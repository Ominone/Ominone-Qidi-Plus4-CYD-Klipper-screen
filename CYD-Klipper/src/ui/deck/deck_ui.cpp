// "Deck" interface for large landscape screens: cards, labeled icons and fixed tabs along the bottom.
// Replaces the sidebar of nav_buttons.cpp when CYD_DECK_UI is defined.
#ifdef CYD_DECK_UI
#include "deck_ui.h"
#include "deck_icons.h"
#include "../nav_buttons.h"
#include "../ui_utils.h"
#include "../macros.h"
#include "../camera_view.h"
#include "../../demo/demo.h"
#include "../alerts.h"
#include "../graph_view.h"
#include "../bed_view.h"
#include "../screws_view.h"
#include "../../core/bed_screws.h"
#include "../../core/semaphore.h"
#include "../job_page.h"
#include "../panels/panel.h"
#include "../../conf/global_config.h"
#include "../../core/camera_stream.h"
#include "../../core/lv_setup.h"
#include "../../core/screen_driver.h"
#include "../../core/clock.h"
#include "../../core/file_list.h"
#include "../../core/graph_loader.h"
#include "../../core/last_print.h"
#include "../../core/printer_commands.h"
#include "../../core/printer_job.h"
#include "../../core/current_printer.h"
#include "../../core/printer_integration.hpp"
#include <Arduino.h>
#include <Preferences.h>
#include <stdio.h>

#if CYD_SCREEN_WIDTH_PX != 800 || CYD_SCREEN_HEIGHT_PX != 480
#error "The deck interface is laid out for 800x480 screens"
#endif

LV_FONT_DECLARE(deck_font_small);
LV_FONT_DECLARE(deck_font_base);
LV_FONT_DECLARE(deck_font_mid);
LV_FONT_DECLARE(deck_font_temp);

#define C_BG lv_color_hex(0x11161B)
#define C_TABS lv_color_hex(0x181E24)
#define C_CARD lv_color_hex(0x1D242B)
#define C_TILE lv_color_hex(0x29323A)
#define C_LINE lv_color_hex(0x36414B)
#define C_OUTLINE lv_color_hex(0x4C5963)
#define C_TEXT lv_color_hex(0xF1F4F6)
#define C_MUTED lv_color_hex(0xB4BFC8)
// The accent color can be chosen in the settings
#define C_ACCENT lv_color_hex(deck_accent())
#define C_ON_ACCENT lv_color_hex(deck_on_accent())
#define C_ACCENT_DIM tint(C_ACCENT, 41, C_TABS)
#define C_STOP lv_color_hex(0x46252A)
#define C_ON_STOP lv_color_hex(0xFFB0A6)
#define C_WARN lv_color_hex(0xB3261E)
#define C_HEATING lv_color_hex(0xFF5247)
#define C_CHANGED lv_color_hex(0xF5B649) // Always yellow, also with another accent color
#define C_ON_COOL lv_color_hex(0xA9D8FF)

// Each kind of control has its own color. Red is only for heating, stopping and warnings
#define COLOR_FAN 0x5FB8FF
#define COLOR_OFFSET 0xC39BFF
#define COLOR_SPEED 0x74D68F
#define COLOR_FLOW 0xFF9F5A
#define COLOR_MESH 0x58CDB8
#define COLOR_ESTOP 0xFF8A80
static const uint32_t axis_colors[] = {0xFF8A80, 0x74D68F, 0x5FB8FF};

#define GAP 12
#define RADIUS 14
#define PAGE_HEIGHT (CYD_SCREEN_HEIGHT_PX - DECK_TABS_HEIGHT_PX)
#define CAMERA_WIDTH 512
#define CAMERA_HEIGHT 288
#define SIDE_X (GAP * 2 + CAMERA_WIDTH)
#define SIDE_WIDTH (CYD_SCREEN_WIDTH_PX - SIDE_X - GAP)
#define ROW2_Y (GAP * 2 + CAMERA_HEIGHT)
#define ROW2_HEIGHT (PAGE_HEIGHT - ROW2_Y - GAP)

#define CONFIRM_MS 4000
#define DATA_STALE_MS 5000
#define CHAMBER_MIN_TEMP 45
#define CHAMBER_MAX_TEMP 65
#define PREHEAT_CHIME_MS (20 * 60 * 1000UL)
#define PREHEAT_REACHED 2 // Degrees below the target that count as reached ...
#define PREHEAT_LOST 5    // ... and as cooled down again, for example with the door open

// ---------------------------------------------------------------- colors

typedef struct {
    uint32_t color;
    uint32_t text; // On top of the color
} Accent;

static const Accent accents[] = {{0xF5B649, 0x1B1508}, {0x5FB8FF, 0x08151F}, {0x74D68F, 0x0A190F}, {0xC39BFF, 0x170F22}};
#define ACCENT_COUNT 4
static unsigned char accent = 0;

uint32_t deck_accent()
{
    return accents[accent].color;
}

uint32_t deck_on_accent()
{
    return accents[accent].text;
}

static void load_accent()
{
    Preferences preferences;

    if (preferences.begin("deck", true))
    {
        accent = preferences.getUChar("accent", 0);
        preferences.end();
    }

    if (accent >= ACCENT_COUNT)
    {
        accent = 0;
    }
}

// A dark background with some color in it: strength 0 to 255
static lv_color_t tint(lv_color_t color, uint8_t strength, lv_color_t background)
{
    return lv_color_mix(color, background, strength);
}

// ---------------------------------------------------------------- heaters

typedef struct {
    const char* name;
    PrinterTemperatureDevice device;
    PrinterTemperatureDeviceIndex index;
    const lv_img_dsc_t* icon_small;
    const lv_img_dsc_t* icon_large;
    uint32_t color;
} Heater;

static const Heater heaters[] = {
    {"Nozzle", PrinterTemperatureDeviceNozzle1, PrinterTemperatureDeviceIndexNozzle1, &deck_icon_nozzle_24, &deck_icon_nozzle_34, 0xFF9470},
    {"Bed", PrinterTemperatureDeviceBed, PrinterTemperatureDeviceIndexBed, &deck_icon_bed_24, &deck_icon_bed_34, 0x58CDB8},
    {"Chamber", PrinterTemperatureDeviceChamber, PrinterTemperatureDeviceIndexChamber, &deck_icon_chamber_24, &deck_icon_chamber_34, 0x9DB2FF},
};

static bool has_chamber()
{
    return get_current_printer()->supported_temperature_devices & PrinterTemperatureDeviceChamber;
}

static int heater_count()
{
    return has_chamber() ? 3 : 2;
}

// There are two Preheat buttons if the printer has a chamber heater: with and without the chamber
static unsigned short preheat_bed = 100;
static unsigned short preheat_chamber = 60;
static unsigned short preheat_bed_only = 60;
// Minutes until a preheat is turned off if no print starts, 0 = never
static unsigned short preheat_off_after = 60;

static bool is_bed_preheat(int temp)
{
    return temp >= 30 && temp <= 120;
}

static void load_preheat()
{
    static bool loaded = false;

    if (loaded)
    {
        return;
    }

    loaded = true;
    Preferences preferences;

    if (preferences.begin("deck", true))
    {
        preheat_bed = preferences.getUShort("bed", preheat_bed);
        preheat_chamber = preferences.getUShort("chamber", preheat_chamber);
        preheat_bed_only = preferences.getUShort("bed_only", preheat_bed_only);
        preheat_off_after = preferences.getUShort("off_after", preheat_off_after);
        preferences.end();
    }

    // Older versions saved 0 when nothing was typed
    if (!is_bed_preheat(preheat_bed)) preheat_bed = 100;
    if (!is_bed_preheat(preheat_bed_only)) preheat_bed_only = 60;
}

static void save_preheat()
{
    if (demo_is_on())
    {
        return;
    }

    Preferences preferences;
    preferences.begin("deck", false);
    preferences.putUShort("bed", preheat_bed);
    preferences.putUShort("chamber", preheat_chamber);
    preferences.putUShort("bed_only", preheat_bed_only);
    preferences.putUShort("off_after", preheat_off_after);
    preferences.end();
}

// Temperature history for the graph: one sample per 10 seconds, 20 minutes in total
#define HISTORY_SIZE 120
#define HISTORY_INTERVAL_MS 10000
static lv_coord_t history[3][HISTORY_SIZE];
static lv_obj_t* chart = NULL;
static lv_obj_t* chart_labels[3];
static lv_chart_series_t* chart_series[3];

static void chart_refresh()
{
    int highest = 0;

    for (int i = 0; i < heater_count(); i++)
    {
        for (int j = 0; j < HISTORY_SIZE; j++)
        {
            if (history[i][j] != LV_CHART_POINT_NONE)
            {
                highest = LV_MAX(highest, history[i][j]);
            }
        }
    }

    int range = LV_MAX(100, (highest + 49) / 50 * 50);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, range);
    lv_label_set_text_fmt(chart_labels[0], "%d", range);
    lv_label_set_text_fmt(chart_labels[1], "%d", range / 2);
    lv_label_set_text(chart_labels[2], "0");
    lv_chart_refresh(chart);
}

static void history_sample(lv_timer_t* timer)
{
    PrinterData* data = get_current_printer_data();

    for (int i = 0; i < 3; i++)
    {
        memmove(history[i], history[i] + 1, sizeof(history[i]) - sizeof(history[i][0]));
        bool known = data->state > PrinterStateError && i < heater_count();
        history[i][HISTORY_SIZE - 1] = known ? (lv_coord_t)(data->temperatures[heaters[i].index] + 0.5f) : LV_CHART_POINT_NONE;
    }

    if (chart != NULL)
    {
        chart_refresh();
    }
}

// ---------------------------------------------------------------- building blocks

static lv_obj_t* create_box(lv_obj_t* parent, int x, int y, int w, int h, lv_color_t color)
{
    lv_obj_t* box = lv_create_empty_panel(parent);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_size(box, w, h);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(box, color, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, RADIUS, 0);
    return box;
}

static lv_obj_t* create_label(lv_obj_t* parent, const char* text, const lv_font_t* font, lv_color_t color)
{
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    return label;
}

static lv_obj_t* create_icon(lv_obj_t* parent, const lv_img_dsc_t* icon, lv_color_t color)
{
    lv_obj_t* img = lv_img_create(parent);
    lv_img_set_src(img, icon);
    lv_obj_set_style_img_recolor(img, color, 0);
    lv_obj_set_style_img_recolor_opa(img, LV_OPA_COVER, 0);
    return img;
}

static void subscribe(lv_obj_t* obj, lv_event_cb_t callback, const void* user_data = NULL)
{
    lv_obj_add_event_cb(obj, callback, LV_EVENT_MSG_RECEIVED, (void*)user_data);
    lv_msg_subscribe_obj(DATA_PRINTER_DATA, obj, NULL);
}

// Printer data arrives every second. Setting a style redraws the object, so only do that when it changes
static void change_bg(lv_obj_t* obj, lv_color_t color)
{
    if (lv_obj_get_style_bg_color(obj, 0).full != color.full)
    {
        lv_obj_set_style_bg_color(obj, color, 0);
    }
}

static void change_text(lv_obj_t* label, const char* text, lv_color_t color)
{
    if (strcmp(lv_label_get_text(label), text) != 0)
    {
        lv_label_set_text(label, text);
    }

    if (lv_obj_get_style_text_color(label, 0).full != color.full)
    {
        lv_obj_set_style_text_color(label, color, 0);
    }
}

// An icon on a tinted square. It is one object, because long lists have many of them
static lv_obj_t* create_badge(lv_obj_t* parent, const lv_img_dsc_t* icon, lv_color_t color, int size)
{
    lv_obj_t* img = create_icon(parent, icon, color);
    lv_obj_set_style_pad_all(img, (size - icon->header.w) / 2, 0);
    lv_obj_set_style_bg_color(img, tint(color, 48, C_CARD), 0);
    lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(img, 11, 0);
    return img;
}

static lv_obj_t* create_bar(lv_obj_t* parent, int x, int y, int w, int h, int range, lv_color_t color)
{
    lv_obj_t* bar = lv_bar_create(parent);
    lv_obj_set_pos(bar, x, y);
    lv_obj_set_size(bar, w, h);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_bar_set_range(bar, 0, range);
    lv_obj_set_style_bg_color(bar, C_LINE, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar, color, LV_PART_INDICATOR);
    return bar;
}

// Progress from 0 to 1000 around a circle
static lv_obj_t* create_ring(lv_obj_t* parent, int x, int y, int size, int width)
{
    lv_obj_t* ring = lv_arc_create(parent);
    lv_obj_remove_style(ring, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ring, x, y);
    lv_obj_set_size(ring, size, size);
    lv_obj_set_style_pad_all(ring, 0, 0);
    lv_arc_set_rotation(ring, 270);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_arc_set_range(ring, 0, 1000);
    lv_obj_set_style_arc_width(ring, width, 0);
    lv_obj_set_style_arc_width(ring, width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring, C_LINE, 0);
    lv_obj_set_style_arc_color(ring, C_ACCENT, LV_PART_INDICATOR);
    return ring;
}

static lv_obj_t* create_centered(lv_obj_t* parent, int y, const char* text, const lv_font_t* font, lv_color_t color)
{
    lv_obj_t* label = create_label(parent, text, font, color);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

// Large button with an icon above its text. Returns the button, the text label is its second child
static lv_obj_t* create_tile(lv_obj_t* parent, int x, int y, int w, int h, const lv_img_dsc_t* icon, const char* text, lv_color_t bg, lv_color_t fg, lv_event_cb_t callback, const void* user_data = NULL)
{
    lv_obj_t* btn = lv_btn_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, RADIUS, 0);
    lv_obj_set_style_bg_color(btn, bg, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_layout_flex_column(btn, LV_FLEX_ALIGN_CENTER, 0, 4);
    lv_obj_add_event_cb(btn, callback, LV_EVENT_CLICKED, (void*)user_data);
    create_icon(btn, icon, fg);
    create_label(btn, text, &deck_font_base, fg);
    lv_obj_set_style_bg_opa(btn, LV_OPA_50, LV_STATE_DISABLED); // Its color would look usable otherwise
    return btn;
}

static void set_enabled(lv_obj_t* btn, bool enabled)
{
    if (enabled)
    {
        lv_obj_clear_state(btn, LV_STATE_DISABLED);
    }
    else
    {
        lv_obj_add_state(btn, LV_STATE_DISABLED);
    }

    for (unsigned int i = 0; i < lv_obj_get_child_cnt(btn); i++)
    {
        lv_obj_set_style_opa(lv_obj_get_child(btn, i), enabled ? LV_OPA_COVER : LV_OPA_50, 0);
    }
}

static bool is_idle()
{
    // The printer calls itself idle during a Shake&Tune test, and while it levels the bed
    return get_current_printer_data()->state == PrinterStateIdle && !printer_job_is_running();
}

// ---------------------------------------------------------------- actions

static void goto_panel(lv_event_t* e)
{
    nav_buttons_setup((PANEL_TYPE)(intptr_t)lv_event_get_user_data(e));
}

static void run_feature(lv_event_t* e)
{
    current_printer_execute_feature((PrinterFeatures)(intptr_t)lv_event_get_user_data(e));
}

static int preheat_bed_target(bool bed_only)
{
    return bed_only ? preheat_bed_only : preheat_bed;
}

static int preheat_chamber_target(bool bed_only)
{
    return bed_only ? 0 : preheat_chamber;
}

// The preheat that was started with a button on this screen
static unsigned long heating_since = 0; // 0 = none
static lv_obj_t* starting = NULL; // The message that a print is being started
static int heating_bed;
static int heating_chamber;

static void click_preheat(lv_event_t* e)
{
    bool bed_only = lv_event_get_user_data(e) != NULL;

    if (!is_idle())
    {
        return;
    }

    if (has_chamber())
    {
        int chamber = preheat_chamber_target(bed_only);

        // Also turns the chamber off, if it was still on for another material
        if (chamber > 0 || get_current_printer_data()->target_temperatures[PrinterTemperatureDeviceIndexChamber] > 0)
        {
            current_printer_set_target_temperature(PrinterTemperatureDeviceChamber, chamber);
        }
    }

    current_printer_set_target_temperature(PrinterTemperatureDeviceBed, preheat_bed_target(bed_only));
    heating_since = millis() | 1;
    heating_bed = preheat_bed_target(bed_only);
    heating_chamber = preheat_chamber_target(bed_only);
}

// Turns the heaters off if no print starts. Only for a preheat from this screen that nobody has changed since
static void preheat_off_tick()
{
    PrinterData* data = get_current_printer_data();
    BasePrinter* printer = get_current_printer();

    if (heating_since == 0 || data->state <= PrinterStateError || printer->last_data_ms == 0 || millis() - printer->last_data_ms > DATA_STALE_MS || printer_job_is_running())
    {
        return;
    }

    unsigned long age = millis() - heating_since;
    bool same = (int)data->target_temperatures[PrinterTemperatureDeviceIndexBed] == heating_bed
        && (!has_chamber() || (int)data->target_temperatures[PrinterTemperatureDeviceIndexChamber] == heating_chamber);

    if (data->state != PrinterStateIdle || (!same && age > 15000))
    {
        LOG_LN("Preheat: in use or changed, so it won't be turned off");
        heating_since = 0;
        return;
    }

    if (same && preheat_off_after > 0 && age >= preheat_off_after * 60000UL && starting == NULL)
    {
        LOG_LN("Preheat: no print started, turning the heaters off");
        heating_since = 0;
        current_printer_execute_feature(PrinterFeatureCooldown);
        char text[120];
        snprintf(text, sizeof(text), "No print started within %d minutes after you tapped Preheat.", preheat_off_after);
        alerts_show_note("The heaters were turned off", text);
    }
}


// How far the heaters of a preheat button are below their targets. -1 if the printer isn't set to these temperatures
static int preheat_missing(bool bed_only)
{
    PrinterData* data = get_current_printer_data();
    int bed = preheat_bed_target(bed_only);
    int chamber = has_chamber() ? preheat_chamber_target(bed_only) : 0;

    if (bed <= 0 || (int)data->target_temperatures[PrinterTemperatureDeviceIndexBed] != bed
        || (has_chamber() && (int)data->target_temperatures[PrinterTemperatureDeviceIndexChamber] != chamber))
    {
        return -1;
    }

    float missing = bed - data->temperatures[PrinterTemperatureDeviceIndexBed];

    if (chamber > 0)
    {
        missing = LV_MAX(missing, chamber - data->temperatures[PrinterTemperatureDeviceIndexChamber]);
    }

    return missing > 0 ? (int)ceilf(missing) : 0;
}

typedef struct {
    int preheat; // Which preheat is being timed, 0 = none
    bool warm;
    bool done;
    unsigned long warm_since;
} PreheatTimer;

// Returns true once per preheat, when it has been at its temperatures long enough
static bool preheat_timer_update(PreheatTimer* timer, int preheat, int missing, unsigned long now)
{
    if (preheat != timer->preheat)
    {
        *timer = {};
        timer->preheat = preheat;
    }

    if (preheat == 0 || timer->done)
    {
        return false;
    }

    if (!timer->warm && missing <= PREHEAT_REACHED)
    {
        timer->warm = true;
        timer->warm_since = now;
        LOG_LN("Preheat: at temperature, 20 minutes start");
    }
    else if (timer->warm && missing > PREHEAT_LOST)
    {
        timer->warm = false;
        LOG_LN("Preheat: cooled down, 20 minutes start again later");
    }

    timer->done = timer->warm && now - timer->warm_since >= PREHEAT_CHIME_MS;
    return timer->done;
}

static void preheat_chime_tick()
{
    static PreheatTimer timer;
    BasePrinter* printer = get_current_printer();
    PrinterState state = get_current_printer_data()->state;

    // Without live temperatures, wait. The time keeps counting
    if (state <= PrinterStateError || printer->last_data_ms == 0 || millis() - printer->last_data_ms > DATA_STALE_MS || printer_job_is_running())
    {
        return;
    }

    int preheat = 0;
    int missing = 0;

    if (state == PrinterStateIdle)
    {
        for (int bed_only = 0; bed_only < 2 && preheat == 0; bed_only++)
        {
            missing = preheat_missing(bed_only);
            // The temperatures are part of it, so that a changed setting starts again
            preheat = missing < 0 ? 0 : (preheat_bed_target(bed_only) << 8) + preheat_chamber_target(bed_only) + 1;
        }
    }

    if (preheat_timer_update(&timer, preheat, missing, millis()))
    {
        LOG_LN("Preheat: 20 minutes at temperature");
        if (alerts_sound_allowed()) buzzer_chime();
    }
}

static void click_cooldown(lv_event_t* e)
{
    // Turning the heaters off would ruin a print
    if (is_idle())
    {
        current_printer_execute_feature(PrinterFeatureCooldown);
    }
}

// Buttons that need a second tap. The first tap changes the text for a few seconds
static lv_obj_t* armed_button = NULL;
static unsigned long armed_at;
static const char* armed_text;

static void disarm()
{
    if (armed_button != NULL)
    {
        lv_label_set_text(lv_obj_get_child(armed_button, lv_obj_get_child_cnt(armed_button) - 1), armed_text);
        armed_button = NULL;
    }
}

static void on_armed_delete(lv_event_t* e)
{
    if (armed_button == lv_event_get_target(e))
    {
        armed_button = NULL;
    }
}

static bool confirm_tap(lv_obj_t* btn, const char* original_text)
{
    if (armed_button == btn)
    {
        disarm();
        return true;
    }

    disarm();
    armed_button = btn;
    armed_text = original_text;
    armed_at = millis();
    lv_label_set_text(lv_obj_get_child(btn, lv_obj_get_child_cnt(btn) - 1), "Sure?");
    return false;
}

static void click_stop(lv_event_t* e)
{
    if (confirm_tap(lv_event_get_target(e), "Stop"))
    {
        current_printer_execute_feature(PrinterFeatureStop);
    }
}

static void click_estop(lv_event_t* e)
{
    if (confirm_tap(lv_event_get_target(e), "Stop now"))
    {
        current_printer_execute_feature(PrinterFeatureEmergencyStop);
    }
}

// Old numbers look just like live ones, so say on every page when the printer stopped sending them
static void update_stale_note()
{
    static lv_obj_t* note = NULL;
    static unsigned long shown_seconds = 0;
    BasePrinter* printer = get_current_printer();
    unsigned long last_data = printer->last_data_ms;
    unsigned long age = millis() - last_data;
    bool stale = last_data != 0 && get_current_printer_data()->state != PrinterStateOffline && age > DATA_STALE_MS && age < 0x80000000UL;

    if (!stale)
    {
        if (note != NULL)
        {
            LOG_LN("Old data note: hidden");
            lv_obj_del(note);
            note = NULL;
        }

        return;
    }

    if (note == NULL)
    {
        LOG_F(("Old data note: shown, %s\n", printer->busy ? "busy" : "no connection"));
        note = create_label(lv_layer_top(), "", &deck_font_small, C_TEXT);
        lv_obj_set_style_bg_color(note, C_WARN, 0);
        lv_obj_set_style_bg_opa(note, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(note, 8, 0);
        lv_obj_set_style_pad_hor(note, 14, 0);
        lv_obj_set_style_pad_ver(note, 7, 0);
        lv_obj_align(note, LV_ALIGN_TOP_MID, 0, GAP * 2);
        shown_seconds = 0;
    }

    if (age / 1000 != shown_seconds)
    {
        shown_seconds = age / 1000;
        lv_label_set_text_fmt(note, printer->busy ? "Printer busy, not updating: numbers are %lu s old" : "No connection: numbers are %lu s old", shown_seconds);
    }
}

// Says why the printer refused a command
static void command_error_tick()
{
    char text[200];
    bool start_failed;

    if (!printer_command_take_error(text, sizeof(text), &start_failed))
    {
        return;
    }

    if (start_failed && starting != NULL)
    {
        lv_obj_del(starting);
    }

    if (strstr(text, "emergency stop") != NULL)
    {
        // Too important to go away by itself
        alerts_show_note("The stop was NOT confirmed", "Use the power switch on the printer if it is still moving or heating.");
        buzzer_alarm();
        return;
    }

    lv_create_popup_message(text, 12000);
}

static void starting_tick();

static void deck_tick(lv_timer_t* timer)
{
    update_stale_note();
    preheat_chime_tick();
    preheat_off_tick();
    command_error_tick();
    starting_tick();
    alerts_tick();

    graph_view_tick();
    bed_view_tick();
    screws_view_tick();

    if (armed_button != NULL && millis() - armed_at > CONFIRM_MS)
    {
        disarm();
    }
}

// ---------------------------------------------------------------- home

static lv_obj_t* camera_image;
static lv_obj_t* camera_tag;
static lv_timer_t* camera_timer;
static lv_img_dsc_t camera_dsc;
static bool camera_has_picture;

static void set_camera_tag(const char* text, lv_color_t color)
{
    if (strcmp(lv_label_get_text(camera_tag), text) != 0)
    {
        lv_label_set_text(camera_tag, text);
        lv_obj_set_style_bg_color(camera_tag, color, 0);
    }
}

static void camera_refresh(lv_timer_t* timer)
{
    CameraFrame frame;

    if (camera_stream_get_frame(&frame))
    {
        lv_img_cache_invalidate_src(&camera_dsc);
        camera_dsc.header.always_zero = 0;
        camera_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
        camera_dsc.header.w = frame.width;
        camera_dsc.header.h = frame.height;
        camera_dsc.data_size = frame.width * frame.height * sizeof(lv_color_t);
        camera_dsc.data = (const uint8_t*)frame.pixels;
        lv_img_set_src(camera_image, &camera_dsc);
        lv_obj_invalidate(camera_image);
        camera_has_picture = true;
    }

    unsigned long age = camera_stream_age_ms();
    char text[40];

    if (!camera_stream_is_old())
    {
        set_camera_tag(!camera_has_picture ? "Connecting to camera" : demo_is_on() ? "Demo picture" : "Live", C_BG);
    }
    else if (camera_has_picture)
    {
        // An old picture looks just like a live one, so always say when it stopped updating
        snprintf(text, sizeof(text), "Not live: %lu s old", age / 1000);
        set_camera_tag(text, C_WARN);
    }
    else
    {
        set_camera_tag("No camera picture", C_WARN);
    }
}

static void on_camera_delete(lv_event_t* e)
{
    camera_stream_stop();
    lv_timer_del(camera_timer);
}

static void open_camera(lv_event_t* e)
{
    camera_view_open();
}

static void click_sleep(lv_event_t* e)
{
    screen_sleep_now();
}

static void create_camera(lv_obj_t* page)
{
    lv_obj_t* card = create_box(page, GAP, GAP, CAMERA_WIDTH, CAMERA_HEIGHT, C_CARD);
    lv_obj_add_event_cb(card, open_camera, LV_EVENT_CLICKED, NULL);

    camera_has_picture = false;
    camera_image = lv_img_create(card);
    lv_obj_center(camera_image);

    camera_tag = create_label(card, "Connecting to camera", &deck_font_small, C_TEXT);
    lv_obj_set_pos(camera_tag, GAP, GAP);
    lv_obj_set_style_bg_color(camera_tag, C_BG, 0);
    lv_obj_set_style_bg_opa(camera_tag, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(camera_tag, 8, 0);
    lv_obj_set_style_pad_hor(camera_tag, 11, 0);
    lv_obj_set_style_pad_ver(camera_tag, 5, 0);

    lv_obj_t* sleep = lv_btn_create(card);
    lv_obj_set_size(sleep, 64, 64);
    lv_obj_align(sleep, LV_ALIGN_TOP_RIGHT, -GAP, GAP);
    lv_obj_set_style_pad_all(sleep, 0, 0);
    lv_obj_set_style_bg_color(sleep, C_BG, 0);
    lv_obj_set_ext_click_area(sleep, GAP);
    lv_obj_add_event_cb(sleep, click_sleep, LV_EVENT_CLICKED, NULL);
    lv_obj_center(create_icon(sleep, &deck_icon_sleep_34, C_TEXT));

    if (get_current_printer()->printer_config->printer_type != PrinterTypeKlipper)
    {
        lv_label_set_text(camera_tag, "No camera for this printer");
        lv_obj_clear_flag(card, LV_OBJ_FLAG_CLICKABLE);
        return;
    }

    if (!camera_stream_start(get_current_printer()->printer_config->printer_host, CAMERA_WIDTH, CAMERA_HEIGHT))
    {
        lv_label_set_text(camera_tag, "Not enough memory for the camera");
        return;
    }

    camera_timer = lv_timer_create(camera_refresh, 30, NULL);
    lv_obj_add_event_cb(card, on_camera_delete, LV_EVENT_DELETE, NULL);
}

// Red as long as the heater is on, also when it has reached its target
static void update_heater_value(lv_event_t* e)
{
    const Heater* heater = (const Heater*)lv_event_get_user_data(e);
    float now = get_current_printer_data()->temperatures[heater->index];
    bool is_on = get_current_printer_data()->target_temperatures[heater->index] > 0;

    char text[12];
    snprintf(text, sizeof(text), "%.0f\xC2\xB0", now);
    change_text(lv_event_get_target(e), text, is_on ? C_HEATING : C_TEXT);
}

// How close the heater is to its target
static void update_heater_bar(lv_event_t* e)
{
    const Heater* heater = (const Heater*)lv_event_get_user_data(e);
    float now = get_current_printer_data()->temperatures[heater->index];
    float target = get_current_printer_data()->target_temperatures[heater->index];
    lv_bar_set_value(lv_event_get_target(e), target > 0 ? LV_MIN(100, (int)(now * 100 / target + 0.5f)) : 0, LV_ANIM_OFF);
}

static void update_heater_target(lv_event_t* e)
{
    const Heater* heater = (const Heater*)lv_event_get_user_data(e);
    lv_obj_t* label = lv_event_get_target(e);
    float target = get_current_printer_data()->target_temperatures[heater->index];
    char text[12];
    snprintf(text, sizeof(text), "/ %.0f", target);
    lv_label_set_text(label, target > 0 ? text : "off");
    lv_obj_align_to(label, lv_obj_get_child(lv_obj_get_parent(label), 2), LV_ALIGN_OUT_RIGHT_BOTTOM, 6, -5);
}

static void create_heater_cards(lv_obj_t* page)
{
    int count = heater_count();
    int width = (CAMERA_WIDTH - GAP * (count - 1)) / count;

    for (int i = 0; i < count; i++)
    {
        const Heater* heater = &heaters[i];
        lv_obj_t* card = create_box(page, GAP + (width + GAP) * i, ROW2_Y, width, ROW2_HEIGHT, C_CARD);
        lv_obj_add_event_cb(card, goto_panel, LV_EVENT_CLICKED, (void*)PANEL_TEMP);

        lv_obj_set_pos(create_icon(card, heater->icon_small, lv_color_hex(heater->color)), 14, 11);
        lv_obj_set_pos(create_label(card, heater->name, &deck_font_small, lv_color_hex(heater->color)), 44, 12);

        lv_obj_t* value = create_label(card, "", &deck_font_temp, C_TEXT);
        lv_obj_set_pos(value, 14, 38);
        subscribe(value, update_heater_value, heater);

        subscribe(create_label(card, "", &deck_font_small, C_MUTED), update_heater_target, heater);
        subscribe(create_bar(card, 14, 78, width - 28, 6, 100, lv_color_hex(heater->color)), update_heater_bar, heater);
    }
}

// The large font only has numbers, so the percent sign is a label of its own
static void update_percentage(lv_event_t* e)
{
    lv_obj_t* label = lv_event_get_target(e);
    lv_label_set_text_fmt(label, "%d", (int)(get_current_printer_data()->print_progress * 100));
    lv_obj_align(label, LV_ALIGN_TOP_MID, -11, lv_obj_get_style_y(label, 0));
    lv_obj_align_to((lv_obj_t*)lv_event_get_user_data(e), label, LV_ALIGN_OUT_RIGHT_BOTTOM, 2, -1);
}

static void update_time_left(lv_event_t* e)
{
    PrinterData* data = get_current_printer_data();
    lv_obj_t* label = lv_event_get_target(e);

    // While it heats and homes, the time left isn't known yet
    if (data->state == PrinterStatePrinting && data->remaining_time_s < 1 && data->print_progress < 0.01f)
    {
        change_text(label, "Getting ready", C_TEXT);
        return;
    }

    if (data->state == PrinterStatePaused)
    {
        lv_label_set_text(label, "Paused");
        return;
    }

    int minutes = data->remaining_time_s / 60;

    if (minutes >= 60)
    {
        lv_label_set_text_fmt(label, "%dh %02dm left", minutes / 60, minutes % 60);
    }
    else
    {
        lv_label_set_text_fmt(label, "%dm left", minutes);
    }
}

static void update_done_at(lv_event_t* e)
{
    PrinterData* data = get_current_printer_data();
    char when[24] = "";
    char text[40] = "";

    if (data->state == PrinterStatePrinting && data->remaining_time_s > 0 && clock_text(when, sizeof(when), time(NULL) + (long)data->remaining_time_s))
    {
        snprintf(text, sizeof(text), isdigit(when[0]) ? "Done at %s" : "Done %s", when);
    }

    change_text(lv_event_get_target(e), text, C_ACCENT);
}

static void update_layer(lv_event_t* e)
{
    PrinterData* data = get_current_printer_data();

    if (data->total_layers > 0)
    {
        lv_label_set_text_fmt(lv_event_get_target(e), "Layer %d of %d", data->current_layer, data->total_layers);
    }
    else
    {
        lv_label_set_text(lv_event_get_target(e), "");
    }
}

static void update_ring(lv_event_t* e)
{
    lv_arc_set_value(lv_event_get_target(e), get_current_printer_data()->print_progress * 1000);
}

static void create_print_card(lv_obj_t* page)
{
    lv_obj_t* card = create_box(page, SIDE_X, GAP, SIDE_WIDTH, CAMERA_HEIGHT, C_CARD);
    const int inner = SIDE_WIDTH - 40;
    const char* filename = get_current_printer_data()->print_filename;
    char name[84];
    print_display_name(filename != NULL ? filename : "", name, sizeof(name));

    lv_obj_t* label = create_label(card, name, &deck_font_small, C_MUTED);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, inner, lv_font_get_line_height(&deck_font_small));
    lv_obj_set_pos(label, 20, 16);

    subscribe(create_ring(card, (SIDE_WIDTH - 150) / 2, 44, 150, 13), update_ring);
    lv_obj_t* percent = create_label(card, "%", &deck_font_mid, C_TEXT);
    label = create_centered(card, 103, "", &deck_font_temp, C_TEXT);
    subscribe(label, update_percentage, percent);

    subscribe(create_centered(card, 199, "", &deck_font_mid, C_TEXT), update_time_left);
    subscribe(create_centered(card, 231, "", &deck_font_small, C_ACCENT), update_done_at);
    subscribe(create_centered(card, 256, "", &deck_font_small, C_MUTED), update_layer);
}

static void update_preheat_text(lv_event_t* e)
{
    int missing = preheat_missing(lv_event_get_user_data(e) != NULL);
    lv_label_set_text(lv_event_get_target(e), missing < 0 ? "Preheat" : missing <= PREHEAT_REACHED ? "Preheated" : "Heating up");
}

static void create_preheat_button(lv_obj_t* page, int x, int w, int h, bool bed_only)
{
    lv_obj_t* btn = create_tile(page, x, GAP, w, h, &deck_icon_heat_34, "Preheat", C_ACCENT, C_ON_ACCENT, click_preheat, (void*)(intptr_t)bed_only);
    lv_obj_t* title = lv_obj_get_child(btn, 1);

    if (!has_chamber())
    {
        lv_obj_set_style_text_font(title, &deck_font_mid, 0);
    }

    subscribe(title, update_preheat_text, (void*)(intptr_t)bed_only);

    lv_obj_t* sub = create_label(btn, "", &deck_font_small, C_ON_ACCENT);
    lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);
    int chamber = preheat_chamber_target(bed_only);

    if (!has_chamber())
    {
        lv_label_set_text_fmt(sub, "Bed %d\xC2\xB0", preheat_bed);
    }
    else if (chamber > 0)
    {
        lv_label_set_text_fmt(sub, "Bed %d\xC2\xB0\nChamber %d\xC2\xB0", preheat_bed_target(bed_only), chamber);
    }
    else
    {
        lv_label_set_text_fmt(sub, "Bed %d\xC2\xB0\nChamber off", preheat_bed_target(bed_only));
    }
}

static const char* result_name(PrintResult result)
{
    return result == PrintResultDone ? "Done" : result == PrintResultCancelled ? "Cancelled" : result == PrintResultFailed ? "Failed" : "No prints yet";
}

static lv_color_t result_color(PrintResult result)
{
    return result == PrintResultDone ? lv_color_hex(COLOR_SPEED) : result == PrintResultFailed ? C_HEATING : C_MUTED;
}

static void update_last_print(lv_event_t* e)
{
    LastPrint last = last_print_get();
    lv_obj_t* card = lv_event_get_target(e);
    bool known = last.result != PrintResultUnknown && last.result != PrintResultRunning;
    char text[48];
    snprintf(text, sizeof(text), known ? "%s, %dh %02dm" : "%s", result_name(known ? last.result : PrintResultUnknown), last.duration_s / 3600, last.duration_s / 60 % 60);
    change_text(lv_obj_get_child(card, 0), known ? last.name : "Last print", known ? C_TEXT : C_MUTED);
    change_text(lv_obj_get_child(card, 1), text, result_color(known ? last.result : PrintResultUnknown));

    if (lv_obj_get_style_border_color(card, 0).full != result_color(last.result).full)
    {
        lv_obj_set_style_border_color(card, result_color(last.result), 0);
    }
}

static void open_last_print(lv_event_t* e);

static void create_last_print(lv_obj_t* page, int y, int h)
{
    lv_obj_t* card = create_box(page, SIDE_X, y, SIDE_WIDTH, h, C_CARD);
    lv_obj_set_style_border_side(card, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(card, 6, 0);
    lv_obj_add_event_cb(card, open_last_print, LV_EVENT_CLICKED, NULL);
    lv_obj_t* label = create_label(card, "", &deck_font_small, C_TEXT);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, SIDE_WIDTH - 32, lv_font_get_line_height(&deck_font_small));
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 12, -13);
    lv_obj_align(create_label(card, "", &deck_font_small, C_MUTED), LV_ALIGN_LEFT_MID, 12, 13);
    subscribe(card, update_last_print);
}

static void create_home(lv_obj_t* page)
{
    create_camera(page);
    create_heater_cards(page);

    if (is_idle())
    {
        const int preheat_height = 134;
        const int last_height = 72;
        const int files_y = GAP * 3 + preheat_height + last_height;

        if (has_chamber())
        {
            const int half = (SIDE_WIDTH - GAP) / 2;
            create_preheat_button(page, SIDE_X, half, preheat_height, true);
            create_preheat_button(page, SIDE_X + half + GAP, half, preheat_height, false);
        }
        else
        {
            create_preheat_button(page, SIDE_X, SIDE_WIDTH, preheat_height, false);
        }

        create_last_print(page, GAP * 2 + preheat_height, last_height);
        lv_layout_flex_row(create_tile(page, SIDE_X, files_y, SIDE_WIDTH, GAP + CAMERA_HEIGHT - files_y, &deck_icon_files_34, "Choose a file", C_TILE, C_TEXT, goto_panel, (void*)PANEL_FILES), LV_FLEX_ALIGN_CENTER, 10, 0);
        create_tile(page, SIDE_X, ROW2_Y, SIDE_WIDTH, ROW2_HEIGHT, &deck_icon_cool_34, "Cooldown", tint(lv_color_hex(COLOR_FAN), 56, C_CARD), C_ON_COOL, click_cooldown);
        return;
    }

    create_print_card(page);
    const int half = (SIDE_WIDTH - GAP) / 2;

    if (get_current_printer_data()->state == PrinterStatePaused)
    {
        create_tile(page, SIDE_X, ROW2_Y, half, ROW2_HEIGHT, &deck_icon_play_34, "Resume", C_ACCENT, C_ON_ACCENT, run_feature, (void*)PrinterFeatureResume);
    }
    else
    {
        create_tile(page, SIDE_X, ROW2_Y, half, ROW2_HEIGHT, &deck_icon_pause_34, "Pause", C_ACCENT, C_ON_ACCENT, run_feature, (void*)PrinterFeaturePause);
    }

    lv_obj_t* stop = create_tile(page, SIDE_X + half + GAP, ROW2_Y, half, ROW2_HEIGHT, &deck_icon_stop_34, "Stop", C_STOP, C_ON_STOP, click_stop);
    lv_obj_add_event_cb(stop, on_armed_delete, LV_EVENT_DELETE, NULL);
}

// ---------------------------------------------------------------- heat

static const Heater* editing_heater;

static void heater_entered(lv_event_t* e)
{
    int temp = atoi(lv_textarea_get_text(lv_event_get_target(e)));

    if (temp < 0 || temp > 400)
    {
        return;
    }

    if (editing_heater->device == PrinterTemperatureDeviceChamber && temp != 0 && (temp < CHAMBER_MIN_TEMP || temp > CHAMBER_MAX_TEMP))
    {
        lv_create_popup_message("The chamber can be set from 45 to 65, or 0 to turn it off.", 5000);
        return;
    }

    current_printer_set_target_temperature(editing_heater->device, temp);
}

static void click_target(lv_event_t* e)
{
    editing_heater = (const Heater*)lv_event_get_user_data(e);
    lv_create_keyboard_text_entry(heater_entered, editing_heater->device == PrinterTemperatureDeviceChamber
        ? "Chamber target: 45 to 65, 0 = off"
        : editing_heater->device == PrinterTemperatureDeviceBed ? "Bed target, 0 = off" : "Nozzle target, 0 = off");
}

static void update_target_button(lv_event_t* e)
{
    const Heater* heater = (const Heater*)lv_event_get_user_data(e);
    lv_obj_t* btn = lv_obj_get_parent(lv_event_get_target(e));
    int target = get_current_printer_data()->target_temperatures[heater->index];
    lv_color_t border = target > 0 ? lv_color_hex(heater->color) : C_OUTLINE;
    char text[20];
    snprintf(text, sizeof(text), "Target %d\xC2\xB0", target);
    change_text(lv_event_get_target(e), target > 0 ? text : "Set", C_TEXT);
    change_bg(btn, target > 0 ? tint(lv_color_hex(heater->color), 48, C_CARD) : C_CARD);

    if (lv_obj_get_style_border_color(btn, 0).full != border.full)
    {
        lv_obj_set_style_border_color(btn, border, 0);
    }
}

static void on_chart_delete(lv_event_t* e)
{
    chart = NULL;
}

static void create_chart(lv_obj_t* page, int height)
{
    lv_obj_t* card = create_box(page, SIDE_X, GAP, SIDE_WIDTH, height, C_CARD);
    lv_obj_set_pos(create_label(card, "Last 20 minutes", &deck_font_small, C_MUTED), 16, 14);

    const int top = 54;
    const int chart_height = height - top - 24;
    chart = lv_chart_create(card);
    lv_obj_add_event_cb(chart, on_chart_delete, LV_EVENT_DELETE, NULL);
    lv_obj_set_pos(chart, 52, top);
    lv_obj_set_size(chart, SIDE_WIDTH - 52 - 16, chart_height);
    lv_obj_set_style_pad_all(chart, 0, 0);
    lv_obj_set_style_border_width(chart, 0, 0);
    lv_obj_set_style_radius(chart, 0, 0);
    lv_obj_set_style_bg_opa(chart, LV_OPA_TRANSP, 0);
    lv_obj_set_style_line_color(chart, C_LINE, 0);
    lv_obj_set_style_line_width(chart, 3, LV_PART_ITEMS);
    lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, HISTORY_SIZE);
    lv_chart_set_div_line_count(chart, 3, 0);

    for (int i = 0; i < heater_count(); i++)
    {
        chart_series[i] = lv_chart_add_series(chart, lv_color_hex(heaters[i].color), LV_CHART_AXIS_PRIMARY_Y);
        lv_chart_set_ext_y_array(chart, chart_series[i], history[i]);
    }

    for (int i = 0; i < 3; i++)
    {
        chart_labels[i] = create_label(card, "", &deck_font_small, C_MUTED);
        lv_obj_set_pos(chart_labels[i], 16, top + chart_height * i / 2 - lv_font_get_line_height(&deck_font_small) / 2);
    }

    chart_refresh();
}

static void close_overlay(lv_event_t* e)
{
    lv_obj_del_async((lv_obj_t*)lv_event_get_user_data(e));
}

// Dims the screen and returns a card in the middle of it. The overlay is the parent of the card
static lv_obj_t* create_dialog(int w, int h)
{
    lv_obj_t* overlay = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_size(overlay, CYD_SCREEN_WIDTH_PX, CYD_SCREEN_HEIGHT_PX);
    lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_70, 0);
    lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    return create_box(overlay, (CYD_SCREEN_WIDTH_PX - w) / 2, (CYD_SCREEN_HEIGHT_PX - h) / 2, w, h, C_CARD);
}

static void open_last_print(lv_event_t* e)
{
    LastPrint last = last_print_get();

    if (last.result == PrintResultUnknown || last.result == PrintResultRunning)
    {
        return;
    }

    lv_obj_t* card = create_dialog(600, 290);
    lv_obj_t* label = create_label(card, last.name, &deck_font_base, C_TEXT);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, 560, lv_font_get_line_height(&deck_font_base) * 2);
    lv_obj_set_pos(label, 20, 18);

    char values[4][40];
    const char* names[] = {"Result", "Time", "Filament", "Ended"};
    strlcpy(values[0], result_name(last.result), sizeof(values[0]));
    snprintf(values[1], sizeof(values[1]), "%dh %02dm", last.duration_s / 3600, last.duration_s / 60 % 60);
    snprintf(values[2], sizeof(values[2]), "%.1f m", last.filament_m);
    if (last.ended_at == 0 || !clock_text(values[3], sizeof(values[3]), last.ended_at)) strcpy(values[3], "-");

    for (int i = 0; i < 4; i++)
    {
        int x = 20 + i * 142;
        lv_obj_set_pos(create_label(card, names[i], &deck_font_small, C_MUTED), x, 96);
        label = create_label(card, values[i], &deck_font_base, i == 0 ? result_color(last.result) : C_TEXT);
        lv_obj_set_width(label, 138);
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
        lv_obj_set_pos(label, x, 120);
    }

    create_tile(card, 380, 190, 200, 82, &deck_icon_left_34, "Close", C_TILE, C_TEXT, close_overlay, lv_obj_get_parent(card));
}

static void update_filament_button(lv_event_t* e)
{
    set_enabled(lv_event_get_target(e), get_current_printer_data()->can_extrude && get_current_printer_data()->state != PrinterStatePrinting);
}

static void update_filament_hint(lv_event_t* e)
{
    lv_label_set_text(lv_event_get_target(e), get_current_printer_data()->can_extrude
        ? "Each tap moves the filament 25 mm."
        : "Heat the nozzle first. Filament can't move while it's cold.");
}

static void open_filament(lv_event_t* e)
{
    const int w = 560;
    const int button = (w - 40 - GAP * 2) / 3;
    lv_obj_t* card = create_dialog(w, 230);
    lv_obj_t* overlay = lv_obj_get_parent(card);

    lv_obj_set_pos(create_label(card, "Load or unload filament", &deck_font_mid, C_TEXT), 20, 18);
    lv_obj_t* hint = create_label(card, "", &deck_font_small, C_MUTED);
    lv_obj_set_pos(hint, 20, 58);
    subscribe(hint, update_filament_hint);

    if (get_current_printer()->printer_config->custom_filament_move_macros)
    {
        lv_msg_unsubscribe_obj(DATA_PRINTER_DATA, hint);
        lv_label_set_text(hint, "Runs your FILAMENT_EXTRUDE or FILAMENT_RETRACT macro.");
    }

    subscribe(create_tile(card, 20, 110, button, 100, &deck_icon_down_34, "Load", C_TILE, C_TEXT, run_feature, (void*)PrinterFeatureExtrude), update_filament_button);
    subscribe(create_tile(card, 20 + button + GAP, 110, button, 100, &deck_icon_up_34, "Unload", C_TILE, C_TEXT, run_feature, (void*)PrinterFeatureRetract), update_filament_button);
    create_tile(card, 20 + (button + GAP) * 2, 110, button, 100, &deck_icon_left_34, "Close", C_TILE, C_TEXT, close_overlay, overlay);
    lv_msg_send(DATA_PRINTER_DATA, get_current_printer());
}

static void create_heat(lv_obj_t* page)
{
    const int row_height = 92;
    const int rows_height = row_height * 3 + GAP * 2;
    const int bottom_y = GAP * 2 + rows_height;
    const int bottom_height = PAGE_HEIGHT - bottom_y - GAP;

    for (int i = 0; i < heater_count(); i++)
    {
        const Heater* heater = &heaters[i];
        lv_obj_t* card = create_box(page, GAP, GAP + (row_height + GAP) * i, CAMERA_WIDTH, row_height, C_CARD);

        lv_obj_align(create_badge(card, heater->icon_large, lv_color_hex(heater->color), 52), LV_ALIGN_LEFT_MID, 14, 0);
        lv_obj_align(create_label(card, heater->name, &deck_font_base, C_TEXT), LV_ALIGN_LEFT_MID, 80, -7);

        lv_obj_t* value = create_label(card, "", &deck_font_temp, C_TEXT);
        lv_obj_align(value, LV_ALIGN_LEFT_MID, 190, -7);
        subscribe(value, update_heater_value, heater);
        subscribe(create_bar(card, 80, 72, 236, 6, 100, lv_color_hex(heater->color)), update_heater_bar, heater);

        lv_obj_t* btn = lv_btn_create(card);
        lv_obj_set_size(btn, 164, 64);
        lv_obj_align(btn, LV_ALIGN_RIGHT_MID, -14, 0);
        lv_obj_set_style_border_width(btn, 2, 0);
        lv_obj_set_style_border_color(btn, C_OUTLINE, 0);
        lv_obj_add_event_cb(btn, click_target, LV_EVENT_CLICKED, (void*)heater);

        lv_obj_t* label = create_label(btn, "", &deck_font_base, C_TEXT);
        lv_obj_center(label);
        subscribe(label, update_target_button, heater);
    }

    create_chart(page, rows_height);

    // One or two Preheat buttons, and Cooldown
    const int count = has_chamber() ? 3 : 2;
    const int width = (CAMERA_WIDTH - GAP * (count - 1)) / count;
    const lv_color_t color = is_idle() ? C_ACCENT : C_TILE, text_color = is_idle() ? C_ON_ACCENT : C_TEXT;

    if (has_chamber())
    {
        char text[24];
        snprintf(text, sizeof(text), "Bed %d\xC2\xB0", preheat_bed_only);
        set_enabled(create_tile(page, GAP, bottom_y, width, bottom_height, &deck_icon_heat_34, text, color, text_color, click_preheat, (void*)1), is_idle());
        snprintf(text, sizeof(text), preheat_chamber > 0 ? "%d\xC2\xB0 + %d\xC2\xB0" : "Bed %d\xC2\xB0", preheat_bed, preheat_chamber);
        set_enabled(create_tile(page, GAP * 2 + width, bottom_y, width, bottom_height, &deck_icon_heat_34, text, color, text_color, click_preheat), is_idle());
    }
    else
    {
        set_enabled(create_tile(page, GAP, bottom_y, width, bottom_height, &deck_icon_heat_34, "Preheat", color, text_color, click_preheat), is_idle());
    }

    set_enabled(create_tile(page, GAP * count + width * (count - 1), bottom_y, width, bottom_height, &deck_icon_cool_34, "Cooldown", tint(lv_color_hex(COLOR_FAN), 56, C_CARD), C_ON_COOL, click_cooldown), is_idle());
    set_enabled(create_tile(page, SIDE_X, bottom_y, SIDE_WIDTH, bottom_height, &deck_icon_nozzle_34, "Load or unload filament", tint(lv_color_hex(heaters[0].color), 46, C_CARD), lv_color_hex(0xFFC3AE), open_filament), get_current_printer_data()->state != PrinterStatePrinting);
}

// ---------------------------------------------------------------- move

typedef struct {
    const char* axis;
    float direction;
} Jog;

static const Jog jogs[] = {{"X", -1}, {"X", 1}, {"Y", 1}, {"Y", -1}, {"Z", 1}, {"Z", -1}};
static const float jog_steps[] = {0.1f, 1, 10, 50};
static const char* jog_step_names[] = {"0.1", "1", "10", "50"};
static int jog_step = 2;
static lv_obj_t* step_buttons[4];

static bool can_jog()
{
    return get_current_printer_data()->homed_axis && get_current_printer_data()->state != PrinterStatePrinting && !printer_job_is_running();
}

static void click_jog(lv_event_t* e)
{
    const Jog* jog = (const Jog*)lv_event_get_user_data(e);

    if (can_jog())
    {
        current_printer_move_printer(jog->axis, jog->direction * jog_steps[jog_step], true);
    }
}

// Never while paused: homing could drive the nozzle into the print, and without motors its position is lost
static void click_when_idle(lv_event_t* e)
{
    if (is_idle())
    {
        run_feature(e);
    }
}

static void update_idle_button(lv_event_t* e)
{
    set_enabled(lv_event_get_target(e), is_idle());
}

static void update_jog_button(lv_event_t* e)
{
    set_enabled(lv_event_get_target(e), can_jog());
}

static void show_steps()
{
    for (int i = 0; i < 4; i++)
    {
        lv_obj_set_style_bg_color(step_buttons[i], i == jog_step ? C_ACCENT : C_TILE, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(step_buttons[i], 0), i == jog_step ? C_ON_ACCENT : C_TEXT, 0);
    }
}

static void click_step(lv_event_t* e)
{
    jog_step = (int)(intptr_t)lv_event_get_user_data(e);
    show_steps();
}

static void update_position(lv_event_t* e)
{
    int axis = (int)(intptr_t)lv_event_get_user_data(e);
    char text[16];
    snprintf(text, sizeof(text), axis == 2 ? "%.2f" : "%.1f", get_current_printer_data()->position[axis]);
    lv_label_set_text(lv_event_get_target(e), get_current_printer_data()->homed_axis ? text : "?");
}

static void update_move_hint(lv_event_t* e)
{
    lv_label_set_text(lv_event_get_target(e), get_current_printer_data()->state == PrinterStatePaused ? "Paused: Home is blocked" : get_current_printer_data()->homed_axis ? "Distance per tap, mm" : "Tap Home first");
}

static lv_obj_t* create_jog(lv_obj_t* card, int x, int y, int size, const lv_img_dsc_t* icon, const char* text, int axis, const Jog* jog)
{
    lv_color_t color = lv_color_hex(axis_colors[axis]);
    lv_obj_t* btn = create_tile(card, x, y, size, size, icon, text, tint(color, 51, C_CARD), tint(color, 128, lv_color_white()), click_jog, jog);
    subscribe(btn, update_jog_button);
    return btn;
}

static void create_move(lv_obj_t* page)
{
    const int cell = 116;
    const int card_height = PAGE_HEIGHT - GAP * 2;
    const int xy_width = cell * 3 + 8 * 4;
    const int top = (card_height - cell * 3 - 16) / 2;

    lv_obj_t* card = create_box(page, GAP, GAP, xy_width, card_height, C_CARD);
    auto at = [&](int i) { return 8 + (cell + 8) * i; };
    auto row = [&](int i) { return top + (cell + 8) * i; };

    create_jog(card, at(1), row(0), cell, &deck_icon_up_34, "Y+", 1, &jogs[2]);
    create_jog(card, at(0), row(1), cell, &deck_icon_left_34, "X-", 0, &jogs[0]);
    create_jog(card, at(2), row(1), cell, &deck_icon_right_34, "X+", 0, &jogs[1]);
    create_jog(card, at(1), row(2), cell, &deck_icon_down_34, "Y-", 1, &jogs[3]);
    subscribe(create_tile(card, at(1), row(1), cell, cell, &deck_icon_home_34, "Home", C_ACCENT, C_ON_ACCENT, click_when_idle, (void*)PrinterFeatureHome), update_idle_button);

    const int z_x = GAP * 2 + xy_width;
    const int z_width = cell + 16;
    card = create_box(page, z_x, GAP, z_width, card_height, C_CARD);
    create_jog(card, 8, row(0), cell, &deck_icon_up_34, "Z+", 2, &jogs[4]);
    create_jog(card, 8, row(2), cell, &deck_icon_down_34, "Z-", 2, &jogs[5]);
    lv_obj_t* label = create_label(card, "Z height", &deck_font_small, C_MUTED);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);

    const int right_x = z_x + z_width + GAP;
    const int right_width = CYD_SCREEN_WIDTH_PX - right_x - GAP;
    card = create_box(page, right_x, GAP, right_width, 170, C_CARD);
    const char* names[] = {"X", "Y", "Z"};

    for (int i = 0; i < 3; i++)
    {
        lv_color_t color = lv_color_hex(axis_colors[i]);
        lv_obj_t* badge = create_box(card, 16, 18 + i * 48, 34, 34, tint(color, 56, C_CARD));
        lv_obj_set_style_radius(badge, 9, 0);
        lv_obj_center(create_label(badge, names[i], &deck_font_base, color));
        label = create_label(card, "", &deck_font_mid, C_TEXT);
        lv_obj_set_width(label, right_width - 80);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(label, 62, 22 + i * 48);
        subscribe(label, update_position, (void*)(intptr_t)i);
    }

    card = create_box(page, right_x, GAP * 2 + 170, right_width, 112, C_CARD);
    label = create_label(card, "", &deck_font_small, C_MUTED);
    lv_obj_set_pos(label, 14, 12);
    subscribe(label, update_move_hint);
    const int step_width = (right_width - 16 - 6 * 3) / 4;

    for (int i = 0; i < 4; i++)
    {
        lv_obj_t* btn = lv_btn_create(card);
        lv_obj_set_pos(btn, 8 + (step_width + 6) * i, 44);
        lv_obj_set_size(btn, step_width, 60);
        lv_obj_set_style_pad_all(btn, 0, 0);
        lv_obj_add_event_cb(btn, click_step, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        lv_obj_center(create_label(btn, jog_step_names[i], &deck_font_base, C_TEXT));
        step_buttons[i] = btn;
    }

    show_steps();

    const int off_y = GAP * 3 + 170 + 112;
    const int off_width = (right_width - GAP) / 2;
    subscribe(create_tile(page, right_x, off_y, off_width, PAGE_HEIGHT - off_y - GAP, &deck_icon_off_34, "Motors off", C_TILE, C_TEXT, click_when_idle, (void*)PrinterFeatureDisableSteppers), update_idle_button);

    if (get_current_printer()->supports_feature(PrinterFeatureEmergencyStop))
    {
        lv_obj_t* stop = create_tile(page, right_x + off_width + GAP, off_y, off_width, PAGE_HEIGHT - off_y - GAP, &deck_icon_warn_34, "Stop now", C_STOP, C_ON_STOP, click_estop);
        lv_obj_add_event_cb(stop, on_armed_delete, LV_EVENT_DELETE, NULL);
    }
}

// ---------------------------------------------------------------- tune

static void click_tune_step(lv_event_t* e)
{
    // The next printer data may take a second, so show the new value right away where it's already known
    lv_msg_send(DATA_PRINTER_DATA, get_current_printer());
}

static void create_tune_button(lv_obj_t* card, int x, int height, const char* text, lv_color_t color, lv_event_cb_t callback, const void* user_data)
{
    lv_obj_t* btn = lv_btn_create(card);
    lv_obj_set_size(btn, 96, height);
    lv_obj_align(btn, LV_ALIGN_LEFT_MID, x, 0);
    lv_obj_set_style_bg_color(btn, color, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_add_event_cb(btn, callback, LV_EVENT_CLICKED, (void*)user_data);
    lv_obj_add_event_cb(btn, click_tune_step, LV_EVENT_CLICKED, NULL);
    lv_obj_center(create_label(btn, text, &deck_font_base, C_TEXT));
}

// Runs after the printer has set the text of a fan, for example "60%"
static void update_fan(lv_event_t* e)
{
    lv_obj_t* value = lv_event_get_target(e);
    lv_obj_t* btn = lv_obj_get_parent(value);
    int percent = atoi(lv_label_get_text(value));
    lv_color_t color = percent > 0 ? lv_color_hex(COLOR_FAN) : C_MUTED;

    if (percent <= 0)
    {
        lv_label_set_text(value, "Off");
    }

    change_bg(btn, percent > 0 ? tint(lv_color_hex(COLOR_FAN), 38, C_CARD) : C_CARD);
    change_text(value, lv_label_get_text(value), percent > 0 ? C_TEXT : C_MUTED);

    if (lv_obj_get_style_text_color(lv_obj_get_child(btn, 1), 0).full != color.full)
    {
        lv_obj_set_style_img_recolor(lv_obj_get_child(btn, 0), color, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(btn, 1), color, 0);
    }

    lv_bar_set_value((lv_obj_t*)lv_event_get_user_data(e), LV_MAX(0, percent), LV_ANIM_OFF);
}

// Also after its text is set: shows that a value was changed, so that nobody forgets about it
static void update_changed(lv_event_t* e)
{
    lv_obj_t* value = lv_event_get_target(e);
    lv_obj_t* note = (lv_obj_t*)lv_event_get_user_data(e);
    const char* text = lv_label_get_text(value);
    bool is_percent = strchr(text, '%') != NULL;
    bool changed = is_percent ? atoi(text) != 100 : fabsf(atof(text)) >= 0.0005f;

    change_text(value, text, changed ? C_CHANGED : C_TEXT);
    change_text(note, changed && is_percent ? "changed" : "", C_CHANGED);
    lv_obj_align_to(note, value, LV_ALIGN_OUT_RIGHT_BOTTOM, 6, -2);
}

// Inside the ring: the layer, or the percentage if the file doesn't say how many layers it has
static void update_layer_ring(lv_event_t* e)
{
    PrinterData* data = get_current_printer_data();
    lv_obj_t* ring = lv_event_get_target(e);
    bool printing = data->state >= PrinterStatePrinting;
    bool layers = data->total_layers > 0;
    char number[12] = "-";
    char total[20] = "";

    if (printing)
    {
        snprintf(number, sizeof(number), "%d", layers ? data->current_layer : (int)(data->print_progress * 100));
        layers ? snprintf(total, sizeof(total), "of %d", data->total_layers) : snprintf(total, sizeof(total), "percent");
    }

    lv_arc_set_value(ring, printing ? data->print_progress * 1000 : 0);
    change_text(lv_obj_get_child(ring, 0), layers || !printing ? "Layer" : "Printed", C_MUTED);
    change_text(lv_obj_get_child(ring, 1), number, C_TEXT);
    change_text(lv_obj_get_child(ring, 2), total, C_MUTED);
}

typedef struct {
    const char* name;
    const lv_img_dsc_t* icon;
    uint32_t color;
} TuneLook;

static const TuneLook* tune_look(const char* name)
{
    static const TuneLook looks[] = {
        {"Z offset", &deck_icon_zoffset_24, COLOR_OFFSET},
        {"Speed", &deck_icon_speed_24, COLOR_SPEED},
        {"Flow", &deck_icon_flow_24, COLOR_FLOW},
        {"", &deck_icon_tune_24, 0xB4BFC8},
    };

    for (int i = 0; i < 3; i++)
    {
        if (strcmp(name, looks[i].name) == 0)
        {
            return &looks[i];
        }
    }

    return &looks[3];
}

static void update_detail(lv_event_t* e)
{
    PrinterData* data = get_current_printer_data();
    bool printing = data->state >= PrinterStatePrinting;
    char text[32] = "-";

    switch ((int)(intptr_t)lv_event_get_user_data(e))
    {
        case 0:
            if (printing) snprintf(text, sizeof(text), "%.2f m", data->filament_used_mm / 1000);
            break;
        case 1:
            snprintf(text, sizeof(text), "%d mm/s", data->feedrate_mm_per_s);
            break;
        case 2:
            snprintf(text, sizeof(text), "%.3f", data->pressure_advance);
            break;
        default:
            break;
    }

    lv_label_set_text(lv_event_get_target(e), text);
}

// Returns false if the printer's menus can't be shown this way
static bool create_tune(lv_obj_t* page)
{
    BasePrinter* printer = get_current_printer();
    int fans = 0;

    for (int i = 0; i < printer->custom_menus_count; i++)
    {
        if (printer->custom_menus[i].name == NULL)
        {
            return false;
        }

        fans += printer->custom_menus[i].step == NULL;
    }

    if (fans == 0 || printer->custom_menus_count - fans > 3)
    {
        return false;
    }

    const int fan_height = 104;
    const int fan_width = (CAMERA_WIDTH - GAP * (fans - 1)) / fans;
    const int row_height = (PAGE_HEIGHT - GAP * 2 - fan_height - GAP * 3) / 3;
    int fan = 0;
    int row = 0;

    for (int i = 0; i < printer->custom_menus_count; i++)
    {
        PrinterUiPanel* menu = &printer->custom_menus[i];

        if (menu->step == NULL)
        {
            lv_obj_t* btn = lv_btn_create(page);
            lv_obj_set_pos(btn, GAP + (fan_width + GAP) * fan++, GAP);
            lv_obj_set_size(btn, fan_width, fan_height);
            lv_obj_set_style_radius(btn, RADIUS, 0);
            lv_obj_set_style_pad_all(btn, 0, 0);
            lv_obj_add_event_cb(btn, (lv_event_cb_t)menu->open_panel, LV_EVENT_CLICKED, NULL);
            lv_obj_set_pos(create_icon(btn, &deck_icon_fan_24, C_MUTED), 14, 13);
            lv_obj_set_pos(create_label(btn, menu->name, &deck_font_small, C_MUTED), 45, 15);
            lv_obj_t* value = create_label(btn, "", &deck_font_mid, C_TEXT);
            lv_obj_set_pos(value, 14, 49);
            subscribe(value, (lv_event_cb_t)menu->set_value);
            lv_obj_t* bar = create_bar(btn, 14, fan_height - 18, fan_width - 28, 7, 100, lv_color_hex(COLOR_FAN));
            lv_obj_add_event_cb(value, update_fan, LV_EVENT_MSG_RECEIVED, bar);
            continue;
        }

        lv_obj_t* card = create_box(page, GAP, GAP * 2 + fan_height + (row_height + GAP) * row++, CAMERA_WIDTH, row_height, C_CARD);
        const TuneLook* look = tune_look(menu->name);
        const lv_color_t color = lv_color_hex(look->color);
        const lv_color_t button_color = tint(color, 51, C_CARD);
        lv_obj_set_style_border_side(card, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_width(card, 6, 0);
        lv_obj_set_style_border_color(card, color, 0);
        lv_obj_align(create_icon(card, look->icon, color), LV_ALIGN_LEFT_MID, 12, -17);
        lv_obj_align(create_label(card, menu->name, &deck_font_small, color), LV_ALIGN_LEFT_MID, 42, -17);
        lv_obj_t* value = create_label(card, "", &deck_font_mid, C_TEXT);
        lv_obj_align(value, LV_ALIGN_LEFT_MID, 14, 14);
        subscribe(value, (lv_event_cb_t)menu->set_value);
        lv_obj_add_event_cb(value, update_changed, LV_EVENT_MSG_RECEIVED, create_label(card, "", &deck_font_small, C_CHANGED));

        const int button_height = row_height - 20;
        const int x = CAMERA_WIDTH - 6 - 10 - 96 * 3 - 8 * 2; // From the colored edge
        create_tune_button(card, x, button_height, menu->step_text[0], button_color, (lv_event_cb_t)menu->step, menu->step_data[0]);
        create_tune_button(card, x + 104, button_height, menu->step_text[1], button_color, (lv_event_cb_t)menu->step, menu->step_data[1]);
        create_tune_button(card, x + 208, button_height, "More", C_TILE, (lv_event_cb_t)menu->open_panel, NULL);
    }

    lv_obj_t* card = create_box(page, SIDE_X, GAP, SIDE_WIDTH, PAGE_HEIGHT - GAP * 2, C_CARD);
    lv_obj_t* ring = create_ring(card, (SIDE_WIDTH - 160) / 2, 16, 160, 11);
    create_centered(ring, 38, "", &deck_font_small, C_MUTED);
    create_centered(ring, 64, "", &deck_font_temp, C_TEXT);
    create_centered(ring, 102, "", &deck_font_small, C_MUTED);
    subscribe(ring, update_layer_ring);
    const char* names[] = {"Filament", "Move speed", "Pressure adv."};
    const char* axes[] = {"X", "Y", "Z"};

    for (int i = 0; i < 3; i++)
    {
        lv_obj_set_pos(create_label(card, names[i], &deck_font_small, C_MUTED), 18, 194 + i * 37);
        lv_obj_t* value = create_label(card, "", &deck_font_base, C_TEXT);
        lv_obj_align(value, LV_ALIGN_TOP_RIGHT, -18, 192 + i * 37);
        subscribe(value, update_detail, (void*)(intptr_t)i);

        lv_obj_t* box = create_box(card, 12 + i * 78, 314, 72, 66, C_TILE);
        lv_obj_set_style_radius(box, 10, 0);
        create_centered(box, 11, axes[i], &deck_font_small, lv_color_hex(axis_colors[i]));
        subscribe(create_centered(box, 35, "", &deck_font_small, C_TEXT), update_position, (void*)(intptr_t)i);
    }

    return true;
}

// ---------------------------------------------------------------- files

static FilePage* files = NULL;
static int files_page = 0;
static unsigned int files_version;
static lv_obj_t* file_details[FILES_PER_PAGE];
static lv_timer_t* files_timer;

// "1h 54m, PETG-CF, 24 g"
static void describe_file(const FileEntry* entry, char* text, size_t size)
{
    int length = 0;
    text[0] = '\0';

    if (entry->seconds >= 3600) length += snprintf(text, size, "%dh %02dm", entry->seconds / 3600, entry->seconds / 60 % 60);
    else if (entry->seconds > 0) length += snprintf(text, size, "%dm", LV_MAX(1, entry->seconds / 60));
    if (entry->material[0] != '\0') length += snprintf(text + length, size - length, "%s%s", length > 0 ? ", " : "", entry->material);
    if (entry->grams >= 0.5f) snprintf(text + length, size - length, "%s%.0f g", length > 0 ? ", " : "", entry->grams);
}

// A print was started here, and the printer hasn't reacted yet. That can take half a minute
static unsigned long starting_since;

static void on_starting_delete(lv_event_t* e)
{
    starting = NULL;
}

static void close_starting(lv_event_t* e)
{
    if (starting != NULL)
    {
        lv_obj_del_async(starting);
    }
}

static void show_starting(const char* name)
{
    lv_obj_t* card = create_dialog(600, 250);
    starting = lv_obj_get_parent(card);
    starting_since = millis();
    lv_obj_add_event_cb(starting, on_starting_delete, LV_EVENT_DELETE, NULL);
    lv_obj_set_pos(create_badge(card, &deck_icon_play_34, C_ACCENT, 60), 24, 24);
    lv_obj_set_pos(create_label(card, "Starting the print...", &deck_font_mid, C_TEXT), 104, 22);
    lv_obj_t* label = create_label(card, name, &deck_font_small, C_MUTED);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, 470, lv_font_get_line_height(&deck_font_small));
    lv_obj_set_pos(label, 104, 60);
    lv_obj_set_pos(create_label(card, "The printer can need half a minute to prepare the file.\nThis page changes by itself when it starts.", &deck_font_small, C_TEXT), 24, 106);
    lv_obj_t* btn = lv_btn_create(card);
    lv_obj_set_size(btn, 160, 56);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_RIGHT, -20, -18);
    lv_obj_add_event_cb(btn, close_starting, LV_EVENT_CLICKED, NULL);
    lv_obj_center(create_label(btn, "Hide", &deck_font_base, C_TEXT));
}

static void starting_tick()
{
    if (starting != NULL && millis() - starting_since > 90000)
    {
        lv_obj_del(starting);
        lv_create_popup_message("The printer hasn't started the print yet. Check the printer.", 15000);
    }
}

// The page about one file, before it is printed
static const FileEntry* chosen;
static GraphJob* chosen_picture = NULL;
static lv_timer_t* chosen_timer;
static lv_obj_t* chosen_image;
static lv_obj_t* chosen_text;
static lv_img_dsc_t chosen_dsc;
static bool chosen_asked;
#define PICTURE_SIZE 200

static void update_chosen(lv_timer_t* timer)
{
    if (!chosen->ready)
    {
        return;
    }

    if (!chosen_asked)
    {
        chosen_asked = true;
        char text[64];
        describe_file(chosen, text, sizeof(text));
        lv_label_set_text(chosen_text, text[0] != '\0' ? text : "The file has no details.");
        chosen_picture = chosen->picture != NULL ? file_picture_load(chosen->picture, PICTURE_SIZE, PICTURE_SIZE, 0x29323A) : NULL;
    }

    if (chosen_picture == NULL || graph_state(chosen_picture) == GraphStateLoading)
    {
        if (chosen_picture == NULL) lv_timer_pause(chosen_timer);
        return;
    }

    lv_timer_pause(chosen_timer);

    if (graph_state(chosen_picture) != GraphStateReady)
    {
        return;
    }

    const GraphPicture* picture = graph_whole(chosen_picture);
    chosen_dsc = {};
    chosen_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    chosen_dsc.header.w = picture->width;
    chosen_dsc.header.h = picture->height;
    chosen_dsc.data_size = picture->width * picture->height * sizeof(lv_color_t);
    chosen_dsc.data = (const uint8_t*)picture->pixels;
    lv_obj_set_style_img_recolor_opa(chosen_image, LV_OPA_TRANSP, 0);
    lv_img_set_src(chosen_image, &chosen_dsc);
    lv_obj_center(chosen_image);
}

static void on_chosen_delete(lv_event_t* e)
{
    lv_timer_del(chosen_timer);

    if (chosen_picture != NULL)
    {
        graph_release(chosen_picture);
        chosen_picture = NULL;
    }
}

static void click_print(lv_event_t* e)
{
    lv_obj_del_async((lv_obj_t*)lv_event_get_user_data(e));

    if (!is_idle())
    {
        return;
    }

    char name[84];
    print_display_name(chosen->path, name, sizeof(name));
    show_starting(name);
    current_printer_start_file(chosen->path);
}

static void click_file(lv_event_t* e)
{
    if (!is_idle())
    {
        return;
    }

    chosen = (const FileEntry*)lv_event_get_user_data(e);
    chosen_asked = false;
    const int w = 700;
    const int text_x = 20 + PICTURE_SIZE + 20;
    const int button = (w - text_x - 20 - GAP) / 2;
    lv_obj_t* card = create_dialog(w, PICTURE_SIZE + 40);
    lv_obj_t* overlay = lv_obj_get_parent(card);
    lv_obj_add_event_cb(overlay, on_chosen_delete, LV_EVENT_DELETE, NULL);

    lv_obj_t* frame = create_box(card, 20, 20, PICTURE_SIZE, PICTURE_SIZE, C_TILE);
    chosen_image = create_icon(frame, &deck_icon_files_34, C_MUTED);
    lv_obj_center(chosen_image);

    char name[84];
    print_display_name(chosen->path, name, sizeof(name));
    lv_obj_t* label = create_label(card, name, &deck_font_base, C_TEXT);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, w - text_x - 20, lv_font_get_line_height(&deck_font_base) * 2);
    lv_obj_set_pos(label, text_x, 20);
    chosen_text = create_label(card, "Reading the details...", &deck_font_small, C_ACCENT);
    lv_obj_set_pos(chosen_text, text_x, 78);
    lv_obj_set_pos(create_label(card, "Check the bed is clear before you print.", &deck_font_small, C_MUTED), text_x, 104);

    create_tile(card, text_x, PICTURE_SIZE + 20 - 84, button, 84, &deck_icon_left_34, "Cancel", C_TILE, C_TEXT, close_overlay, overlay);
    create_tile(card, text_x + button + GAP, PICTURE_SIZE + 20 - 84, button, 84, &deck_icon_play_34, "Print", C_ACCENT, C_ON_ACCENT, click_print, overlay);
    chosen_timer = lv_timer_create(update_chosen, 100, NULL);
}

static lv_obj_t* create_list(lv_obj_t* page)
{
    lv_obj_t* list = lv_create_empty_panel(page);
    lv_obj_set_size(list, CYD_SCREEN_WIDTH_PX, PAGE_HEIGHT);
    lv_obj_set_style_pad_all(list, GAP, 0);
    lv_layout_flex_column(list, LV_FLEX_ALIGN_START, 0, 8);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    return list;
}

static void create_message(lv_obj_t* page, const char* title, const char* text)
{
    lv_obj_t* label = create_label(page, title, &deck_font_mid, C_TEXT);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, -40);
    label = create_label(page, text, &deck_font_small, C_MUTED);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 20);
}

static void update_files(lv_timer_t* timer)
{
    if (files->version == files_version)
    {
        return;
    }

    files_version = files->version;

    for (int i = 0; i < files->count; i++)
    {
        if (files->entries[i].ready)
        {
            char text[64];
            describe_file(&files->entries[i], text, sizeof(text));
            change_text(file_details[i], text, C_MUTED);
        }
    }
}

static void on_files_delete(lv_event_t* e)
{
    lv_timer_del(files_timer);
    file_page_release(files);
    files = NULL;
}

static void click_files_page(lv_event_t* e)
{
    files_page += (int)(intptr_t)lv_event_get_user_data(e);
    nav_buttons_setup(PANEL_FILES);
}

static void add_page_button(lv_obj_t* row, const char* text, int step, lv_align_t align, bool enabled)
{
    lv_obj_t* btn = lv_btn_create(row);
    lv_obj_set_size(btn, 200, 56);
    lv_obj_align(btn, align, align == LV_ALIGN_LEFT_MID ? 10 : -10, 0);
    lv_obj_add_event_cb(btn, click_files_page, LV_EVENT_CLICKED, (void*)(intptr_t)step);
    lv_obj_center(create_label(btn, text, &deck_font_base, C_TEXT));
    set_enabled(btn, enabled);
}

static void create_files(lv_obj_t* page)
{
    freeze_request_thread();
    FilePage* found = file_page_open(files_page);
    unfreeze_request_thread();

    if (!found->success || found->count == 0)
    {
        found->success ? create_message(page, "No files yet", "Files you send to the printer show up here.")
            : create_message(page, "Couldn't read the files", "Check that the printer is on, then open this tab again.");
        file_page_release(found);
        return;
    }

    files = found;
    files_page = found->page;
    files_version = 0;
    lv_obj_t* list = create_list(page);
    lv_obj_add_event_cb(list, on_files_delete, LV_EVENT_DELETE, NULL);
    files_timer = lv_timer_create(update_files, 300, NULL);

    if (!is_idle())
    {
        create_label(list, "You can start another file when this print is done.", &deck_font_small, C_MUTED);
    }

    for (int i = 0; i < files->count; i++)
    {
        FileEntry* entry = &files->entries[i];
        char name[84];
        print_display_name(entry->path, name, sizeof(name));
        lv_obj_t* btn = lv_btn_create(list);
        lv_obj_set_size(btn, CYD_SCREEN_WIDTH_PX - GAP * 2, 72);
        lv_obj_set_style_bg_color(btn, C_CARD, 0);
        lv_obj_set_style_pad_all(btn, 0, 0);
        lv_obj_add_event_cb(btn, click_file, LV_EVENT_CLICKED, entry);
        lv_obj_align(create_badge(btn, &deck_icon_files_34, C_ACCENT, 48), LV_ALIGN_LEFT_MID, 12, 0);
        lv_obj_t* label = create_label(btn, name, &deck_font_base, C_TEXT);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_size(label, CYD_SCREEN_WIDTH_PX - GAP * 2 - 76 - 56, lv_font_get_line_height(&deck_font_base));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 76, -13);
        file_details[i] = create_label(btn, "", &deck_font_small, C_MUTED);
        lv_obj_align(file_details[i], LV_ALIGN_LEFT_MID, 76, 15);
        lv_obj_align(create_icon(btn, &deck_icon_play_24, C_MUTED), LV_ALIGN_RIGHT_MID, -18, 0);
        set_enabled(btn, is_idle());
    }

    if (files->total > FILES_PER_PAGE)
    {
        lv_obj_t* row = create_box(list, 0, 0, CYD_SCREEN_WIDTH_PX - GAP * 2, 72, C_BG);
        int first = files->page * FILES_PER_PAGE;
        add_page_button(row, "Newer files", -1, LV_ALIGN_LEFT_MID, files->page > 0);
        add_page_button(row, "Older files", 1, LV_ALIGN_RIGHT_MID, first + files->count < files->total);
        lv_obj_t* label = create_label(row, "", &deck_font_small, C_MUTED);
        lv_label_set_text_fmt(label, "%d to %d of %d", first + 1, first + files->count, files->total);
        lv_obj_center(label);
    }
}

// ---------------------------------------------------------------- setup pages

lv_obj_t* deck_bar_button(lv_obj_t* bar, const char* text, int width, lv_event_cb_t on_click, bool main)
{
    // The buttons go from right to left
    lv_coord_t right = (lv_coord_t)(intptr_t)lv_obj_get_user_data(bar);
    lv_obj_t* btn = lv_btn_create(bar);
    lv_obj_set_size(btn, width, 52);
    lv_obj_align(btn, LV_ALIGN_RIGHT_MID, -GAP - right, 0);
    lv_obj_set_user_data(bar, (void*)(intptr_t)(right + width + GAP));
    // Otherwise a tap takes the focus from a text field, which hides the keyboard
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, NULL);
    if (main) lv_obj_set_style_bg_color(btn, C_ACCENT, 0);
    lv_obj_center(create_label(btn, text, &deck_font_base, main ? C_ON_ACCENT : C_TEXT));
    return btn;
}

lv_obj_t* deck_setup_bar(const char* title, lv_event_cb_t on_back)
{
    lv_obj_t* bar = create_box(lv_scr_act(), 0, 0, CYD_SCREEN_WIDTH_PX, DECK_BAR_HEIGHT_PX, C_TABS);
    lv_obj_set_style_radius(bar, 0, 0);
    int x = GAP * 2;

    if (on_back != NULL)
    {
        lv_obj_t* btn = lv_btn_create(bar);
        lv_obj_set_size(btn, 72, 52);
        lv_obj_align(btn, LV_ALIGN_LEFT_MID, GAP, 0);
        lv_obj_add_event_cb(btn, on_back, LV_EVENT_CLICKED, NULL);
        lv_obj_center(create_icon(btn, &deck_icon_left_34, C_TEXT));
        x += 72 + GAP;
    }

    // The title is the first label in the bar, so that it can be changed into a message
    lv_obj_t* label = create_label(bar, title, &deck_font_base, C_TEXT);
    lv_obj_align(label, LV_ALIGN_LEFT_MID, x, 0);
    lv_obj_move_to_index(label, 0);
    return bar;
}

lv_obj_t* deck_setup_list()
{
    lv_obj_t* list = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_pos(list, 0, DECK_BAR_HEIGHT_PX);
    lv_obj_set_size(list, CYD_SCREEN_WIDTH_PX, CYD_SCREEN_HEIGHT_PX - DECK_BAR_HEIGHT_PX);
    lv_obj_set_style_pad_all(list, GAP, 0);
    lv_layout_flex_column(list, LV_FLEX_ALIGN_START, 0, 8);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    return list;
}

lv_obj_t* deck_setup_row(lv_obj_t* list, const lv_img_dsc_t* icon, const char* title, const char* hint, lv_event_cb_t on_click, void* user_data)
{
    lv_obj_t* btn = lv_btn_create(list);
    lv_obj_set_size(btn, CYD_SCREEN_WIDTH_PX - GAP * 2, 72);
    lv_obj_set_style_bg_color(btn, C_CARD, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, user_data);
    lv_obj_align(create_badge(btn, icon, C_ACCENT, 48), LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_t* label = create_label(btn, title, &deck_font_base, C_TEXT);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, CYD_SCREEN_WIDTH_PX - GAP * 2 - 76 - 56, lv_font_get_line_height(&deck_font_base));
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 76, -13);
    lv_obj_align(create_label(btn, hint, &deck_font_small, C_MUTED), LV_ALIGN_LEFT_MID, 76, 15);
    return btn;
}

// ---------------------------------------------------------------- macros and settings

static void open_bed(lv_event_t* e)
{
    bed_view_open();
}

static void open_screws(lv_event_t* e)
{
    screws_view_open();
}

static void open_graphs(lv_event_t* e)
{
    graph_list_open();
}

static void open_job(lv_event_t* e)
{
    job_page_show_running();
}

// Card with an icon and room for a control on the right
static lv_obj_t* create_action_row(lv_obj_t* list, const lv_img_dsc_t* icon, uint32_t color, const char* title, const char* hint)
{
    lv_obj_t* row = create_box(list, 0, 0, CYD_SCREEN_WIDTH_PX - GAP * 2, 72, C_CARD);
    lv_obj_align(create_badge(row, icon, lv_color_hex(color), 50), LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_t* label = create_label(row, title, &deck_font_base, C_TEXT);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, 480, lv_font_get_line_height(&deck_font_base));
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 78, hint != NULL ? -13 : 0);

    if (hint != NULL)
    {
        lv_obj_align(create_label(row, hint, &deck_font_small, C_MUTED), LV_ALIGN_LEFT_MID, 78, 14);
    }

    return row;
}

void deck_macro_row(lv_obj_t* list, const char* name, lv_event_cb_t on_run, const char* macro)
{
    deck_settings_button(create_action_row(list, &deck_icon_macros_34, COLOR_FAN, name, NULL), "Run", on_run, (void*)macro);
}

void deck_power_row(lv_obj_t* list, const char* name, lv_event_cb_t on_toggle, bool state, void* user_data)
{
    deck_settings_switch(create_action_row(list, &deck_icon_off_34, COLOR_SPEED, name, NULL), on_toggle, state, user_data);
}

static void create_macros(lv_obj_t* page)
{
    if (printer_job_is_running())
    {
        create_message(page, printer_job_current() == PrinterJobShake ? "A Shake&Tune test is running" : printer_job_current() == PrinterJobLevel ? "The bed is being leveled" : printer_job_current() == PrinterJobSaveMesh ? "The bed mesh is being saved" : "The bed is being measured", "Macros can be used again when it is done.");
        lv_obj_t* btn = lv_btn_create(page);
        lv_obj_set_size(btn, 260, 64);
        lv_obj_align(btn, LV_ALIGN_CENTER, 0, 90);
        lv_obj_add_event_cb(btn, open_job, LV_EVENT_CLICKED, NULL);
        lv_obj_center(create_label(btn, "Show progress", &deck_font_base, C_TEXT));
        return;
    }

    lv_obj_t* list = create_list(page);

    if (get_current_printer()->printer_config->printer_type == PrinterTypeKlipper)
    {
        deck_settings_button(create_action_row(list, &deck_icon_mesh_34, COLOR_MESH, "Bed mesh", "See the bed in 3D, or level it"), "Open", open_bed, NULL);

        freeze_request_thread();
        bool has_screws = bed_screws_available();
        unfreeze_request_thread();

        if (has_screws)
        {
            deck_settings_button(create_action_row(list, &deck_icon_bed_34, COLOR_SPEED, "Bed screws", "Measure the four corners and adjust them"), "Open", open_screws, NULL);
        }

        deck_settings_button(create_action_row(list, &deck_icon_wave_34, COLOR_OFFSET, "Shake&Tune", "Tests and graphs"), "Open", open_graphs, NULL);
    }

    int count = macros_add_power_devices_to_panel(list, get_current_printer());
    count += macros_add_macros_to_panel(list, get_current_printer());

    if (get_current_printer()->supports_feature(PrinterFeatureEmergencyStop))
    {
        lv_obj_t* row = create_action_row(list, &deck_icon_warn_34, COLOR_ESTOP, "Emergency stop", NULL);
        deck_settings_button(row, "Stop now", click_estop, NULL);
        lv_obj_t* btn = lv_obj_get_child(row, -1);
        lv_obj_set_style_bg_color(btn, C_STOP, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), C_ON_STOP, 0);
    }

    if (count == 0)
    {
        lv_obj_t* label = create_label(list, "No macros yet. To show one here, add this line to it in the printer's config:\ndescription: CYD_SCREEN_MACRO", &deck_font_small, C_MUTED);
        lv_obj_set_width(label, CYD_SCREEN_WIDTH_PX - GAP * 4);
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    }
}

enum PreheatSetting { PreheatBed, PreheatChamber, PreheatBedOnly };
static PreheatSetting editing_preheat;

// Shows the settings again after a change, at the same place in the list
static void refresh_settings()
{
    lv_obj_t* list = lv_obj_get_child(lv_obj_get_child(lv_scr_act(), 0), 0);
    lv_coord_t y = lv_obj_get_scroll_y(list);
    nav_buttons_setup(PANEL_SETTINGS);
    list = lv_obj_get_child(lv_obj_get_child(lv_scr_act(), 0), 0);
    lv_obj_update_layout(list);
    lv_obj_scroll_to_y(list, y, LV_ANIM_OFF);
}

static void preheat_entered(lv_event_t* e)
{
    const char* typed = lv_textarea_get_text(lv_event_get_target(e));

    // Nothing typed: keep the old number. atoi would make it 0
    if (typed[0] == '\0')
    {
        return;
    }

    int temp = atoi(typed);

    const bool editing_chamber = editing_preheat == PreheatChamber;

    if (editing_chamber && (temp == 0 || (temp >= CHAMBER_MIN_TEMP && temp <= CHAMBER_MAX_TEMP)))
    {
        preheat_chamber = temp;
    }
    else if (!editing_chamber && is_bed_preheat(temp))
    {
        (editing_preheat == PreheatBedOnly ? preheat_bed_only : preheat_bed) = temp;
    }
    else
    {
        lv_create_popup_message(editing_chamber ? "The chamber can be set from 45 to 65, or 0 to leave it off." : "The bed can be set from 30 to 120.", 5000);
        return;
    }

    save_preheat();
    refresh_settings();
}

static void edit_preheat(lv_event_t* e)
{
    editing_preheat = (PreheatSetting)(intptr_t)lv_event_get_user_data(e);
    lv_create_keyboard_text_entry(preheat_entered, editing_preheat == PreheatChamber ? "Chamber: 45 to 65, 0 = off" : "Bed: 30 to 120");
}

// Settings are cards with a title above them. Each row has its control on the right
#define SETTINGS_WIDTH (CYD_SCREEN_WIDTH_PX - GAP * 2)

lv_obj_t* deck_settings_list(lv_obj_t* page)
{
    return create_list(page);
}

lv_obj_t* deck_settings_section(lv_obj_t* list, const char* title, const lv_img_dsc_t* icon, uint32_t color)
{
    lv_obj_t* label = create_label(list, title, &deck_font_base, icon != NULL ? lv_color_hex(color) : C_ACCENT);
    lv_obj_set_width(label, SETTINGS_WIDTH);
    lv_obj_set_style_pad_left(label, icon != NULL ? 38 : 6, 0);
    lv_obj_set_style_pad_top(label, lv_obj_get_child_cnt(list) > 1 ? 10 : 0, 0);

    if (icon != NULL)
    {
        lv_obj_set_pos(create_icon(label, icon, lv_color_hex(color)), -32, -1);
    }

    lv_obj_t* card = create_box(list, 0, 0, SETTINGS_WIDTH, LV_SIZE_CONTENT, C_CARD);
    lv_layout_flex_column(card, LV_FLEX_ALIGN_START, 0, 0);
    return card;
}

lv_obj_t* deck_settings_row(lv_obj_t* section, const char* title, const char* hint)
{
    lv_obj_t* row = lv_create_empty_panel(section);
    lv_obj_set_size(row, SETTINGS_WIDTH, 76);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    // A line between rows. The first one has it too, but invisible, so that everything lines up
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, C_LINE, 0);
    lv_obj_set_style_border_opa(row, lv_obj_get_child_cnt(section) > 1 ? LV_OPA_COVER : LV_OPA_TRANSP, 0);

    lv_obj_align(create_label(row, title, &deck_font_base, C_TEXT), LV_ALIGN_LEFT_MID, 18, hint != NULL ? -13 : 0);

    if (hint != NULL)
    {
        lv_obj_align(create_label(row, hint, &deck_font_small, C_MUTED), LV_ALIGN_LEFT_MID, 18, 14);
    }

    return row;
}

static void place_control(lv_obj_t* control, int width, int height)
{
    lv_obj_set_size(control, width, height);
    lv_obj_align(control, LV_ALIGN_RIGHT_MID, -14, 0);
}

void deck_settings_button(lv_obj_t* row, const char* text, lv_event_cb_t on_click, void* user_data)
{
    lv_obj_t* btn = lv_btn_create(row);
    place_control(btn, 190, 56);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, user_data);
    lv_obj_add_event_cb(btn, on_armed_delete, LV_EVENT_DELETE, NULL);
    lv_obj_center(create_label(btn, text, &deck_font_base, C_TEXT));
}

void deck_settings_switch(lv_obj_t* row, lv_event_cb_t on_toggle, bool state, void* user_data)
{
    lv_obj_t* toggle = lv_switch_create(row);
    place_control(toggle, 88, 46);
    lv_obj_set_ext_click_area(toggle, 14);
    lv_obj_add_event_cb(toggle, on_toggle, LV_EVENT_VALUE_CHANGED, user_data);

    if (state)
    {
        lv_obj_add_state(toggle, LV_STATE_CHECKED);
    }
}

void deck_settings_dropdown(lv_obj_t* row, lv_event_cb_t on_change, const char* options, int index)
{
    lv_obj_t* dropdown = lv_dropdown_create(row);
    lv_dropdown_set_options(dropdown, options);
    lv_dropdown_set_selected(dropdown, index);
    place_control(dropdown, 190, 56);
    lv_obj_add_event_cb(dropdown, on_change, LV_EVENT_VALUE_CHANGED, NULL);
}

void deck_settings_text(lv_obj_t* row, const char* text)
{
    lv_obj_align(create_label(row, text, &deck_font_base, C_MUTED), LV_ALIGN_RIGHT_MID, -18, 0);
}

static void click_accent(lv_event_t* e)
{
    accent = (unsigned char)(intptr_t)lv_event_get_user_data(e);

    if (!demo_is_on())
    {
        Preferences preferences;
        preferences.begin("deck", false);
        preferences.putUChar("accent", accent);
        preferences.end();
    }

    deck_apply_theme(lv_disp_get_default());
    refresh_settings();
}

void deck_settings_add_accent(lv_obj_t* section)
{
    lv_obj_t* row = deck_settings_row(section, "Accent color", "Buttons and highlights");

    for (int i = 0; i < ACCENT_COUNT; i++)
    {
        lv_obj_t* btn = lv_btn_create(row);
        lv_obj_set_size(btn, 44, 44);
        lv_obj_align(btn, LV_ALIGN_RIGHT_MID, -18 - (ACCENT_COUNT - 1 - i) * 62, 0);
        lv_obj_set_ext_click_area(btn, 9);
        lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(accents[i].color), 0);
        lv_obj_add_event_cb(btn, click_accent, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        if (i == accent)
        {
            lv_obj_set_style_outline_width(btn, 3, 0);
            lv_obj_set_style_outline_pad(btn, 3, 0);
            lv_obj_set_style_outline_color(btn, C_TEXT, 0);
            lv_obj_set_style_outline_opa(btn, LV_OPA_COVER, 0);
        }
    }
}

int deck_preheat_bed()
{
    return preheat_bed;
}

bool deck_confirm_click(lv_event_t* e, const char* original_text)
{
    return confirm_tap(lv_event_get_target(e), original_text);
}

static void click_chime(lv_event_t* e)
{
    buzzer_chime();
}

static const unsigned short off_choices[] = {0, 30, 60, 120, 240};

static void choose_off_after(lv_event_t* e)
{
    preheat_off_after = off_choices[LV_MIN(4, lv_dropdown_get_selected(lv_event_get_target(e)))];
    save_preheat();
}

static void add_chime_row(lv_obj_t* section)
{
    int index = 0;
    while (index < 4 && off_choices[index] != preheat_off_after) index++;
    deck_settings_dropdown(deck_settings_row(section, "Turn off by itself", "If no print starts after you tapped Preheat here"), choose_off_after, "Never\n30 min\n1 hour\n2 hours\n4 hours", index);
    deck_settings_button(deck_settings_row(section, "Chime", "Plays when the preheat has been at temperature for 20 minutes"), "Try it", click_chime, NULL);
}

void deck_settings_add_preheat(lv_obj_t* section)
{
    char text[12];

    if (has_chamber())
    {
        snprintf(text, sizeof(text), "%d\xC2\xB0", preheat_bed_only);
        deck_settings_button(deck_settings_row(section, "Left button: bed", "Turns the chamber heater off"), text, edit_preheat, (void*)PreheatBedOnly);
        snprintf(text, sizeof(text), "%d\xC2\xB0", preheat_bed);
        deck_settings_button(deck_settings_row(section, "Right button: bed", NULL), text, edit_preheat, (void*)PreheatBed);
        snprintf(text, sizeof(text), preheat_chamber > 0 ? "%d\xC2\xB0" : "Off", preheat_chamber);
        deck_settings_button(deck_settings_row(section, "Right button: chamber", NULL), text, edit_preheat, (void*)PreheatChamber);
        add_chime_row(section);
        return;
    }

    snprintf(text, sizeof(text), "%d\xC2\xB0", preheat_bed);
    deck_settings_button(deck_settings_row(section, "Bed", NULL), text, edit_preheat, (void*)PreheatBed);
    add_chime_row(section);
}

// ---------------------------------------------------------------- tabs

static void create_tab(lv_obj_t* bar, const lv_img_dsc_t* icon, const char* text, PANEL_TYPE panel, bool active, bool enabled)
{
    lv_color_t color = active ? C_ACCENT : C_MUTED;
    lv_obj_t* btn = lv_btn_create(bar);
    lv_obj_set_height(btn, DECK_TABS_HEIGHT_PX - 12);
    lv_obj_set_flex_grow(btn, 1);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_style_bg_color(btn, C_ACCENT_DIM, 0);
    lv_obj_set_style_bg_opa(btn, active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_layout_flex_row(btn, LV_FLEX_ALIGN_CENTER, 8, 0);
    lv_obj_add_event_cb(btn, goto_panel, LV_EVENT_CLICKED, (void*)panel);
    create_icon(btn, icon, color);
    create_label(btn, text, &deck_font_small, color);
    set_enabled(btn, enabled);
}

void nav_buttons_setup(PANEL_TYPE active_panel)
{
    lv_obj_t* screen = lv_scr_act();
    lv_obj_clean(screen);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    load_preheat();

    PrinterState state = get_current_printer_data()->state;
    // Commands sent during a test would run right after it, when nobody expects them
    bool connected = state > PrinterStateError && !printer_job_is_running();
    bool printing = state == PrinterStatePrinting;

    lv_obj_t* page = lv_create_empty_panel(screen);
    lv_obj_set_size(page, CYD_SCREEN_WIDTH_PX, PAGE_HEIGHT);
    lv_obj_align(page, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t* bar = create_box(screen, 0, PAGE_HEIGHT, CYD_SCREEN_WIDTH_PX, DECK_TABS_HEIGHT_PX, C_TABS);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_hor(bar, GAP, 0);
    lv_layout_flex_row(bar, LV_FLEX_ALIGN_START, 4, 0);

    PANEL_TYPE home = state == PrinterStateOffline ? PANEL_CONNECTING : state == PrinterStateError ? PANEL_ERROR : PANEL_PROGRESS;
    create_tab(bar, &deck_icon_home_24, "Home", home, active_panel == home, true);
    create_tab(bar, &deck_icon_temp_24, "Heat", PANEL_TEMP, active_panel == PANEL_TEMP, connected);
    create_tab(bar, printing ? &deck_icon_tune_24 : &deck_icon_move_24, printing ? "Tune" : "Move", PANEL_MOVE, active_panel == PANEL_MOVE || active_panel == PANEL_STATS, connected);
    create_tab(bar, &deck_icon_files_24, "Files", PANEL_FILES, active_panel == PANEL_FILES, connected);
    create_tab(bar, &deck_icon_macros_24, "Macros", PANEL_MACROS, active_panel == PANEL_MACROS, state != PrinterStateOffline);

    if (global_config.multi_printer_mode)
    {
        create_tab(bar, &deck_icon_nozzle_24, "Printers", PANEL_PRINTER, active_panel == PANEL_PRINTER, true);
    }

    create_tab(bar, &deck_icon_settings_24, "Settings", PANEL_SETTINGS, active_panel == PANEL_SETTINGS, true);

    switch (active_panel)
    {
        case PANEL_PROGRESS:
            create_home(page);
            break;
        case PANEL_TEMP:
            create_heat(page);
            break;
        case PANEL_MOVE:
            if (!printing)
            {
                create_move(page);
                break;
            }
            // Falls through
        case PANEL_STATS:
            if (!create_tune(page))
            {
                stats_panel_init(page);
            }
            break;
        case PANEL_FILES:
            create_files(page);
            break;
        case PANEL_MACROS:
            create_macros(page);
            break;
        case PANEL_SETTINGS:
            settings_panel_init(page);
            break;
        case PANEL_PRINTER:
            printer_panel_init(page);
            break;
        case PANEL_ERROR:
            error_panel_init(page);
            break;
        case PANEL_CONNECTING:
            connecting_panel_init(page);
            break;
    }

    lv_msg_send(DATA_PRINTER_DATA, get_current_printer());
}

void nav_style_setup()
{
    alerts_load();
    for (int i = 0; i < 3; i++)
    {
        for (int j = 0; j < HISTORY_SIZE; j++)
        {
            history[i][j] = LV_CHART_POINT_NONE;
        }
    }

    lv_timer_create(history_sample, HISTORY_INTERVAL_MS, NULL);
    lv_timer_create(deck_tick, 200, NULL);
}

// ---------------------------------------------------------------- theme

static lv_style_t style_screen;
static lv_style_t style_card;
static lv_style_t style_button;
static lv_style_t style_field;
static lv_style_t style_key;
static lv_style_t style_dropdown;
static lv_style_t style_disabled;

static void theme_apply(lv_theme_t* theme, lv_obj_t* obj)
{
    if (lv_obj_get_parent(obj) == NULL)
    {
        lv_obj_add_style(obj, &style_screen, 0);
    }
    else if (lv_obj_check_type(obj, &lv_btn_class))
    {
        lv_obj_add_style(obj, &style_button, 0);
        lv_obj_add_style(obj, &style_disabled, LV_STATE_DISABLED);
    }
    else if (lv_obj_check_type(obj, &lv_dropdown_class) || lv_obj_check_type(obj, &lv_textarea_class))
    {
        lv_obj_add_style(obj, &style_field, 0);

        if (lv_obj_check_type(obj, &lv_dropdown_class))
        {
            lv_obj_add_style(obj, &style_dropdown, 0);
        }
    }
    else if (lv_obj_check_type(obj, &lv_keyboard_class))
    {
        lv_obj_add_style(obj, &style_card, 0);
        lv_obj_add_style(obj, &style_key, LV_PART_ITEMS);
    }
    else if (lv_obj_check_type(obj, &lv_obj_class) || lv_obj_check_type(obj, &lv_dropdownlist_class) || lv_obj_check_type(obj, &lv_list_class))
    {
        lv_obj_add_style(obj, &style_card, 0);
    }
}

void deck_apply_theme(lv_disp_t* disp)
{
    static bool ready = false;
    static lv_theme_t theme;

    if (!ready)
    {
        ready = true;
        load_accent();

        lv_style_init(&style_screen);
        lv_style_set_bg_color(&style_screen, C_BG);
        lv_style_set_text_color(&style_screen, C_TEXT);

        lv_style_init(&style_card);
        lv_style_set_bg_color(&style_card, C_CARD);
        lv_style_set_border_color(&style_card, C_LINE);
        lv_style_set_text_color(&style_card, C_TEXT);

        lv_style_init(&style_button);
        lv_style_set_bg_color(&style_button, C_TILE);
        lv_style_set_text_color(&style_button, C_TEXT);
        lv_style_set_radius(&style_button, GAP);
        lv_style_set_shadow_width(&style_button, 0);

        lv_style_init(&style_field);
        lv_style_set_bg_color(&style_field, C_TILE);
        lv_style_set_text_color(&style_field, C_TEXT);
        lv_style_set_border_color(&style_field, C_OUTLINE);
        lv_style_set_radius(&style_field, GAP);

        lv_style_init(&style_dropdown);
        lv_style_set_pad_ver(&style_dropdown, (CYD_SCREEN_MIN_BUTTON_HEIGHT_PX - 4 - lv_font_get_line_height(&deck_font_base)) / 2);

        lv_style_init(&style_disabled);
        lv_style_set_color_filter_opa(&style_disabled, LV_OPA_TRANSP);

        lv_style_init(&style_key);
        lv_style_set_bg_color(&style_key, C_TILE);
        lv_style_set_text_color(&style_key, C_TEXT);
        lv_style_set_shadow_width(&style_key, 0);
    }

    lv_theme_t* base = lv_theme_default_init(disp, C_ACCENT, lv_color_hex(0x58CDB8), true, &deck_font_base);
    theme = *base;
    lv_theme_set_parent(&theme, base);
    lv_theme_set_apply_cb(&theme, theme_apply);
    lv_disp_set_theme(disp, &theme);
}
#endif // CYD_DECK_UI
