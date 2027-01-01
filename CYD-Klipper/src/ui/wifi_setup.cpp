#include "lvgl.h"
#include "wifi_setup.h"
#include "../conf/global_config.h"
#include "ui_utils.h"
#include "WiFi.h"
#include "../core/data_setup.h"
#include "../core/lv_setup.h"
#include "serial/serial_console.h"
#include "panels/panel.h"
#include "../core/semaphore.h"
#include "../demo/demo.h"
#include "../core/printer_job.h"
#include "deck/deck_ui.h"
#include "deck/deck_icons.h"

void wifi_init_inner();
void wifi_pass_entry(const char* ssid);

const char * current_ssid_ptr = NULL;

static void reset_btn_event_handler(lv_event_t * e) {
    global_config.wifi_configured = false;
    wifi_init_inner();
}

static void demo_btn_event_handler(lv_event_t * e) {
    demo_switch(true);
}

static void keyboard_cb_enter_password(lv_event_t * e) {
    lv_obj_t * ta = lv_event_get_target(e);
    lv_obj_t * kb = (lv_obj_t *)lv_event_get_user_data(e);
    const char * txt = lv_textarea_get_text(ta);
    global_config.wifi_configured = true;
    strcpy(global_config.wifi_SSID, current_ssid_ptr);
    strcpy(global_config.wifi_password, txt);
    write_global_config();
    wifi_init_inner();
}

static void btn_reuse_password(lv_event_t * e)
{
    ESP.restart();
}

static void btn_no_reuse_password(lv_event_t * e)
{
    lv_create_keyboard_text_entry(keyboard_cb_enter_password, "Wi-Fi password", LV_KEYBOARD_MODE_TEXT_LOWER, CYD_SCREEN_WIDTH_PX * 0.75, 63, "", false);
}

void ask_reuse_password(const char * ssid){
    lv_obj_t * root = lv_obj_create(lv_scr_act());
    lv_obj_set_size(root, CYD_SCREEN_WIDTH_PX - CYD_SCREEN_GAP_PX * 2, CYD_SCREEN_HEIGHT_PX - CYD_SCREEN_GAP_PX * 2);
    lv_obj_align(root, LV_ALIGN_CENTER, 0, 0);
    lv_layout_flex_column(root, LV_FLEX_ALIGN_SPACE_BETWEEN);

    lv_obj_t * label = lv_label_create(root);
    lv_label_set_text_fmt(label, "Use the saved password for %s?\nIt has %d characters.", ssid, strlen(global_config.wifi_password));

    lv_obj_t * button_row = lv_create_empty_panel(root);
    lv_layout_flex_row(button_row, LV_FLEX_ALIGN_SPACE_BETWEEN);
    lv_obj_set_size(button_row, lv_pct(100), CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);

    lv_obj_t * no_btn = lv_btn_create(button_row);
    lv_obj_add_event_cb(no_btn, btn_no_reuse_password, LV_EVENT_CLICKED, (void*)ssid);
    lv_obj_add_event_cb(no_btn, destroy_event_user_data, LV_EVENT_CLICKED, root);
    lv_obj_set_height(no_btn, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);
    lv_obj_set_width(no_btn, lv_pct(48));
    lv_obj_set_style_pad_all(no_btn, CYD_SCREEN_GAP_PX, 0);

    label = lv_label_create(no_btn);
    lv_label_set_text(label, "Type it again");
    lv_obj_center(label);

    lv_obj_t * yes_btn = lv_btn_create(button_row);
    lv_obj_add_event_cb(yes_btn, btn_reuse_password, LV_EVENT_CLICKED, (void*)ssid);
    lv_obj_set_height(yes_btn, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);
    lv_obj_set_width(yes_btn, lv_pct(48));
    lv_obj_set_style_pad_all(yes_btn, CYD_SCREEN_GAP_PX, 0);

    label = lv_label_create(yes_btn);
    lv_label_set_text(label, "Use it");
    lv_obj_center(label);
}

void wifi_pass_entry(const char* ssid)
{
    current_ssid_ptr = ssid;

    if (strcmp(ssid, global_config.wifi_SSID) == 0){
        ask_reuse_password(ssid);
        return;
    }

    btn_no_reuse_password(NULL);
}

static void wifi_btn_event_handler(lv_event_t * e){
    delay(100);
    char* ssid = (char*)e->user_data;
    LOG_LN(ssid);
    wifi_pass_entry(ssid);
}

static void wifi_keyboard_cb_manual_ssid(lv_event_t * e){
    lv_obj_t * ta = lv_event_get_target(e);
    lv_obj_t * kb = (lv_obj_t *)lv_event_get_user_data(e);
    const char * text = lv_textarea_get_text(ta);
    char * text_copy = (char*)malloc(strlen(text) + 1);
    strcpy(text_copy, text);
    LOG_LN(text_copy);
    wifi_pass_entry(text_copy);
}

static void wifi_btn_manual_ssid(lv_event_t * e){
    lv_create_keyboard_text_entry(wifi_keyboard_cb_manual_ssid, "Network name", LV_KEYBOARD_MODE_TEXT_LOWER, CYD_SCREEN_WIDTH_PX * 0.75, 31, "", false);
}

static void wifi_btn_skip_setup(lv_event_t * e){
    global_config.wifi_configuration_skipped = true;
    write_global_config();
}

static void wifi_btn_settings(lv_event_t * e){
    lv_obj_clean(lv_scr_act());
    lv_obj_t * panel = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_size(panel, CYD_SCREEN_WIDTH_PX, CYD_SCREEN_HEIGHT_PX);
    lv_layout_flex_column(panel);

    lv_obj_t * btn = lv_btn_create(panel);
    lv_obj_add_event_cb(btn, reset_btn_event_handler, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_radius(btn, 0, 0);
    lv_obj_set_size(btn, LV_PCT(100), CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);

    lv_obj_t * label = lv_label_create(btn);
    lv_label_set_text(label, "Return to WiFi Setup");
    lv_obj_center(label);

    settings_section_device(panel);
}

#ifdef CYD_DECK_UI
static lv_obj_t* connecting_hint = NULL;
static unsigned long connecting_since;

static void show_connecting()
{
    lv_obj_t* bar = deck_setup_bar("Connecting to Wi-Fi");
    deck_bar_button(bar, "Other network", 170, reset_btn_event_handler);
    if (demo_is_available()) deck_bar_button(bar, "Demo without a printer", 250, demo_btn_event_handler);

    lv_obj_t* label = lv_label_create(lv_scr_act());
    lv_label_set_text(label, global_config.wifi_SSID);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
    connecting_hint = lv_label_create(lv_scr_act());
    lv_label_set_text(connecting_hint, "This can take up to half a minute.");
    lv_obj_set_style_text_align(connecting_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(connecting_hint, lv_color_hex(0xB4BFC8), 0);
    lv_obj_align(connecting_hint, LV_ALIGN_CENTER, 0, 52);
    connecting_since = millis();
}

// Says what may be wrong, and keeps trying
static void connecting_tick()
{
    if (connecting_hint == NULL || millis() - connecting_since < 30000)
    {
        return;
    }

    connecting_since = millis();
    lv_label_set_text(connecting_hint, WiFi.status() == WL_NO_SSID_AVAIL ? "This network isn't in reach. Still trying."
        : "Still trying. If this keeps failing, the password may be wrong:\ntap Other network to enter it again.");
    LOG_LN("WiFi: trying again");
    WiFi.disconnect();
    WiFi.begin(global_config.wifi_SSID, global_config.wifi_password[0] == '\0' ? NULL : global_config.wifi_password);
}

static void show_networks()
{
    lv_obj_t* label = lv_label_create(lv_scr_act());
    lv_label_set_text(label, "Searching for networks...");
    lv_obj_center(label);
    lv_refr_now(NULL);
    int count = WiFi.scanNetworks();
    lv_obj_clean(lv_scr_act());

    lv_obj_t* bar = deck_setup_bar("Choose your Wi-Fi");
    deck_bar_button(bar, LV_SYMBOL_SETTINGS, 56, wifi_btn_settings);
    deck_bar_button(bar, "Skip", 80, wifi_btn_skip_setup);
    if (demo_is_available()) deck_bar_button(bar, "Demo", 90, demo_btn_event_handler);
    deck_bar_button(bar, "Type a name", 136, wifi_btn_manual_ssid);
    deck_bar_button(bar, "Search again", 140, reset_btn_event_handler);
    lv_obj_t* list = deck_setup_list();
    int shown = 0;

    // Strongest first. A network with several access points is in the list more than once, and a hidden one has no name
    for (int i = 0; i < count && shown < 20; i++)
    {
        String name = WiFi.SSID(i);
        bool again = name.isEmpty();

        for (int j = 0; j < i && !again; j++)
        {
            again = WiFi.SSID(j) == name;
        }

        if (again)
        {
            continue;
        }

        char hint[48];
        int signal = WiFi.RSSI(i);
        snprintf(hint, sizeof(hint), "%s signal%s", signal > -60 ? "Strong" : signal > -72 ? "Good" : "Weak", WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? ", no password" : "");
        deck_setup_row(list, &deck_icon_wifi_24, name.c_str(), hint, wifi_btn_event_handler, strdup(name.c_str()));
        shown++;
    }

    WiFi.scanDelete();

    if (shown == 0)
    {
        label = lv_label_create(list);
        lv_label_set_text(label, "No networks found. Tap Search again.");
    }
}
#endif

void wifi_init_inner(){
#ifdef CYD_DECK_UI
    connecting_hint = NULL;
#endif
    WiFi.disconnect();

    lv_obj_clean(lv_scr_act());

    if (global_config.wifi_configured){
        if (global_config.wifi_password[0] == '\0')
        {
            WiFi.begin(global_config.wifi_SSID);
        }
        else 
        {
            WiFi.begin(global_config.wifi_SSID, global_config.wifi_password);
        }
        
        LOG_F(("Connecting to %s with a password length of %d\n", global_config.wifi_SSID, strlen(global_config.wifi_password)))

#ifdef CYD_DECK_UI
        show_connecting();
        return;
#endif

        lv_obj_t * label = lv_label_create(lv_scr_act());
        lv_label_set_text(label, "Connecting to WiFi");
        lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);

        lv_obj_t * resetBtn = lv_btn_create(lv_scr_act());
        lv_obj_add_event_cb(resetBtn, reset_btn_event_handler, LV_EVENT_CLICKED, NULL);
        lv_obj_set_height(resetBtn, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);
        lv_obj_align(resetBtn, LV_ALIGN_CENTER, 0, CYD_SCREEN_GAP_PX + CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);

        label = lv_label_create(resetBtn);
        lv_label_set_text(label, "Reset");
        lv_obj_center(label);

        if (demo_is_available())
        {
            lv_obj_t * demo_btn = lv_btn_create(lv_scr_act());
            lv_obj_add_event_cb(demo_btn, demo_btn_event_handler, LV_EVENT_CLICKED, NULL);
            lv_obj_set_height(demo_btn, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);
            lv_obj_align(demo_btn, LV_ALIGN_BOTTOM_MID, 0, -CYD_SCREEN_GAP_PX);
    
            label = lv_label_create(demo_btn);
            lv_label_set_text(label, "Demo without a printer");
            lv_obj_center(label);
        }

        return;
    } 

#ifdef CYD_DECK_UI
    show_networks();
    return;
#endif

    lv_obj_t * label = lv_label_create(lv_scr_act());
    lv_label_set_text(label, "Scanning for networks...");
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);

    lv_timer_handler();
    lv_task_handler();
    lv_refr_now(NULL);

    lv_obj_clean(lv_scr_act());

    lv_obj_t * root = lv_create_empty_panel(lv_scr_act());
    lv_obj_set_size(root, CYD_SCREEN_WIDTH_PX, CYD_SCREEN_HEIGHT_PX);
    lv_layout_flex_column(root);
    lv_obj_set_style_pad_all(root, CYD_SCREEN_GAP_PX, 0);

    lv_obj_t * top_row = lv_create_empty_panel(root);
    lv_obj_set_size(top_row, CYD_SCREEN_WIDTH_PX - CYD_SCREEN_GAP_PX * 2, LV_SIZE_CONTENT);
    lv_layout_flex_row(top_row);

    label = lv_label_create(top_row);
    lv_label_set_text(label, "Select a network");
    lv_obj_set_flex_grow(label, 1);

    lv_obj_t * btn = lv_btn_create(top_row);
    lv_obj_add_event_cb(btn, wifi_btn_settings, LV_EVENT_CLICKED, NULL);
    lv_obj_set_size(btn, CYD_SCREEN_MIN_BUTTON_WIDTH_PX, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);

    label = lv_label_create(btn);
    lv_label_set_text(label, LV_SYMBOL_SETTINGS);
    lv_obj_center(label);

    btn = lv_btn_create(top_row);
    lv_obj_add_event_cb(btn, wifi_btn_skip_setup, LV_EVENT_CLICKED, NULL);
    lv_obj_set_size(btn, CYD_SCREEN_MIN_BUTTON_WIDTH_PX * 1.5, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);

    label = lv_label_create(btn);
    lv_label_set_text(label, "Skip");
    lv_obj_center(label);

    if (demo_is_available())
    {
        btn = lv_btn_create(top_row);
        lv_obj_add_event_cb(btn, demo_btn_event_handler, LV_EVENT_CLICKED, NULL);
        lv_obj_set_size(btn, CYD_SCREEN_MIN_BUTTON_WIDTH_PX * 1.5, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);

        label = lv_label_create(btn);
        lv_label_set_text(label, "Demo");
        lv_obj_center(label);
    }

    btn = lv_btn_create(top_row);
    lv_obj_add_event_cb(btn, wifi_btn_manual_ssid, LV_EVENT_CLICKED, NULL);
    lv_obj_set_size(btn, CYD_SCREEN_MIN_BUTTON_WIDTH_PX, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);

    label = lv_label_create(btn);
    lv_label_set_text(label, LV_SYMBOL_KEYBOARD);
    lv_obj_center(label);

    btn = lv_btn_create(top_row);
    lv_obj_add_event_cb(btn, reset_btn_event_handler, LV_EVENT_CLICKED, NULL);
    lv_obj_set_size(btn, CYD_SCREEN_MIN_BUTTON_WIDTH_PX, CYD_SCREEN_MIN_BUTTON_HEIGHT_PX);

    label = lv_label_create(btn);
    lv_label_set_text(label, LV_SYMBOL_REFRESH);
    lv_obj_center(label);

    lv_obj_t * list = lv_list_create(root);
    lv_obj_set_width(list, CYD_SCREEN_WIDTH_PX - CYD_SCREEN_GAP_PX * 2);
    lv_obj_set_flex_grow(list, 1);

    int n = WiFi.scanNetworks();

    for (int i = 0; i < n; ++i) {
        String ssid = WiFi.SSID(i);
        char* ssid_copy = (char*)malloc(ssid.length() + 1);
        int j = 0;

        for (; j < ssid.length(); ++j){
            if (ssid[j] == '\0')
                continue;

            ssid_copy[j] = ssid[j];
        }

        ssid_copy[j] = '\0';

        lv_obj_t * btn = lv_list_add_btn(list, LV_SYMBOL_WIFI, ssid_copy);
        lv_obj_add_event_cb(btn, wifi_btn_event_handler, LV_EVENT_CLICKED, (void*)ssid_copy);
    }
}

const char* errs[] = {
    "Idle",
    "No SSID Available",
    "Scan Completed",
    "Connected",
    "Connection Failed",
    "Connection Lost",
    "Disconnected"
};

const int print_freq = 1000;
int print_timer = 0;

void wifi_init(){
    if (global_config.wifi_configuration_skipped)
    {
        return;
    }

    WiFi.mode(WIFI_STA);
    // Several access points can share one name. Without this, the first one found is used, even if it is the farthest
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
    wifi_init_inner();

    while (!global_config.wifi_configuration_skipped && (!global_config.wifi_configured || WiFi.status() != WL_CONNECTED)){
        if (millis() - print_timer > print_freq){
            print_timer = millis();
            LOG_F(("WiFi Status: %s\n", errs[WiFi.status()]))
        }
        
#ifdef CYD_DECK_UI
        connecting_tick();
#endif
        lv_handler();
        serial_console::run();
    }
}

#define WIFI_SETTLE_MS 3000
#define WIFI_TRY_MS 20000
#define WIFI_RESTART_MS (10 * 60 * 1000UL)

#define WIFI_WEAK_DBM -68
#define WIFI_BETTER_DB 10
#define WIFI_WEAK_MS 20000
#define WIFI_SEARCH_MS (5 * 60 * 1000UL)

// The screen gets carried around, but stays with its access point until that is completely out of reach. Returns true
// if the signal is weak and there is a much stronger access point with the same name
static bool found_stronger_wifi()
{
    static unsigned long good_at = 0;
    static unsigned long searched_at = 0;
    static unsigned long checked_at = 0;
    static bool searching = false;

    if (millis() - checked_at < 1000)
    {
        return false;
    }

    checked_at = millis();
    int signal = WiFi.RSSI();

    if (!searching)
    {
        if (signal >= WIFI_WEAK_DBM || good_at == 0)
        {
            good_at = millis();
        }

        if (millis() - good_at > WIFI_WEAK_MS && (searched_at == 0 || millis() - searched_at > WIFI_SEARCH_MS))
        {
            LOG_F(("WiFi: weak signal, %d dBm. Looking for a stronger access point\n", signal))
            searched_at = millis();
            searching = WiFi.scanNetworks(true) != WIFI_SCAN_FAILED;
        }

        return false;
    }

    int count = WiFi.scanComplete();

    if (count == WIFI_SCAN_RUNNING)
    {
        return false;
    }

    searching = false;
    int best = -200;

    for (int i = 0; i < count; i++)
    {
        if (WiFi.SSID(i) == global_config.wifi_SSID && WiFi.RSSI(i) > best)
        {
            best = WiFi.RSSI(i);
        }
    }

    WiFi.scanDelete();
    LOG_F(("WiFi: the strongest access point has %d dBm\n", best))
    return best >= signal + WIFI_BETTER_DB;
}

// Connects again after the connection was lost. Never waits, so that the screen keeps reacting to touches and can show
// that its numbers and picture are old
void wifi_ok(){
    static enum { Connected, Settling, Trying } step = Connected;
    static unsigned long lost_at = 0;
    static unsigned long step_at = 0;

    if (!global_config.wifi_configured)
    {
        return;
    }

    if (WiFi.status() == WL_CONNECTED)
    {
        if (step != Connected)
        {
            LOG_F(("WiFi is back after %lu s\n", (millis() - lost_at) / 1000))
            step = Connected;
        }

#ifdef CYD_DECK_UI
        // Not during a test or leveling, which is being watched
        if (printer_job_is_running())
        {
            return;
        }
#endif

        if (!found_stronger_wifi())
        {
            return;
        }

        LOG_LN("WiFi: moving to the stronger access point");
    }

    switch (step)
    {
        case Connected:
            LOG_LN("WiFi Connection Lost. Reconnecting...");
            lost_at = step_at = millis();
            WiFi.disconnect();
            step = Settling;
            break;
        case Settling:
            if (millis() - step_at > WIFI_SETTLE_MS)
            {
                WiFi.begin(global_config.wifi_SSID, global_config.wifi_password[0] == '\0' ? NULL : global_config.wifi_password);
                step_at = millis();
                step = Trying;
            }
            break;
        case Trying:
            if (millis() - step_at > WIFI_TRY_MS)
            {
                LOG_F(("WiFi Status: %d, trying again\n", WiFi.status()))
#ifdef CYD_DECK_UI
                const bool may_restart = !printer_job_is_running();
#else
                const bool may_restart = true;
#endif
                if (may_restart && millis() - lost_at > WIFI_RESTART_MS)
                {
                    LOG_LN("WiFi Connection failed to reconnect. Restarting...");
                    ESP.restart();
                }

                WiFi.disconnect();
                step_at = millis();
                step = Settling;
            }
            break;
    }
}
