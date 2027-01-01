#include "../deck/deck_ui.h"
#include "../deck/deck_icons.h"
#include "../alerts.h"
#include "lvgl.h"
#include "panel.h"
#include "../../core/screen_driver.h"
#include "../../conf/global_config.h"
#include "../main_ui.h"
#include "../ui_utils.h"
#include <Esp.h>
#include "../../core/lv_setup.h"
#include "../ota_setup.h"
#include "../nav_buttons.h"
#include "../../core/printer_integration.hpp"
#include "../../demo/demo.h"

#ifndef REPO_VERSION
    #define REPO_VERSION "Unknown"
#endif // REPO_VERSION

static void invert_color_switch(lv_event_t * e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.printer_config[global_config.printer_index].invert_colors = checked;
    write_global_config();
    set_invert_display();
}

static void reset_calibration_click(lv_event_t * e){
    global_config.screen_calibrated = false;
    write_global_config();
    ESP.restart();
}

static void reset_click(lv_event_t * e){
    ESP.restart();
}

static void reset_wifi_click(lv_event_t * e){
    global_config.wifi_configured = false;
    global_config.wifi_configuration_skipped = false;
    write_global_config();
    ESP.restart();
}

static void reset_ip_click(lv_event_t * e){
    get_current_printer()->printer_config->setup_complete = false;
    write_global_config();
    ESP.restart();
}

static void light_mode_switch(lv_event_t * e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    get_current_printer()->printer_config->light_mode = checked;
    write_global_config();
    set_color_scheme();
}

static void filament_move_mode_switch(lv_event_t * e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    get_current_printer()->printer_config->custom_filament_move_macros = checked;
    write_global_config();
}

static void show_stats_on_progress_panel_dropdown(lv_event_t * e){
    auto selected = lv_dropdown_get_selected(lv_event_get_target(e));
    get_current_printer()->printer_config->show_stats_on_progress_panel = selected;
    write_global_config();
}

static void theme_dropdown(lv_event_t * e){
    lv_obj_t * dropdown = lv_event_get_target(e);
    auto selected = lv_dropdown_get_selected(dropdown);
    get_current_printer()->printer_config->color_scheme = selected;
    set_color_scheme();
    write_global_config();
}

const char* brightness_options = "100%\n75%\n50%\n25%";
const unsigned char  brightness_options_values[] = { 255, 192, 128, 64 };

static void brightness_dropdown(lv_event_t * e){
    lv_obj_t * dropdown = lv_event_get_target(e);
    auto selected = lv_dropdown_get_selected(dropdown);
    global_config.brightness = brightness_options_values[selected];
    set_screen_brightness();
    write_global_config();
}

const char* wake_timeout_options = "1m\n2m\n5m\n10m\n15m\n30m\n1h\n2h\n4h";
const char  wake_timeout_options_values[] = { 1, 2, 5, 10, 15, 30, 60, 120, 240 };

static void wake_timeout_dropdown(lv_event_t * e){
    lv_obj_t * dropdown = lv_event_get_target(e);
    auto selected = lv_dropdown_get_selected(dropdown);
    global_config.screen_timeout = wake_timeout_options_values[selected];
    set_screen_timer_period();
    write_global_config();
}

static void dualusb_screen_fix_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.display_mode = checked;
    write_global_config();
    ESP.restart();
}

static void disable_m117_messaging_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.disable_m117_messaging = checked;
    write_global_config();
}

static void sort_macros_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.sort_macros = checked;
    write_global_config();
}

static void show_estop_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.show_estop = checked;
    write_global_config();
}

static void full_filenames_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.full_filenames = checked;
    write_global_config();
}

static void double_size_gcode_img_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.double_size_gcode_img = checked;
    write_global_config();
}

static void rotate_screen_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.rotate_screen = checked;
    global_config.screen_calibrated = false;
    write_global_config();
    ESP.restart();
}

static void on_during_print_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.on_during_print = checked;
    check_if_screen_needs_to_be_disabled();
    write_global_config();
}

static void btn_ota_do_update(lv_event_t * e){
    set_ready_for_ota_update();
}

static void auto_ota_update_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.auto_ota_update = checked;
    write_global_config();
}

static void multi_printer_switch(lv_event_t* e){
    bool checked = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    global_config.multi_printer_mode = checked;
    write_global_config();
    nav_buttons_setup(PANEL_SETTINGS);
}

const char* estimated_time_options = "Percentage\nInterpolated\nSlicer";

static void estimated_time_dropdown(lv_event_t * e){
    lv_obj_t * dropdown = lv_event_get_target(e);
    get_current_printer()->printer_config->remaining_time_calc_mode = lv_dropdown_get_selected(dropdown);
    write_global_config();
}

#ifdef CYD_DECK_UI
static void show_messages_switch(lv_event_t* e){
    global_config.disable_m117_messaging = !lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    write_global_config();
}

// These restart the screen, so they need a second tap
static void change_wifi_click(lv_event_t* e){
    if (deck_confirm_click(e, "Change"))
        reset_wifi_click(e);
}

static void change_printer_click(lv_event_t* e){
    if (deck_confirm_click(e, "Change"))
        reset_ip_click(e);
}

static void restart_click(lv_event_t* e){
    if (deck_confirm_click(e, "Restart"))
        reset_click(e);
}

static void demo_click(lv_event_t* e){
    if (deck_confirm_click(e, demo_is_on() ? "Leave" : "Start"))
        demo_switch(!demo_is_on());
}

static void turn_picture_click(lv_event_t* e){
    if (!deck_confirm_click(e, "Turn"))
        return;

    global_config.rotate_screen = !global_config.rotate_screen;
    write_global_config();
    ESP.restart();
}

static int find_option(const unsigned char* values, int count, int value)
{
    for (int i = 0; i < count; i++){
        if (values[i] == value)
            return i;
    }

    return 0;
}

static void add_screen_section(lv_obj_t* list, bool during_setup)
{
    lv_obj_t* section = deck_settings_section(list, "Screen", &deck_icon_screen_24, 0x5FB8FF);
    deck_settings_dropdown(deck_settings_row(section, "Brightness", NULL), brightness_dropdown, brightness_options,
        find_option(brightness_options_values, SIZEOF(brightness_options_values), global_config.brightness));

    if (!during_setup)
    {
        deck_settings_dropdown(deck_settings_row(section, "Turn off after", "Touch the screen to wake it"), wake_timeout_dropdown,
            "1 min\n2 min\n5 min\n10 min\n15 min\n30 min\n1 hour\n2 hours\n4 hours",
            find_option((const unsigned char*)wake_timeout_options_values, SIZEOF(wake_timeout_options_values), global_config.screen_timeout));
        deck_settings_add_accent(section);
        deck_settings_switch(deck_settings_row(section, "Stay on while printing", "Uses more battery"), on_during_print_switch, global_config.on_during_print);
    }

    deck_settings_button(deck_settings_row(section, "Turn picture upside down", "Restarts the screen"), "Turn", turn_picture_click);
}

static void add_about_section(lv_obj_t* list)
{
    lv_obj_t* section = deck_settings_section(list, "About", &deck_icon_info_24, 0xB4BFC8);
    deck_settings_text(deck_settings_row(section, "Version", NULL), REPO_VERSION);
    deck_settings_button(deck_settings_row(section, "Restart the screen", "Doesn't affect the printer"), "Restart", restart_click);
}

// Also shown from the Wi-Fi setup, before there is a printer
void settings_section_device(lv_obj_t* panel)
{
    add_screen_section(panel, true);
    add_about_section(panel);
}

void settings_panel_init(lv_obj_t* panel){
    PrinterConfiguration* config = get_current_printer()->printer_config;
    bool is_klipper = config->printer_type == PrinterTypeKlipper || config->printer_type == PrinterTypeKlipperSerial;
    lv_obj_t* list = deck_settings_list(panel);

    if (demo_is_on())
    {
        lv_obj_t* demo = deck_settings_section(list, "Demo", &deck_icon_play_24, 0xC39BFF);
        deck_settings_button(deck_settings_row(demo, "Leave the demo", "Restarts, then connects to your real printer"), "Leave", demo_click);
    }

    add_screen_section(list, false);
    deck_settings_add_preheat(deck_settings_section(list, "Preheat buttons", &deck_icon_bed_24, 0xF5B649));
    alerts_add_settings(list);

    lv_obj_t* section = deck_settings_section(list, "Printing", &deck_icon_nozzle_24, 0xFF9470);

    if (is_klipper)
    {
        deck_settings_dropdown(deck_settings_row(section, "Time left is based on", global_config.multi_printer_mode ? "Saved for this printer only" : NULL),
            estimated_time_dropdown, "Progress\nMixed\nSlicer", config->remaining_time_calc_mode);
        deck_settings_switch(deck_settings_row(section, "Show printer messages", "Pops up messages sent with M117"), show_messages_switch, !global_config.disable_m117_messaging);
        deck_settings_switch(deck_settings_row(section, "Use my own filament macros", "Load and Unload run FILAMENT_EXTRUDE and FILAMENT_RETRACT"), filament_move_mode_switch, config->custom_filament_move_macros);
    }

    deck_settings_switch(deck_settings_row(section, "Sort macros by name", NULL), sort_macros_switch, global_config.sort_macros);

    section = deck_settings_section(list, "Connection", &deck_icon_wifi_24, 0x74D68F);
    deck_settings_button(deck_settings_row(section, "Wi-Fi", "Restarts, then asks for your network"), "Change", change_wifi_click);
    deck_settings_button(deck_settings_row(section, "Printer address", "Restarts, then asks for the address and key"), "Change", change_printer_click);
    deck_settings_switch(deck_settings_row(section, "More than one printer", "Adds a Printers tab"), multi_printer_switch, global_config.multi_printer_mode);

    if (!demo_is_on() && demo_is_available())
    {
        section = deck_settings_section(list, "Demo", &deck_icon_play_24, 0xC39BFF);
        deck_settings_button(deck_settings_row(section, "Demo mode", "A pretend printer, for showing the screen without Wi-Fi"), "Start", demo_click);
    }

    add_about_section(list);
}
#else
#define PRINTER_SPECIFIC_SETTING global_config.multi_printer_mode ? "Stored per printer" : NULL

void settings_section_theming(lv_obj_t* panel)
{
    lv_obj_t * label = lv_label_create(panel);
    lv_label_set_text(label, "Theming");

    lv_create_custom_menu_dropdown("Theme", panel, theme_dropdown, "Blue\nGreen\nLime\nGrey\nYellow\nOrange\nRed\nPurple", get_current_printer()->printer_config->color_scheme, NULL, PRINTER_SPECIFIC_SETTING);
    lv_create_custom_menu_switch("Light Mode", panel, light_mode_switch, get_current_printer()->printer_config->light_mode, NULL, PRINTER_SPECIFIC_SETTING);
}

void settings_section_behaviour(lv_obj_t* panel)
{
    PrinterType printer_type = get_current_printer()->printer_config->printer_type;
    bool is_klipper = printer_type == PrinterTypeKlipper || printer_type == PrinterTypeKlipperSerial;
    bool is_octo = printer_type == PrinterTypeOctoprint;
    bool is_bambu = printer_type == PrinterTypeBambuLocal;

    lv_obj_t * label = lv_label_create(panel);
    lv_label_set_text(label, "\nBehaviour");
    
    if (is_klipper)
    {
        lv_create_custom_menu_dropdown("Estimated Time", panel, estimated_time_dropdown, estimated_time_options, get_current_printer()->printer_config->remaining_time_calc_mode, NULL, PRINTER_SPECIFIC_SETTING);
        lv_create_custom_menu_dropdown("Stats in Progress Screen", panel, show_stats_on_progress_panel_dropdown, "None\nLayers\nPartial\nAll", get_current_printer()->printer_config->show_stats_on_progress_panel, NULL, PRINTER_SPECIFIC_SETTING);
    }
    else if (is_bambu)
    {
        lv_create_custom_menu_dropdown("Stats in Progress Screen", panel, show_stats_on_progress_panel_dropdown, "None\nLayers", get_current_printer()->printer_config->show_stats_on_progress_panel, NULL, PRINTER_SPECIFIC_SETTING);
    }

#ifndef CYD_SCREEN_DISABLE_TIMEOUT
    int wake_timeout_settings_index = 0;
    for (int i = 0; i < SIZEOF(wake_timeout_options_values); i++){
        if (wake_timeout_options_values[i] == global_config.screen_timeout){
            wake_timeout_settings_index = i;
            break;
        }
    }

    lv_create_custom_menu_dropdown("Wake Timeout", panel, wake_timeout_dropdown, wake_timeout_options, wake_timeout_settings_index);
#endif

#ifndef CYD_SCREEN_DISABLE_TIMEOUT
    lv_create_custom_menu_switch("Screen On During Print", panel, on_during_print_switch, global_config.on_during_print);
#endif

    lv_create_custom_menu_switch("Multi Printer Mode", panel, multi_printer_switch, global_config.multi_printer_mode);
    
    if (is_klipper)
    {
        lv_create_custom_menu_switch("Disable M117 Messaging", panel, disable_m117_messaging_switch, global_config.disable_m117_messaging);

        lv_create_custom_menu_switch("Custom Filament Move Macros", panel, filament_move_mode_switch, get_current_printer()->printer_config->custom_filament_move_macros, NULL, 
            global_config.multi_printer_mode
                ? "Calls FILAMENT_RETRACT and\nFILAMENT_EXTRUDE in temperature menu\nwhen enabled. Stored per printer."
                : "Calls FILAMENT_RETRACT and\nFILAMENT_EXTRUDE in temperature menu\nwhen enabled");

        lv_create_custom_menu_switch("Show Emergency Stop", panel, show_estop_switch, global_config.show_estop);
    }

    lv_create_custom_menu_switch("Sort Macros A->Z", panel, sort_macros_switch, global_config.sort_macros);
    lv_create_custom_menu_switch("Show Full Filenames", panel, full_filenames_switch, global_config.full_filenames);
    lv_create_custom_menu_switch("2X Size Gcode Image", panel, double_size_gcode_img_switch, global_config.double_size_gcode_img);
    lv_create_custom_menu_button("Configure Printer Host", panel, reset_ip_click, "Restart");
}

void settings_section_device(lv_obj_t* panel)
{
    lv_obj_t * label = lv_label_create(panel);
    lv_label_set_text(label, "\nDevice");

    int brightness_settings_index = 0;
    for (int i = 0; i < SIZEOF(brightness_options_values); i++){
        if (brightness_options_values[i] == global_config.brightness){
            brightness_settings_index = i;
            break;
        }
    }

    lv_create_custom_menu_dropdown("Brightness", panel, brightness_dropdown, brightness_options, brightness_settings_index);

#ifndef CYD_SCREEN_DISABLE_INVERT_COLORS
    lv_create_custom_menu_switch("Invert Colors", panel, invert_color_switch, global_config.printer_config[global_config.printer_index].invert_colors, NULL, (global_config.multi_printer_mode) ? "Stored per printer" 
    #ifdef CYD_SCREEN_DRIVER_ESP32_2432S028R
        "\nIntended for the 2.8\" dual USB model screen" :  "Intended for the 2.8\" dual USB model screen"
    #else
       : NULL
    #endif
    );
#endif // CYD_SCREEN_DISABLE_INVERT_COLORS

#ifdef CYD_SCREEN_DRIVER_ESP32_2432S028R
    lv_create_custom_menu_switch("Screen Color Fix", panel, dualusb_screen_fix_switch, global_config.display_mode, NULL, "ONLY for the 2.8\" dual USB model screen");
#endif

#if defined(CYD_SCREEN_DRIVER_ESP32_SMARTDISPLAY) && !defined(CYD_SCREEN_DISABLE_TOUCH_CALIBRATION)
    // TODO: Rotating screen requires different calibration points. 
#else
    lv_create_custom_menu_switch("Rotate Screen", panel, rotate_screen_switch, global_config.rotate_screen);
#endif

    lv_create_custom_menu_switch("Auto Update", panel, auto_ota_update_switch, global_config.auto_ota_update);
    lv_create_custom_menu_label("Version", panel, REPO_VERSION "  ");

    if (ota_has_update()){
        lv_obj_t *btn = lv_btn_create(panel);
        lv_obj_add_event_cb(btn, btn_ota_do_update, LV_EVENT_CLICKED, NULL);

        lv_obj_t *label = lv_label_create(btn);
        lv_label_set_text_fmt(label, "Update to %s", ota_new_version_name().c_str());
        lv_obj_center(label);

        lv_create_custom_menu_entry("Device", btn, panel);
    }
    else {
        lv_create_custom_menu_label("Device", panel, ARDUINO_BOARD "  ");
    }

#ifndef CYD_SCREEN_DISABLE_TOUCH_CALIBRATION
    lv_create_custom_menu_button("Calibrate Touch", panel, reset_calibration_click, "Restart");
#endif // CYD_SCREEN_DISABLE_TOUCH_CALIBRATION

    lv_create_custom_menu_button("Configure WiFi", panel, reset_wifi_click, "Restart");
    lv_create_custom_menu_button("Restart ESP", panel, reset_click, "Restart");
}

void settings_panel_init(lv_obj_t* panel){
    lv_obj_set_style_pad_all(panel, CYD_SCREEN_GAP_PX, 0);
    lv_layout_flex_column(panel);
    lv_obj_set_scrollbar_mode(panel, LV_SCROLLBAR_MODE_OFF);

    settings_section_theming(panel);
    settings_section_behaviour(panel);
    settings_section_device(panel);
}
#endif // CYD_DECK_UI
