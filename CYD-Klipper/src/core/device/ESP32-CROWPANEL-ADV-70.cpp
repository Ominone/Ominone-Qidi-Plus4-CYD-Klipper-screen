// Elecrow CrowPanel Advance 7.0" (DIS02170A), hardware V1.3, V1.4 and V1.5.
// Pins and timings from Elecrow's V1.3/V1.4/V1.5 examples:
// https://github.com/Elecrow-RD/CrowPanel-Advance-7-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480

#ifdef CYD_SCREEN_DRIVER_ESP32_CROWPANEL_ADV_70
#include "../screen_driver.h"
#include "lvgl.h"
#include "../../conf/global_config.h"
#include <Arduino.h>
#include <LovyanGFX.hpp>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <new>
#include <algorithm>

#ifdef CYD_SCREEN_VERTICAL
#error "Vertical screen not supported with the ESP32_CROWPANEL_ADV_70 driver"
#endif

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 1, 0)
#error "This display needs bounce buffers, so Arduino core 3.x. Build it with tools/build.ps1 (see CLAUDE.md)"
#endif

#define PANEL_I2C_PORT 0
#define PANEL_I2C_SDA 15
#define PANEL_I2C_SCL 16
#define PANEL_I2C_FREQ 100000
#define GT911_ADDR 0x5D
#define GT911_INT 1
// An onboard microcontroller controls the backlight and the touch reset line
#define BOARD_MCU_ADDR 0x30
#define BOARD_MCU_TOUCH_RESET 250
#define BOARD_MCU_BACKLIGHT_OFF 245 // 0 = brightest, 244 = dimmest, 245 = off

// Buzzer: one fixed pitch, no volume. Not in Elecrow's documentation, but proven on V1.5 boards
#define BOARD_MCU_BUZZER_ON 246
#define BOARD_MCU_BUZZER_OFF 247

#define DRAW_BUFFER_LINES 24

// Pixel clock. 16 MHz = 39 Hz refresh, 14 MHz = 34 Hz. Below 14 MHz the panel rejects the signal and shows its
// built-in color test. Both 14 and 16 are proven on this panel model; some units glitch at the bottom edge with 14.
#ifndef PANEL_PCLK_HZ
#define PANEL_PCLK_HZ 16000000
#endif

// The panel is fed from two small buffers in internal RAM, which are refilled from the picture in PSRAM. Feeding it
// from PSRAM directly (as LovyanGFX does) makes the picture flicker and shift whenever Wi-Fi, the camera or drawing
// keep the PSRAM busy. The screen height must be a multiple of this. Uses 2 * 800 * 2 bytes per line.
#ifndef PANEL_BOUNCE_LINES
#define PANEL_BOUNCE_LINES 20
#endif

static lv_disp_draw_buf_t draw_buf;
static lv_color_t buf[CYD_SCREEN_WIDTH_PX * DRAW_BUFFER_LINES];

static esp_lcd_panel_handle_t panel = nullptr;

// Drawing goes to a hidden picture, which is shown when it is complete. Drawing on the visible one makes pages ripple
// while they scroll. frames[1] is null if there was no memory for it; then the visible one is used after all.
static uint16_t *frames[2] = {nullptr, nullptr};
static int shown_frame = 0;
static volatile uint32_t frames_sent = 0;
static uint32_t shown_since;
static bool drawing = false;

// What the last drawing changed. The other picture doesn't have it yet
static lv_area_t changed_areas[LV_INV_BUF_SIZE];
static int changed_count = 0;

static bool IRAM_ATTR on_frame_sent(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *event_data, void *user_ctx)
{
    frames_sent = frames_sent + 1;
    return false;
}

// LovyanGFX is only used for touch and I2C. Created in screen_setup(), in zeroed static memory: LovyanGFX leaves some
// members uninitialized and relies on static objects being zeroed.
alignas(lgfx::Touch_GT911) static uint8_t touch_storage[sizeof(lgfx::Touch_GT911)];
static lgfx::Touch_GT911 *touch = nullptr;

static bool start_panel()
{
    static const int data_pins[] = {
        21, 47, 48, 45, 38,    // B0-B4
        9, 10, 11, 12, 13, 14, // G0-G5
        7, 17, 18, 3, 46,      // R0-R4
    };

    esp_lcd_rgb_panel_config_t config = {};
    config.clk_src = LCD_CLK_SRC_DEFAULT;
    config.timings.pclk_hz = PANEL_PCLK_HZ;
    config.timings.h_res = CYD_SCREEN_WIDTH_PX;
    config.timings.v_res = CYD_SCREEN_HEIGHT_PX;
    config.timings.hsync_pulse_width = 4;
    config.timings.hsync_back_porch = 8;
    config.timings.hsync_front_porch = 8;
    config.timings.vsync_pulse_width = 4;
    config.timings.vsync_back_porch = 8;
    config.timings.vsync_front_porch = 8;
    config.timings.flags.pclk_active_neg = 1;
    config.data_width = 16;
    config.bits_per_pixel = 16;
    config.num_fbs = 2;
    config.bounce_buffer_size_px = CYD_SCREEN_WIDTH_PX * PANEL_BOUNCE_LINES;
    config.hsync_gpio_num = 40;
    config.vsync_gpio_num = 41;
    config.de_gpio_num = 42;
    config.pclk_gpio_num = 39;
    config.disp_gpio_num = -1;
    config.flags.fb_in_psram = 1;
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 4, 0)
    config.sram_trans_align = 4;
    config.psram_trans_align = 64;
#endif

    for (int i = 0; i < 16; i++)
    {
        config.data_gpio_nums[i] = data_pins[i];
    }

    esp_err_t result = esp_lcd_new_rgb_panel(&config, &panel);

    if (result == ESP_ERR_NO_MEM)
    {
        config.num_fbs = 1;
        result = esp_lcd_new_rgb_panel(&config, &panel);
    }

    if (result == ESP_OK)
    {
        esp_lcd_rgb_panel_event_callbacks_t callbacks = {};
        callbacks.on_bounce_frame_finish = on_frame_sent;
        result = esp_lcd_rgb_panel_register_event_callbacks(panel, &callbacks, nullptr);
    }

    if (result == ESP_OK) result = esp_lcd_panel_reset(panel);
    if (result == ESP_OK) result = esp_lcd_panel_init(panel);

    if (result != ESP_OK)
    {
        Serial.printf("Display: FAILED (%s)\n", esp_err_to_name(result));
        panel = nullptr;
        return false;
    }

    if (config.num_fbs == 2)
    {
        esp_lcd_rgb_panel_get_frame_buffer(panel, 2, (void **)&frames[0], (void **)&frames[1]);
    }

    Serial.printf("Display: ok, %d MHz, %d bounce lines, %d pictures\n", PANEL_PCLK_HZ / 1000000, PANEL_BOUNCE_LINES, config.num_fbs);
    return true;
}

static void start_touch()
{
    touch = new (touch_storage) lgfx::Touch_GT911();
    auto config = touch->config();
    config.x_min = 0;
    config.x_max = CYD_SCREEN_WIDTH_PX;
    config.y_min = 0;
    config.y_max = CYD_SCREEN_HEIGHT_PX;
    config.pin_int = -1;
    config.pin_rst = -1;
    config.bus_shared = false;
    config.offset_rotation = 0;
    config.i2c_port = PANEL_I2C_PORT;
    config.i2c_addr = GT911_ADDR;
    config.pin_sda = PANEL_I2C_SDA;
    config.pin_scl = PANEL_I2C_SCL;
    config.freq = 400000;
    touch->config(config);
    touch->init();
}

// Makes the hidden picture ready to draw on. Call it before the first pixels of a drawing
static void begin_frame()
{
    // Until the display has really switched, the picture we want to draw on is still visible
    for (int i = 0; i < 100 && frames_sent == shown_since; i++)
    {
        delay(1);
    }

    lv_disp_t *disp = _lv_refr_get_disp_refreshing();

    for (int i = 0; i < changed_count; i++)
    {
        lv_area_t *area = &changed_areas[i];
        bool drawn_again = false;

        // Usually true while scrolling or showing the camera, which saves a lot of copying
        for (int j = 0; j < disp->inv_p && !drawn_again; j++)
        {
            drawn_again = !disp->inv_area_joined[j] && _lv_area_is_in(area, &disp->inv_areas[j], 0);
        }

        if (drawn_again)
        {
            continue;
        }

        int width = lv_area_get_width(area);
        int x = global_config.rotate_screen ? CYD_SCREEN_WIDTH_PX - 1 - area->x2 : area->x1;
        int first = global_config.rotate_screen ? CYD_SCREEN_HEIGHT_PX - 1 - area->y2 : area->y1;

        for (int y = first; y < first + lv_area_get_height(area); y++)
        {
            int offset = y * CYD_SCREEN_WIDTH_PX + x;
            memcpy(frames[1 - shown_frame] + offset, frames[shown_frame] + offset, width * sizeof(uint16_t));
        }
    }

    changed_count = 0;

    for (int i = 0; i < disp->inv_p; i++)
    {
        if (!disp->inv_area_joined[i])
        {
            changed_areas[changed_count++] = disp->inv_areas[i];
        }
    }
}

static void show_frame()
{
    shown_frame = 1 - shown_frame;
    // Given one of its own pictures, the driver copies nothing and switches to it when the current one is sent
    esp_lcd_panel_draw_bitmap(panel, 0, 0, CYD_SCREEN_WIDTH_PX, CYD_SCREEN_HEIGHT_PX, frames[shown_frame]);
    shown_since = frames_sent;
}

static void push_pixels(int x, int y, int w, int h, uint16_t* pixels)
{
    if (panel == nullptr)
    {
        return;
    }

    if (global_config.rotate_screen)
    {
        std::reverse(pixels, pixels + w * h);
        x = CYD_SCREEN_WIDTH_PX - x - w;
        y = CYD_SCREEN_HEIGHT_PX - y - h;
    }

    if (frames[1] == nullptr)
    {
        esp_lcd_panel_draw_bitmap(panel, x, y, x + w, y + h, pixels);
        return;
    }

    uint16_t *to = frames[1 - shown_frame] + y * CYD_SCREEN_WIDTH_PX + x;

    for (int i = 0; i < h; i++)
    {
        memcpy(to + i * CYD_SCREEN_WIDTH_PX, pixels + i * w, w * sizeof(uint16_t));
    }
}

static bool read_touch(uint16_t* x, uint16_t* y)
{
    lgfx::touch_point_t point;

    if (touch == nullptr || touch->getTouchRaw(&point, 1) == 0)
    {
        return false;
    }

    *x = global_config.rotate_screen ? CYD_SCREEN_WIDTH_PX - 1 - point.x : point.x;
    *y = global_config.rotate_screen ? CYD_SCREEN_HEIGHT_PX - 1 - point.y : point.y;
    return true;
}

static bool board_mcu_write(uint8_t command)
{
    return lgfx::i2c::transactionWrite(PANEL_I2C_PORT, BOARD_MCU_ADDR, &command, 1, PANEL_I2C_FREQ).has_value();
}

static bool gt911_present()
{
    // Read the first byte of the product ID register (0x8140), which is '9'
    const uint8_t reg[] = {0x81, 0x40};
    uint8_t id = 0;
    return lgfx::i2c::transactionWriteRead(PANEL_I2C_PORT, GT911_ADDR, reg, sizeof(reg), &id, 1, PANEL_I2C_FREQ).has_value() && id == '9';
}

// The board's microcontroller can start later than the ESP32, and ignores commands until then
static bool board_mcu_wait()
{
    for (int attempt = 0; attempt < 60; attempt++)
    {
        if (board_mcu_write(0)) // Full brightness
        {
            Serial.printf("Backlight controller ready after %d tries\n", attempt + 1);
            return true;
        }

        delay(50);
    }

    Serial.println("Backlight controller not answering");
    return false;
}

static void touch_wake()
{
    // Unlike Elecrow's example, give up eventually so the display still works without touch
    for (int attempt = 0; attempt < 10; attempt++)
    {
        if (gt911_present())
        {
            Serial.println("Touch controller ready");
            return;
        }

        // INT held low while the touch controller resets selects address 0x5D
        board_mcu_write(BOARD_MCU_TOUCH_RESET);
        pinMode(GT911_INT, OUTPUT);
        digitalWrite(GT911_INT, LOW);
        delay(120);
        pinMode(GT911_INT, INPUT);
        delay(100);
    }

    Serial.println("Touch controller not found");
}

static int pending_brightness = -1;

void screen_setBrightness(unsigned char brightness)
{
    uint8_t command = brightness == 0
        ? BOARD_MCU_BACKLIGHT_OFF
        : (uint8_t)((255 - brightness) * 244 / 254);

    pending_brightness = brightness;

    for (int attempt = 0; attempt < 3; attempt++)
    {
        if (board_mcu_write(command))
        {
            pending_brightness = -1;
            return;
        }

        delay(5);
    }
}

static void buzzer_off()
{
    // It must never stay on
    for (int attempt = 0; attempt < 20 && !board_mcu_write(BOARD_MCU_BUZZER_OFF); attempt++)
    {
        delay(5);
    }
}

static const uint16_t* sound_pattern;
static unsigned int sound_length;
static unsigned int sound_step;
static bool sound_ok;
static lv_timer_t* sound_timer = NULL;

static void sound_tick(lv_timer_t* timer)
{
    if (sound_step >= sound_length)
    {
        Serial.println(sound_ok ? "Chime: played" : "Chime: buzzer not answering");
        sound_timer = NULL;
        lv_timer_del(timer);
        return;
    }

    if (sound_step % 2 == 0)
    {
        sound_ok = board_mcu_write(BOARD_MCU_BUZZER_ON) && sound_ok;
    }
    else
    {
        buzzer_off();
    }

    lv_timer_set_period(timer, LV_MAX(1, sound_pattern[sound_step]));
    sound_step++;
}

// Milliseconds on, off, on, off ... Plays from a timer, so that the screen keeps working. The touch controller is on the
// same wires, so this can't be a task of its own
static void play(const uint16_t* pattern, unsigned int length)
{
    buzzer_off();
    sound_pattern = pattern;
    sound_length = length;
    sound_step = 0;
    sound_ok = true;

    if (sound_timer == NULL)
    {
        sound_timer = lv_timer_create(sound_tick, 1, NULL);
    }

    lv_timer_set_period(sound_timer, 1);
}

void buzzer_chime()
{
    static const uint16_t pattern[] = {50, 80, 50, 80, 50, 80, 180, 350, 50, 80, 50, 80, 50, 80, 180, 0};
    play(pattern, 16);
}

void buzzer_alarm()
{
    static const uint16_t pattern[] = {350, 150, 350, 150, 350, 300, 350, 150, 350, 150, 350, 0};
    play(pattern, 12);
}

void set_invert_display()
{
    lv_obj_invalidate(lv_scr_act());
}

static void screen_lv_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p)
{
    uint32_t w = (area->x2 - area->x1 + 1);
    uint32_t h = (area->y2 - area->y1 + 1);

    if (global_config.printer_config[global_config.printer_index].invert_colors)
    {
        for (uint32_t i = 0; i < w * h; i++)
        {
            color_p[i].full ^= 0xFFFF;
        }
    }

#ifdef EMULATOR_TEST
    static int count = 0;
    if (count++ < 25) Serial.printf("flush %d..%d,%d..%d px %04x\n", area->x1, area->x2, area->y1, area->y2, color_p[w * h / 2].full);
    lv_disp_flush_ready(disp);
    return;
#endif
    const bool hidden = panel != nullptr && frames[1] != nullptr;

    if (hidden && !drawing)
    {
        begin_frame();
        drawing = true;
    }

    push_pixels(area->x1, area->y1, w, h, (uint16_t *)color_p);

    if (hidden && lv_disp_flush_is_last(disp))
    {
        show_frame();
        drawing = false;
    }

    lv_disp_flush_ready(disp);
}

static void screen_lv_touchRead(lv_indev_drv_t *indev_driver, lv_indev_data_t *data)
{
    uint16_t touchX = 0, touchY = 0;
    data->state = LV_INDEV_STATE_REL;

    // Try again later if the backlight didn't accept its last setting
    static unsigned long last_retry = 0;

    if (pending_brightness >= 0 && millis() - last_retry > 1000)
    {
        last_retry = millis();
        screen_setBrightness(pending_brightness);
    }

#ifdef EMULATOR_TEST
    return;
#endif
    if (read_touch(&touchX, &touchY) && touchX < CYD_SCREEN_WIDTH_PX && touchY < CYD_SCREEN_HEIGHT_PX)
    {
        data->state = LV_INDEV_STATE_PR;
        data->point.x = touchX;
        data->point.y = touchY;
    }
}

void screen_setup()
{
    lgfx::i2c::init(PANEL_I2C_PORT, PANEL_I2C_SDA, PANEL_I2C_SCL);
    delay(50);
    board_mcu_wait();
    buzzer_off(); // In case the ESP32 restarted during a chime
    touch_wake();
    Serial.printf("PSRAM: %u bytes\n", ESP.getPsramSize());

#ifndef EMULATOR_TEST
    start_panel();
    start_touch();
    Serial.printf("Internal RAM free: %u, largest block %u\n", heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
#endif

    lv_init();
    lv_disp_draw_buf_init(&draw_buf, buf, NULL, CYD_SCREEN_WIDTH_PX * DRAW_BUFFER_LINES);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = CYD_SCREEN_WIDTH_PX;
    disp_drv.ver_res = CYD_SCREEN_HEIGHT_PX;
    disp_drv.flush_cb = screen_lv_flush;
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = screen_lv_touchRead;
    lv_indev_drv_register(&indev_drv);
}

#endif // CYD_SCREEN_DRIVER_ESP32_CROWPANEL_ADV_70
