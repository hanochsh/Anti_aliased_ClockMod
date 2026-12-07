#pragma once
// =========================================================================
// Weather_Fetch.h - OpenWeatherMap 5-day / 3-hour forecast, fetched in a
// background FreeRTOS task (core 0) so the clock never freezes.
//
// From one request (cnt=40, ~5 days) we build:
//   - current conditions + 24h high/low
//   - 4 hourly rows (+2h, +4h, +6h, +8h, interpolated)
//   - 4 daily rows (tomorrow .. +4 days: high/low, max rain chance, midday sky)
//
// The task fills a private snapshot, then copies it into the globals from
// the .ino while holding s_wxMutex. renderWeatherPanel() holds the same
// mutex while it draws, so it never sees half-updated data.
// =========================================================================

#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <TimeLib.h>
#include <NetworkClientSecure.h>
#include "Secrets.h"      // IMS_API_TOKEN
#include "IMS_Tables.h"   // IMS stations + forecast cities

// Location: the "Weather city" from the WiFi setup page (g_weatherCity in
// WiFi_Setup.h); Tel Aviv when none is set.
#define WX_DEFAULT_CITY "Tel Aviv,IL"
#define OWM_API_KEY     "91697f781be1daa54d31d7b4bcb75e5b"
#define WXBIT_API_KEY   "f846dc6a4520446f8d6861f4d4b7bcb2"

// Refresh intervals (ms)
static const uint32_t WX_FETCH_INTERVAL_MS = 15UL * 60UL * 1000UL; // 15 minutes
static const uint32_t WX_RETRY_INTERVAL_MS = 60UL * 1000UL;        // 1 minute on error
static const int WX_FORECAST_POINTS = 40;                          // 40 x 3h = 5 days

static const uint32_t WX_TASK_STACK = 12288;   // + TLS for the IMS requests
static const UBaseType_t WX_TASK_PRIORITY = 1;
static const BaseType_t WX_TASK_CORE = 0;

// Globals defined in main .ino (ForecastSlot / FORECAST_ROWS are defined there too)
extern int weatherTempC;
extern int weatherHighC;
extern int weatherLowC;
extern int weatherPopPct;
extern int weatherCondCode;
extern bool weatherIsNight;
extern char weatherCondition[24];
extern char weatherTown[24];
extern bool weatherFromIms;
extern volatile uint32_t g_sunriseUtc, g_sunsetUtc;
extern ForecastSlot forecastSlots[FORECAST_ROWS];
extern ForecastSlot dailySlots[FORECAST_ROWS];
extern int dailySlotCount;
extern bool timeValid;
extern float time_secs;

// Time helpers defined in NTP_Time.h
extern time_t getLocalTime(void);

// Forward declaration of panel renderer in main .ino
static void renderWeatherPanel(void);

// ---------- shared-data lock ----------------------------------------------
static SemaphoreHandle_t s_wxMutex = nullptr;
static TaskHandle_t s_wxTask = nullptr;
static volatile bool wxDataUpdated = false;

static void wxLock(void) {
    if (s_wxMutex == nullptr) s_wxMutex = xSemaphoreCreateMutex();   // first call is from setup()
    xSemaphoreTake(s_wxMutex, portMAX_DELAY);
}
static void wxUnlock(void) {
    xSemaphoreGive(s_wxMutex);
}

// Everything one fetch produces; filled privately by the task, then copied
struct WeatherSnapshot {
    int tempC, highC, lowC, popPct, condCode;
    bool isNight;
    char condition[24];
    char town[24];        // city name as reported by OpenWeatherMap
    bool inIsrael;        // OWM country == IL -> use IMS data
    float lat, lon;       // city coordinates (from OWM)
    long todayDayNum;     // local calendar day (days since 1970)
    bool fromIms;         // IMS data was applied
    uint32_t sunrise, sunset;   // today's sunrise / sunset (UTC)
    long tzOffset;        // city's current UTC offset in seconds (incl. daylight saving)
    ForecastSlot hourly[FORECAST_ROWS];
    ForecastSlot daily[FORECAST_ROWS];
    int dailyCount;
};
static WeatherSnapshot s_wxStage;
static volatile long s_wxTzOffsetLatest = 0;   // written under s_wxMutex, applied on the main loop

// UTC time handed over from the main loop. TimeLib (now/hour/weekday/dayShortStr)
// keeps hidden static state, so the task never calls it - it uses plain math.
static volatile uint32_t s_wxNowUtc = 0;

static inline int utcHourOf(time_t local) { return (int)((local % 86400L) / 3600L); }
static const char* dayNameOf(long dayNumber) {       // days since 1970-01-01 (a Thursday)
    static const char* const names[7] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };
    return names[((dayNumber % 7) + 7) % 7];
}

// ---------- helpers ---------------------------------------------------------

// Short English description for an OpenWeatherMap condition id
static const char* mapWeatherCondition(int code) {
    switch (code) {
        case 200: case 201: case 202: case 230: case 231: case 232: return "Thunder & Rain";
        case 500: return "Light Rain";
        case 501: return "Rain";
        case 502: case 503: case 504: return "Heavy Rain";
        case 511: return "Freezing Rain";
        case 600: return "Light Snow";
        case 601: return "Snow";
        case 602: return "Heavy Snow";
        case 701: return "Mist";
        case 711: return "Smoke";
        case 721: return "Haze";
        case 731: return "Dust Whirls";
        case 741: return "Fog";
        case 751: return "Sand";
        case 761: return "Dust";
        case 762: return "Volcanic Ash";
        case 771: return "Squalls";
        case 781: return "Tornado";
        case 800: return "Clear Sky";
        case 801: return "Few Clouds";
        case 802: return "Partly Cloudy";
        case 803: return "Mostly Cloudy";
        case 804: return "Overcast";
        default: break;
    }
    if (code >= 200 && code < 300) return "Thunderstorm";
    if (code >= 300 && code < 400) return "Drizzle";
    if (code >= 520 && code < 600) return "Showers";
    if (code >= 611 && code <= 616) return "Sleet";
    if (code >= 620 && code < 700) return "Snow Showers";
    if (code >= 700 && code < 800) return "Mist";
    return "Weather";
}

static bool iconIsNight(JsonVariantConst item) {
    const char* icon = item["weather"][0]["icon"] | "01d";
    return strlen(icon) >= 3 && icon[2] == 'n';
}

static float itemValue(JsonVariantConst item, const char* field, float fallback) {
    if (strcmp(field, "pop") == 0) return (item["pop"] | 0.0f) * 100.0f;
    return item["main"][field] | fallback;
}

// Linear interpolation of `field` at UTC time `t` across the 3-hour points
static float valueAt(JsonArrayConst list, time_t t, const char* field, float fallback) {
    size_t n = list.size();
    if (n == 0) return fallback;
    time_t t0 = list[0]["dt"] | (long)0;
    if (t <= t0 || n == 1) return itemValue(list[0], field, fallback);
    for (size_t i = 0; i + 1 < n; i++) {
        time_t a = list[i]["dt"] | (long)0;
        time_t b = list[i + 1]["dt"] | (long)0;
        if (t >= a && t <= b && b > a) {
            float f = (float)(t - a) / (float)(b - a);
            float va = itemValue(list[i], field, fallback);
            float vb = itemValue(list[i + 1], field, fallback);
            return va + (vb - va) * f;
        }
    }
    return itemValue(list[n - 1], field, fallback);
}

// Index of the forecast point closest to UTC time `t`
static size_t nearestIndex(JsonArrayConst list, time_t t) {
    size_t best = 0;
    long bestDiff = LONG_MAX;
    for (size_t i = 0; i < list.size(); i++) {
        long d = labs((long)((list[i]["dt"] | (long)0) - t));
        if (d < bestDiff) { bestDiff = d; best = i; }
    }
    return best;
}

// ---------- location -------------------------------------------------------

static void urlEncode(const char* in, char* out, size_t outSize) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const uint8_t* p = (const uint8_t*)in; *p && o + 4 < outSize; p++) {
        if (isalnum(*p) || *p == ',' || *p == '-' || *p == '.' || *p == '_') {
            out[o++] = (char)*p;
        } else {
            out[o++] = '%';
            out[o++] = hex[*p >> 4];
            out[o++] = hex[*p & 15];
        }
    }
    out[o] = '\0';
}

// "Tel Aviv , il" -> "Tel Aviv,il": drop spaces around commas (OWM needs that)
static void tidyCityName(const char* in, char* out, size_t outSize) {
    size_t o = 0;
    for (const char* p = in; *p && o + 1 < outSize; p++) {
        if (*p == ' ' && (p[1] == ',' || (o > 0 && out[o - 1] == ','))) continue;
        out[o++] = *p;
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = '\0';
}

// "q=<city>": the city from the setup page, or Tel Aviv when none is set
static void buildLocationQuery(char* buf, size_t n) {
    char enc[96], city[48];
    tidyCityName(g_weatherCity[0] ? g_weatherCity : WX_DEFAULT_CITY, city, sizeof(city));
    urlEncode(city, enc, sizeof(enc));
    snprintf(buf, n, "q=%s", enc);
}

// ---------- fetch -----------------------------------------------------------

static bool fetchOpenWeatherOnce(WeatherSnapshot& out) {
    if (WiFi.status() != WL_CONNECTED) return false;

    // Location / key are passed as %s arguments (never inside the format string:
    // a URL-encoded "%20" there would be read as a printf conversion).
    char loc[120];
    buildLocationQuery(loc, sizeof(loc));
    char url[256];
    snprintf(url, sizeof(url),
        "http://api.openweathermap.org/data/2.5/forecast?%s&units=metric&cnt=%d&APPID=%s",
        loc, WX_FORECAST_POINTS, OWM_API_KEY);

    WiFiClient client;
    HTTPClient http;
    http.setConnectTimeout(5000);
    http.setTimeout(8000);
    http.useHTTP10(true);   // plain body stream (no chunking) for the streaming JSON parser

    if (!http.begin(client, url)) {
        Serial.println("[WX] http.begin failed");
        return false;
    }

    int httpCode = http.GET();
    if (httpCode != HTTP_CODE_OK) {
        Serial.printf("[WX] HTTP error: %d (%s)\n", httpCode,
            httpCode < 0 ? http.errorToString(httpCode).c_str() : http.getString().c_str());
        http.end();
        return false;
    }

    JsonDocument filter;
    filter["city"]["timezone"] = true;
    filter["city"]["name"] = true;
    filter["city"]["country"] = true;
    filter["city"]["sunrise"] = true;
    filter["city"]["sunset"] = true;
    filter["city"]["coord"]["lat"] = true;
    filter["city"]["coord"]["lon"] = true;
    filter["list"][0]["dt"] = true;
    filter["list"][0]["pop"] = true;
    filter["list"][0]["main"]["temp"] = true;
    filter["list"][0]["main"]["temp_min"] = true;
    filter["list"][0]["main"]["temp_max"] = true;
    filter["list"][0]["weather"][0]["id"] = true;
    filter["list"][0]["weather"][0]["icon"] = true;

    // Parse straight from the socket: the 5-day reply is ~16 KB, no String copy needed
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
    http.end();
    if (err) {
        Serial.printf("[WX] JSON parse failed: %s\n", err.c_str());
        return false;
    }

    JsonArrayConst list = doc["list"].as<JsonArrayConst>();
    if (list.isNull() || list.size() == 0) {
        Serial.println("[WX] Empty forecast list in JSON");
        return false;
    }
    const long tz = doc["city"]["timezone"] | 7200L;   // seconds east of UTC
    strlcpy(out.town, doc["city"]["name"] | "", sizeof(out.town));
    out.tzOffset = tz;
    out.inIsrael = strcmp(doc["city"]["country"] | "", "IL") == 0;
    out.lat = doc["city"]["coord"]["lat"] | 0.0f;
    out.lon = doc["city"]["coord"]["lon"] | 0.0f;
    out.fromIms = false;
    out.sunrise = doc["city"]["sunrise"] | 0UL;
    out.sunset = doc["city"]["sunset"] | 0UL;

    // "Now" in UTC: NTP time when available, otherwise the first forecast point
    const time_t firstDt = list[0]["dt"] | (long)0;
    const time_t nowUtc = (s_wxNowUtc > 1600000000UL) ? (time_t)s_wxNowUtc : firstDt;

    // --- current conditions ---
    JsonVariantConst cur = list[nearestIndex(list, nowUtc)];
    float tempNow = valueAt(list, nowUtc, "temp", 20.0f);
    float popNow = valueAt(list, nowUtc, "pop", 0.0f);
    out.tempC = (int)roundf(tempNow);
    out.popPct = (int)roundf(constrain(popNow, 0.0f, 100.0f));
    out.condCode = cur["weather"][0]["id"] | 800;
    out.isNight = iconIsNight(cur);
    strlcpy(out.condition, mapWeatherCondition(out.condCode), sizeof(out.condition));

    // --- next-24h high / low ---
    float dayMin = tempNow, dayMax = tempNow;
    for (JsonVariantConst item : list) {
        time_t dt = item["dt"] | (long)0;
        if (dt > nowUtc + 24L * 3600L) break;
        float tMin = item["main"]["temp_min"] | tempNow;
        float tMax = item["main"]["temp_max"] | tempNow;
        if (tMin < dayMin) dayMin = tMin;
        if (tMax > dayMax) dayMax = tMax;
    }
    out.lowC = (int)roundf(dayMin);
    out.highC = (int)roundf(dayMax);

    // --- hourly rows: +2h, +4h, +6h, +8h ---
    for (int i = 0; i < FORECAST_ROWS; i++) {
        time_t t = nowUtc + (time_t)(i + 1) * 2 * 3600;
        time_t local = t + tz;
        ForecastSlot& s = out.hourly[i];
        snprintf(s.label, sizeof(s.label), "%02d:00", utcHourOf(local));
        s.tempC = (int)roundf(valueAt(list, t, "temp", tempNow));
        s.lowC = s.tempC;
        s.popPct = (int)roundf(constrain(valueAt(list, t, "pop", popNow), 0.0f, 100.0f));
        JsonVariantConst near = list[nearestIndex(list, t)];
        s.condCode = near["weather"][0]["id"] | out.condCode;
        s.isNight = iconIsNight(near);
    }

    // --- daily rows: tomorrow .. +4 days (local calendar days) ---
    const long today = (long)((nowUtc + tz) / 86400L);
    out.todayDayNum = today;
    out.dailyCount = 0;
    for (int d = 0; d < FORECAST_ROWS; d++) {
        const long dayNum = today + 1 + d;
        float lo = 1000.0f, hi = -1000.0f, pop = 0.0f;
        int cond = 800, bestDist = 99, points = 0;
        for (JsonVariantConst item : list) {
            time_t local = (time_t)(item["dt"] | (long)0) + tz;
            if ((long)(local / 86400L) != dayNum) continue;
            points++;
            float t = item["main"]["temp"] | 20.0f;
            float tMin = item["main"]["temp_min"] | t;
            float tMax = item["main"]["temp_max"] | t;
            if (tMin < lo) lo = tMin;
            if (tMax > hi) hi = tMax;
            float p = (item["pop"] | 0.0f) * 100.0f;
            if (p > pop) pop = p;
            int dist = abs(utcHourOf(local) - 13);   // sky around early afternoon
            if (dist < bestDist) { bestDist = dist; cond = item["weather"][0]["id"] | 800; }
        }
        if (points < 2) break;                       // last day may be missing / too partial
        ForecastSlot& s = out.daily[out.dailyCount++];
        strlcpy(s.label, dayNameOf(dayNum), sizeof(s.label));
        s.tempC = (int)roundf(hi);
        s.lowC = (int)roundf(lo);
        s.popPct = (int)roundf(constrain(pop, 0.0f, 100.0f));
        s.condCode = cond;
        s.isNight = false;
    }
    return true;
}

// ---------- IMS (Israel Meteorological Service) ------------------------------
// For cities in Israel:
//   - current temperature = live reading of the nearest IMS station
//     (api.ims.gov.il envista API, token in Secrets.h)
//   - daily rows = official IMS 4-day city forecast (isr_cities.xml, public)
// Hourly rows, rain chance and current conditions stay on OpenWeatherMap.

static const uint32_t IMS_FORECAST_REFRESH_MS = 60UL * 60UL * 1000UL;   // issued twice a day

struct ImsDay { long dayNum; int hi, lo, code; bool hasLo; };   // last forecast day has no low
static ImsDay s_imsDays[6];
static int s_imsDayCount = 0;
static char s_imsCity[24] = "";
static uint32_t s_imsLastForecastMs = 0;
static bool s_imsHaveForecast = false;

// IMS weather code -> OpenWeatherMap-style id (drives icons and texts)
static int imsCodeToOwm(int c) {
    switch (c) {
        case 1250: return 800;   // Clear
        case 1220: return 802;   // Partly cloudy
        case 1230: return 804;   // Cloudy
        case 1570: return 761;   // Dust
        case 1010: return 751;   // Sandstorms
        case 1160: return 741;   // Fog
        case 1310: case 1580: case 1270: return 800;   // Hot / Extremely hot / Muggy
        case 1320: case 1590: case 1300: return 800;   // Cold / Extremely cold / Frost
        case 1530: return 520;   // Partly cloudy, possible rain -> showers
        case 1540: return 500;   // Cloudy, possible rain
        case 1560: return 500;   // Cloudy, light rain
        case 1140: return 501;   // Rainy
        case 1020: return 201;   // Thunderstorms
        case 1510: return 502;   // Stormy
        case 1260: return 771;   // Windy
        case 1080: return 611;   // Sleet
        case 1070: return 600;   // Light snow
        case 1060: return 601;   // Snow
        case 1520: return 602;   // Heavy snow
        default:   return 802;
    }
}

static float approxDist2(float lat1, float lon1, float lat2, float lon2) {
    float dx = (lon2 - lon1) * cosf(lat1 * 0.0174533f);
    float dy = lat2 - lat1;
    return dx * dx + dy * dy;
}

// Days since 1970-01-01 for "YYYY-MM-DD" (civil calendar)
static long dayNumberFromIso(const char* s) {
    int y = atoi(s), m = atoi(s + 5), d = atoi(s + 8);
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153L * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// Live temperature (TD) of an IMS station
static bool imsFetchStationTemp(int stationId, float& tempC) {
    char url[96];
    snprintf(url, sizeof(url), "https://api.ims.gov.il/v1/envista/stations/%d/data/latest", stationId);
    NetworkClientSecure client;
    client.setInsecure();
    client.setHandshakeTimeout(15);
    HTTPClient http;
    http.setConnectTimeout(8000);
    http.setTimeout(10000);
    if (!http.begin(client, url)) return false;
    http.addHeader("Authorization", "ApiToken " IMS_API_TOKEN);
    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[IMS] station %d: HTTP %d\n", stationId, code);
        http.end();
        return false;
    }
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, http.getString());
    http.end();
    if (err) return false;
    for (JsonVariantConst ch : doc["data"][0]["channels"].as<JsonArrayConst>()) {
        if (strcmp(ch["name"] | "", "TD") == 0 && (ch["valid"] | false)) {
            tempC = ch["value"] | -100.0f;
            return tempC > -50.0f;
        }
    }
    return false;
}

// Value of <ElementName>name</ElementName><ElementValue>X< inside [from, to)
static bool imsElement(const char* from, const char* to, const char* name, int& value) {
    char key[64];
    snprintf(key, sizeof(key), "<ElementName>%s</ElementName><ElementValue>", name);
    const char* p = strstr(from, key);
    if (!p || p >= to) return false;
    value = atoi(p + strlen(key));
    return true;
}

// Download isr_cities.xml and keep the days for one city
static bool imsFetchCityForecast(const char* cityName) {
    NetworkClientSecure client;
    client.setInsecure();
    client.setHandshakeTimeout(15);
    HTTPClient http;
    http.setConnectTimeout(8000);
    http.setTimeout(10000);
    if (!http.begin(client, "https://ims.gov.il/sites/default/files/ims_data/xml_files/isr_cities.xml")) return false;
    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[IMS] city forecast: HTTP %d\n", code);
        http.end();
        return false;
    }
    String xml = http.getString();   // ~31 KB, goes to PSRAM
    http.end();

    char key[64];
    snprintf(key, sizeof(key), "<LocationNameEng>%s</LocationNameEng>", cityName);
    const char* start = strstr(xml.c_str(), key);
    if (!start) return false;
    const char* end = strstr(start, "</Location>");
    if (!end) end = xml.c_str() + xml.length();

    s_imsDayCount = 0;
    for (const char* p = strstr(start, "<TimeUnitData>"); p && p < end && s_imsDayCount < 6;
         p = strstr(p + 1, "<TimeUnitData>")) {
        const char* next = strstr(p + 1, "</TimeUnitData>");
        if (!next || next > end) break;
        const char* d = strstr(p, "<Date>");
        if (!d || d > next) continue;
        ImsDay day = { dayNumberFromIso(d + 6), 0, 0, 0, false };
        bool hasHi = imsElement(p, next, "Maximum temperature", day.hi);
        day.hasLo = imsElement(p, next, "Minimum temperature", day.lo);
        imsElement(p, next, "Weather code", day.code);
        if (hasHi) s_imsDays[s_imsDayCount++] = day;   // today's evening entry has only a low
    }
    strlcpy(s_imsCity, cityName, sizeof(s_imsCity));
    Serial.printf("[IMS] forecast for %s: %d days\n", cityName, s_imsDayCount);
    return s_imsDayCount > 0;
}

// Replace current temperature and daily rows with IMS data (Israel only)
static void applyImsData(WeatherSnapshot& w) {
    w.fromIms = false;
    if (!w.inIsrael) return;

    // nearest station -> live temperature
    int best = -1;
    float bestD = 1e9f;
    for (int i = 0; i < IMS_STATION_COUNT; i++) {
        float d = approxDist2(w.lat, w.lon, IMS_STATIONS[i].lat, IMS_STATIONS[i].lon);
        if (d < bestD) { bestD = d; best = i; }
    }
    float t;
    if (best >= 0 && imsFetchStationTemp(IMS_STATIONS[best].id, t)) {
        Serial.printf("[IMS] %s: %.1fC (OWM %dC)\n", IMS_STATIONS[best].name, t, w.tempC);
        w.tempC = (int)roundf(t);
        if (w.tempC > w.highC) w.highC = w.tempC;
        if (w.tempC < w.lowC) w.lowC = w.tempC;
        w.fromIms = true;
    }

    // nearest forecast city -> daily rows (refreshed hourly or when the city changes)
    int bc = 0;
    float bcD = 1e9f;
    for (int i = 0; i < IMS_FORECAST_CITY_COUNT; i++) {
        float d = approxDist2(w.lat, w.lon, IMS_FORECAST_CITIES[i].lat, IMS_FORECAST_CITIES[i].lon);
        if (d < bcD) { bcD = d; bc = i; }
    }
    const char* city = IMS_FORECAST_CITIES[bc].name;
    if (!s_imsHaveForecast || strcmp(city, s_imsCity) != 0 ||
        millis() - s_imsLastForecastMs > IMS_FORECAST_REFRESH_MS) {
        if (imsFetchCityForecast(city)) {
            s_imsHaveForecast = true;
            s_imsLastForecastMs = millis();
        }
    }
    if (!s_imsHaveForecast || strcmp(city, s_imsCity) != 0) return;

    // Merge per day: IMS high + icon (and low when IMS has one); otherwise keep
    // OpenWeatherMap's values for that day. Rain % always stays from OWM.
    int rows = w.dailyCount;
    for (int d = 0; d < FORECAST_ROWS; d++) {
        long dayNum = w.todayDayNum + 1 + d;
        const ImsDay* im = nullptr;
        for (int k = 0; k < s_imsDayCount; k++) {
            if (s_imsDays[k].dayNum == dayNum) { im = &s_imsDays[k]; break; }
        }
        bool haveOwm = d < w.dailyCount;
        if (!im) {
            if (!haveOwm) break;           // neither source has this day
            continue;                      // keep the OWM row
        }
        if (!im->hasLo && !haveOwm) break; // no low from either source
        ForecastSlot& s = w.daily[d];
        int owmLow = haveOwm ? s.lowC : 0;
        int pop = haveOwm ? s.popPct : 0;
        strlcpy(s.label, dayNameOf(dayNum), sizeof(s.label));
        s.tempC = im->hi;
        s.lowC = im->hasLo ? im->lo : owmLow;
        s.condCode = imsCodeToOwm(im->code);
        s.popPct = pop;
        s.isNight = false;
        if (d + 1 > rows) rows = d + 1;
        w.fromIms = true;
    }
    w.dailyCount = rows;
}

static void publishWeatherSnapshot(const WeatherSnapshot& s) {
    wxLock();
    weatherTempC = s.tempC;
    weatherHighC = s.highC;
    weatherLowC = s.lowC;
    weatherPopPct = s.popPct;
    weatherCondCode = s.condCode;
    weatherIsNight = s.isNight;
    strlcpy(weatherCondition, s.condition, sizeof(weatherCondition));
    if (s.town[0]) strlcpy(weatherTown, s.town, sizeof(weatherTown));
    weatherFromIms = s.fromIms;
    if (s.sunrise && s.sunset) { g_sunriseUtc = s.sunrise; g_sunsetUtc = s.sunset; }
    s_wxTzOffsetLatest = s.tzOffset;
    memcpy(forecastSlots, s.hourly, sizeof(s.hourly));
    if (s.dailyCount > 0) {
        memcpy(dailySlots, s.daily, sizeof(s.daily));
        dailySlotCount = s.dailyCount;
    }
    wxUnlock();
    wxDataUpdated = true;
}

static void weatherFetchTask(void*) {
    for (;;) {
        if (WiFi.status() != WL_CONNECTED) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        uint32_t t0 = millis();
        bool ok = fetchOpenWeatherOnce(s_wxStage);
        if (ok) applyImsData(s_wxStage);   // Israel: IMS live temp + official daily forecast
        if (ok) {
            publishWeatherSnapshot(s_wxStage);
            const WeatherSnapshot& w = s_wxStage;
            Serial.printf("[WX] %s: %dC (H:%d L:%d) PoP:%d%% %s | hourly %s=%d %s=%d %s=%d %s=%d"
                " | daily %d days, first %s %d/%d | %u ms, stack left %u\n",
                w.town, w.tempC, w.highC, w.lowC, w.popPct, w.condition,
                w.hourly[0].label, w.hourly[0].tempC, w.hourly[1].label, w.hourly[1].tempC,
                w.hourly[2].label, w.hourly[2].tempC, w.hourly[3].label, w.hourly[3].tempC,
                w.dailyCount, w.daily[0].label, w.daily[0].tempC, w.daily[0].lowC,
                (unsigned)(millis() - t0), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
        }
        vTaskDelay(pdMS_TO_TICKS(ok ? WX_FETCH_INTERVAL_MS : WX_RETRY_INTERVAL_MS));
    }
}

// Call from loop(): starts the background task once and redraws the panel
// when new data has arrived. Never blocks.
static void updateWeatherNonBlocking(void) {
    if (timeValid) s_wxNowUtc = (uint32_t)now();   // TimeLib keeps UTC (see NTP_Time.h)

    if (s_wxTask == nullptr) {
        wxLock(); wxUnlock();   // make sure the mutex exists before the task uses it
        if (xTaskCreatePinnedToCore(weatherFetchTask, "wxFetch", WX_TASK_STACK, nullptr,
                WX_TASK_PRIORITY, &s_wxTask, WX_TASK_CORE) != pdPASS) {
            s_wxTask = nullptr;
            Serial.println("[WX] ERROR: could not start weather task");
        }
    }

    if (wxDataUpdated) {
        wxDataUpdated = false;

        // Clock face follows the weather city's time zone
        wxLock();
        long off = s_wxTzOffsetLatest;
        wxUnlock();
        if (!g_tzValid || off != g_tzOffsetSec) {
            Serial.printf("[WX] Clock time zone -> UTC%+.1f h\n", off / 3600.0f);
            g_tzOffsetSec = (int32_t)off;
            g_tzValid = true;
            saveTimeZoneOffset(g_tzOffsetSec);
            resyncClockToLocalTime();
            initialDateRedrawn = false;   // redraw the date on the face
        }
        renderWeatherPanel();   // does nothing while a news flash is on screen
    }
}
