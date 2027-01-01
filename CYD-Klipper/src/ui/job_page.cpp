#ifdef CYD_DECK_UI
#include "job_page.h"
#include "ui_utils.h"
#include "nav_buttons.h"
#include "deck/deck_ui.h"
#include "../conf/global_config.h"
#include "../core/bed_level.h"
#include "../core/current_printer.h"
#include "../core/lv_setup.h"
#include "../core/printer_integration.hpp"
#include "../core/printer_job.h"
#include "../core/shake_test.h"

static lv_obj_t* running_label;
static lv_timer_t* running_timer = NULL;

lv_obj_t* job_page_create(const char* title, lv_event_cb_t back)
{
    lv_obj_clean(lv_scr_act());
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* bar = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_size(bar, CYD_SCREEN_WIDTH_PX, DECK_TABS_HEIGHT_PX);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* btn = lv_btn_create(bar);
    lv_obj_set_size(btn, 150, DECK_TABS_HEIGHT_PX - 10);
    lv_obj_align(btn, LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_add_event_cb(btn, back, LV_EVENT_CLICKED, NULL);
    lv_obj_t* label = lv_label_create(btn);
    lv_label_set_text(label, LV_SYMBOL_LEFT " Back");
    lv_obj_center(label);

    label = lv_label_create(bar);
    lv_label_set_text(label, title);
    lv_obj_center(label);
    return bar;
}

lv_obj_t* job_page_text(const char* text, int y, uint32_t color)
{
    lv_obj_t* label = lv_label_create(lv_scr_act());
    lv_label_set_text(label, text);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(label, CYD_SCREEN_WIDTH_PX - 80);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_line_space(label, 10, 0);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 40, y);
    return label;
}

static void add_bar_button(lv_obj_t* bar, const char* text, uint32_t color, uint32_t text_color, lv_event_cb_t callback, void* user_data)
{
    deck_settings_button(bar, text, callback, user_data);
    lv_obj_t* btn = lv_obj_get_child(bar, -1);
    lv_obj_set_style_bg_color(btn, lv_color_hex(color), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), lv_color_hex(text_color), 0);
}

void job_page_main_button(lv_obj_t* bar, const char* text, lv_event_cb_t callback, void* user_data)
{
    add_bar_button(bar, text, JOB_PAGE_ACCENT, deck_on_accent(), callback, user_data);
}

static void go_home(lv_event_t* e)
{
    nav_buttons_setup(PANEL_PROGRESS);
}

static void update_running(lv_timer_t* t)
{
    unsigned long seconds = printer_job_elapsed_ms() / 1000;
    unsigned long minutes = seconds / 60;
    seconds %= 60;

    if (printer_job_current() == PrinterJobLevel)
    {
        PrinterData* data = get_current_printer_data();
        int target = bed_level_temperature();
        int bed = (int)data->temperatures[PrinterTemperatureDeviceIndexBed];

        // While it heats, the target is set and not reached yet
        if (target > 0 && bed < target - 1 && data->target_temperatures[PrinterTemperatureDeviceIndexBed] > 0)
        {
            lv_label_set_text_fmt(running_label, "Heating the bed: %d of %d\xC2\xB0\nRunning for %lu:%02lu.", bed, target, minutes, seconds);
        }
        else
        {
            lv_label_set_text_fmt(running_label, "Leveling the bed\nRunning for %lu:%02lu.", minutes, seconds);
        }
    }
#ifdef CYD_SCREEN_CAMERA
    else if (printer_job_current() == PrinterJobShake)
    {
        lv_label_set_text_fmt(running_label, "%s\nRunning for %lu:%02lu. Usually takes %s.",
            shake_test_name(shake_test_current()), minutes, seconds, shake_test_duration(shake_test_current()));
    }
#endif
    else if (printer_job_current() == PrinterJobScrewsStart)
    {
        lv_label_set_text_fmt(running_label, "Finding the height of the bed\nRunning for %lu:%02lu.", minutes, seconds);
    }
    else if (printer_job_current() == PrinterJobScrewsMeasure)
    {
        lv_label_set_text_fmt(running_label, "Measuring the bed\nRunning for %lu:%02lu.", minutes, seconds);
    }
    else
    {
        lv_label_set_text_fmt(running_label, "Saving the bed mesh\n%lu:%02lu", minutes, seconds);
    }
}

static void on_running_delete(lv_event_t* e)
{
    lv_timer_del(running_timer);
    running_timer = NULL;
}

static void click_emergency_stop(lv_event_t* e)
{
    if (deck_confirm_click(e, "Stop now"))
    {
        current_printer_execute_feature(PrinterFeatureEmergencyStop);
    }
}

void job_page_show_running()
{
    lv_obj_t* bar = job_page_create("", go_home);
    lv_label_set_text(lv_obj_get_child(lv_obj_get_child(bar, 0), 0), LV_SYMBOL_LEFT " Home");
    running_label = job_page_text("", 50, JOB_PAGE_ACCENT);
    lv_obj_add_event_cb(running_label, on_running_delete, LV_EVENT_DELETE, NULL);

    if (printer_job_current() == PrinterJobSaveMesh)
    {
        job_page_text("The printer's firmware restarts now. The screen shows that it isn't connected for a moment.", 150);
    }
    else
    {
        add_bar_button(bar, "Stop now", 0x46252A, 0xFFB0A6, click_emergency_stop, NULL);
        const char* stop = "Stop now is an emergency stop: the motors and heaters turn off right away, and the printer has to be restarted.";
        String text = printer_job_current() == PrinterJobLevel
            ? "The new wireframe opens by itself when it's done. The nozzle is turned off then, and so is the bed if it was heated for this.\n\n"
            : printer_job_current() == PrinterJobScrewsStart
            ? "The page with the four corners opens by itself when it's done. The nozzle is turned off then.\n\n"
            : printer_job_current() == PrinterJobScrewsMeasure
            ? "This only takes a few seconds per corner.\n\n"
            : "The graph opens by itself when it's done. The printer is quiet for a few minutes while it calculates.\n\n";
        job_page_text((text + stop).c_str(), 150);
    }

    running_timer = lv_timer_create(update_running, 500, NULL);
    update_running(NULL);
}

void job_page_started()
{
    // Keep Stop within reach
    screen_timer_wake();
    screen_timer_stop();
    job_page_show_running();
}
#endif
