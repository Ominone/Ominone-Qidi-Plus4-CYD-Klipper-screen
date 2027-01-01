#pragma once
#include <Arduino.h>
#include <time.h>

// The local time, for quiet hours and the time a print is done. Comes from the internet, or else from the printer
#define CLOCK_ZONE_COUNT 10
extern const char* const clock_zone_names; // For a dropdown

void clock_load();
void clock_start(); // When there is a connection
int clock_zone();
void clock_set_zone(int zone);
// Date header of an answer of the printer: "Fri, 01 Jan 2027 21:33:09 GMT"
void clock_from_header(const String& date);
bool clock_is_known();
// Returns false if the time isn't known. after_s: that many seconds from now
bool clock_local(struct tm* time, long after_s = 0);
// "3:40 PM", with the day in front if it isn't today
bool clock_text(char* text, size_t size, time_t when);
