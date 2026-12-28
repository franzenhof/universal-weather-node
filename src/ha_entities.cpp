#include "ha_entities.h"
#include "hash_util.h"
#include "out_names.h"
#include "station_table.h"
#include "config.h"
#include "globals.h"
#include "units.h"
#include <stdio.h>
#include <string.h>

const char* haUnitText(HaUnit u)
{
    const bool imperial = gCfg.unitSystem == 1;
    switch (u) {
        // HA's unit_of_measurement wants the degree sign (the telemetry's own unit fields stay plain "C" / "F")
        case HU_TEMP:     return imperial ? "\xC2\xB0" "F" : "\xC2\xB0" "C";
        case HU_TDELTA:   return imperial ? "\xC2\xB0" "F" : "K";
        case HU_WIND:     return windSpeedUnitLabel(gCfg);
        case HU_RAIN:     return rainUnitLabel(gCfg);
        case HU_RAINRATE: return rainRateUnitLabel(gCfg);
        case HU_PRESS:    return pressureUnitLabel(gCfg);
        case HU_DEG:      return "\xC2\xB0";
        case HU_PCT:      return "%";
        case HU_LX:       return "lx";
        case HU_WM2:      return "W/m\xC2\xB2";
        case HU_V:        return "V";
        case HU_A:        return "A";
        case HU_W:        return "W";
        case HU_KWH:      return "kWh";
        case HU_KM:       return "km";
        case HU_KMMI:     return imperial ? "mi" : "km";
        case HU_MFT:      return cloudBaseUnitLabel(gCfg);
        case HU_DBM:      return "dBm";
        case HU_S:        return "s";
        case HU_MIN:      return "min";
        case HU_H:        return "h";
        case HU_UV:       return "index";
        case HU_UGM3:     return "\xC2\xB5g/m\xC2\xB3";
        case HU_PPM:      return "ppm";
        case HU_USCM:     return "\xC2\xB5S/cm";
        case HU_MM:       return "mm";
        case HU_KPA:      return "kPa";
        case HU_BFT:      return "Bft";
        case HU_KIB:      return "KiB";
        case HU_RPM:      return "rpm";
        case HU_GM3:      return "g/m\xC2\xB3";
        default:          return nullptr;
    }
}

void haTemplate(char* out, size_t len, HaTpl t, const char* field)
{
    const char* dot = strchr(field, '.');
    const int pl = dot ? (int)(dot - field) : (int)strlen(field);
    switch (t) {
        case HT_NESTED:   // an attribute of an undefined parent would be a template error in HA
            snprintf(out, len, "{{ (value_json.%.*s | default({})).%s | default(None) }}", pl, field, dot ? dot + 1 : "");
            break;
        case HT_FLAG:
            snprintf(out, len, "{{ 'ON' if value_json.%.*s is defined and value_json.%s else 'OFF' }}", pl, field, field);
            break;
        default:
            snprintf(out, len, "{{ value_json.%s | default(None) }}", field);
            break;
    }
}

namespace {
constexpr const char* M = "measurement";
constexpr const char* TI = "total_increasing";   // a counter / a sum restarting at 0 (a decrease = a new cycle; "total" would need last_reset)
}

// The node's values. Station rows take their key and field from out_names.h; the rest are the board's sensors and the I/O block.
const HaNodeEntity HA_NODE[] = {
    // wind: the PCB anemometer, or a wireless group seen (ha_groups.h)
    { SK_DIR,            nullptr, nullptr, "Wind Direction",           HU_DEG,      nullptr,     nullptr, HT_PLAIN, HC_WIND },
    { SK_WIND,           nullptr, nullptr, "Wind Speed",               HU_WIND,     "wind_speed", M,      HT_PLAIN, HC_WIND },
    { SK_GUST,           nullptr, nullptr, "Wind Gust",                HU_WIND,     "wind_speed", M,      HT_PLAIN, HC_WIND },
    { SK_GUST_MAX_TODAY, nullptr, nullptr, "Gust Max Today",           HU_WIND,     "wind_speed", M,      HT_PLAIN, HC_WIND },
    { SK_DIR_TEXT,       nullptr, nullptr, "Wind Direction (compass)", HU_NONE,     nullptr,     nullptr, HT_PLAIN, HC_WIND },
    { SK_WIND_10M,       nullptr, nullptr, "Wind Speed (10 min)",      HU_WIND,     "wind_speed", M,      HT_PLAIN, HC_WIND },
    { SK_GUST_10M,       nullptr, nullptr, "Wind Gust (10 min)",       HU_WIND,     "wind_speed", M,      HT_PLAIN, HC_WIND },
    { SK_DIR_10M,        nullptr, nullptr, "Wind Direction (10 min)",  HU_DEG,      nullptr,     nullptr, HT_PLAIN, HC_WIND },
    { SK_BFT,            nullptr, nullptr, "Beaufort",                 HU_BFT,      nullptr,     M,       HT_PLAIN, HC_WIND },
    { SK_WIND_RUN_TODAY, nullptr, nullptr, "Wind Run Today",           HU_KMMI,     "distance",  TI,      HT_PLAIN, HC_WIND },
    // rain
    { SK_RAIN_RATE,      nullptr, nullptr, "Rain Rate",                HU_RAINRATE, "precipitation_intensity", M, HT_PLAIN, HC_RAIN },
    { SK_RAIN,           nullptr, nullptr, "Rain (cycle)",             HU_RAIN,     "precipitation", M,   HT_PLAIN, HC_RAIN },
    { SK_RAIN_TOTAL,     nullptr, nullptr, "Rain Since Start",         HU_RAIN,     "precipitation", TI,  HT_PLAIN, HC_RAIN },
    { SK_RAIN_1H,        nullptr, nullptr, "Rain Last Hour",           HU_RAIN,     "precipitation", M,   HT_PLAIN, HC_RAIN },
    { SK_RAIN_24H,       nullptr, nullptr, "Rain Last 24 h",           HU_RAIN,     "precipitation", M,   HT_PLAIN, HC_RAIN },
    { SK_RAIN_DAY,       nullptr, nullptr, "Rain Today",               HU_RAIN,     "precipitation", TI,  HT_PLAIN, HC_RAIN },
    { SK_RAIN_YESTERDAY, nullptr, nullptr, "Rain Yesterday",           HU_RAIN,     "precipitation", M,   HT_PLAIN, HC_RAIN },
    { SK_RAIN_WEEK,      nullptr, nullptr, "Rain This Week",           HU_RAIN,     "precipitation", TI,  HT_PLAIN, HC_RAIN },
    { SK_RAIN_MONTH,     nullptr, nullptr, "Rain This Month",          HU_RAIN,     "precipitation", TI,  HT_PLAIN, HC_RAIN },
    { SK_RAIN_YEAR,      nullptr, nullptr, "Rain This Year",           HU_RAIN,     "precipitation", TI,  HT_PLAIN, HC_RAIN },
    { SK_LAST_RAIN,      nullptr, nullptr, "Last Rain",                HU_NONE,     "timestamp", nullptr, HT_PLAIN, HC_RAIN },
    { SK_RAIN_EVENT,     nullptr, nullptr, "Rain Event",               HU_RAIN,     "precipitation", M,   HT_PLAIN, HC_RAIN },
    { SK_RAIN_EVENT_START, nullptr, nullptr, "Rain Event Start",       HU_NONE,     "timestamp", nullptr, HT_PLAIN, HC_RAIN },
    // air: the board's air sensors or the wireless groups seen
    { SK_TEMP,           nullptr, nullptr, "Temperature",              HU_TEMP,     "temperature", M,     HT_PLAIN, HC_TEMP },
    { SK_TEMP_MIN_TODAY, nullptr, nullptr, "Temperature Min Today",    HU_TEMP,     "temperature", M,     HT_PLAIN, HC_TEMP },
    { SK_TEMP_MAX_TODAY, nullptr, nullptr, "Temperature Max Today",    HU_TEMP,     "temperature", M,     HT_PLAIN, HC_TEMP },
    { SK_FEELS,          nullptr, nullptr, "Feels Like",               HU_TEMP,     "temperature", M,     HT_PLAIN, HC_TEMP },
    { SK_TEMP_TREND,     nullptr, nullptr, "Temperature Change (1 h)", HU_TDELTA,   nullptr,     M,       HT_PLAIN, HC_TEMP },
    { SK_WARN_FROST,     nullptr, nullptr, "Frost",                    HU_NONE,     "cold",      nullptr, HT_FLAG,  HC_TEMP },
    { SK_HUM,            nullptr, nullptr, "Humidity",                 HU_PCT,      "humidity",  M,       HT_PLAIN, HC_HUM },
    { SK_DEW,            nullptr, nullptr, "Dew Point",                HU_TEMP,     "temperature", M,     HT_PLAIN, HC_HUM },
    { SK_VPD,            nullptr, nullptr, "Vapour Pressure Deficit",  HU_KPA,      "pressure",  M,       HT_PLAIN, HC_HUM },
    { SK_CLOUDBASE,      nullptr, nullptr, "Cloud Base",               HU_MFT,      "distance",  M,       HT_PLAIN, HC_HUM },
    { SK_ABSHUM,         nullptr, nullptr, "Absolute Humidity",        HU_GM3,      nullptr,     M,       HT_PLAIN, HC_HUM },
    { SK_WARN_FOG,       nullptr, nullptr, "Fog / Dew",                HU_NONE,     "moisture",  nullptr, HT_FLAG,  HC_HUM },
    { SK_WARN_SULTRY,    nullptr, nullptr, "Sultry",                   HU_NONE,     "heat",      nullptr, HT_FLAG,  HC_HUM },
    { SK_PRESS,          nullptr, nullptr, "Pressure (absolute)",      HU_PRESS,    "pressure",  M,       HT_PLAIN, HC_PRESS },
    { SK_QNH,            nullptr, nullptr, "Pressure (QNH)",           HU_PRESS,    "pressure",  M,       HT_PLAIN, HC_PRESS },   // QFF: ha_discovery.cpp
    { SK_PTEND3H,        nullptr, nullptr, "Pressure Change (3 h)",    HU_PRESS,    nullptr,     M,       HT_PLAIN, HC_PRESS },
    { SK_PTEND_TEXT,     nullptr, nullptr, "Pressure Tendency",        HU_NONE,     nullptr,     nullptr, HT_PLAIN, HC_PRESS },
    { SK_WEATHER_TREND,  nullptr, nullptr, "Weather Trend",            HU_NONE,     nullptr,     nullptr, HT_PLAIN, HC_PRESS },
    { SK_LUX,            nullptr, nullptr, "Illuminance",              HU_LX,       "illuminance", M,     HT_PLAIN, HC_LIGHT },
    { SK_SUN_TODAY,      nullptr, nullptr, "Sunshine Today",           HU_MIN,      "duration",  TI,      HT_PLAIN, HC_LIGHT },
    { SK_SUN_YESTERDAY,  nullptr, nullptr, "Sunshine Yesterday",       HU_MIN,      "duration",  M,       HT_PLAIN, HC_LIGHT },
    { SK_UV,             nullptr, nullptr, "UV Index",                 HU_UV,       nullptr,     M,       HT_PLAIN, HC_UV },
    // ET0 (FAO-56): needs a solar radiation sensor (the light source's W/m2); not precipitation, so no device class
    { SK_ET0_RATE,       nullptr, nullptr, "Evapotranspiration ET0",   HU_RAINRATE, nullptr,     M,       HT_PLAIN, HC_LIGHT },
    { SK_ET0_DAY,        nullptr, nullptr, "Evapotranspiration ET0 Today", HU_RAIN, nullptr,     TI,      HT_PLAIN, HC_LIGHT },
    // further I2C sensors (sensors.h I2cExtra): announced once one answered since the start
    { -1, "sky_temperature",  "i2c.skyTemp",       "Sky Temperature",    HU_TEMP, "temperature",    M, HT_PLAIN, HC_SKY },
    { -1, "cloud_cover",      "i2c.cloudCoverPct", "Cloud Cover",        HU_PCT,  nullptr,          M, HT_PLAIN, HC_SKY },
    { -1, "co2",              "i2c.co2Ppm",        "CO2",                HU_PPM,  "carbon_dioxide", M, HT_PLAIN, HC_CO2 },
    { -1, "dc_voltage",       "i2c.voltageV",      "Voltage",            HU_V,    "voltage",        M, HT_PLAIN, HC_POWER },
    { -1, "dc_current",       "i2c.currentA",      "Current",            HU_A,    "current",        M, HT_PLAIN, HC_POWER },
    { -1, "dc_power",         "i2c.powerW",        "Power",              HU_W,    "power",          M, HT_PLAIN, HC_POWER },
    // the LiPo input and the V4 Full I/O block
    { -1, "battery",          "batteryVolt",       "Battery Voltage",    HU_V,    "voltage",        M, HT_PLAIN, HC_LIPO },
    { -1, "uv_sensor_volts",  "uvSensorVolts",     "UV Sensor Voltage",  HU_V,    "voltage",        M, HT_PLAIN, HC_UVIN },
    { -1, "wind2_speed",      "wind2.speed",       "Wind 2 Speed",       HU_WIND, "wind_speed",     M, HT_NESTED, HC_WIND2 },
    { -1, "wind2_gust",       "wind2.gust",        "Wind 2 Gust",        HU_WIND, "wind_speed",     M, HT_NESTED, HC_WIND2 },
    { -1, "wind2_dir",        "wind2.dirDeg",      "Wind 2 Direction",   HU_DEG,  nullptr,    nullptr, HT_NESTED, HC_WIND2DIR },
    { -1, "aux_analog",       "auxAnalogV",        "AUX Analog Input",   HU_V,    "voltage",        M, HT_PLAIN, HC_AUXAIN },
    { -1, "aux_pulses",       "auxPulses",         "AUX Pulses (cycle)", HU_NONE, nullptr,          M, HT_PLAIN, HC_AUXPULSE },
    { -1, "aux_pulses_total", "auxPulsesTotal",    "AUX Pulses Total",   HU_NONE, nullptr,         TI, HT_PLAIN, HC_AUXPULSE },
    { -1, "heater_duty",      "heater.dutyPct",    "Heater",             HU_PCT,  nullptr,          M, HT_NESTED, HC_HEATER },
    { -1, "fan_duty",         "fan.dutyPct",       "Fan",                HU_PCT,  nullptr,          M, HT_NESTED, HC_FAN },
    { -1, "fan_rpm",          "fan.rpm",           "Fan Speed",          HU_RPM,  nullptr,          M, HT_NESTED, HC_TACHO },
    { -1, "victron_battery_v", "victron.batteryV",  "Victron Battery Voltage", HU_V,   "voltage",  M, HT_NESTED, HC_VICTRON },
    { -1, "victron_battery_a", "victron.batteryA",  "Victron Battery Current", HU_A,   "current",  M, HT_NESTED, HC_VICTRON },
    { -1, "victron_pv_w",     "victron.pvW",       "Victron PV Power",   HU_W,    "power",          M, HT_NESTED, HC_VICTRON },
    { -1, "victron_yield_today", "victron.yieldTodayKWh", "Victron Yield Today", HU_KWH, "energy", TI, HT_NESTED, HC_VICTRON },
    { -1, "victron_soc",      "victron.socPct",    "Victron State of Charge", HU_PCT, "battery",    M, HT_NESTED, HC_VICTRON },
    { -1, "victron_load_a",   "victron.loadA",     "Victron Load Current", HU_A,  "current",        M, HT_NESTED, HC_VICTRON },
};
const int HA_NODE_COUNT = (int)(sizeof(HA_NODE) / sizeof(HA_NODE[0]));

const HaNodeEntity HA_SYSTEM[] = {
    { -1, "cpu_temp",          "cpuTemp",                 "CPU Temperature",   HU_TEMP, "temperature", M,  HT_PLAIN,  HC_ALWAYS },
    { -1, "reset_reason",      "resetReason",             "Last Restart",      HU_NONE, nullptr, nullptr, HT_PLAIN,  HC_ALWAYS },
    { -1, "free_heap",         "freeHeapKiB",             "Free Heap",         HU_KIB,  nullptr,       M,  HT_PLAIN,  HC_DEBUG },
    { -1, "uptime",            "uptimeH",                 "Uptime",            HU_H,    nullptr,       TI, HT_PLAIN,  HC_DEBUG },
    { -1, "cycle",             "cycle",                   "Cycle Counter",     HU_NONE, nullptr,       TI, HT_PLAIN,  HC_DEBUG },
    // sun / moon (astro.h): /api/data "astro", left out until the clock is set
    { -1, "sunrise",           "astro.sunrise",           "Sunrise",           HU_NONE, "timestamp", nullptr, HT_NESTED, HC_ASTRO },
    { -1, "sunset",            "astro.sunset",            "Sunset",            HU_NONE, "timestamp", nullptr, HT_NESTED, HC_ASTRO },
    { -1, "moonrise",          "astro.moonrise",          "Moonrise",          HU_NONE, "timestamp", nullptr, HT_NESTED, HC_ASTRO },
    { -1, "moonset",           "astro.moonset",           "Moonset",           HU_NONE, "timestamp", nullptr, HT_NESTED, HC_ASTRO },
    { -1, "moon_phase",        "astro.moonPhase",         "Moon Phase",        HU_NONE, nullptr, nullptr, HT_NESTED, HC_ASTRO },
    { -1, "moon_illumination", "astro.moonIlluminationPct", "Moon Illumination", HU_PCT, nullptr,      M,  HT_NESTED, HC_ASTRO },
    { -1, "send_fail_count",   "status.sendFailCount",    "Send Fail Count",   HU_NONE, nullptr,       M,  HT_NESTED, HC_ALWAYS },
};
const int HA_SYSTEM_COUNT = (int)(sizeof(HA_SYSTEM) / sizeof(HA_SYSTEM[0]));

const char* haNodeKey(const HaNodeEntity& e)
{
    return e.row >= 0 ? onName(OB_HA, OCL_STATION, COMP_STATION[e.row].key) : e.key;
}
const char* haNodeField(const HaNodeEntity& e)
{
    return e.row >= 0 ? onName(OB_MQTT, OCL_STATION, COMP_STATION[e.row].key) : e.field;
}

void haUniqueKey(char* out, size_t len, HaIdKind kind, const char* clientId, const char* internalId, const char* key)
{
    switch (kind) {
        case HID_NODE: snprintf(out, len, "%s_%s", clientId, key); break;
        case HID_RF:   snprintf(out, len, "%s_rf_%s_%s", clientId, internalId, key); break;
        default:       snprintf(out, len, "%s_val_%s_%s", clientId, internalId, key); break;
    }
}

uint32_t haIdHash(const char* s) { return fnv1aStr(s); }
