#ifdef CYD_DECK_UI
#include "screws_view.h"
#include "lvgl.h"
#include "ui_utils.h"
#include "nav_buttons.h"
#include "job_page.h"
#include "main_ui.h"
#include "deck/deck_ui.h"
#include "../conf/global_config.h"
#include "../core/bed_screws.h"
#include "../core/current_printer.h"
#include "../core/lv_setup.h"
#include "../core/printer_integration.hpp"
#include "../core/printer_job.h"
#include <algorithm>
#include <stdlib.h>

LV_FONT_DECLARE(deck_font_small);
LV_FONT_DECLARE(deck_font_base);
LV_FONT_DECLARE(deck_font_mid);

#define LEVEL_TOLERANCE 2 // In 1/100 mm
#define COLOR_CARD 0x1D242B
#define COLOR_TILE 0x29323A
#define COLOR_LINE 0x36414B
#define COLOR_OUTLINE 0x4C5963
#define COLOR_TEXT 0xF1F4F6
#define COLOR_MUTED 0xB4BFC8
#define COLOR_GOOD 0x74D68F
#define COLOR_HIGH 0xFF9F5A
#define COLOR_LOW 0x5FB8FF

static bool is_open = false;
static unsigned int shown_version;
static bool shown_idle;
static bool shown_measuring;
static lv_obj_t* bed_box;
static lv_obj_t* range_label;
static int measured, level;
static char problem[200] = "";

static bool is_idle()
{
    return get_current_printer_data()->state == PrinterStateIdle && !printer_job_is_running();
}

static bool is_measuring()
{
    return printer_job_is_running() && printer_job_current() == PrinterJobScrewsMeasure;
}

static void on_delete(lv_event_t* e) { is_open = false; }
static void go_back(lv_event_t* e) { problem[0] = '\0'; nav_buttons_setup(PANEL_MACROS); }
static void go_to_screws(lv_event_t* e) { screws_view_open(); }

static lv_obj_t* add_label(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color, int x, int y)
{
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, x, y);
    return label;
}

static lv_obj_t* add_box(lv_obj_t* parent, int x, int y, int width, int height, uint32_t color)
{
    lv_obj_t* box = lv_create_empty_panel(parent);
    lv_obj_set_size(box, width, height);
    lv_obj_set_pos(box, x, y);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(box, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 14, 0);
    return box;
}

// ---------------------------------------------------------------- actions

static void click_start(lv_event_t* e)
{
    // The state may have changed since the page was opened
    if (!is_idle() || !bed_screws_start())
    {
        screws_view_open();
        return;
    }

    problem[0] = '\0';
    job_page_started();
}

static void open_start(lv_event_t* e)
{
    lv_obj_t* bar = job_page_create("Bed screws", go_to_screws);

    if (is_idle())
    {
        job_page_main_button(bar, "Start", click_start);
    }

    job_page_text(is_idle() ? "Only start this when you're next to the printer" : "The printer is busy, so this isn't possible now", 36, JOB_PAGE_ACCENT);
    job_page_text("- The bed is empty, and the plate is on it.\n"
        "- The nozzle is clean: it touches the bed to find its height.\n"
        "- The nozzle gets hot, about 150 to 200\xC2\xB0. It's turned off afterwards.\n"
        "- The bed's heater stays as it is now. For the best result, heat the bed first.\n\n"
        "The printer homes and finds the height of the middle of the bed. That takes a few minutes. "
        "After that, you can measure the corners as often as you like.", 86);
}

static void measure(int screw)
{
    if (is_idle() && bed_screws_measure(screw))
    {
        problem[0] = '\0';
        // Keep Stop within reach
        screen_timer_wake();
        screen_timer_stop();
    }

    screws_view_open();
}

static void click_all(lv_event_t* e) { measure(BED_SCREW_COUNT); }
static void click_corner(lv_event_t* e) { measure((int)(intptr_t)lv_event_get_user_data(e)); }

static void click_stop(lv_event_t* e)
{
    if (deck_confirm_click(e, "Stop now"))
    {
        current_printer_execute_feature(PrinterFeatureEmergencyStop);
    }
}

// ---------------------------------------------------------------- page

// Measured on the owner's Plus4 with M4 screws (front right, January 2027): seen from below, clockwise lowers the corner and
// counterclockwise raises it. Half a turn moved the bed 0.21 mm instead of 0.35, because the bed gives way
#define BED_FOLLOWS 0.6f

static void write_turn(int height, char* text, size_t size)
{
    static const struct { float turns; const char* name; } fractions[] = {
        {1 / 24.0, "1/24"}, {1 / 16.0, "1/16"}, {1 / 12.0, "1/12"}, {1 / 8.0, "1/8"}, {1 / 6.0, "1/6"}, {1 / 4.0, "1/4"},
        {1 / 3.0, "1/3"}, {1 / 2.0, "1/2"}, {2 / 3.0, "2/3"}, {3 / 4.0, "3/4"}, {1, "1"},
    };
    float pitch = bed_screws_pitch() * BED_FOLLOWS;
    text[0] = '\0';

    if (pitch <= 0)
    {
        return;
    }

    float turns = abs(height) / 100.0f / pitch;

    if (turns > 1.1f)
    {
        snprintf(text, size, ": turn %.1f", turns);
        return;
    }

    const char* best = fractions[0].name;
    float smallest = 100;

    for (auto& fraction : fractions)
    {
        float difference = fabsf(fraction.turns - turns);

        if (difference < smallest)
        {
            smallest = difference;
            best = fraction.name;
        }
    }

    snprintf(text, size, ": turn %s", best);
}

static void add_corner(lv_obj_t* bed, int screw)
{
    static const char* names[] = {"Back left", "Back right", "Front left", "Front right"};
    int height;
    bool measured = bed_screws_height(screw, &height);
    bool busy = bed_screws_measuring() == screw;
    uint32_t color = !measured ? COLOR_MUTED : abs(height) <= LEVEL_TOLERANCE ? COLOR_GOOD : height > 0 ? COLOR_HIGH : COLOR_LOW;

    lv_obj_t* btn = lv_btn_create(bed);
    lv_obj_set_size(btn, 196, 132);
    lv_obj_set_pos(btn, screw % 2 == 0 ? 10 : 262, screw < 2 ? 10 : 174);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_style_bg_color(btn, measured ? lv_color_mix(lv_color_hex(color), lv_color_hex(COLOR_CARD), 51) : lv_color_hex(COLOR_TILE), 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(busy ? JOB_PAGE_ACCENT : measured ? color : COLOR_OUTLINE), 0);
    lv_obj_add_event_cb(btn, click_corner, LV_EVENT_CLICKED, (void*)(intptr_t)screw);
    add_label(btn, names[screw], &deck_font_small, COLOR_MUTED, 14, 9);

    if (!measured)
    {
        const char* text = busy ? "Measuring..." : bed_screws_ready() && !is_measuring() ? "Tap to measure" : "Not measured";
        add_label(btn, text, &deck_font_base, busy ? JOB_PAGE_ACCENT : COLOR_TEXT, 14, 52);
    }
    else
    {
        char text[32];
        snprintf(text, sizeof(text), "%s%d.%02d mm", height > 0 ? "+" : height < 0 ? "-" : "", abs(height) / 100, abs(height) % 100);
        add_label(btn, text, &deck_font_mid, COLOR_TEXT, 14, 35);
        bool level = color == COLOR_GOOD;

        if (level)
        {
            add_label(btn, "Level", &deck_font_base, color, 14, 70);
            add_label(btn, "Leave it", &deck_font_small, COLOR_TEXT, 14, 98);
        }
        else
        {
            char turn[24];
            write_turn(height, turn, sizeof(turn));
            snprintf(text, sizeof(text), "%s%s", height > 0 ? "High" : "Low", turn);
            add_label(btn, text, &deck_font_base, color, 14, 70);
            add_label(btn, height > 0 ? "clockwise" : "counterclockwise", &deck_font_small, COLOR_TEXT, 14, 98);
        }
    }

    // Not with the disabled state, because that makes the heights hard to read
    if (!bed_screws_ready() || !is_idle())
    {
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    }
}

// The heights and the difference between them
static void draw_bed()
{
    // First, so that a change during drawing is drawn again
    shown_version = bed_screws_version();
    lv_obj_clean(bed_box);
    lv_obj_center(add_label(bed_box, bed_screws_ready() ? "0.00" : "-", &deck_font_small, COLOR_MUTED, 0, 0));
    int lowest = 0, highest = 0;
    measured = level = 0;

    for (int i = 0; i < BED_SCREW_COUNT; i++)
    {
        add_corner(bed_box, i);
        int height;

        if (bed_screws_height(i, &height))
        {
            lowest = measured == 0 ? height : std::min(lowest, height);
            highest = measured == 0 ? height : std::max(highest, height);
            measured++;
            level += abs(height) <= LEVEL_TOLERANCE;
        }
    }

    char range[16] = "-";

    if (measured > 1)
    {
        snprintf(range, sizeof(range), "%d.%02d mm", (highest - lowest) / 100, (highest - lowest) % 100);
    }

    lv_label_set_text(range_label, range);
}

void screws_view_open()
{
    if (printer_job_is_running() && !is_measuring())
    {
        job_page_show_running();
        return;
    }

    shown_idle = is_idle();
    shown_measuring = is_measuring();
    bool ready = bed_screws_ready();
    lv_obj_t* bar = job_page_create("", go_back);
    lv_obj_t* card = add_box(lv_scr_act(), 28, 12, 512, 392, COLOR_CARD);
    lv_obj_add_event_cb(card, on_delete, LV_EVENT_DELETE, NULL);
    is_open = true;

    lv_obj_align(add_label(card, "Back", &deck_font_small, COLOR_MUTED, 0, 0), LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_align(add_label(card, "Front", &deck_font_small, COLOR_MUTED, 0, 0), LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_t* bed = add_box(card, 20, 36, 472, 320, 0x161C22);
    lv_obj_set_style_border_width(bed, 2, 0);
    lv_obj_set_style_border_color(bed, lv_color_hex(COLOR_LINE), 0);
    bed_box = bed;
    lv_obj_t* side = add_box(lv_scr_act(), 568, 12, 220, 392, COLOR_CARD);
    range_label = add_label(side, "", &deck_font_mid, COLOR_TEXT, 18, 38);
    draw_bed();

    bool done = measured == BED_SCREW_COUNT && level == BED_SCREW_COUNT;
    const char* title = "Turn and measure";
    const char* text = "Turn a screw, then tap that corner to measure it again.";

    if (shown_measuring)
    {
        title = "Measuring";
        text = "Keep your hands away from the bed.";
    }
    else if (problem[0] != '\0')
    {
        title = "Not measured";
        text = problem;
    }
    else if (!ready)
    {
        title = "Start first";
        text = "The printer has to find the height of the middle of the bed.";
    }
    else if (measured == 0)
    {
        title = "Ready";
        text = "Measure all four corners, or tap one.";
    }
    else if (done)
    {
        title = "Bed is level";
        text = "All four corners are within 0.02 mm of the middle.";
    }

    add_label(side, "Difference", &deck_font_small, COLOR_MUTED, 18, 14);
    add_label(side, title, &deck_font_base, done && problem[0] == '\0' ? COLOR_GOOD : JOB_PAGE_ACCENT, 18, 90);
    lv_obj_t* label = add_label(side, text, &deck_font_small, COLOR_TEXT, 18, 122);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, 188, 158);
    label = add_label(side, "Heights compared\nwith the middle, in mm.\nTurns are about, and\nseen from below.", &deck_font_small, COLOR_MUTED, 18, 294);

    if (shown_measuring)
    {
        deck_settings_button(bar, "Stop now", click_stop, NULL);
        lv_obj_t* btn = lv_obj_get_child(bar, -1);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x46252A), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), lv_color_hex(0xFFB0A6), 0);
        return;
    }

    if (!ready)
    {
        job_page_main_button(bar, "Start", open_start);
        lv_obj_t* btn = lv_obj_get_child(bar, -1);
        lv_obj_set_size(btn, 402, DECK_TABS_HEIGHT_PX - 10);
        lv_obj_align(btn, LV_ALIGN_RIGHT_MID, -12, 0);
        if (!is_idle()) lv_obj_add_state(btn, LV_STATE_DISABLED);
        return;
    }

    for (bool all : {false, true})
    {
        lv_obj_t* btn = lv_btn_create(bar);
        lv_obj_set_size(btn, all ? 402 : 200, DECK_TABS_HEIGHT_PX - 10);
        lv_obj_align(btn, LV_ALIGN_LEFT_MID, all ? 386 : 174, 0);
        lv_obj_add_event_cb(btn, all ? click_all : open_start, LV_EVENT_CLICKED, NULL);
        label = lv_label_create(btn);
        lv_label_set_text(label, all ? "Measure all four corners" : "Start over");
        lv_obj_center(label);

        if (!is_idle())
        {
            lv_obj_add_state(btn, LV_STATE_DISABLED);
        }
        else if (all && !done)
        {
            lv_obj_set_style_bg_color(btn, lv_color_hex(JOB_PAGE_ACCENT), 0);
            lv_obj_set_style_text_color(label, lv_color_hex(deck_on_accent()), 0);
        }
    }
}

void screws_view_tick()
{
    bed_screws_check();
    bool was_start = true;
    int result = printer_job_take_result(PrinterJobScrewsStart);

    if (result == ScrewsResultNone)
    {
        was_start = false;
        result = printer_job_take_result(PrinterJobScrewsMeasure);
    }

    if (result != ScrewsResultNone)
    {
        // Lets the screen turn off again
        check_if_screen_needs_to_be_disabled();
        strlcpy(problem, result == ScrewsResultFailed ? printer_job_message() : "", sizeof(problem));

        // After an emergency stop, the page with the printer's error is already open
        if (get_current_printer_data()->state <= PrinterStateError)
        {
            problem[0] = '\0';
            return;
        }

        if (was_start || is_open)
        {
            screws_view_open();
        }

        return;
    }

    if (!is_open)
    {
        return;
    }

    if (shown_measuring && is_measuring())
    {
        // Not the whole page, or the second tap on Stop could be lost
        if (shown_version != bed_screws_version())
        {
            draw_bed();
        }
    }
    else if (shown_version != bed_screws_version() || shown_idle != is_idle())
    {
        screws_view_open();
    }
}
#endif
