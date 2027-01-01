#ifdef CYD_DECK_UI
#include "bed_screws.h"
#include "printer_job.h"
#include "moonraker.h"
#include "current_printer.h"
#include "printer_integration.hpp"
#include "../conf/global_config.h"
#include <HTTPClient.h>
#include <atomic>

#define MAX_START_MS (20 * 60 * 1000)
#define MEASURE_TIMEOUT_MS 40000 // One corner takes a few seconds
#define NOT_MEASURED INT32_MIN

static const char* const macros[BED_SCREW_COUNT] = {"SBL", "SBR", "SFL", "SFR"};
static std::atomic<int> heights[BED_SCREW_COUNT] = {{NOT_MEASURED}, {NOT_MEASURED}, {NOT_MEASURED}, {NOT_MEASURED}};
static std::atomic<bool> ready{false};
static std::atomic<int> measuring{-1};
static std::atomic<float> pitch{0};
static std::atomic<unsigned int> version{0};
static int wanted = BED_SCREW_COUNT;
static const void* owner = NULL; // The printer that was measured

bool bed_screws_ready() { return ready; }
int bed_screws_measuring() { return measuring; }
float bed_screws_pitch() { return pitch; }
unsigned int bed_screws_version() { return version; }

bool bed_screws_height(int screw, int* height)
{
    *height = heights[screw];
    return *height != NOT_MEASURED;
}

static void forget()
{
    ready = false;

    for (auto& height : heights)
    {
        height = NOT_MEASURED;
    }

    version++;
}

bool bed_screws_available()
{
    return printer_has_macros({"SCREW_ADJUST_START", "SFL", "SFR", "SBL", "SBR"});
}

// The thread is only in the printer's config if it has [screws_tilt_adjust]
static float find_pitch()
{
    JsonDocument filter;
    filter["result"]["status"]["configfile"]["settings"]["screws_tilt_adjust"]["screw_thread"] = true;
    JsonDocument doc;

    if (moonraker_request("/printer/objects/query?configfile=settings", false, 10000, &doc, &filter) != 200)
    {
        return 0;
    }

    const char* thread = doc["result"]["status"]["configfile"]["settings"]["screws_tilt_adjust"]["screw_thread"] | "";
    const char* size = strstr(thread, "-M");
    return size == NULL ? 0 : size[2] == '3' ? 0.5f : size[2] == '4' ? 0.7f : size[2] == '5' ? 0.8f : size[2] == '6' ? 1.0f : 0;
}

static int run_start()
{
    PrinterStatus status;

    if (!printer_job_check_idle(&status))
    {
        return ScrewsResultFailed;
    }

    pitch = find_pitch();
    double console_time = printer_job_console_time();
    bool was_busy = false;
    // The macro turns the nozzle off at the end
    bool finished = printer_job_run_script("SCREW_ADJUST_START", MAX_START_MS, &was_busy);

    if (finished)
    {
        printer_job_read_error(console_time);

        if (was_busy && printer_job_message()[0] == '\0' && printer_job_get_status(&status) && status.homed)
        {
            ready = true;
            version++;
            return ScrewsResultDone;
        }

        if (printer_job_message()[0] == '\0')
        {
            printer_job_set_message("The printer stopped before it was ready to measure. Look at the console in Fluidd for the reason.");
        }
    }

    // An error skips the end of the macro, and that would leave the nozzle on
    for (int i = 0; i < 5; i++)
    {
        // After an emergency stop, Klipper has already turned it off
        if ((printer_job_get_status(&status) && !status.ready) || printer_job_send("M104 S0"))
        {
            return ScrewsResultFailed;
        }

        delay(2000);
    }

    char text[200];
    snprintf(text, sizeof(text), "%.120s\n\nThe nozzle may still be on, so check it.", printer_job_message());
    printer_job_set_message(text);
    return ScrewsResultFailed;
}

static bool measure(int screw)
{
    heights[screw] = NOT_MEASURED;
    measuring = screw;
    version++;

    double console_time = printer_job_console_time();
    // The answer comes when the macro is done. G90 because the macros expect absolute positions
    int code = moonraker_request(String("/printer/gcode/script?script=G90%0A") + macros[screw], true, MEASURE_TIMEOUT_MS, NULL);

    if (code != 200)
    {
        printer_job_set_message(code < 0 ? "Lost contact with the printer while it was measuring. Check it, then start over." : "The printer couldn't measure this corner.");
        if (code > 0) printer_job_read_error(console_time);
        return false;
    }

    PrinterStatus status;
    unsigned long waiting_since = millis();

    do
    {
        delay(300);

        if (millis() - waiting_since > MEASURE_TIMEOUT_MS)
        {
            printer_job_set_message("The printer takes too long to measure this corner. Check it, then start over.");
            return false;
        }
    }
    while (!printer_job_get_status(&status) || (status.ready && status.busy));

    JsonDocument doc;
    JsonObject beacon;

    if (status.ready && moonraker_request("/printer/objects/query?beacon=last_probe_result,last_z_result", false, 5000, &doc) == 200)
    {
        beacon = doc["result"]["status"]["beacon"];
    }

    // This is the height compared with Z=0, with the distance of the probe already taken off
    if (strcmp(beacon["last_probe_result"] | "", "ok") != 0 || !beacon["last_z_result"].is<float>())
    {
        printer_job_set_message("The printer gave no result for this corner.");
        return false;
    }

    heights[screw] = lroundf(beacon["last_z_result"].as<float>() * 100);
    LOG_F(("Screws: %s is %d\n", macros[screw], heights[screw].load()))
    return true;
}

static int run_measure()
{
    PrinterStatus status;

    if (!printer_job_check_idle(&status))
    {
        return ScrewsResultFailed;
    }

    if (!status.homed)
    {
        forget();
        printer_job_set_message("The motors were turned off, so the printer has to start over.");
        return ScrewsResultFailed;
    }

    bool ok = true;

    for (int i = 0; i < BED_SCREW_COUNT && ok; i++)
    {
        if (wanted == BED_SCREW_COUNT || wanted == i)
        {
            ok = measure(i);
        }
    }

    measuring = -1;
    version++;
    return ok ? ScrewsResultDone : ScrewsResultFailed;
}

bool bed_screws_start()
{
    if (printer_job_is_running())
    {
        return false;
    }

    forget();
    owner = get_current_printer();
    return printer_job_start(PrinterJobScrewsStart, run_start);
}

bool bed_screws_measure(int screw)
{
    if (printer_job_is_running() || !ready)
    {
        return false;
    }

    wanted = screw;
    return printer_job_start(PrinterJobScrewsMeasure, run_measure);
}

void bed_screws_check()
{
    if (!ready)
    {
        return;
    }

    PrinterState state = get_current_printer_data()->state;
    bool other_job = printer_job_is_running() && printer_job_current() != PrinterJobScrewsStart && printer_job_current() != PrinterJobScrewsMeasure;

    if (owner != get_current_printer() || state <= PrinterStateError || state == PrinterStatePrinting || state == PrinterStatePaused || other_job)
    {
        forget();
    }
}
#endif
