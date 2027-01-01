#pragma once
#ifdef CYD_DECK_UI
#include <Arduino.h>
#include <initializer_list>

// Long jobs on the printer that aren't prints. The printer reports "standby" meanwhile, so the interface has to use
// printer_job_is_running() to block everything that shouldn't happen. Only one job runs at a time
enum PrinterJob {
    PrinterJobNone,
    PrinterJobShake,
    PrinterJobLevel,
    PrinterJobSaveMesh,
    PrinterJobScrewsStart,
    PrinterJobScrewsMeasure,
};

typedef struct {
    bool ready;    // Klipper is running
    bool busy;     // Moving, or running a command. Stays on during a whole script
    bool printing; // Also when paused
    bool homed;
    float accel_to_decel; // Current limit, 0 if this Klipper doesn't have it
} PrinterStatus;

// Runs the function on a task of its own. Its return value is the result, which can't be 0
bool printer_job_start(PrinterJob job, int (*run)());
bool printer_job_is_running();
PrinterJob printer_job_current();
unsigned long printer_job_elapsed_ms();
// Returns the result once, and 0 when there is none for this job
int printer_job_take_result(PrinterJob job);
const char* printer_job_message();

// For the jobs themselves. Those that can fail put the reason in the message
void printer_job_set_message(const char* text);
bool printer_job_get_status(PrinterStatus* status);
// Whether the printer can start something now
bool printer_job_check_idle(PrinterStatus* status);
// Sends a script and waits until the printer is done with it. That says nothing about errors in the script
bool printer_job_run_script(const String& script, unsigned long max_duration_ms, bool* was_busy = NULL);
// Sends a script that is done right away
bool printer_job_send(const String& script);
// Time of the newest line in the printer's console
double printer_job_console_time();
// Replaces the message by the last error in the console after that time, if there is one
void printer_job_read_error(double since);
// Whether the printer has all of these macros. Not only for jobs
bool printer_has_macros(std::initializer_list<const char*> names);
#endif
