#include "station_table.h"
#include <mutex>
#include "locks.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include "derived.h"
#include "seqlock.h"
#include "value_meta.h"

namespace {
SeqBox<StationSnap> gBox;
std::mutex gWriters;
}

StationSnap stSnap()
{
    StationSnap s;
    if (!gBox.read(s)) s = StationSnap();
    return s;
}

void stUpdateImpl(void (*f)(StationSnap&, void*), void* ctx)
{
    LeafLock lock(gWriters);
    SeqBox<StationSnap>::Write w(gBox);
    f(*w, ctx);
}

PathValues stBasePath() { return stSnap().base; }

#ifdef UWN_HOST_TEST_ACCESS
StationSnap& stTestSnap() { return const_cast<StationSnap&>(gBox.peek()); }
#endif

// ---- the rows (moved here from computed.cpp) ----
// What the station code does today (derived_now.cpp, derived.h): dew point, vapour pressure deficit and cloud base from
// the resolved temperature and humidity, feels-like from temperature, humidity and the wind of the cycle. Columns: key,
// quantity, formula shown read-only, the live placeholder it is read through (nullptr = ph_live.cpp reads it by its key),
// the history kind, the type.
const CompStationValue COMP_STATION[] = {
    { "temp",      VQ_TEMPERATURE,  "",                                           "temp",      VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "hum",       VQ_HUMIDITY,     "",                                           "hum",       VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "press",     VQ_PRESSURE,     "",                                           "press",     VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "qnh",       VQ_PRESSURE,     "",                                           "qnh",       VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "wind",      VQ_WIND_SPEED,   "",                                           "wind",      VKIND_WIND_SPEED, STY_NUMBER, nullptr },
    { "gust",      VQ_WIND_SPEED,   "",                                           "gust",      VKIND_WIND_SPEED, STY_NUMBER, nullptr },
    { "dir",       VQ_NUMBER,       "",                                           "dir",       VKIND_DIRECTION, STY_NUMBER, nullptr },
    { "uv",        VQ_UV_INDEX,     "",                                           "uv",        VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "lux",       VQ_ILLUMINANCE,  "",                                           "lux",       VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "dew",       VQ_TEMPERATURE,  "dewpoint(station.temp, station.hum)",        "dew",       VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "feels",     VQ_TEMPERATURE,  "feelslike(station.temp, station.hum, station.wind)", "feels", VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "vpd",       VQ_VPD,          "vpd(station.temp, station.hum)",             nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "cloudbase", VQ_DISTANCE,     "cloudbase(station.temp, station.hum)",       nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "qnh.trend3h", VQ_PRESSURE,     "",                                           "ptend3h",   VKIND_MEASUREMENT, STY_NUMBER, "ptend3h" },
    { "wind.avg10m", VQ_WIND_SPEED,   "",                                           "wind_10m",  VKIND_WIND_SPEED, STY_NUMBER, "wind_10m" },
    { "wind.gust10m", VQ_WIND_SPEED,   "",                                           "gust_10m",  VKIND_WIND_SPEED, STY_NUMBER, "gust_10m" },
    { "bft",       VQ_NUMBER,       "",                                           "bft",       VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    // the rain of the measurement cycle (an increase: what the history sums per bucket); the other rain rows are views of the counter `rain`
    { "rain.delta", VQ_PRECIPITATION, "",                                          "rain",      VKIND_COUNTER, STY_NUMBER, "rain" },
    { "rain.today", VQ_PRECIPITATION, "",                                          "rain_day",  VKIND_MEASUREMENT, STY_NUMBER, "rain_day" },
    { "rain.1h",   VQ_PRECIPITATION, "",                                          "rain_1h",   VKIND_MEASUREMENT, STY_NUMBER, "rain_1h" },
    { "rain.24h",  VQ_PRECIPITATION, "",                                          "rain_24h",  VKIND_MEASUREMENT, STY_NUMBER, "rain_24h" },
    { "rain.rate", VQ_PRECIPITATION_RATE, "",                                     "rain_rate", VKIND_MEASUREMENT, STY_NUMBER, "rain_rate" },
    // the running total since the start (the selected rain source; 0 after a rain reset): what a virtual sensor's rain field sends
    { "rain",      VQ_PRECIPITATION, "",                                          "rain_total", VKIND_COUNTER, STY_NUMBER, "rain_total" },
    // (K4) what the outputs send as station fields; ph_live.cpp phStationLookup() reads these by key
    { "solar",     VQ_NUMBER,       "",                                           nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr },   // W/m2 of the light source
    { "dir.avg10m", VQ_NUMBER,       "",                                           nullptr,     VKIND_DIRECTION, STY_NUMBER, "dir_10m" },     // the WMO vector mean
    { "temp.min_today", VQ_TEMPERATURE, "",                                       nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "temp_min_today" },
    { "temp.max_today", VQ_TEMPERATURE, "",                                       nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "temp_max_today" },
    { "gust.max_today", VQ_WIND_SPEED,  "",                                       nullptr,     VKIND_WIND_SPEED, STY_NUMBER, "gust_max_today" },
    { "wind_run.today", VQ_DISTANCE,    "",                                       nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "wind_run_today" },   // m
    { "rain.yesterday", VQ_PRECIPITATION, "",                                     nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "rain_yesterday" },
    { "rain.week", VQ_PRECIPITATION, "",                                          nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "rain_week" },
    { "rain.month", VQ_PRECIPITATION, "",                                         nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "rain_month" },
    { "rain.year", VQ_PRECIPITATION, "",                                          nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "rain_year" },
    { "rain_event", VQ_PRECIPITATION, "",                                         nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr },
    { "sun.today", VQ_NUMBER,       "",                                           nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "sun_today" },   // seconds
    { "sun.yesterday", VQ_NUMBER,   "",                                           nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "sun_yesterday" },
    { "temp.trend1h", VQ_NUMBER,      "",                                           nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "temp_trend" },   // K change in 1 h (a difference: no unit conversion)
    { "dir_text",  VQ_NUMBER,       "",                                           nullptr,     VKIND_MEASUREMENT, STY_TEXT, nullptr },
    { "ptend_text", VQ_NUMBER,      "",                                           nullptr,     VKIND_MEASUREMENT, STY_TEXT, nullptr },
    { "weather_trend", VQ_NUMBER,   "",                                           nullptr,     VKIND_MEASUREMENT, STY_TEXT, nullptr },
    { "rain.last", VQ_NUMBER,       "",                                           nullptr,     VKIND_MEASUREMENT, STY_TIME, "last_rain" },
    { "rain_event_start", VQ_NUMBER, "",                                          nullptr,     VKIND_MEASUREMENT, STY_TIME, nullptr },
    { "warn_frost", VQ_NUMBER,      "",                                           nullptr,     VKIND_MEASUREMENT, STY_BINARY, nullptr },
    { "warn_fog",  VQ_NUMBER,       "",                                           nullptr,     VKIND_MEASUREMENT, STY_BINARY, nullptr },
    { "warn_sultry", VQ_NUMBER,     "",                                           nullptr,     VKIND_MEASUREMENT, STY_BINARY, nullptr },
    // base rows of the station's other two counters (the rain record): no number of their own, their views are what they offer
    { "sun",       VQ_NUMBER,       "",                                           nullptr,     VKIND_COUNTER, STY_NUMBER, nullptr },   // seconds
    { "wind_run",  VQ_DISTANCE,     "",                                           nullptr,     VKIND_COUNTER, STY_NUMBER, nullptr },   // m
};
const int COMP_STATION_COUNT = sizeof(COMP_STATION) / sizeof(COMP_STATION[0]);
static_assert(sizeof(COMP_STATION) / sizeof(COMP_STATION[0]) == SK_COUNT, "one row per StationKey");

const CompStationValue* compStationFind(const char* key)
{
    const int i = stKeyIndex(key);
    return i >= 0 ? &COMP_STATION[i] : nullptr;
}

int stKeyIndex(const char* key)
{
    if (!key) return -1;
    for (int i = 0; i < COMP_STATION_COUNT; i++) if (!strcmp(COMP_STATION[i].key, key)) return i;
    return -1;
}

const char* stLegacyKey(int row)
{
    if (row < 0 || row >= COMP_STATION_COUNT) return "";
    return COMP_STATION[row].legacy ? COMP_STATION[row].legacy : COMP_STATION[row].key;
}

int stKeyIndexLegacy(const char* legacyKey)
{
    if (!legacyKey) return -1;
    for (int i = 0; i < COMP_STATION_COUNT; i++) if (!strcmp(stLegacyKey(i), legacyKey)) return i;
    return -1;
}

StRef stRefParse(const char* text)
{
    StRef r;
    if (!text || !text[0]) return r;
    const int whole = stKeyIndex(text);
    if (whole >= 0) { r.ok = true; r.row = whole; r.base = whole; strlcpy(r.key, text, sizeof r.key); return r; }
    const char* dot = strrchr(text, '.');
    if (!dot) {   // an unknown key without a view: the reader decides
        if (strlen(text) >= sizeof r.key) return r;
        r.ok = true; strlcpy(r.key, text, sizeof r.key); return r;
    }
    const size_t n = (size_t)(dot - text);
    const ViewId v = viewByName(dot + 1);
    if (!n || n >= sizeof r.key || v == VW_NONE) return r;
    char b[sizeof r.key];
    memcpy(b, text, n); b[n] = '\0';
    const int bi = stKeyIndex(b);
    if (bi >= 0 && !stViewOffered(bi, v)) return r;   // not a view of this row's kind
    r.ok = true; r.base = bi; r.view = v; strlcpy(r.key, b, sizeof r.key);
    return r;
}

bool stViewOffered(int row, ViewId v)
{
    if (row < 0 || row >= COMP_STATION_COUNT) return false;
    const CompStationValue& r = COMP_STATION[row];
    if (!viewOffered(r.kind, v)) return false;
    return !(r.kind == VKIND_COUNTER && strcmp(r.key, "rain") && (v == VW_TOTAL || v == VW_DELTA || v == VW_RATE));
}

ViewId stRowView(int row, char base[24])
{
    base[0] = '\0';
    if (row < 0 || row >= COMP_STATION_COUNT) return VW_NONE;
    const char* key = COMP_STATION[row].key;
    const char* dot = strrchr(key, '.');
    const ViewId v = dot ? viewByName(dot + 1) : VW_NONE;
    const size_t n = dot ? (size_t)(dot - key) : strlen(key);
    char b[24];
    if (v != VW_NONE && n < sizeof b) { memcpy(b, key, n); b[n] = '\0'; }
    if (v == VW_NONE || n >= sizeof b || stKeyIndex(b) < 0) { strlcpy(base, key, 24); return VW_NONE; }
    memcpy(base, key, n); base[n] = '\0';
    return v;
}

const char* compStationKeyOf(const char* name)
{
    const size_t l = strlen(COMP_STATION_NAME);
    if (!name || strncasecmp(name, COMP_STATION_NAME, l) || name[l] != '.') return nullptr;
    return name + l + 1;
}

namespace {
const char* const TRENDS[] = { "storm warning", "worsening", "improving", "settled", "unsettled", "no change" };
}

int stTrendCode(const char* t)
{
    if (!t) return -1;
    for (size_t i = 0; i < sizeof(TRENDS) / sizeof(TRENDS[0]); i++) if (!strcmp(t, TRENDS[i])) return (int)i;
    return -1;
}

bool stFormatText(int key, float code, char* out, size_t len)
{
    if (!out || !len) return false;
    out[0] = '\0';
    const int c = (int)code;
    switch (key) {
        case SK_DIR_TEXT:
            if (c < 0 || c > 15) return false;
            snprintf(out, len, "%s", windDirText(c * 45 / 2));   // 22.5 degrees per step: windDirText(int) of the sector's centre
            return true;
        case SK_PTEND_TEXT:
            if (c < PT_FALLING_VERY_RAPIDLY || c > PT_RISING_VERY_RAPIDLY) return false;
            snprintf(out, len, "%s", pressureTendencyText((PressureTendency)c));
            return true;
        case SK_WEATHER_TREND:
            if (c < 0 || c >= (int)(sizeof(TRENDS) / sizeof(TRENDS[0]))) return false;
            snprintf(out, len, "%s", TRENDS[c]);
            return true;
        default: return false;
    }
}
