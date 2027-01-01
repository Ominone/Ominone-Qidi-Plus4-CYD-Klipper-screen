
#include "data_setup.h"
#include "semaphore.h"
#include <esp_task_wdt.h>
#include <UrlEncode.h>
#include <WiFi.h>
#include <ping/ping_sock.h>
#include "printer_integration.hpp"
#include "klipper/klipper_printer_integration.hpp"
#include "klipper-serial/serial_klipper_printer_integration.hpp"
#include "bambu/bambu_printer_integration.hpp"
#include "octoprint/octoprint_printer_integration.hpp"
#include "last_print.h"

const long data_update_interval = 780;

void fetch_printer_data()
{
    freeze_request_thread();

    if (get_current_printer_data()->state == PrinterStateOffline)
    {
        if (!get_current_printer()->connect())
        {
            LOG_LN("Failed to connect to printer");
            unfreeze_request_thread();
            return;
        }
    }

    bool fetch_result = get_current_printer()->fetch();
    unfreeze_request_thread();

    freeze_render_thread();
    if (!fetch_result)
    {
        LOG_LN("Failed to fetch printer data")
        get_current_printer()->disconnect();
    }

    get_current_printer()->AnnouncePrinterData();
    unfreeze_render_thread();
}

void fetch_printer_data_minimal()
{
    PrinterDataMinimal data[PRINTER_CONFIG_COUNT] = {{}};
    for (int i = 0; i < get_printer_count(); i++)
    {
        freeze_request_thread();
        BasePrinter* printer = get_printer(i);
        unfreeze_request_thread();
        data[i] = printer->fetch_min();
    }
    freeze_render_thread();
    announce_printer_data_minimal(data);
    unfreeze_render_thread();
}

void data_loop()
{
    // Causes other threads that are trying to lock the thread to actually lock it
    unfreeze_render_thread();
    delay(1);
    freeze_render_thread();
}

#define NETWORK_SILENT_MS 10000
#define NETWORK_CHECK_INTERVAL_MS 20000

static void on_ping_end(esp_ping_handle_t ping, void* param)
{
    xTaskNotifyGive((TaskHandle_t)param);
}

// Returns the number of answers to 4 pings, or -1 if it couldn't be tested
static int ping_router()
{
    ip_addr_t address = {};
    IPAddress router = WiFi.gatewayIP();
    IP_ADDR4(&address, router[0], router[1], router[2], router[3]);

    esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
    config.target_addr = address;
    config.count = 4;
    config.interval_ms = 300;
    config.timeout_ms = 700;
    config.task_stack_size = 3072;

    esp_ping_callbacks_t callbacks = {};
    callbacks.on_ping_end = on_ping_end;
    callbacks.cb_args = xTaskGetCurrentTaskHandle();

    esp_ping_handle_t ping = NULL;

    if (esp_ping_new_session(&config, &callbacks, &ping) != ESP_OK)
    {
        return -1;
    }

    ulTaskNotifyTake(pdTRUE, 0);
    uint32_t replies = 0;
    bool done = esp_ping_start(ping) == ESP_OK && ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(8000)) > 0;
    esp_ping_get_profile(ping, ESP_PING_PROF_REPLY, &replies, sizeof(replies));
    esp_ping_stop(ping);
    esp_ping_delete_session(ping);
    return done ? (int)replies : -1;
}

// Sometimes the Wi-Fi says it's connected, with a good signal, but nothing gets through. It never recovers by itself.
// So when the printer is silent and the router is too, disconnect. wifi_ok() then connects again
static void check_network()
{
    static unsigned long last_check = 0;
    unsigned long last_data = get_current_printer()->last_data_ms;

    if (WiFi.status() != WL_CONNECTED
        || millis() - last_data < NETWORK_SILENT_MS
        || millis() - last_check < NETWORK_CHECK_INTERVAL_MS)
    {
        return;
    }

    int replies = ping_router();
    last_check = millis();
    LOG_F(("Network check: printer silent for %lu s, router answered %d of 4 pings\n", (millis() - last_data) / 1000, replies));

    if (replies == 0)
    {
        LOG_LN("Network check: connection is dead, reconnecting");
        WiFi.disconnect();
    }
}

void data_loop_background(void * param){
#if ESP_IDF_VERSION_MAJOR >= 5
    // Arduino core 3.x already started the watchdog, with a shorter timeout
    esp_task_wdt_config_t watchdog = {};
    watchdog.timeout_ms = 10000;
    watchdog.idle_core_mask = 1 << 0;
    watchdog.trigger_panic = true;
    esp_task_wdt_reconfigure(&watchdog);
#else
    esp_task_wdt_init(10, true);
#endif
    int loop_iter = 20;
    while (true){
        delay(data_update_interval);

        static unsigned long last_wifi_log = 0;

        if (millis() - last_wifi_log > 5000)
        {
            last_wifi_log = millis();
            LOG_F(("Wi-Fi: status %d, signal %d dBm, channel %d, router %s, address %s\n", WiFi.status(), WiFi.RSSI(), WiFi.channel(), WiFi.BSSIDstr().c_str(), WiFi.localIP().toString().c_str()));
        }

        fetch_printer_data();
        check_network();
#ifdef CYD_DECK_UI
        last_print_tick();
#endif
        if (global_config.multi_printer_mode) {
            if (loop_iter++ > 20){
                fetch_printer_data_minimal();
                loop_iter = 0;
            }
        }
    }
}

TaskHandle_t background_loop;

void data_setup()
{
    BasePrinter** available_printers = (BasePrinter**)malloc(sizeof(BasePrinter*) * PRINTER_CONFIG_COUNT);
    int count = 0;
    int true_current_printer_index = 0;
    for (int i = 0; i < PRINTER_CONFIG_COUNT; i++)
    {
        if (global_config.printer_config[i].setup_complete)
        {
            if (global_config.printer_index == i)
            {
                true_current_printer_index = count;;
            }

            switch (global_config.printer_config[i].printer_type)
            {
                case PrinterType::PrinterTypeKlipper:
                    available_printers[count++] = new KlipperPrinter(i);
                    break;
                case PrinterType::PrinterTypeBambuLocal:
                    available_printers[count++] = new BambuPrinter(i);
                    break;
                case PrinterType::PrinterTypeKlipperSerial:
                    available_printers[count++] = new SerialKlipperPrinter(i);
                    break;
                case PrinterType::PrinterTypeOctoprint:
                    available_printers[count++] = new OctoPrinter(i);
                    break;
            }
        }
    }
    
    initialize_printers(available_printers, count);
    set_current_printer(true_current_printer_index);
    LOG_F(("Free heap after printer creation: %d bytes\n", esp_get_free_heap_size()));
    semaphore_init();
    fetch_printer_data();
    freeze_render_thread();
    xTaskCreatePinnedToCore(data_loop_background, "data_loop_background", 6144, NULL, 2, &background_loop, 0);
}
