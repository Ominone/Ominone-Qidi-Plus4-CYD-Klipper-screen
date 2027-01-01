#if defined(CYD_SCREEN_CAMERA) && defined(CYD_DECK_UI)
#include "graph_view.h"
#include "lvgl.h"
#include "ui_utils.h"
#include "nav_buttons.h"
#include "job_page.h"
#include "deck/deck_icons.h"
#include "deck/deck_ui.h"
#include "../conf/global_config.h"
#include "../core/graph_loader.h"
#include "../core/semaphore.h"
#include "../core/printer_job.h"
#include "../core/shake_test.h"
#include "../core/lv_setup.h"
#include "../core/current_printer.h"
#include "../core/printer_integration.hpp"
#include "main_ui.h"
#include <Arduino.h>

#define MAX_GRAPHS 20
#define AREA_WIDTH CYD_SCREEN_WIDTH_PX
#define AREA_HEIGHT (CYD_SCREEN_HEIGHT_PX - DECK_TABS_HEIGHT_PX)

static GraphFile* graphs = NULL;
static GraphJob* job = NULL;
static lv_timer_t* timer = NULL;
static lv_img_dsc_t picture;
static lv_obj_t* area;
static lv_obj_t* image;
static lv_obj_t* message;
static lv_obj_t* zoom_label;
static bool is_zoomed;

static void go_to_macros(lv_event_t* e)
{
    nav_buttons_setup(PANEL_MACROS);
}

static void go_to_list(lv_event_t* e)
{
    graph_list_open();
}

static void show_picture(const GraphPicture* source)
{
    picture.header.always_zero = 0;
    picture.header.cf = LV_IMG_CF_TRUE_COLOR;
    picture.header.w = source->width;
    picture.header.h = source->height;
    picture.data_size = source->width * source->height * sizeof(lv_color_t);
    picture.data = (const uint8_t*)source->pixels;
    lv_img_cache_invalidate_src(&picture);
    lv_img_set_src(image, &picture);
    lv_obj_set_pos(image, LV_MAX(0, (AREA_WIDTH - source->width) / 2), LV_MAX(0, (AREA_HEIGHT - source->height) / 2));
    lv_obj_update_layout(area);
}

// Zooms in on a point of the screen, or out if it's zoomed in
static void toggle_zoom(int x, int y)
{
    const GraphPicture* whole = graph_whole(job);
    const GraphPicture* zoomed = graph_zoomed(job);

    if (zoomed->pixels == NULL)
    {
        return;
    }

    is_zoomed = !is_zoomed;
    lv_obj_scroll_to(area, 0, 0, LV_ANIM_OFF);

    if (is_zoomed)
    {
        int left = (x - (AREA_WIDTH - whole->width) / 2) * zoomed->width / whole->width - AREA_WIDTH / 2;
        int top = (y - (AREA_HEIGHT - whole->height) / 2) * zoomed->height / whole->height - AREA_HEIGHT / 2;
        show_picture(zoomed);
        lv_obj_add_flag(area, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_scroll_to(area, LV_CLAMP(0, left, LV_MAX(0, zoomed->width - AREA_WIDTH)), LV_CLAMP(0, top, LV_MAX(0, zoomed->height - AREA_HEIGHT)), LV_ANIM_OFF);
    }
    else
    {
        show_picture(whole);
        lv_obj_clear_flag(area, LV_OBJ_FLAG_SCROLLABLE);
    }

    lv_label_set_text(zoom_label, is_zoomed ? "Whole graph" : "Zoom in");
}

static void click_picture(lv_event_t* e)
{
    if (job != NULL && graph_state(job) == GraphStateReady)
    {
        lv_point_t point;
        lv_indev_get_point(lv_indev_get_act(), &point);
        toggle_zoom(point.x, point.y);
    }
}

static void click_zoom(lv_event_t* e)
{
    if (job != NULL && graph_state(job) == GraphStateReady)
    {
        // The top left has the title and the first peaks
        toggle_zoom(0, 0);
    }
}

static void update(lv_timer_t* t)
{
    GraphState state = graph_state(job);

    if (state == GraphStateLoading)
    {
        lv_label_set_text_fmt(message, "Loading the graph: %d%%", graph_progress(job));
        return;
    }

    lv_timer_pause(timer);

    if (state == GraphStateFailed)
    {
        lv_label_set_text(message, graph_error(job));
        return;
    }

    lv_obj_add_flag(message, LV_OBJ_FLAG_HIDDEN);
    show_picture(graph_whole(job));

    if (graph_zoomed(job)->pixels != NULL)
    {
        lv_obj_clear_flag(lv_obj_get_parent(zoom_label), LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_view_delete(lv_event_t* e)
{
    if (timer != NULL)
    {
        lv_timer_del(timer);
        timer = NULL;
    }

    if (job != NULL)
    {
        graph_release(job);
        job = NULL;
    }
}

static void show_graph(GraphFile file)
{
    char title[64];
    snprintf(title, sizeof(title), "%s, %s", file.title, file.date);
    lv_obj_t* bar = job_page_create(title, go_to_list);
    is_zoomed = false;

    area = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_size(area, AREA_WIDTH, AREA_HEIGHT);
    lv_obj_align(area, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_clear_flag(area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(area, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(area, click_picture, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(area, on_view_delete, LV_EVENT_DELETE, NULL);

    image = lv_img_create(area);
    message = lv_label_create(area);
    lv_label_set_text(message, "Loading the graph");
    lv_obj_center(message);

    lv_obj_t* btn = lv_btn_create(bar);
    lv_obj_set_size(btn, 170, DECK_TABS_HEIGHT_PX - 10);
    lv_obj_align(btn, LV_ALIGN_RIGHT_MID, -12, 0);
    lv_obj_add_event_cb(btn, click_zoom, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
    zoom_label = lv_label_create(btn);
    lv_label_set_text(zoom_label, "Zoom in");
    lv_obj_center(zoom_label);

    job = graph_load(file.path, AREA_WIDTH, AREA_HEIGHT);

    if (job == NULL)
    {
        lv_label_set_text(message, "Not enough memory for this graph");
        return;
    }

    timer = lv_timer_create(update, 200, NULL);
}

static void open_graph(lv_event_t* e)
{
    show_graph(*(const GraphFile*)lv_event_get_user_data(e));
}

// ---------------------------------------------------------------- tests

static void click_start(lv_event_t* e)
{
    // The state may have changed since the page was opened
    if (get_current_printer_data()->state != PrinterStateIdle || !shake_test_start((ShakeTest)(intptr_t)lv_event_get_user_data(e)))
    {
        graph_list_open();
        return;
    }

    job_page_started();
}

static void open_confirm(lv_event_t* e)
{
    ShakeTest test = (ShakeTest)(intptr_t)lv_event_get_user_data(e);
    lv_obj_t* bar = job_page_create(shake_test_name(test), go_to_list);
    job_page_main_button(bar, "Start the test", click_start, (void*)(intptr_t)test);
    job_page_text("Only start this when you're next to the printer", 40, JOB_PAGE_ACCENT);
    job_page_text("- The bed is empty, and nothing is in the way.\n"
        "- The printer shakes hard and gets loud.\n"
        "- It homes first if needed, then moves to the middle of the bed.\n"
        "- Afterwards, check that the probe's bolts are still tight.\n\n"
        "This only measures. It doesn't change the printer's settings.", 100);
}

void graph_view_tick()
{
    ShakeResult result = shake_test_take_result();

    if (result == ShakeResultNone)
    {
        return;
    }

    // Lets the screen turn off again
    check_if_screen_needs_to_be_disabled();

    // After an emergency stop, the page with the printer's error is already open
    if (get_current_printer_data()->state <= PrinterStateError)
    {
        return;
    }

    GraphFile file;

    if (result == ShakeResultGraph && graph_list(&file, 1) > 0)
    {
        show_graph(file);
        lv_create_popup_message("Done. Check that the probe's bolts are still tight. Tap to close.", 15000);
        return;
    }

    job_page_create("Shake&Tune", go_to_list);
    job_page_text("No new graph", 50, JOB_PAGE_ACCENT);
    job_page_text(result == ShakeResultFailed ? printer_job_message() : "The graph is ready, but couldn't be opened. Go back to see the list.", 110);
}

static void on_list_delete(lv_event_t* e)
{
    free(graphs);
    graphs = NULL;
}

void graph_list_open()
{
    if (printer_job_is_running())
    {
        job_page_show_running();
        return;
    }

    job_page_create("Shake&Tune", go_to_macros);
    lv_obj_t* list = deck_settings_list(lv_scr_act());
    lv_obj_add_event_cb(list, on_list_delete, LV_EVENT_DELETE, NULL);
    graphs = (GraphFile*)malloc(sizeof(GraphFile) * MAX_GRAPHS);
    int count = -1;
    bool can_test = false;

    if (graphs != NULL)
    {
        freeze_request_thread();
        count = graph_list(graphs, MAX_GRAPHS);
        can_test = count >= 0 && shake_test_available();
        unfreeze_request_thread();
    }

    if (can_test)
    {
        bool idle = get_current_printer_data()->state == PrinterStateIdle;
        lv_obj_t* section = deck_settings_section(list, idle ? "Run a test" : "Run a test (not while printing)", &deck_icon_wave_24, 0xC39BFF);

        for (int i = 0; i < ShakeTestCount; i++)
        {
            lv_obj_t* row = deck_settings_row(section, shake_test_name((ShakeTest)i), shake_test_duration((ShakeTest)i));
            deck_settings_button(row, "Start", open_confirm, (void*)(intptr_t)i);
            lv_obj_t* btn = lv_obj_get_child(row, -1);

            if (idle)
            {
                lv_obj_set_style_bg_color(btn, lv_color_hex(JOB_PAGE_ACCENT), 0);
                lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), lv_color_hex(deck_on_accent()), 0);
            }
            else
            {
                lv_obj_add_state(btn, LV_STATE_DISABLED);
            }
        }
    }

    if (count <= 0)
    {
        lv_obj_t* label = lv_label_create(list);
        lv_label_set_text(label, count == 0 ? "No graphs yet. They show up here after a Shake&Tune test." : "Couldn't read the graphs. Check that the printer is on, then try again.");
        return;
    }

    lv_obj_t* section = deck_settings_section(list, "Graphs, newest first", &deck_icon_files_24, 0x5FB8FF);

    for (int i = 0; i < count; i++)
    {
        deck_settings_button(deck_settings_row(section, graphs[i].title, graphs[i].date), "Open", open_graph, &graphs[i]);
    }
}
#endif
