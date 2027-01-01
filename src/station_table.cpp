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
// the resolved temperature and humidity, feels-like from temperature, humidity and the wind of the cycle (their formulas:
// station_derived.h). Columns: key, quantity, the live placeholder it is read through (nullptr = ph_live.cpp reads it by its key),
// the history kind, the type, the old key, the base fields it is derived from (reads: what a formula that reads it
// depends on, docs/design/station-graph.md; QNH / QFF: the pressure, and the temperature and humidity QFF uses).
namespace {
constexpr uint16_t RT = svBit(SV_TEMP), RH = svBit(SV_HUM), RP = svBit(SV_PRESS), RW = svBit(SV_WIND), RR = svBit(SV_RAIN),
                   RU = svBit(SV_UV), RL = svBit(SV_LIGHT);
// the derived fields are nodes of their own (station_derived.h): what they read follows from their inputs
constexpr uint16_t RQ = stfBit(STF_DERIVED + DF_QNH), RDEW = stfBit(STF_DERIVED + DF_DEW), RFEELS = stfBit(STF_DERIVED + DF_FEELS),
                   RVPD = stfBit(STF_DERIVED + DF_VPD), RCLOUD = stfBit(STF_DERIVED + DF_CLOUDBASE),
                   RABSHUM = stfBit(STF_DERIVED + DF_ABSHUM), RET0 = stfBit(STF_DERIVED + DF_ET0);
}
constexpr CompStationValue COMP_STATION[] = {
    { "temp",      VQ_TEMPERATURE,  "temp",      VKIND_MEASUREMENT, STY_NUMBER, nullptr, RT },
    { "hum",       VQ_HUMIDITY,     "hum",       VKIND_MEASUREMENT, STY_NUMBER, nullptr, RH },
    { "press",     VQ_PRESSURE,     "press",     VKIND_MEASUREMENT, STY_NUMBER, nullptr, RP },
    { "qnh",       VQ_PRESSURE,     "qnh",       VKIND_MEASUREMENT, STY_NUMBER, nullptr, RQ },
    { "wind",      VQ_WIND_SPEED,   "wind",      VKIND_WIND_SPEED, STY_NUMBER, nullptr, RW },
    { "gust",      VQ_WIND_SPEED,   "gust",      VKIND_WIND_SPEED, STY_NUMBER, nullptr, RW },
    { "dir",       VQ_NUMBER,       "dir",       VKIND_DIRECTION, STY_NUMBER, nullptr, RW },
    { "uv",        VQ_UV_INDEX,     "uv",        VKIND_MEASUREMENT, STY_NUMBER, nullptr, RU },
    { "lux",       VQ_ILLUMINANCE,  "lux",       VKIND_MEASUREMENT, STY_NUMBER, nullptr, RL },
    { "dew",       VQ_TEMPERATURE,  "dew",       VKIND_MEASUREMENT, STY_NUMBER, nullptr, RDEW },
    { "feels",     VQ_TEMPERATURE,  "feels", VKIND_MEASUREMENT, STY_NUMBER, nullptr, RFEELS },
    { "vpd",       VQ_VPD,          nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr, RVPD },
    { "cloudbase", VQ_DISTANCE,     nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr, RCLOUD },
    { "qnh.trend3h", VQ_PRESSURE,     "ptend3h",   VKIND_MEASUREMENT, STY_NUMBER, "ptend3h", RQ },
    { "wind.avg10m", VQ_WIND_SPEED,   "wind_10m",  VKIND_WIND_SPEED, STY_NUMBER, "wind_10m", RW },
    { "wind.gust10m", VQ_WIND_SPEED,   "gust_10m",  VKIND_WIND_SPEED, STY_NUMBER, "gust_10m", RW },
    { "bft",       VQ_NUMBER,       "bft",       VKIND_MEASUREMENT, STY_NUMBER, nullptr, RW },
    // the rain of the measurement cycle (an increase: what the history sums per bucket); the other rain rows are views of the counter `rain`
    { "rain.delta", VQ_PRECIPITATION, "rain",      VKIND_COUNTER, STY_NUMBER, "rain", RR },
    { "rain.today", VQ_PRECIPITATION, "rain_day",  VKIND_MEASUREMENT, STY_NUMBER, "rain_day", RR },
    { "rain.1h",   VQ_PRECIPITATION, "rain_1h",   VKIND_MEASUREMENT, STY_NUMBER, "rain_1h", RR },
    { "rain.24h",  VQ_PRECIPITATION, "rain_24h",  VKIND_MEASUREMENT, STY_NUMBER, "rain_24h", RR },
    { "rain.rate", VQ_PRECIPITATION_RATE, "rain_rate", VKIND_MEASUREMENT, STY_NUMBER, "rain_rate", RR },
    // the running total since the start (the selected rain source; 0 after a rain reset): what a virtual sensor's rain field sends
    { "rain",      VQ_PRECIPITATION, "rain_total", VKIND_COUNTER, STY_NUMBER, "rain_total", RR },
    // (K4) what the outputs send as station fields; ph_live.cpp phStationLookup() reads these by key
    { "solar",     VQ_NUMBER,       nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr, RL },   // W/m2 of the light source
    { "dir.avg10m", VQ_NUMBER,       nullptr,     VKIND_DIRECTION, STY_NUMBER, "dir_10m", RW },     // the WMO vector mean
    { "temp.min_today", VQ_TEMPERATURE, nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "temp_min_today", RT },
    { "temp.max_today", VQ_TEMPERATURE, nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "temp_max_today", RT },
    { "gust.max_today", VQ_WIND_SPEED,  nullptr,     VKIND_WIND_SPEED, STY_NUMBER, "gust_max_today", RW },
    { "wind_run.today", VQ_DISTANCE,    nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "wind_run_today", RW },   // m
    { "rain.yesterday", VQ_PRECIPITATION, nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "rain_yesterday", RR },
    { "rain.week", VQ_PRECIPITATION, nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "rain_week", RR },
    { "rain.month", VQ_PRECIPITATION, nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "rain_month", RR },
    { "rain.year", VQ_PRECIPITATION, nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "rain_year", RR },
    { "rain_event", VQ_PRECIPITATION, nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr, RR },
    { "sun.today", VQ_NUMBER,       nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "sun_today", RL },   // seconds
    { "sun.yesterday", VQ_NUMBER,   nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "sun_yesterday", RL },
    { "temp.trend1h", VQ_TEMP_DELTA,  nullptr,     VKIND_MEASUREMENT, STY_NUMBER, "temp_trend", RT },   // K change in 1 h (a difference: x 1.8 for F, no offset)
    { "dir_text",  VQ_NUMBER,       nullptr,     VKIND_MEASUREMENT, STY_TEXT, nullptr, RW },
    { "ptend_text", VQ_NUMBER,      nullptr,     VKIND_MEASUREMENT, STY_TEXT, nullptr, RQ },
    { "weather_trend", VQ_NUMBER,   nullptr,     VKIND_MEASUREMENT, STY_TEXT, nullptr, STFB_ALL },
    { "rain.last", VQ_NUMBER,       nullptr,     VKIND_MEASUREMENT, STY_TIME, "last_rain", RR },
    { "rain_event_start", VQ_NUMBER, nullptr,     VKIND_MEASUREMENT, STY_TIME, nullptr, RR },
    { "warn_frost", VQ_NUMBER,      nullptr,     VKIND_MEASUREMENT, STY_BINARY, nullptr, RT | RH },
    { "warn_fog",  VQ_NUMBER,       nullptr,     VKIND_MEASUREMENT, STY_BINARY, nullptr, RT | RH },
    { "warn_sultry", VQ_NUMBER,     nullptr,     VKIND_MEASUREMENT, STY_BINARY, nullptr, RT | RH },
    { "abshum",    VQ_ABS_HUMIDITY, nullptr,     VKIND_MEASUREMENT, STY_NUMBER, nullptr, RABSHUM },
    { "et0_rate",  VQ_PRECIPITATION_RATE, nullptr, VKIND_MEASUREMENT, STY_NUMBER, nullptr, RET0 },
    // today's sum of et0_rate since local midnight (like rain.today: a daily total that restarts, read as a measurement)
    { "et0_day",   VQ_PRECIPITATION, nullptr,    VKIND_MEASUREMENT, STY_NUMBER, nullptr, RET0 },
    // base rows of the station's other two counters (the rain record): no number of their own, their views are what they offer
    { "sun",       VQ_NUMBER,       nullptr,     VKIND_COUNTER, STY_NUMBER, nullptr, RL },   // seconds
    { "wind_run",  VQ_DISTANCE,     nullptr,     VKIND_COUNTER, STY_NUMBER, nullptr, RW },   // m
};
const int COMP_STATION_COUNT = sizeof(COMP_STATION) / sizeof(COMP_STATION[0]);
static_assert(sizeof(COMP_STATION) / sizeof(COMP_STATION[0]) == SK_COUNT, "one row per StationKey");
namespace {
constexpr bool readsDeclared(int i) { return i >= SK_COUNT || (COMP_STATION[i].reads && !(COMP_STATION[i].reads & ~STFB_ALL) && readsDeclared(i + 1)); }
}
static_assert(readsDeclared(0), "every station row names the base fields it is derived from");
static_assert(COMP_STATION[SK_TEMP].reads == svBit(SV_TEMP) && COMP_STATION[SK_HUM].reads == svBit(SV_HUM) &&
              COMP_STATION[SK_PRESS].reads == svBit(SV_PRESS) && COMP_STATION[SK_WIND].reads == svBit(SV_WIND) &&
              COMP_STATION[SK_UV].reads == svBit(SV_UV) && COMP_STATION[SK_LUX].reads == svBit(SV_LIGHT) &&
              COMP_STATION[SK_RAIN_TOTAL].reads == svBit(SV_RAIN), "a base row reads its own field");
static_assert(COMP_STATION[SK_DEW].reads == RDEW && COMP_STATION[SK_FEELS].reads == RFEELS && COMP_STATION[SK_VPD].reads == RVPD &&
              COMP_STATION[SK_CLOUDBASE].reads == RCLOUD && COMP_STATION[SK_QNH].reads == RQ && COMP_STATION[SK_ABSHUM].reads == RABSHUM &&
              COMP_STATION[SK_ET0_RATE].reads == RET0, "a derived row is its field's node");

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

bool stBaseOnly(int row)
{
    if (row < 0 || row >= COMP_STATION_COUNT) return false;
    const CompStationValue& r = COMP_STATION[row];   // a counter's base row (no view in the key), other than the rain
    return r.kind == VKIND_COUNTER && !strchr(r.key, '.') && strcmp(r.key, "rain");
}

bool stBaseOnlyKey(const char* key)
{
    return key && stBaseOnly(stKeyIndex(key));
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
