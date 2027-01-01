#ifdef CYD_SCREEN_CAMERA
#include "shake_test.h"
#include "graph_loader.h"
#include "moonraker.h"
#include "printer_job.h"
#include "../conf/global_config.h"
#include <Arduino.h>
#include <ArduinoJson.h>

#define MAX_DURATION_MS (30 * 60 * 1000)

typedef struct {
    const char* name;
    const char* duration; // Shaking takes 128 seconds per direction, and each graph 1 to 3 minutes
    const char* script;
} TestInfo;

static const TestInfo tests[ShakeTestCount] = {
    {"Belt comparison", "5 to 8 minutes", "COMPARE_BELTS_RESPONSES"},
    {"Input shaper, X axis", "3 to 6 minutes", "AXES_SHAPER_CALIBRATION AXIS=X"},
    {"Input shaper, Y axis", "3 to 6 minutes", "AXES_SHAPER_CALIBRATION AXIS=Y"},
    {"Input shaper, both axes", "6 to 11 minutes", "AXES_SHAPER_CALIBRATION AXIS=ALL"},
};

static ShakeTest current;

// The limit in the printer's config, or 0 if it couldn't be read
static float get_configured_accel_to_decel()
{
    JsonDocument filter;
    filter["result"]["status"]["configfile"]["settings"]["printer"]["max_accel_to_decel"] = true;
    JsonDocument doc;

    if (moonraker_request("/printer/objects/query?configfile=settings", false, 5000, &doc, &filter) != 200)
    {
        return 0;
    }

    return doc["result"]["status"]["configfile"]["settings"]["printer"]["max_accel_to_decel"] | 0.0f;
}

static String accel_to_decel_command(float value)
{
    return "SET_VELOCITY_LIMIT ACCEL_TO_DECEL=" + String(value, 0);
}

static bool newest_graph(char* stamp, size_t size)
{
    GraphFile file;
    int count = graph_list(&file, 1);
    strlcpy(stamp, count > 0 ? file.stamp : "", size);
    return count >= 0;
}

static int run()
{
    char before[16];
    char after[16];
    PrinterStatus status;

    if (!printer_job_check_idle(&status))
    {
        return ShakeResultFailed;
    }

    if (!newest_graph(before, sizeof(before)))
    {
        printer_job_set_message("The printer didn't answer, so nothing was started.");
        return ShakeResultFailed;
    }

    // Prints lower max_accel_to_decel, and it stays low afterwards. Shake&Tune doesn't raise it, which makes the shaking
    // weak and slow: the sweep then ends at half the frequency. So use the configured limit during the test
    float old_limit = status.accel_to_decel;
    float limit = 0;

    if (old_limit > 0)
    {
        limit = get_configured_accel_to_decel();

        if (limit <= 0)
        {
            printer_job_set_message("The printer's limits couldn't be read. The test was not started.");
            return ShakeResultFailed;
        }
    }

    double console_time = printer_job_console_time();
    String script = tests[current].script;

    if (limit > 0)
    {
        script = accel_to_decel_command(limit) + "\n" + script + "\n" + accel_to_decel_command(old_limit);
    }

    if (!status.homed)
    {
        script = "G28\n" + script;
    }

#ifdef TEST_SHAKE_SCRIPT
    // For trying this without moving the printer: only waits, and then an older graph counts as new
    LOG_F(("Shake&Tune: would send %s\n", script.c_str()))
    script.replace(tests[current].script, "G4 P25000");
    if (current != ShakeTestBelts) strcpy(before, "20261220_194000");
#endif

    if (!printer_job_run_script(script, MAX_DURATION_MS))
    {
        return ShakeResultFailed;
    }

    // An error skips the rest of the script, so make sure that the old limit is back
    if (limit > 0 && printer_job_get_status(&status) && status.accel_to_decel != old_limit)
    {
        printer_job_send(accel_to_decel_command(old_limit));
    }

    for (int i = 0; i < 5; i++)
    {
        if (newest_graph(after, sizeof(after)) && strcmp(after, before) > 0)
        {
            return ShakeResultGraph;
        }

        delay(1000);
    }

    printer_job_set_message("The test ended without a new graph. Look at the console in Fluidd for the reason.");
    printer_job_read_error(console_time);
    return ShakeResultFailed;
}

bool shake_test_start(ShakeTest test)
{
    if (printer_job_is_running())
    {
        return false;
    }

    current = test;
    return printer_job_start(PrinterJobShake, run);
}

bool shake_test_available()
{
    return printer_has_macros({"COMPARE_BELTS_RESPONSES"});
}

const char* shake_test_name(ShakeTest test) { return tests[test].name; }
const char* shake_test_duration(ShakeTest test) { return tests[test].duration; }
ShakeTest shake_test_current() { return current; }
ShakeResult shake_test_take_result() { return (ShakeResult)printer_job_take_result(PrinterJobShake); }
#endif
