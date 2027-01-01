#pragma once
#ifdef CYD_DECK_UI
#include "lvgl.h"
#include "../core/printer_integration.hpp"

// Tells when a print is done, fails or pauses: with a message on top of every page and a sound. During quiet hours only a
// failed print makes a sound and turns the screen on. The switch in the settings turns off all of it, also the preheat chime
void alerts_load();
void alerts_tick();
// A pause or stop that was tapped on this screen isn't news
void alerts_note_command(PrinterFeatures feature);
bool alerts_sound_allowed(); // For sounds that aren't urgent
// A message that stays until it is tapped. Never makes a sound
void alerts_show_note(const char* title, const char* text);
void alerts_add_settings(lv_obj_t* list);
#endif
