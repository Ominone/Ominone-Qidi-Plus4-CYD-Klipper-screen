#include "clock.h"
#include "../demo/demo.h"
#include <Preferences.h>
#include <esp_sntp.h>
#include <sys/time.h>

#define OLDEST_VALID 1767225600 // 2026

const char* const clock_zone_names = "US Eastern\nUS Central\nUS Mountain\nUS Arizona\nUS Pacific\nUS Alaska\nUS Hawaii\nUK\nCentral Europe\nUTC";
static const char* const rules[CLOCK_ZONE_COUNT] = {
    "EST5EDT,M3.2.0,M11.1.0", "CST6CDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "MST7", "PST8PDT,M3.2.0,M11.1.0",
    "AKST9AKDT,M3.2.0,M11.1.0", "HST10", "GMT0BST,M3.5.0/1,M10.5.0", "CET-1CEST,M3.5.0,M10.5.0/3", "UTC0",
};

static int zone = 0;
static volatile bool from_internet = false;

static void apply_zone()
{
    setenv("TZ", rules[zone], 1);
    tzset();
}

void clock_load()
{
    Preferences preferences;

    if (preferences.begin("deck", true))
    {
        zone = preferences.getUChar("zone", 0);
        preferences.end();
    }

    zone = zone < CLOCK_ZONE_COUNT ? zone : 0;
    apply_zone();
}

static void on_sync(struct timeval* time) { from_internet = true; }

void clock_start()
{
    sntp_set_time_sync_notification_cb(on_sync);
    configTzTime(rules[zone], "pool.ntp.org");
}

int clock_zone() { return zone; }

void clock_set_zone(int new_zone)
{
    zone = constrain(new_zone, 0, CLOCK_ZONE_COUNT - 1);
    apply_zone();

    if (!demo_is_on())
    {
        Preferences preferences;
        preferences.begin("deck", false);
        preferences.putUChar("zone", zone);
        preferences.end();
    }
}

// Days since 1970
static long days_of(int year, int month, int day)
{
    year -= month <= 2;
    long era = year / 400;
    long of_era = year - era * 400;
    long of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}

void clock_from_header(const String& date)
{
    static const char* const months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int day, year, hour, minute, second;
    char month[4] = "";

    if (from_internet || sscanf(date.c_str(), "%*3s, %d %3s %d %d:%d:%d", &day, month, &year, &hour, &minute, &second) != 6)
    {
        return;
    }

    const char* found = strstr(months, month);

    if (found == NULL)
    {
        return;
    }

    time_t now = days_of(year, (found - months) / 3 + 1, day) * 86400L + hour * 3600 + minute * 60 + second;

    if (now > OLDEST_VALID && labs((long)(time(NULL) - now)) > 3)
    {
        struct timeval value = {now, 0};
        settimeofday(&value, NULL);
    }
}

bool clock_is_known() { return time(NULL) > OLDEST_VALID; }

bool clock_local(struct tm* result, long after_s)
{
    time_t when = time(NULL) + after_s;
    localtime_r(&when, result);
    return clock_is_known();
}

bool clock_text(char* text, size_t size, time_t when)
{
    struct tm now, then;
    time_t today = time(NULL);

    if (!clock_is_known())
    {
        text[0] = '\0';
        return false;
    }

    localtime_r(&today, &now);
    localtime_r(&when, &then);
    int hour = then.tm_hour % 12 == 0 ? 12 : then.tm_hour % 12;
    const char* half = then.tm_hour < 12 ? "AM" : "PM";

    if (now.tm_yday == then.tm_yday && now.tm_year == then.tm_year)
    {
        snprintf(text, size, "%d:%02d %s", hour, then.tm_min, half);
        return true;
    }

    char day[12];
    // A weekday is only clear within a week
    strftime(day, sizeof(day), labs((long)(when - today)) < 6 * 86400L ? "%a" : "%b %d", &then);
    snprintf(text, size, "%s %d:%02d %s", day, hour, then.tm_min, half);
    return true;
}
