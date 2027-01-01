#include "out_names.h"
#include "station_table.h"
#include "value_read.h"
#include "board_table.h"
#include <string.h>

const char* const OUT_BIT_KEYS[OB_COUNT] = { "mqtt", "ha", "influx", "metrics", "loxone" };

int obByKey(const char* key)
{
    if (!key) return -1;
    for (int i = 0; i < OB_COUNT; i++) if (!strcmp(key, OUT_BIT_KEYS[i])) return i;
    return -1;
}

namespace {
struct Names { const char* json; const char* ha; const char* influx; const char* metrics; };

// The station's rows, in StationKey order. json: buildJsonPayload() (also /api/data); ha: wifi_mqtt.cpp's entity keys; influx:
// the main line; metrics: the station gauges. nullptr = not in that output today.
const Names STATION[SK_COUNT] = {
    /* temp */      { "temp",           "temp",               "temperature",  "temp" },
    /* hum */       { "humidityPct",    "humidity",           "humidity",     "hum" },
    /* press */     { "pressureAbs",    "pressure_abs",       "pressure_abs", "press" },
    /* qnh */       { "pressureQnh",    "pressure_qnh",       "pressure_sea", "qnh" },
    /* wind */      { "windSpeed",      "wind_speed",         "wind_speed",   "wind" },
    /* gust */      { "windGust",       "wind_gust",          "wind_gust",    "gust" },
    /* dir */       { "windDirDeg",     "wind_dir",           "wind_dir",     "dir" },
    /* uv */        { "uvIndex",        "uv_index",           "uv",           "uv" },
    /* lux */       { "lightLux",       "light",              "illuminance",  "lux" },
    /* dew */       { "dewPoint",       "dew_point",          nullptr,        nullptr },
    /* feels */     { "feelsLike",      "feels_like",         nullptr,        nullptr },
    /* vpd */       { "vpd",            "vpd",                nullptr,        nullptr },
    /* cloudbase */ { "cloudBase",      "cloud_base",         nullptr,        nullptr },
    /* ptend3h */   { "pressureTrend3h", "pressure_trend",    nullptr,        nullptr },
    /* wind_10m */  { "windSpeed10min", "wind_speed_10min",   nullptr,        nullptr },
    /* gust_10m */  { "windGust10min",  "wind_gust_10min",    nullptr,        nullptr },
    /* bft */       { "beaufort",       "beaufort",           nullptr,        nullptr },
    /* rain */      { "rain",           "rain_mm",            nullptr,        nullptr },
    /* rain_day */  { "rainToday",      "rain_today",         nullptr,        nullptr },
    /* rain_1h */   { "rain1h",         "rain_1h",            nullptr,        nullptr },
    /* rain_24h */  { "rain24h",        "rain_24h",           nullptr,        nullptr },
    /* rain_rate */ { "rainRate",       "rain_rate",          "rain_rate",    "rain_rate" },
    /* rain_total */{ "rainSinceStart", "rain_since_start",   "rain_total",   "rain_total" },
    /* solar */     { nullptr,          nullptr,              nullptr,        nullptr },
    /* dir_10m */   { "windDir10min",   "wind_dir_10min",     nullptr,        nullptr },
    /* temp_min */  { "tempMinToday",   "temp_min_today",     nullptr,        nullptr },
    /* temp_max */  { "tempMaxToday",   "temp_max_today",     nullptr,        nullptr },
    /* gust_max */  { "gustMaxToday",   "gust_max_today",     nullptr,        nullptr },
    /* wind_run */  { "windRunToday",   "wind_run_today",     nullptr,        nullptr },
    /* rain_yday */ { "rainYesterday",  "rain_yesterday",     nullptr,        nullptr },
    /* rain_week */ { "rainWeek",       "rain_week",          nullptr,        nullptr },
    /* rain_month */{ "rainMonth",      "rain_month",         nullptr,        nullptr },
    /* rain_year */ { "rainYear",       "rain_year",          nullptr,        nullptr },
    /* rain_event */{ "rainEvent",      "rain_event",         nullptr,        nullptr },
    /* sun_today */ { "sunshineTodayMin", "sunshine_today",   nullptr,        nullptr },
    /* sun_yday */  { "sunshineYesterdayMin", "sunshine_yesterday", nullptr,  nullptr },
    /* temp_trend */{ "tempTrend1h",    "temp_trend",         nullptr,        nullptr },
    /* dir_text */  { "windDirText",    "wind_dir_text",      nullptr,        nullptr },
    /* ptend_text */{ "pressureTendency", "pressure_tendency", nullptr,      nullptr },
    /* weather_trend */ { "weatherTrend", "weather_trend",    nullptr,        nullptr },
    /* last_rain */ { "lastRain",       "last_rain",          nullptr,        nullptr },
    /* rain_event_start */ { "rainEventStart", "rain_event_start", nullptr,  nullptr },
    /* warn_frost */{ "warnings.frost", "warn_frost",         nullptr,        nullptr },
    /* warn_fog */  { "warnings.fog",   "warn_fog",           nullptr,        nullptr },
    /* warn_sultry */{ "warnings.sultry", "warn_sultry",      nullptr,        nullptr },
    /* abshum */    { "absHumidity",    "abs_humidity",       nullptr,        nullptr },
    /* et0_rate */  { "et0Rate",        "et0_rate",           nullptr,        nullptr },
    /* et0_day */   { "et0Today",       "et0_today",          nullptr,        nullptr },
    /* sun */       { nullptr,          nullptr,              nullptr,        nullptr },
    /* wind_run */  { nullptr,          nullptr,              nullptr,        nullptr },
};

// The fixed keys of a table sensor, in VrdKey order. json: rfSensors[] (addRfSensorJson()); ha: ha_rf.cpp ENTITIES keys; influx:
// the _rf line; metrics: nullptr = the key itself, "-" = not a metric.
struct RfNames { const char* key; Names n; };
const RfNames RADIO[VK_COUNT] = {
    /* temp */   { "temp",         { "temp",             "temp",               "temperature",     "temp" } },
    /* hum */    { "hum",          { "humidityPct",      "humidity",           "humidity",        "hum" } },
    /* press */  { "press",        { "pressure",         "pressure",           "pressure_abs",    "press" } },
    /* wind */   { "wind",         { "windSpeed",        "wind_speed",         "wind_speed",      "wind" } },
    /* gust */   { "gust",         { "windGust",         "wind_gust",          "wind_gust",       "gust" } },
    /* dir */    { "dir",          { "windDirDeg",       "wind_dir",           "wind_dir",        "dir" } },
    /* rain */   { "rain",         { "rainTotal",        "rain_total",         "rain_total",      "rain" } },
    /* uv */     { "uv",           { "uvIndex",          "uv_index",           "uv",              "uv" } },
    /* lux */    { "lux",          { "lightLux",         "light",              "illuminance",     "lux" } },
    /* moist */  { "moist",        { "soilMoisturePct",  "soil_moisture",      "soil_moisture",   "moist" } },
    /* leaf */   { "leaf",         { "leafWetnessPct",   "leaf_wetness",       "leaf_wetness",    "leaf" } },
    /* pm1 */    { "pm1",          { "pm1",              "pm1",                nullptr,           nullptr } },
    /* pm25 */   { "pm25",         { "pm25",             "pm25",               "pm25",            "pm25" } },
    /* pm10 */   { "pm10",         { "pm10",             "pm10",               "pm10",            "pm10" } },
    /* co2 */    { "co2",          { "co2Ppm",           "co2",                "co2",             "co2" } },
    /* dist */   { "dist",         { "distanceMm",       "distance",           "distance_mm",     "dist" } },
    /* strikes */{ "strikes",      { "lightningCount",   "lightning_count",    "lightning_count", "strikes" } },
    /* lightning_km */ { "lightning_km", { "lightningDistKm", "lightning_distance", "lightning_distance_km", "lightning_km" } },
    /* ec */     { "ec",           { "conductivityUsCm", "conductivity",       "soil_conductivity", "ec" } },
    /* battv */  { "battv",        { "batteryV",         nullptr,              "battery_volts",   "battv" } },
    /* supercap */{ "supercap",    { "supercapV",        "supercap",           nullptr,           nullptr } },
    // solar / pm4: in the rfSensors[] JSON at their own place (json_payload.cpp), Home Assistant by its entity table; no generic name
    /* solar */  { "solar",        { nullptr,            nullptr,              nullptr,           nullptr } },
    /* pm4 */    { "pm4",          { nullptr,            nullptr,              nullptr,           nullptr } },
    // leak: in the rfSensors[] JSON as "leak" with its raw value, Home Assistant by its entity table; no generic name
    /* leak */   { "leak",         { nullptr,            nullptr,              nullptr,           nullptr } },
};
static_assert(sizeof(RADIO) / sizeof(RADIO[0]) == VK_COUNT, "one row per radio fixed key");

const char* pick(const Names& n, OutBit b)
{
    switch (b) {
        case OB_MQTT: case OB_LOXONE: return n.json;
        case OB_HA:      return n.ha;
        case OB_INFLUX:  return n.influx;
        case OB_METRICS: return n.metrics;
        default:         return nullptr;
    }
}
}  // namespace

const char* onName(OutBit b, OutClass c, const char* key)
{
    if (!key) return nullptr;
    if (c == OCL_STATION) {
        const int i = stKeyIndex(key);
        return i >= 0 ? pick(STATION[i], b) : nullptr;
    }
    if (c == OCL_RADIO) {
        for (int i = 0; i < VK_COUNT; i++) if (!strcmp(RADIO[i].key, key)) return pick(RADIO[i].n, b);
    }
    return nullptr;
}

namespace {
// Board values named in today's Home Assistant output: entry (a PCB input k, or an air chip c) + key -> the node's entity key.
struct BoardHa { int8_t pcb; int8_t chip; const char* key; const char* ha; };
const BoardHa BOARD_HA[] = {
    { -1, AIR_MLX90614, "sky",   "sky_temperature" }, { -1, AIR_MLX90614, "cloud", "cloud_cover" },
    { -1, AIR_SCD41,    "co2",   "co2" },
    { -1, AIR_INA219,   "volt",  "dc_voltage" }, { -1, AIR_INA219, "amps", "dc_current" }, { -1, AIR_INA219, "watts", "dc_power" },
    { -1, AIR_INA226,   "volt",  "dc_voltage" }, { -1, AIR_INA226, "amps", "dc_current" }, { -1, AIR_INA226, "watts", "dc_power" },
    { -1, AIR_ADS1115,  "ain1",  "analog_1" }, { -1, AIR_ADS1115, "ain2", "analog_2" }, { -1, AIR_ADS1115, "ain3", "analog_3" }, { -1, AIR_ADS1115, "ain4", "analog_4" },
    { BT_PCB_BATTERY, -1, "volt", "battery" },
    { BT_PCB_UVINPUT, -1, "volt", "uv_sensor_volts" },
    { BT_PCB_AUX,     -1, "volt", "aux_analog" }, { BT_PCB_AUX, -1, "pulses", "aux_pulses" }, { BT_PCB_AUX, -1, "pulses_total", "aux_pulses_total" },
    { BT_PCB_WIND2,   -1, "wind", "wind2_speed" }, { BT_PCB_WIND2, -1, "gust", "wind2_gust" }, { BT_PCB_WIND2, -1, "dir", "wind2_dir" },
    { BT_PCB_HEATER,  -1, "duty", "heater_duty" },
    { BT_PCB_FAN,     -1, "duty", "fan_duty" }, { BT_PCB_FAN, -1, "rpm", "fan_rpm" },
    { BT_PCB_VICTRON, -1, "batt_v", "victron_battery_v" }, { BT_PCB_VICTRON, -1, "batt_a", "victron_battery_a" }, { BT_PCB_VICTRON, -1, "pv_w", "victron_pv_w" },
    { BT_PCB_VICTRON, -1, "yield_kwh", "victron_yield_today" }, { BT_PCB_VICTRON, -1, "soc", "victron_soc" }, { BT_PCB_VICTRON, -1, "load_a", "victron_load_a" },
};
const char* const PROBE_HA[BS_PROBES] = { "ds18b20_0", "ds18b20_1", "ds18b20_2" };   // a probe's "temp"
int entryOf(const BoardHa& r) { return r.pcb >= 0 ? btIndexOfPcb(r.pcb) : btIndexOfChip(r.chip); }
}  // namespace

const char* onBoardName(OutBit b, int btIndex, const char* key)
{
    if (b != OB_HA || !key) return nullptr;
    if (btIsProbe(btIndex)) return !strcmp(key, "temp") ? PROBE_HA[btIndex] : nullptr;
    for (const BoardHa& r : BOARD_HA) if (entryOf(r) == btIndex && !strcmp(r.key, key)) return r.ha;
    return nullptr;
}

int onBoardOfHa(const char* haKey, int btIndex[2], const char** key)
{
    if (!haKey) return 0;
    int n = 0;
    for (int s = 0; s < BS_PROBES; s++) if (!strcmp(PROBE_HA[s], haKey)) { btIndex[0] = btIndexOfProbe(s); *key = "temp"; return 1; }
    for (const BoardHa& r : BOARD_HA) if (!strcmp(r.ha, haKey) && n < 2) { btIndex[n++] = entryOf(r); *key = r.key; }
    return n;
}

bool mdOutDefault(OutBit b, OutClass c, const char* key) { return onName(b, c, key) != nullptr; }

int onStationRowOfHa(const char* haKey)
{
    if (!haKey) return -1;
    for (int i = 0; i < SK_COUNT; i++) if (STATION[i].ha && !strcmp(STATION[i].ha, haKey)) return i;
    return -1;
}

const char* onRadioKeyOfHa(const char* haKey)
{
    if (!haKey) return nullptr;
    for (int i = 0; i < VK_COUNT; i++) if (RADIO[i].n.ha && !strcmp(RADIO[i].n.ha, haKey)) return RADIO[i].key;
    return nullptr;
}

bool obParseField(const char* name, int& bit, std::string& owner, std::string& key)
{
    if (!name || strncmp(name, "ob_", 3)) return false;
    const char* o = name + 3;
    const char* e = strchr(o, '_');
    if (!e) return false;
    const std::string out(o, (size_t)(e - o));
    bit = obByKey(out.c_str());
    if (bit < 0) return false;
    // owner: exactly 7 characters (an internal ID "L3F9A2C" or "station"), then '_' and the key
    if (strlen(e + 1) < 7 + 1 + 1 || e[1 + 7] != '_') return false;
    owner.assign(e + 1, 7);
    key.assign(e + 1 + 7 + 1);
    return !key.empty();
}
