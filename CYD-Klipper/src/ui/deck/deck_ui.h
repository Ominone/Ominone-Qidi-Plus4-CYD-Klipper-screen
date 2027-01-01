#pragma once
#ifdef CYD_DECK_UI
#include "lvgl.h"

#define DECK_TABS_HEIGHT_PX 64

// Dark card theme, used by every screen including setup
void deck_apply_theme(lv_disp_t* disp);
// The settings page: a list of sections with rows, each with a control on the right
lv_obj_t* deck_settings_list(lv_obj_t* page);
lv_obj_t* deck_settings_section(lv_obj_t* list, const char* title, const lv_img_dsc_t* icon = NULL, uint32_t color = 0);
lv_obj_t* deck_settings_row(lv_obj_t* section, const char* title, const char* hint);
void deck_settings_button(lv_obj_t* row, const char* text, lv_event_cb_t on_click, void* user_data = NULL);
void deck_settings_switch(lv_obj_t* row, lv_event_cb_t on_toggle, bool state, void* user_data = NULL);
void deck_settings_dropdown(lv_obj_t* row, lv_event_cb_t on_change, const char* options, int index);
void deck_settings_text(lv_obj_t* row, const char* text);
// The chosen accent color, and the color of text on top of it
uint32_t deck_accent();
uint32_t deck_on_accent();
void deck_settings_add_accent(lv_obj_t* section);
// Rows of the Macros page. The texts have to stay valid as long as the list
void deck_macro_row(lv_obj_t* list, const char* name, lv_event_cb_t on_run, const char* macro);
void deck_power_row(lv_obj_t* list, const char* name, lv_event_cb_t on_toggle, bool state, void* user_data);
// Preheat temperatures
void deck_settings_add_preheat(lv_obj_t* section);
int deck_preheat_bed();
// Setup pages: a bar with a title, and a button in it. Buttons are placed from the right
#define DECK_BAR_HEIGHT_PX 72
lv_obj_t* deck_setup_bar(const char* title, lv_event_cb_t on_back = NULL);
lv_obj_t* deck_bar_button(lv_obj_t* bar, const char* text, int width, lv_event_cb_t on_click, bool main = false);
// A wide row that can be tapped, with a smaller text under the title
lv_obj_t* deck_setup_row(lv_obj_t* list, const lv_img_dsc_t* icon, const char* title, const char* hint, lv_event_cb_t on_click, void* user_data = NULL);
lv_obj_t* deck_setup_list();
// For buttons that need a second tap: false on the first tap, which changes the text for a few seconds
bool deck_confirm_click(lv_event_t* e, const char* original_text);
#endif
