#ifdef CYD_DECK_UI
#include "alerts.h"
#include "deck/deck_ui.h"
#include "deck/deck_icons.h"
#include "ui_utils.h"
#include "../conf/global_config.h"
#include "../core/clock.h"
#include "../core/last_print.h"
#include "../core/lv_setup.h"
#include "../core/screen_driver.h"
#include "../core/current_printer.h"
#include "../demo/demo.h"
#include <Arduino.h>
#include <Preferences.h>

LV_FONT_DECLARE(deck_font_small);
LV_FONT_DECLARE(deck_font_base);
LV_FONT_DECLARE(deck_font_mid);

#define FAIL_REPEATS 3
#define FAIL_REPEAT_MS 30000
#define OWN_COMMAND_MS 60000
#define HISTORY_WAIT_MS 40000

#define COLOR_GOOD 0x74D68F
#define COLOR_PAUSE 0xF5B649
#define COLOR_BAD 0xFF5247

enum AlertKind { AlertDone, AlertPaused, AlertFailed };

static bool enabled = true;
static bool quiet_on = true;
static unsigned char quiet_from = 21;
static unsigned char quiet_until = 7;

static lv_obj_t* box = NULL;
static int sounds_left = 0;
static bool is_alarm = false;
static unsigned long next_sound;
static unsigned long pause_tapped = 0;
static unsigned long stop_tapped = 0;

void alerts_load()
{
    Preferences preferences;

    if (preferences.begin("deck", true))
    {
        enabled = preferences.getBool("alerts", true);
        quiet_on = preferences.getBool("quiet", true);
        quiet_from = preferences.getUChar("quiet_from", 21) % 24;
        quiet_until = preferences.getUChar("quiet_until", 7) % 24;
        preferences.end();
    }
}

static void save()
{
    if (demo_is_on())
    {
        return;
    }

    Preferences preferences;
    preferences.begin("deck", false);
    preferences.putBool("alerts", enabled);
    preferences.putBool("quiet", quiet_on);
    preferences.putUChar("quiet_from", quiet_from);
    preferences.putUChar("quiet_until", quiet_until);
    preferences.end();
}

static bool in_hours(int hour, int from, int until)
{
    return from <= until ? hour >= from && hour < until : hour >= from || hour < until;
}

static bool is_quiet()
{
    struct tm now;
    // Without a clock there are no quiet hours: better a sound too many than a missed print
    return quiet_on && clock_local(&now) && in_hours(now.tm_hour, quiet_from, quiet_until);
}

bool alerts_sound_allowed()
{
    return enabled && !is_quiet();
}

void alerts_note_command(PrinterFeatures feature)
{
    if (feature == PrinterFeaturePause)
    {
        pause_tapped = millis() | 1;
    }
    else if (feature == PrinterFeatureStop || feature == PrinterFeatureEmergencyStop)
    {
        stop_tapped = millis() | 1;
    }
}

static bool just_tapped(unsigned long at)
{
    return at != 0 && millis() - at < OWN_COMMAND_MS;
}

// ---------------------------------------------------------------- message

static void close_box(lv_event_t* e)
{
    sounds_left = 0;

    if (box != NULL)
    {
        lv_obj_del_async(box);
        box = NULL;
    }
}

static lv_obj_t* add_text(lv_obj_t* card, const char* text, const lv_font_t* font, uint32_t color, int y)
{
    lv_obj_t* label = lv_label_create(card);
    lv_label_set_text(label, text);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(label, 420);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, 110, y);
    return label;
}

static void show(const char* title, const char* text, uint32_t color, const lv_img_dsc_t* icon)
{
    if (box != NULL)
    {
        lv_obj_del(box);
    }

    // On the top layer, so that it stays when the page below changes
    box = lv_create_empty_panel(lv_layer_top());
    lv_obj_set_size(box, CYD_SCREEN_WIDTH_PX, CYD_SCREEN_HEIGHT_PX);
    lv_obj_set_style_bg_color(box, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_70, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* card = lv_create_empty_panel(box);
    lv_obj_set_size(card, 560, 270);
    lv_obj_center(card);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1D242B), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_border_side(card, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(card, 6, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(color), 0);

    lv_obj_t* badge = lv_img_create(card);
    lv_img_set_src(badge, icon);
    lv_obj_set_style_img_recolor(badge, lv_color_hex(color), 0);
    lv_obj_set_style_img_recolor_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(badge, 14, 0);
    lv_obj_set_style_radius(badge, 14, 0);
    lv_obj_set_style_bg_color(badge, lv_color_mix(lv_color_hex(color), lv_color_hex(0x1D242B), 48), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_pos(badge, 24, 22);

    add_text(card, title, &deck_font_mid, 0xF1F4F6, 24);
    lv_obj_t* label = add_text(card, text, &deck_font_small, 0xB4BFC8, 64);
    lv_obj_set_height(label, 112);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);

    lv_obj_t* btn = lv_btn_create(card);
    lv_obj_set_size(btn, 200, 60);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_RIGHT, -20, -18);
    lv_obj_set_style_bg_color(btn, lv_color_hex(deck_accent()), 0);
    lv_obj_add_event_cb(btn, close_box, LV_EVENT_CLICKED, NULL);
    label = lv_label_create(btn);
    lv_label_set_text(label, "OK");
    lv_obj_set_style_text_color(label, lv_color_hex(deck_on_accent()), 0);
    lv_obj_center(label);
}

void alerts_show_note(const char* title, const char* text)
{
    sounds_left = 0;
    show(title, text, COLOR_PAUSE, &deck_icon_cool_34);
}

static void raise_alert(AlertKind kind, const char* text)
{
    static const char* const titles[] = {"The print is done", "The print is paused", "The print failed"};
    static const uint32_t colors[] = {COLOR_GOOD, COLOR_PAUSE, COLOR_BAD};
    static const lv_img_dsc_t* const icons[] = {&deck_icon_files_34, &deck_icon_pause_34, &deck_icon_warn_34};

    if (!enabled)
    {
        LOG_F(("Alert %d: alerts are off\n", kind))
        return;
    }

    bool quiet = is_quiet() && kind != AlertFailed;
    LOG_F(("Alert %d%s: %s\n", kind, quiet ? ", quiet" : "", text))
    show(titles[kind], text, colors[kind], icons[kind]);
    is_alarm = kind == AlertFailed;
    sounds_left = quiet ? 0 : kind == AlertFailed ? FAIL_REPEATS : 1;
    next_sound = millis() + 300; // First let the message appear

    if (!quiet)
    {
        screen_timer_wake();
    }
}

// ---------------------------------------------------------------- what happens to the print

// About the print that is running, because the printer can forget it as soon as it ends
static char active_name[84] = "";
static int active_seconds = 0;

static void print_done(const LastPrint* last)
{
    char text[200];
    const char* name = last != NULL ? last->name : active_name;
    int seconds = last != NULL ? last->duration_s : active_seconds;
    snprintf(text, sizeof(text), "%s\nIt took %dh %02dm. The bed may still be hot.", name, seconds / 3600, seconds / 60 % 60);
    raise_alert(AlertDone, text);
}

static void print_failed(const char* reason)
{
    char text[260];
    snprintf(text, sizeof(text), "%.150s\nThe heaters may still be on, so check the printer.", reason != NULL && *reason != '\0' ? reason : "The printer didn't give a reason.");
    raise_alert(AlertFailed, text);
}

static void watch_print()
{
    static BasePrinter* printer = NULL;
    static PrinterState before = PrinterStateOffline;
    static bool ask_history = false;
    static unsigned int history_version;
    static unsigned long asked_at;
    PrinterData* data = get_current_printer_data();
    PrinterState now = data->state;

    if (printer != get_current_printer())
    {
        printer = get_current_printer();
        before = PrinterStateOffline;
        ask_history = false;
    }

    if (ask_history)
    {
        LastPrint last = last_print_get();

        if (last.version != history_version || millis() - asked_at > HISTORY_WAIT_MS)
        {
            ask_history = last.result == PrintResultRunning && millis() - asked_at < HISTORY_WAIT_MS;
            history_version = last.version;

            if (ask_history) last_print_refresh();
            else if (last.result == PrintResultDone) print_done(&last);
            else if (last.result == PrintResultFailed) print_failed(NULL);
        }
    }

    if (now >= PrinterStatePrinting)
    {
        if (data->print_filename != NULL) print_display_name(data->print_filename, active_name, sizeof(active_name));
        active_seconds = (int)data->elapsed_time_s;
    }

    // Without a connection nothing is known. Afterwards this goes on where it was
    if (now == PrinterStateOffline || now == before)
    {
        return;
    }

    bool was_active = before == PrinterStatePrinting || before == PrinterStatePaused;

    if (was_active && now == PrinterStateError)
    {
        if (!just_tapped(stop_tapped)) print_failed(data->state_message);
    }
    else if (was_active && now == PrinterStateIdle)
    {
        last_print_refresh();

        if (data->print_failed) print_failed(data->print_error);
        else if (data->print_done) print_done(NULL);
        else if (!just_tapped(stop_tapped))
        {
            // The printer has already forgotten it. Its history says whether it was done or cancelled
            ask_history = true;
            asked_at = millis();
            history_version = last_print_get().version;
        }
    }
    else if (before == PrinterStatePrinting && now == PrinterStatePaused && !just_tapped(pause_tapped))
    {
        raise_alert(AlertPaused, "Something paused the print, for example the end of the filament. Check the printer, then tap Resume.");
    }
    else if (now >= PrinterStatePrinting && box != NULL && before < PrinterStatePrinting)
    {
        // A new print: the message about the last one is out of date
        close_box(NULL);
    }

    before = now;
}

void alerts_tick()
{
    watch_print();

    if (sounds_left > 0 && (long)(millis() - next_sound) >= 0)
    {
        sounds_left--;
        next_sound = millis() + FAIL_REPEAT_MS;
        is_alarm ? buzzer_alarm() : buzzer_chime();
    }
}

// ---------------------------------------------------------------- settings

static void toggle_alerts(lv_event_t* e)
{
    enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    if (!enabled) sounds_left = 0;
    save();
}

static void toggle_quiet(lv_event_t* e)
{
    quiet_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    save();
}

static void choose_from(lv_event_t* e)
{
    quiet_from = lv_dropdown_get_selected(lv_event_get_target(e));
    save();
}

static void choose_until(lv_event_t* e)
{
    quiet_until = lv_dropdown_get_selected(lv_event_get_target(e));
    save();
}

static void choose_zone(lv_event_t* e)
{
    clock_set_zone(lv_dropdown_get_selected(lv_event_get_target(e)));
}

static void try_alarm(lv_event_t* e)
{
    buzzer_alarm();
}

static void update_time(lv_event_t* e)
{
    char text[20];
    lv_label_set_text(lv_event_get_target(e), clock_text(text, sizeof(text), time(NULL)) ? text : "Not known yet");
}

void alerts_add_settings(lv_obj_t* list)
{
    static const char* hours = "12 AM\n1 AM\n2 AM\n3 AM\n4 AM\n5 AM\n6 AM\n7 AM\n8 AM\n9 AM\n10 AM\n11 AM\n"
        "12 PM\n1 PM\n2 PM\n3 PM\n4 PM\n5 PM\n6 PM\n7 PM\n8 PM\n9 PM\n10 PM\n11 PM";
    lv_obj_t* section = deck_settings_section(list, "Alerts", &deck_icon_info_24, 0xFF8A80);
    deck_settings_switch(deck_settings_row(section, "All alerts", "When a print is done, fails or pauses. Also the preheat chime"), toggle_alerts, enabled);
    deck_settings_switch(deck_settings_row(section, "Quiet hours", "Only a failed print makes a sound then"), toggle_quiet, quiet_on);
    deck_settings_dropdown(deck_settings_row(section, "Quiet from", NULL), choose_from, hours, quiet_from);
    deck_settings_dropdown(deck_settings_row(section, "Quiet until", NULL), choose_until, hours, quiet_until);
    deck_settings_button(deck_settings_row(section, "Failed print sound", "Repeats 3 times, until you tap OK"), "Try it", try_alarm);

    section = deck_settings_section(list, "Clock", &deck_icon_speed_24, 0x58CDB8);
    deck_settings_dropdown(deck_settings_row(section, "Time zone", NULL), choose_zone, clock_zone_names, clock_zone());
    lv_obj_t* row = deck_settings_row(section, "Time", "From the internet, or else from the printer");
    deck_settings_text(row, "");
    lv_obj_t* label = lv_obj_get_child(row, -1);
    lv_obj_add_event_cb(label, update_time, LV_EVENT_MSG_RECEIVED, NULL);
    lv_msg_subscribe_obj(DATA_PRINTER_DATA, label, NULL);
}
#endif
