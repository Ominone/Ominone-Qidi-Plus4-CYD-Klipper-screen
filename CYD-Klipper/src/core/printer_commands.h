#pragma once
#ifdef CYD_DECK_UI
#include <Arduino.h>
#include "../conf/global_config.h"

// Commands to Klipper over Wi-Fi. They are sent from a task of their own, because the printer only answers when a command
// is done, and the screen has to react to touches meanwhile. They are sent in order, and never again after a failure

// For commands that restart Klipper, which always ends in a broken connection: quiet hides that
bool printer_command_send(PrinterConfiguration* config, const char* gcode, bool quiet = false);
bool printer_command_start_file(PrinterConfiguration* config, const char* filename);
// Overtakes all other commands, and tries again if it fails
void printer_command_emergency_stop(PrinterConfiguration* config);
// The newest reason why a command failed. Returns true once per failure. start_failed: it was the start of a print
bool printer_command_take_error(char* text, size_t size, bool* start_failed);
#endif
