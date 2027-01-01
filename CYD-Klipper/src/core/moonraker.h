#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

// One request to the current printer's Moonraker, for data that isn't fetched all the time. Reads the answer into doc if
// it isn't NULL. Returns the HTTP code, or a negative number if there was no (complete) answer
int moonraker_request(const String& path, bool post, int timeout, JsonDocument* doc, JsonDocument* filter = NULL);
