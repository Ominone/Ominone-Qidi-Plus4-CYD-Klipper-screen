#ifdef CYD_DECK_UI
#include "printer_job.h"
#include "moonraker.h"
#include "current_printer.h"
#include "printer_integration.hpp"
#include "../conf/global_config.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <UrlEncode.h>
#include <atomic>

#define SEND_TIMEOUT_MS 10000
#define POLL_INTERVAL_MS 3000
#define MAX_SILENCE_MS (3 * 60 * 1000)

static std::atomic<bool> running{false};
static std::atomic<int> result{0};
static PrinterJob current = PrinterJobNone;
static int (*current_run)();
static unsigned long started_at;
static char message[200];

void printer_job_set_message(const char* text) { strlcpy(message, text, sizeof(message)); }
const char* printer_job_message() { return message; }
bool printer_job_is_running() { return running; }
PrinterJob printer_job_current() { return current; }
unsigned long printer_job_elapsed_ms() { return millis() - started_at; }
int printer_job_take_result(PrinterJob job) { return !running && current == job ? result.exchange(0) : 0; }

bool printer_job_get_status(PrinterStatus* status)
{
    JsonDocument doc;

    if (moonraker_request("/printer/objects/query?webhooks=state&idle_timeout=state&print_stats=state&toolhead=homed_axes,max_accel_to_decel", false, 5000, &doc) != 200)
    {
        return false;
    }

    JsonObject objects = doc["result"]["status"];
    const char* print_state = objects["print_stats"]["state"] | "";
    status->ready = strcmp(objects["webhooks"]["state"] | "", "ready") == 0;
    status->busy = strcmp(objects["idle_timeout"]["state"] | "", "Printing") == 0;
    status->printing = strcmp(print_state, "printing") == 0 || strcmp(print_state, "paused") == 0;
    status->homed = strcmp(objects["toolhead"]["homed_axes"] | "", "xyz") == 0;
    status->accel_to_decel = objects["toolhead"]["max_accel_to_decel"] | 0.0f;
    return true;
}

bool printer_job_check_idle(PrinterStatus* status)
{
    if (!printer_job_get_status(status))
    {
        printer_job_set_message("The printer didn't answer, so nothing was started.");
        return false;
    }

    if (!status->ready || status->busy || status->printing)
    {
        printer_job_set_message("The printer is busy or not ready, so nothing was started.");
        return false;
    }

    return true;
}

static int send(const String& script, int timeout)
{
    return moonraker_request("/printer/gcode/script?script=" + urlEncode(script), true, timeout, NULL);
}

bool printer_job_send(const String& script)
{
    return send(script, 5000) == 200;
}

bool printer_job_run_script(const String& script, unsigned long max_duration_ms, bool* was_busy)
{
    unsigned long sent_at = millis();
    // The answer only comes when the script is done, so running into the timeout is normal
    int code = send(script, SEND_TIMEOUT_MS);
    LOG_F(("Printer job: sent, HTTP %d\n", code))

    if (code == HTTPC_ERROR_CONNECTION_REFUSED)
    {
        printer_job_set_message("The printer didn't answer, so nothing was started.");
        return false;
    }

    PrinterStatus status;
    unsigned long last_answer = millis();
    int not_busy = 0;

    while (not_busy < 2)
    {
        delay(POLL_INTERVAL_MS);

        // The printer's computer can be too busy to answer, for example while it calculates a graph
        if (printer_job_get_status(&status))
        {
            last_answer = millis();
            not_busy = status.busy ? 0 : not_busy + 1;

            if (status.busy && was_busy != NULL)
            {
                *was_busy = true;
            }

            if (!status.ready)
            {
                printer_job_set_message("The printer stopped before it was done.");
                return false;
            }
        }
        else if (millis() - last_answer > MAX_SILENCE_MS)
        {
            printer_job_set_message("Lost contact with the printer. It may still be busy with this, so check it.");
            return false;
        }

        if (millis() - sent_at > max_duration_ms)
        {
            printer_job_set_message("This takes too long. The printer may still be busy with it, so check it.");
            return false;
        }
    }

    return true;
}

// With since, looks for the last error after that time
static double read_console(double since, bool find_error)
{
    JsonDocument doc;
    double newest = 0;

    if (moonraker_request("/server/gcode_store?count=20", false, 5000, &doc) != 200)
    {
        return 0;
    }

    for (JsonObject line : doc["result"]["gcode_store"].as<JsonArray>())
    {
        const char* text = line["message"] | "";
        newest = line["time"] | 0.0;

        if (find_error && newest > since && strncmp(text, "!!", 2) == 0)
        {
            snprintf(message, sizeof(message), "The printer says: %s", text + 2 + (text[2] == ' '));
        }
    }

    return newest;
}

double printer_job_console_time() { return read_console(0, false); }
void printer_job_read_error(double since) { read_console(since, true); }

bool printer_has_macros(std::initializer_list<const char*> names)
{
    if (get_current_printer()->printer_config->printer_type != PrinterTypeKlipper)
    {
        return false;
    }

    JsonDocument doc;

    if (moonraker_request("/printer/objects/list", false, 3000, &doc) != 200)
    {
        return false;
    }

    size_t found = 0;

    for (JsonVariant object : doc["result"]["objects"].as<JsonArray>())
    {
        const char* text = object | "";

        if (strncmp(text, "gcode_macro ", 12) != 0)
        {
            continue;
        }

        for (const char* name : names)
        {
            found += strcasecmp(text + 12, name) == 0;
        }
    }

    return found == names.size();
}

static void job_task(void* param)
{
    int outcome = current_run();
    LOG_F(("Printer job %d: result %d after %lu s. %s\n", current, outcome, printer_job_elapsed_ms() / 1000, message))
    result = outcome;
    running = false;
    vTaskDelete(NULL);
}

bool printer_job_start(PrinterJob job, int (*run)())
{
    if (running)
    {
        return false;
    }

    current = job;
    current_run = run;
    started_at = millis();
    message[0] = '\0';
    result = 0;
    running = true;

    if (xTaskCreatePinnedToCore(job_task, "printer_job", 8192, NULL, 1, NULL, 0) != pdPASS)
    {
        running = false;
        return false;
    }

    return true;
}
#endif
