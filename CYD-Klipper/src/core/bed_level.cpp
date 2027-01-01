#ifdef CYD_DECK_UI
#include "bed_level.h"
#include "printer_job.h"
#include "moonraker.h"
#include "../conf/global_config.h"

#define MAX_DURATION_MS (60 * 60 * 1000)
#define MAX_SAVE_MS (90 * 1000)

static int temperature;
static BedLevelKind kind = BedLevelNone;

// Both have macros called G29, G31 and G32, and both have M4029, but they do different things. So look for the ones that
// only one of them has
static BedLevelKind find_kind()
{
    if (printer_has_macros({"G29", "G31", "G32", "_FIND_Z_EQUALS_ZERO"}))
    {
        return BedLevelBeacon;
    }

    return printer_has_macros({"_km_globals", "M4029", "M1004"}) ? BedLevelMax4 : BedLevelNone;
}

// The mesh that is in use now
static bool get_profile(char* name, size_t size)
{
    JsonDocument doc;

    if (moonraker_request("/printer/objects/query?bed_mesh=profile_name", false, 5000, &doc) != 200)
    {
        return false;
    }

    strlcpy(name, doc["result"]["status"]["bed_mesh"]["profile_name"] | "", size);
    return true;
}

// An error skips the rest of the script, and that would leave the heaters on
static bool clean_up()
{
    String script = kind == BedLevelMax4 ? "M104 S0\nSET_PRINT_SUB_STATUS SUB_STATUS=\"\"" : "M104 S0\nG31";

    if (temperature > 0)
    {
        script = "M140 S0\n" + script;
    }

    PrinterStatus status;

    for (int i = 0; i < 5; i++)
    {
        // After an emergency stop, Klipper has already turned them off
        if (printer_job_get_status(&status) && !status.ready)
        {
            return true;
        }

        if (printer_job_send(script))
        {
            return true;
        }

        delay(2000);
    }

    return false;
}

static int run_level()
{
    PrinterStatus status;

    if (!printer_job_check_idle(&status))
    {
        return BedResultFailed;
    }

    // The page may have been opened for another printer
    kind = find_kind();

    if (kind == BedLevelNone)
    {
        printer_job_set_message("This printer doesn't have the commands for this, so nothing was started.");
        return BedResultFailed;
    }

    double console_time = printer_job_console_time();
    // Without the first line, only the area of the last print might be measured. Without the second, an old mesh could
    // look like a new one after an error
    String script = "EXCLUDE_OBJECT_DEFINE RESET=1\nBED_MESH_CLEAR\n";

    if (temperature > 0)
    {
        // The same as at the start of a print: heat, then let it settle for a minute
        script += "M140 S" + String(temperature) + "\nM190 S" + String(temperature) + "\nG4 P60000\n";
    }

    if (kind == BedLevelMax4)
    {
        // The steps of QIDI's own calibration (M4029), without cleaning the nozzle, cutting the filament, clearing the Z
        // offset and saving. Its G29 can't be used: that only loads the old mesh if there is one, and saves by itself.
        // 140 degrees is QIDI's temperature for probing
        script += "M104 S140\nG28\nM109 R140\nZ_TILT_ADJUST\nG28\nG1 Z10 F480\nBED_MESH_CALIBRATE PROFILE=default\n"
            "G1 Z50 F480\nSET_PRINT_SUB_STATUS SUB_STATUS=\"\"\nM104 S0";
    }
    else
    {
        // G32 chooses the whole bed, G31 goes back to the area of the print for the next print. G29 leaves the nozzle hot
        script += "G32\nG29\nG31\nM104 S0";
    }

    if (temperature > 0)
    {
        script += "\nM140 S0";
    }

#ifdef TEST_LEVEL_SCRIPT
    // For trying this without moving or heating the printer
    LOG_F(("Bed: would send %s\n", script.c_str()))
    script = "G4 P20000";
#endif

    bool was_busy = false;
    bool finished = printer_job_run_script(script, MAX_DURATION_MS, &was_busy);
    char profile[24] = "";
    bool measured = finished && was_busy && get_profile(profile, sizeof(profile)) && strcmp(profile, "default") == 0;

#ifdef TEST_LEVEL_SCRIPT
    measured = finished && TEST_LEVEL_SCRIPT == 1;
#endif

    if (measured)
    {
        return BedResultDone;
    }

    if (finished)
    {
        printer_job_set_message("Leveling ended without a new mesh. Look at the console in Fluidd for the reason.");
        printer_job_read_error(console_time);
    }

    if (!clean_up())
    {
        char text[200];
        snprintf(text, sizeof(text), "%.120s\n\nThe heaters may still be on, so check them.", printer_job_message());
        printer_job_set_message(text);
    }

    return BedResultFailed;
}

// Returns -1 if the printer didn't answer
static int is_unsaved()
{
    JsonDocument filter;
    filter["result"]["status"]["configfile"]["save_config_pending_items"]["bed_mesh default"]["version"] = true;
    JsonDocument doc;

    if (moonraker_request("/printer/objects/query?configfile=save_config_pending_items", false, 5000, &doc, &filter) != 200)
    {
        return -1;
    }

    return doc["result"]["status"]["configfile"]["save_config_pending_items"]["bed_mesh default"].is<JsonObject>();
}

static int run_save()
{
    PrinterStatus status;

    if (!printer_job_check_idle(&status))
    {
        return BedResultFailed;
    }

    double console_time = printer_job_console_time();
    unsigned long sent_at = millis();
    // The connection usually breaks here, because Klipper restarts. So look at what happened instead of the answer
    printer_job_send("SAVE_CONFIG");

    while (millis() - sent_at < MAX_SAVE_MS)
    {
        delay(2000);

        if (!printer_job_get_status(&status) || !status.ready)
        {
            continue;
        }

        int unsaved = is_unsaved();

        if (unsaved == 0)
        {
            return BedResultDone;
        }

        if (unsaved == 1 && millis() - sent_at > 15000)
        {
            break;
        }
    }

    printer_job_set_message("Couldn't confirm that the mesh was saved. Check the printer.");
    printer_job_read_error(console_time);
    return BedResultFailed;
}

BedLevelKind bed_level_find_kind()
{
    // A running job uses it
    return printer_job_is_running() ? kind : kind = find_kind();
}

BedLevelKind bed_level_kind() { return kind; }

bool bed_level_start(int bed_temperature)
{
    if (printer_job_is_running())
    {
        return false;
    }

    temperature = bed_temperature;
    return printer_job_start(PrinterJobLevel, run_level);
}

int bed_level_temperature() { return temperature; }
bool bed_level_save() { return printer_job_start(PrinterJobSaveMesh, run_save); }
#endif
