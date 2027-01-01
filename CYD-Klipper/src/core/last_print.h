#pragma once
#ifdef CYD_DECK_UI
#include <Arduino.h>

// How the last print ended, from Moonraker's history. Klipper itself forgets it after a restart
enum PrintResult { PrintResultUnknown, PrintResultDone, PrintResultCancelled, PrintResultFailed, PrintResultRunning };

typedef struct {
    PrintResult result;
    char name[84]; // Without folder and extension
    int duration_s;
    float filament_m;
    time_t ended_at; // 0 if unknown
    unsigned int version; // Changes with every answer
} LastPrint;

void last_print_refresh(); // Asks again soon
void last_print_tick();    // In the background
LastPrint last_print_get();
// "folder/some print.gcode" becomes "folder/some print". Hides the slicer's own folder
void print_display_name(const char* path, char* name, size_t size);
#endif
