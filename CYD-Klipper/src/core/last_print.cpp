#ifdef CYD_DECK_UI
#include "last_print.h"
#include "moonraker.h"
#include "current_printer.h"
#include "printer_integration.hpp"
#include <atomic>
#include <freertos/semphr.h>

#define RETRY_MS 5000

static std::atomic<bool> wanted{true};
static std::atomic<unsigned long> next_at{0};
static LastPrint last = {};
static SemaphoreHandle_t lock = xSemaphoreCreateMutex();

void print_display_name(const char* path, char* name, size_t size)
{
    const char* start = strncmp(path, ".cache/", 7) == 0 ? path + 7 : path;
    strlcpy(name, start, size);
    size_t length = strlen(name);

    if (length > 6 && strcasecmp(name + length - 6, ".gcode") == 0)
    {
        name[length - 6] = '\0';
    }
}

void last_print_refresh()
{
    next_at = millis() + 1500; // Moonraker needs a moment to write it down
    wanted = true;
}

LastPrint last_print_get()
{
    xSemaphoreTake(lock, portMAX_DELAY);
    LastPrint copy = last;
    xSemaphoreGive(lock);
    return copy;
}

void last_print_tick()
{
    BasePrinter* printer = get_current_printer();
    static BasePrinter* asked = NULL;

    if (asked != printer)
    {
        asked = printer;
        wanted = true;
        xSemaphoreTake(lock, portMAX_DELAY);
        last.result = PrintResultUnknown;
        last.version++;
        xSemaphoreGive(lock);
    }

    if (!wanted || (long)(millis() - next_at) < 0 || printer->printer_config->printer_type != PrinterTypeKlipper || get_current_printer_data()->state == PrinterStateOffline)
    {
        return;
    }

    JsonDocument filter;
    JsonObject wanted_job = filter["result"]["jobs"].add<JsonObject>();
    for (const char* name : {"filename", "status", "total_duration", "filament_used", "end_time"}) wanted_job[name] = true;
    JsonDocument doc;
    next_at = millis() + RETRY_MS;

    if (moonraker_request("/server/history/list?limit=1&order=desc", false, 3000, &doc, &filter) != 200)
    {
        return;
    }

    wanted = false;
    JsonObject job = doc["result"]["jobs"][0];
    const char* status = job["status"] | "";
    xSemaphoreTake(lock, portMAX_DELAY);
    last.result = *status == '\0' ? PrintResultUnknown : strcmp(status, "completed") == 0 ? PrintResultDone
        : strcmp(status, "cancelled") == 0 ? PrintResultCancelled : strcmp(status, "in_progress") == 0 ? PrintResultRunning : PrintResultFailed;
    print_display_name(job["filename"] | "", last.name, sizeof(last.name));
    last.duration_s = job["total_duration"] | 0.0f;
    last.filament_m = (job["filament_used"] | 0.0f) / 1000;
    last.ended_at = (time_t)(job["end_time"] | 0.0);
    last.version++;
    xSemaphoreGive(lock);
}
#endif
