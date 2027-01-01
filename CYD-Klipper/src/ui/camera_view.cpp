#ifdef CYD_SCREEN_CAMERA
#include "camera_view.h"
#include "../demo/demo.h"
#include "lvgl.h"
#include "ui_utils.h"
#include "nav_buttons.h"
#include "../conf/global_config.h"
#include "../core/camera_stream.h"
#include "../core/current_printer.h"
#include "../core/printer_integration.hpp"
#include <Arduino.h>
#include <stdio.h>

#define STOP_CONFIRM_MS 4000

static lv_obj_t* view = NULL;
static lv_obj_t* image;
static lv_obj_t* notice;
static lv_obj_t* stop_label;
static lv_timer_t* refresh_timer;
static lv_img_dsc_t image_dsc;
static bool has_picture;
static bool stop_armed;
static unsigned long stop_armed_at;

static void refresh_view(lv_timer_t* timer)
{
    CameraFrame frame;

    if (camera_stream_get_frame(&frame))
    {
        lv_img_cache_invalidate_src(&image_dsc);
        image_dsc.header.always_zero = 0;
        image_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
        image_dsc.header.w = frame.width;
        image_dsc.header.h = frame.height;
        image_dsc.data_size = frame.width * frame.height * sizeof(lv_color_t);
        image_dsc.data = (const uint8_t*)frame.pixels;
        lv_img_set_src(image, &image_dsc);
        lv_obj_invalidate(image);
        has_picture = true;
    }

    // An old picture looks just like a live one, so always say when it stopped updating
    unsigned long age = camera_stream_age_ms();

    if (camera_stream_is_old())
    {
        lv_obj_clear_flag(notice, LV_OBJ_FLAG_HIDDEN);

        if (has_picture)
        {
            lv_label_set_text_fmt(notice, LV_SYMBOL_WARNING " NOT LIVE: picture is %lu s old", age / 1000);
        }
        else
        {
            lv_label_set_text_fmt(notice, LV_SYMBOL_WARNING " No camera picture from %s", get_current_printer()->printer_config->printer_host);
        }
    }
    else if (has_picture)
    {
        lv_obj_add_flag(notice, LV_OBJ_FLAG_HIDDEN);
    }

    if (stop_armed && millis() - stop_armed_at > STOP_CONFIRM_MS)
    {
        stop_armed = false;
        lv_label_set_text(stop_label, LV_SYMBOL_STOP " Stop");
    }
}

static void update_status(lv_event_t* e)
{
    lv_obj_t* label = lv_event_get_target(e);
    PrinterData* data = get_current_printer_data();
    char temps[40];
    int length = snprintf(temps, sizeof(temps), "%.0f / %.0f",
        data->temperatures[PrinterTemperatureDeviceIndexNozzle1],
        data->temperatures[PrinterTemperatureDeviceIndexBed]);

    if (get_current_printer()->supported_temperature_devices & PrinterTemperatureDeviceChamber)
    {
        snprintf(temps + length, sizeof(temps) - length, " / %.0f", data->temperatures[PrinterTemperatureDeviceIndexChamber]);
    }

    char text[96];

    if (data->state == PrinterStatePrinting)
    {
        unsigned long minutes = data->remaining_time_s / 60;
        snprintf(text, sizeof(text), "%.0f%%   %luh%02lum left\n%s C", data->print_progress * 100, minutes / 60, minutes % 60, temps);
    }
    else if (data->state == PrinterStatePaused)
    {
        snprintf(text, sizeof(text), "%.0f%%   Paused\n%s C", data->print_progress * 100, temps);
    }
    else
    {
        snprintf(text, sizeof(text), "Idle\n%s C", temps);
    }

    lv_label_set_text(label, text);
}

static void btn_back(lv_event_t* e)
{
#ifdef CYD_DECK_UI
    nav_buttons_setup(PANEL_PROGRESS);
#else
    nav_buttons_setup(get_current_printer_data()->state == PrinterStateIdle ? PANEL_FILES : PANEL_PROGRESS);
#endif
}

static void btn_pause(lv_event_t* e)
{
    current_printer_execute_feature(PrinterFeaturePause);
}

static void btn_resume(lv_event_t* e)
{
    current_printer_execute_feature(PrinterFeatureResume);
}

static void btn_stop(lv_event_t* e)
{
    if (!stop_armed)
    {
        stop_armed = true;
        stop_armed_at = millis();
        lv_label_set_text(stop_label, "Sure? Tap");
        return;
    }

    stop_armed = false;
    lv_label_set_text(stop_label, LV_SYMBOL_STOP " Stop");
    current_printer_execute_feature(PrinterFeatureStop);
}

static void on_delete(lv_event_t* e)
{
    camera_stream_stop();
    lv_timer_del(refresh_timer);
    view = NULL;
}

static lv_obj_t* create_bar_button(lv_obj_t* bar, const char* text, lv_event_cb_t callback)
{
    lv_obj_t* btn = lv_btn_create(bar);
    lv_obj_set_size(btn, CYD_SCREEN_MIN_BUTTON_WIDTH_PX * 5 / 2, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX - CYD_SCREEN_GAP_PX / 2);
    lv_obj_add_event_cb(btn, callback, LV_EVENT_CLICKED, NULL);

    lv_obj_t* label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    return label;
}

bool camera_view_is_open()
{
    return view != NULL;
}

void camera_view_open()
{
    lv_obj_clean(lv_scr_act());
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);
    has_picture = false;
    stop_armed = false;

    view = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_size(view, CYD_SCREEN_WIDTH_PX, CYD_SCREEN_HEIGHT_PX);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(view, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(view, LV_OPA_COVER, 0);

    lv_obj_t* picture_area = lv_create_empty_panel(view);
    lv_obj_set_size(picture_area, CAMERA_MAX_WIDTH, CAMERA_MAX_HEIGHT);
    lv_obj_align(picture_area, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_clear_flag(picture_area, LV_OBJ_FLAG_SCROLLABLE);

    image = lv_img_create(picture_area);
    lv_obj_center(image);

    notice = lv_label_create(picture_area);
    lv_label_set_text(notice, "Connecting to camera...");
    lv_obj_set_style_text_color(notice, lv_color_white(), 0);
    lv_obj_set_style_bg_color(notice, lv_color_hex(0xB00000), 0);
    lv_obj_set_style_bg_opa(notice, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(notice, CYD_SCREEN_GAP_PX, 0);
    lv_obj_align(notice, LV_ALIGN_TOP_MID, 0, CYD_SCREEN_GAP_PX);

    lv_obj_t* bar = lv_create_empty_panel(view);
    lv_obj_set_size(bar, CYD_SCREEN_WIDTH_PX, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_hor(bar, CYD_SCREEN_GAP_PX / 2, 0);
    lv_layout_flex_row(bar);

    create_bar_button(bar, LV_SYMBOL_LEFT " Back", btn_back);

    lv_obj_t* status = lv_label_create(bar);
    lv_label_set_text(status, "");
    lv_obj_set_flex_grow(status, 1);
    lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(status, &CYD_SCREEN_FONT_SMALL, 0);
    lv_obj_set_style_text_color(status, lv_color_white(), 0);
    lv_obj_add_event_cb(status, update_status, LV_EVENT_MSG_RECEIVED, NULL);
    lv_msg_subsribe_obj(DATA_PRINTER_DATA, status, NULL);

    PrinterState state = get_current_printer_data()->state;

    if (state == PrinterStatePrinting || state == PrinterStatePaused)
    {
        if (state == PrinterStatePrinting)
        {
            create_bar_button(bar, LV_SYMBOL_PAUSE " Pause", btn_pause);
        }
        else
        {
            create_bar_button(bar, LV_SYMBOL_PLAY " Resume", btn_resume);
        }

        stop_label = create_bar_button(bar, LV_SYMBOL_STOP " Stop", btn_stop);
        lv_obj_set_style_bg_color(lv_obj_get_parent(stop_label), lv_color_hex(0xB00000), 0);
    }

    refresh_timer = lv_timer_create(refresh_view, 30, NULL);
    lv_obj_add_event_cb(view, on_delete, LV_EVENT_DELETE, NULL);

    if (!camera_stream_start(get_current_printer()->printer_config->printer_host, CAMERA_MAX_WIDTH, CAMERA_MAX_HEIGHT))
    {
        lv_label_set_text(notice, "Not enough memory for the camera");
        lv_timer_pause(refresh_timer);
    }

    lv_msg_send(DATA_PRINTER_DATA, get_current_printer());
}
#endif
