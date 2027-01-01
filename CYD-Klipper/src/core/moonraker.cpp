#include "moonraker.h"
#include "current_printer.h"
#include "printer_integration.hpp"
#include "../conf/global_config.h"
#include <HTTPClient.h>

int moonraker_request(const String& path, bool post, int timeout, JsonDocument* doc, JsonDocument* filter)
{
    PrinterConfiguration* config = get_current_printer()->printer_config;
    HTTPClient client;
    client.useHTTP10(true);
    client.setReuse(false);
    client.setConnectTimeout(3000);
    client.setTimeout(timeout);
    client.begin("http://" + String(config->printer_host) + ":" + String(config->klipper_port) + path);

    if (config->auth_configured)
    {
        client.addHeader("X-Api-Key", config->printer_auth);
    }

    int code = post ? client.POST("") : client.GET();

    if (code == 200 && doc != NULL)
    {
        DeserializationError error = filter != NULL
            ? deserializeJson(*doc, client.getStream(), DeserializationOption::Filter(*filter))
            : deserializeJson(*doc, client.getStream());

        if (error)
        {
            code = HTTPC_ERROR_READ_TIMEOUT;
        }
    }

    client.end();
    return code;
}
