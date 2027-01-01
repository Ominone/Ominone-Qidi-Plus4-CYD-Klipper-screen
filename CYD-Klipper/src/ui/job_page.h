#pragma once
#ifdef CYD_DECK_UI
#include "lvgl.h"
#include "deck/deck_ui.h"

// Full pages for jobs on the printer (see core/printer_job.h)
#define JOB_PAGE_ACCENT deck_accent()
// An empty screen with a bar along the bottom. Returns the bar
lv_obj_t* job_page_create(const char* title, lv_event_cb_t back);
lv_obj_t* job_page_text(const char* text, int y, uint32_t color = 0xFFFFFF);
// At the right of the bar
void job_page_main_button(lv_obj_t* bar, const char* text, lv_event_cb_t callback, void* user_data = NULL);
// The running job, with the time and an emergency stop
void job_page_show_running();
// The same, right after starting one. Also keeps the screen on
void job_page_started();
#endif
