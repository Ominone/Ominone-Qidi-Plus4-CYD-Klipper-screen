#ifdef CYD_DECK_UI
#include "printer_commands.h"
#include <UrlEncode.h>
#include <WiFi.h>
#include <atomic>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#define QUEUE_LENGTH 12
#define MAX_WAITING 5            // Commands that the printer is still busy with
#define MAX_QUEUE_AGE_MS 5000    // Nobody expects a command that is sent much later than the tap
#define MAX_WAIT_MS (15 * 60 * 1000UL)
#define CONNECT_TIMEOUT_MS 2500

struct Command {
    String host;
    int port;
    String key;
    String path;
    bool post;
    bool quiet;
    bool is_start;
    unsigned long created_at;
};

struct Waiting {
    WiFiClient client;
    bool active = false;
    bool quiet;
    bool is_start;
    unsigned long sent_at;
};

static QueueHandle_t queue = NULL;
static SemaphoreHandle_t error_lock = NULL;
static char error_text[200];
static bool error_is_start;
static std::atomic<bool> has_error{false};
static std::atomic<bool> stopping{false};
static std::atomic<unsigned long> stopped_at{0};

static void report(const char* text, bool is_start)
{
    LOG_F(("Command failed: %s\n", text))
    xSemaphoreTake(error_lock, portMAX_DELAY);
    strlcpy(error_text, text, sizeof(error_text));
    error_is_start = is_start;
    has_error = true;
    xSemaphoreGive(error_lock);
}

bool printer_command_take_error(char* text, size_t size, bool* start_failed)
{
    if (!has_error)
    {
        return false;
    }

    xSemaphoreTake(error_lock, portMAX_DELAY);
    strlcpy(text, error_text, size);
    *start_failed = error_is_start;
    has_error = false;
    xSemaphoreGive(error_lock);
    return true;
}

static bool send_request(WiFiClient& client, const Command* command)
{
    if (!client.connect(command->host.c_str(), command->port, CONNECT_TIMEOUT_MS))
    {
        return false;
    }

    client.setNoDelay(true);
    String request = (command->post ? "POST " : "GET ") + command->path + " HTTP/1.1\r\nHost: " + command->host + "\r\nConnection: close\r\n";

    if (!command->key.isEmpty())
    {
        request += "X-Api-Key: " + command->key + "\r\n";
    }

    if (command->post)
    {
        request += "Content-Length: 0\r\n";
    }

    request += "\r\n";
    return client.print(request) == request.length();
}

// The first line of the answer has the result, and what Klipper says about it: "HTTP/1.1 400 Error on 'M140 S999': ..."
static void read_answer(Waiting* waiting)
{
    waiting->client.setTimeout(300);
    String line = waiting->client.readStringUntil('\n');
    line.trim();
    int space = line.indexOf(' ');
    int code = space > 0 ? line.substring(space + 1).toInt() : 0;
    LOG_F(("Command answered: HTTP %d after %lu ms\n", code, millis() - waiting->sent_at))

    // An emergency stop ends everything that was running, which isn't worth a message
    if (code == 200 || code == 0 || waiting->quiet || (stopped_at != 0 && millis() - stopped_at < 30000))
    {
        return;
    }

    if (code == 401 || code == 403)
    {
        report("The printer doesn't accept the key. Set it again in Settings, Printer address.", waiting->is_start);
        return;
    }

    String reason = line.substring(space + 5);
    String text = waiting->is_start ? "The print didn't start" : "The printer refused this";
    report((reason.isEmpty() ? text + "." : text + ":\n" + reason).c_str(), waiting->is_start);
}

static void command_task(void* param)
{
    static Waiting waiting[MAX_WAITING];

    while (true)
    {
        Command* command = NULL;
        bool any = false;

        for (Waiting& entry : waiting)
        {
            if (!entry.active)
            {
                continue;
            }

            if (entry.client.available() > 0)
            {
                read_answer(&entry);
            }
            else if (entry.client.connected() && millis() - entry.sent_at < MAX_WAIT_MS)
            {
                any = true;
                continue;
            }

            entry.client.stop();
            entry.active = false;
        }

        if (xQueueReceive(queue, &command, any ? pdMS_TO_TICKS(50) : portMAX_DELAY) != pdTRUE)
        {
            continue;
        }

        if (stopping || millis() - command->created_at > MAX_QUEUE_AGE_MS)
        {
            if (!stopping) report("No connection, so this wasn't sent to the printer.", command->is_start);
            delete command;
            continue;
        }

        // If all places are taken, stop listening to the oldest one. The printer finishes that command anyway
        Waiting* place = &waiting[0];

        for (Waiting& entry : waiting)
        {
            if (!entry.active)
            {
                place = &entry;
                break;
            }

            if (entry.sent_at < place->sent_at)
            {
                place = &entry;
            }
        }

        place->client.stop();
        place->client = WiFiClient();
        place->active = send_request(place->client, command);
        place->quiet = command->quiet;
        place->is_start = command->is_start;
        place->sent_at = millis();

        if (!place->active)
        {
            place->client.stop();
            report("No connection, so this wasn't sent to the printer.", command->is_start);
        }

        delete command;
        delay(30); // So that the printer gets them in this order
    }
}

static bool prepare()
{
    static bool ready = false;

    if (!ready)
    {
        if (queue == NULL) queue = xQueueCreate(QUEUE_LENGTH, sizeof(Command*));
        if (error_lock == NULL) error_lock = xSemaphoreCreateMutex();
        ready = queue != NULL && error_lock != NULL && xTaskCreatePinnedToCore(command_task, "commands", 5120, NULL, 2, NULL, 0) == pdPASS;
    }

    return ready;
}

static bool add(PrinterConfiguration* config, const String& path, bool post, bool quiet, bool is_start)
{
    if (!prepare())
    {
        return false;
    }

    Command* command = new Command{config->printer_host, (int)config->klipper_port, config->auth_configured ? config->printer_auth : "", path, post, quiet, is_start, millis()};

    if (xQueueSend(queue, &command, 0) != pdTRUE)
    {
        delete command;
        report("Too many commands at once. Wait a moment.", is_start);
        return false;
    }

    return true;
}

bool printer_command_send(PrinterConfiguration* config, const char* gcode, bool quiet)
{
    LOG_F(("Sending gcode: %s\n", gcode))
    return add(config, "/printer/gcode/script?script=" + urlEncode(gcode), false, quiet, false);
}

bool printer_command_start_file(PrinterConfiguration* config, const char* filename)
{
    return add(config, "/printer/print/start?filename=" + urlEncode(filename), true, false, true);
}

static bool stop_request(const Command* command)
{
    WiFiClient client;

    if (!send_request(client, command))
    {
        return false;
    }

    // Reading right away would keep this core busy until the answer comes, and that restarts the screen after 5 seconds
    unsigned long start = millis();

    while (client.available() <= 0 && client.connected() && millis() - start < 3000)
    {
        delay(5);
    }

    client.setTimeout(300);
    String line = client.available() > 0 ? client.readStringUntil('\n') : "";
    client.stop();
    return line.indexOf(" 200") > 0;
}

static void stop_task(void* param)
{
    Command* command = (Command*)param;
    bool done = false;

    for (int i = 0; i < 4 && !done; i++)
    {
        // Which of the two works depends on the version of Moonraker
        command->path = "/printer/emergency_stop";
        command->post = true;
        done = stop_request(command);

        if (!done)
        {
            command->post = false;
            done = stop_request(command);
        }

        // This waits until the running command is done, so it is only the second choice
        if (!done)
        {
            command->path = "/printer/gcode/script?script=M112";
            command->post = false;
            done = stop_request(command);
        }
    }

    Serial.println(done ? "Emergency stop: confirmed by the printer" : "Emergency stop: NOT confirmed");
    stopping = false;

    if (!done)
    {
        report("The printer didn't confirm the emergency stop! Use the switch on the printer.", false);
    }

    delete command;
    vTaskDelete(NULL);
}

void printer_command_emergency_stop(PrinterConfiguration* config)
{
    if (!prepare() || stopping.exchange(true))
    {
        return;
    }

    stopped_at = millis() | 1;
    Command* command = new Command{config->printer_host, (int)config->klipper_port, config->auth_configured ? config->printer_auth : "", "", false, true, false, millis()};

    if (xTaskCreatePinnedToCore(stop_task, "stop", 5120, command, 4, NULL, 0) != pdPASS)
    {
        // Out of memory. Better slow than not at all
        command->path = "/printer/emergency_stop";
        command->post = true;
        bool done = stop_request(command);
        stopping = false;
        delete command;
        if (!done) report("The printer didn't confirm the emergency stop! Use the switch on the printer.", false);
    }
}
#endif
