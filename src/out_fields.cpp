#include "out_fields.h"
#include "station_table.h"
#include "weewx_free.h"
#include "weewx_rec.h"
#include <string.h>

const char* const OF_TARGET_KEYS[OFT_COUNT] = { "awekas", "wu", "wcloud", "wnetpro", "windy", "osem", "wow", "cwop", "ecowitt1", "ecowitt2", "lorawan", "weewx", "hwa", "cmx1", "cmx2" };

int ofTargetByKey(const char* key)
{
    for (int i = 0; key && i < OFT_COUNT; i++) if (!strcmp(key, OF_TARGET_KEYS[i])) return i;
    return -1;
}

namespace {

constexpr uint32_t QT = ofQ(VQ_TEMPERATURE), QH = ofQ(VQ_HUMIDITY), QP = ofQ(VQ_PRESSURE), QW = ofQ(VQ_WIND_SPEED), QR = ofQ(VQ_PRECIPITATION),
                   QRR = ofQ(VQ_PRECIPITATION_RATE), QUV = ofQ(VQ_UV_INDEX), QL = ofQ(VQ_ILLUMINANCE), QN = ofQ(VQ_NUMBER),
                   QPCT = ofQ(VQ_PERCENT) | ofQ(VQ_HUMIDITY) | ofQ(VQ_SOIL_MOISTURE) | ofQ(VQ_NUMBER), QPM = ofQ(VQ_PM);

// A row: id, wire, quantities, kind, default, Auto rule, ordinal, window of a sensor value, flags.
#define F_ST(id, wire, q, kind, st, win)        { id, wire, q, kind, "station." st, OA_STATION, 0, win, 0 }
#define F_AUTO(id, wire, q, rule, n, win, fl)   { id, wire, q, VKIND_MEASUREMENT, "auto", rule, n, win, fl }
#define F_OFF(id, wire, q)                      { id, wire, q, VKIND_MEASUREMENT, "", OA_NONE, 0, OWN_LAST, 0 }

#define M VKIND_MEASUREMENT
#define WS VKIND_WIND_SPEED
#define DIR VKIND_DIRECTION

// The extra values in the order of the old slots (taken as they are at the end of the window, like before); each target lists the ones it has a parameter for.
#define X_INDOOR_T(w)  F_OFF("indoor_temp", w, QT)
#define X_INDOOR_H(w)  F_OFF("indoor_hum", w, QH)
#define X_SOIL(n, w)   F_AUTO("soil_temp" #n, w, QT, OA_SOIL, n - 1, OWN_LAST, 0)
#define X_HUM(n, w)    F_OFF("hum" #n, w, QH)
#define X_MOIST(n, w)  F_AUTO("moist" #n, w, QPCT, OA_MOIST, n - 1, OWN_LAST, 0)
#define X_LEAF(n, w)   F_AUTO("leaf" #n, w, QPCT, OA_LEAF, n - 1, OWN_LAST, 0)
#define X_PM(id, w)    F_AUTO(id, w, QPM | QN, OA_AIR, 0, OWN_LAST, 0)

const OfField AWEKAS_FIELDS[] = {
    F_ST("temp", "temperature", QT, M, "temp", OWN_MEAN),
    F_ST("hum", "humidity", QH, M, "hum", OWN_MEAN),
    F_ST("press", "pressure", QP, M, "qnh", OWN_MEAN),
    F_ST("rain_day", "rain today", QR, M, "rain.today", OWN_LAST),
    F_ST("rain_rate", "rain rate", QRR, M, "rain.rate", OWN_MEAN),
    F_ST("wind", "wind speed", QW, WS, "wind.avg10m", OWN_MEAN),
    F_ST("gust", "wind gust", QW, WS, "wind.gust10m", OWN_MAX),
    F_ST("dir", "wind direction", QN, DIR, "dir.avg10m", OWN_VECTOR),
    F_ST("tendency", "pressure tendency", QP, M, "qnh.trend3h", OWN_LAST),
    F_ST("solar", "solar radiation", QN, M, "solar", OWN_LAST),
    F_ST("uv", "UV index", QUV, M, "uv", OWN_LAST),
    F_ST("lux", "brightness", QL, M, "lux", OWN_LAST),
    F_ST("sunshine", "sunshine today", QN, M, "sun.today", OWN_LAST),
    // the LDS01 air gap (radio key "dist", a plain number in mm - not a length in m like station.cloudbase): OFF_SNOW makes it cm of snow
    F_AUTO("snow", "snow height", QN, OA_SNOW, 0, OWN_LAST, OFF_SNOW),
    X_INDOOR_T("indoortemp"), X_INDOOR_H("indoorhumidity"),
    X_SOIL(1, "soiltemp1"), X_SOIL(2, "soiltemp2"), X_SOIL(3, "soiltemp3"), X_SOIL(4, "soiltemp4"),
    X_HUM(1, "hum1"), X_HUM(2, "hum2"), X_HUM(3, "hum3"), X_HUM(4, "hum4"),
    X_MOIST(1, "soilmoisture1"), X_MOIST(2, "soilmoisture2"), X_MOIST(3, "soilmoisture3"), X_MOIST(4, "soilmoisture4"),
    X_LEAF(1, "leafwetness1"), X_LEAF(2, "leafwetness2"),
    X_PM("pm1", "AqPM1"), X_PM("pm25", "AqPM2.5"), X_PM("pm10", "AqPM10"),
};

// Weather Underground and Wetternetzwerk.pro speak the same protocol: one list.
#define WU_LIKE \
    F_ST("temp", "tempf", QT, M, "temp", OWN_MEAN), \
    F_ST("hum", "humidity", QH, M, "hum", OWN_MEAN), \
    F_ST("dew", "dewptf", QT, M, "dew", OWN_MEAN), \
    F_ST("press", "baromin", QP, M, "qnh", OWN_MEAN), \
    F_ST("rain_day", "dailyrainin", QR, M, "rain.today", OWN_LAST), \
    F_ST("rain_1h", "rainin", QR, M, "rain.1h", OWN_LAST), \
    F_ST("wind", "windspeedmph", QW, WS, "wind.avg10m", OWN_MEAN), \
    F_ST("gust", "windgustmph", QW, WS, "wind.gust10m", OWN_MAX), \
    F_ST("dir", "winddir", QN, DIR, "dir.avg10m", OWN_VECTOR), \
    F_ST("uv", "UV", QUV, M, "uv", OWN_LAST), \
    X_INDOOR_T("indoortempf"), X_INDOOR_H("indoorhumidity"), \
    X_SOIL(1, "soiltempf"), X_SOIL(2, "soiltemp2f"), X_SOIL(3, "soiltemp3f"), X_SOIL(4, "soiltemp4f"), \
    X_MOIST(1, "soilmoisture"), X_MOIST(2, "soilmoisture2"), X_MOIST(3, "soilmoisture3"), X_MOIST(4, "soilmoisture4"), \
    X_LEAF(1, "leafwetness"), X_LEAF(2, "leafwetness2"), \
    X_PM("pm25", "AqPM2.5"), X_PM("pm10", "AqPM10")
const OfField WU_FIELDS[] = { WU_LIKE };
const OfField WNETPRO_FIELDS[] = { WU_LIKE };

// HetWeerActueel: Weather Underground's request plus solar radiation, grass temperature (temp5f) and the rain of the week / month /
// year (hwaportal.nl; the request builder wxHwaUrl). The grass temperature has no Auto and no default: the user picks the sensor.
const OfField HWA_FIELDS[] = {
    WU_LIKE,
    F_ST("solar", "solarradiation", QN, M, "solar", OWN_LAST),
    F_ST("rain_week", "weeklyrainin", QR, M, "rain.week", OWN_LAST),
    F_ST("rain_month", "monthlyrainin", QR, M, "rain.month", OWN_LAST),
    F_ST("rain_year", "yearlyrainin", QR, M, "rain.year", OWN_LAST),
    F_OFF("grass_temp", "temp5f", QT),
};

const OfField WCLOUD_FIELDS[] = {
    F_ST("temp", "temp", QT, M, "temp", OWN_MEAN),
    F_ST("hum", "hum", QH, M, "hum", OWN_MEAN),
    F_ST("dew", "dew", QT, M, "dew", OWN_MEAN),
    F_ST("press", "bar", QP, M, "qnh", OWN_MEAN),
    F_ST("rain_day", "rain", QR, M, "rain.today", OWN_LAST),
    F_ST("rain_rate", "rainrate", QRR, M, "rain.rate", OWN_MEAN),
    F_ST("wind", "wspd", QW, WS, "wind.avg10m", OWN_MEAN),
    F_ST("gust", "wspdhi", QW, WS, "wind.gust10m", OWN_MAX),
    F_ST("dir", "wdir", QN, DIR, "dir.avg10m", OWN_VECTOR),
    F_ST("uv", "uvi", QUV, M, "uv", OWN_LAST),
    X_INDOOR_T("tempin"), X_INDOOR_H("humin"),
    X_PM("pm25", "pm25"), X_PM("pm10", "pm10"),
};

const OfField WINDY_FIELDS[] = {
    F_ST("temp", "temp", QT, M, "temp", OWN_MEAN),
    F_ST("hum", "humidity", QH, M, "hum", OWN_MEAN),
    F_ST("dew", "dewpoint", QT, M, "dew", OWN_MEAN),
    F_ST("press", "pressure", QP, M, "qnh", OWN_MEAN),
    F_ST("rain_1h", "precip", QR, M, "rain.1h", OWN_LAST),
    F_ST("wind", "wind", QW, WS, "wind.avg10m", OWN_MEAN),
    F_ST("gust", "gust", QW, WS, "wind.gust10m", OWN_MAX),
    F_ST("dir", "winddir", QN, DIR, "dir.avg10m", OWN_VECTOR),
    F_ST("uv", "uv", QUV, M, "uv", OWN_LAST),
};

// openSenseMap: the "key=sensorId" list of the settings names these fields.
const OfField OSEM_FIELDS[] = {
    F_ST("temp", "temp", QT, M, "temp", OWN_MEAN),
    F_ST("hum", "hum", QH, M, "hum", OWN_MEAN),
    F_ST("dew", "dew", QT, M, "dew", OWN_MEAN),
    F_ST("press", "press", QP, M, "qnh", OWN_MEAN),
    F_ST("rain_1h", "rain", QR, M, "rain.1h", OWN_LAST),
    F_ST("rain_day", "rainday", QR, M, "rain.today", OWN_LAST),
    F_ST("wind", "wind", QW, WS, "wind.avg10m", OWN_MEAN),
    F_ST("gust", "gust", QW, WS, "wind.gust10m", OWN_MAX),
    F_ST("dir", "dir", QN, DIR, "dir.avg10m", OWN_VECTOR),
    F_ST("uv", "uv", QUV, M, "uv", OWN_LAST),
    F_ST("lux", "lux", QL, M, "lux", OWN_LAST),
};

const OfField WOW_FIELDS[] = {
    F_ST("temp", "tempf", QT, M, "temp", OWN_MEAN),
    F_ST("hum", "humidity", QH, M, "hum", OWN_MEAN),
    F_ST("dew", "dewptf", QT, M, "dew", OWN_MEAN),
    F_ST("press", "baromin", QP, M, "qnh", OWN_MEAN),
    F_ST("rain_day", "dailyrainin", QR, M, "rain.today", OWN_LAST),
    F_ST("wind", "windspeedmph", QW, WS, "wind.avg10m", OWN_MEAN),
    F_ST("gust", "windgustmph", QW, WS, "wind.gust10m", OWN_MAX),
    F_ST("dir", "winddir", QN, DIR, "dir.avg10m", OWN_VECTOR),
};

// CWOP's APRS packet: wind, temperature, rain (last hour, 24 h, since midnight), humidity, pressure.
const OfField CWOP_FIELDS[] = {
    F_ST("temp", "t", QT, M, "temp", OWN_MEAN),
    F_ST("hum", "h", QH, M, "hum", OWN_MEAN),
    F_ST("press", "b", QP, M, "qnh", OWN_MEAN),
    F_ST("rain_1h", "r", QR, M, "rain.1h", OWN_LAST),
    F_ST("rain_24h", "p", QR, M, "rain.24h", OWN_LAST),
    F_ST("rain_day", "P", QR, M, "rain.today", OWN_LAST),
    F_ST("wind", "sss", QW, WS, "wind.avg10m", OWN_MEAN),
    F_ST("gust", "g", QW, WS, "wind.gust10m", OWN_MAX),
    F_ST("dir", "ddd", QN, DIR, "dir.avg10m", OWN_VECTOR),
};

// The Ecowitt protocol (a custom upload's body): imperial on the wire, the references are metric like everywhere. Wind,
// gust and direction now (like a gateway, not the 10-min values): the receivers (CumulusMX, WeeWX, HA) average themselves.
#define ECOWITT_FIELDS_LIST \
    F_ST("temp", "tempf", QT, M, "temp", OWN_MEAN), \
    F_ST("hum", "humidity", QH, M, "hum", OWN_MEAN), \
    F_ST("press", "baromrelin", QP, M, "qnh", OWN_MEAN), \
    F_ST("press_abs", "baromabsin", QP, M, "press", OWN_MEAN), \
    F_ST("wind", "windspeedmph", QW, WS, "wind", OWN_MEAN), \
    F_ST("gust", "windgustmph", QW, WS, "gust", OWN_MAX), \
    F_ST("dir", "winddir", QN, DIR, "dir", OWN_VECTOR), \
    F_ST("gust_max", "maxdailygust", QW, WS, "gust.max_today", OWN_LAST), \
    F_ST("rain_rate", "rainratein", QRR, M, "rain.rate", OWN_MEAN), \
    F_ST("rain_1h", "hourlyrainin", QR, M, "rain.1h", OWN_LAST), \
    F_ST("rain_event", "eventrainin", QR, M, "rain_event", OWN_LAST), \
    F_ST("rain_day", "dailyrainin", QR, M, "rain.today", OWN_LAST), \
    F_ST("rain_week", "weeklyrainin", QR, M, "rain.week", OWN_LAST), \
    F_ST("rain_month", "monthlyrainin", QR, M, "rain.month", OWN_LAST), \
    F_ST("rain_year", "yearlyrainin", QR, M, "rain.year", OWN_LAST), \
    F_ST("uv", "uv", QUV, M, "uv", OWN_LAST), \
    F_ST("solar", "solarradiation", QN, M, "solar", OWN_LAST), \
    X_INDOOR_T("tempinf"), X_INDOOR_H("humidityin"), \
    X_SOIL(1, "tf_ch1"), X_SOIL(2, "tf_ch2"), X_SOIL(3, "tf_ch3"), X_SOIL(4, "tf_ch4"), \
    X_HUM(1, "humidity1"), X_HUM(2, "humidity2"), X_HUM(3, "humidity3"), X_HUM(4, "humidity4"), \
    X_MOIST(1, "soilmoisture1"), X_MOIST(2, "soilmoisture2"), X_MOIST(3, "soilmoisture3"), X_MOIST(4, "soilmoisture4"), \
    X_LEAF(1, "leafwetness_ch1"), X_LEAF(2, "leafwetness_ch2"), \
    X_PM("pm25", "pm25_ch1")
const OfField ECOWITT1_FIELDS[] = { ECOWITT_FIELDS_LIST };
const OfField ECOWITT2_FIELDS[] = { ECOWITT_FIELDS_LIST };

// The CumulusMX JSON upload (cmx_json.h; CumulusMX's "JSON" station): metric on the wire, the wire name is the field's place in the JSON.
// Wind, gust and direction are the 10-minute values (CumulusMX takes the station's own average and gust as they come). The extra
// temperature n, the extra humidity n (both entries of "extratemp") and the other arrays keep their index n: the field's number,
// so an index never moves when a sensor drops out. The rain counter is the running total since the start (0 after a power loss).
#define CMX_FIELDS_LIST \
    F_ST("temp", "temperature.outdoor", QT, M, "temp", OWN_MEAN), \
    F_ST("hum", "humidity.outdoor", QH, M, "hum", OWN_MEAN), \
    F_ST("dew", "temperature.dewpoint", QT, M, "dew", OWN_MEAN), \
    X_INDOOR_T("temperature.indoor"), X_INDOOR_H("humidity.indoor"), \
    F_ST("press", "pressure.sealevel", QP, M, "qnh", OWN_MEAN), \
    F_ST("press_abs", "pressure.absolute", QP, M, "press", OWN_MEAN), \
    F_ST("wind", "wind.speed", QW, WS, "wind.avg10m", OWN_MEAN), \
    F_ST("gust", "wind.gust10m", QW, WS, "wind.gust10m", OWN_MAX), \
    F_ST("dir", "wind.direction", QN, DIR, "dir.avg10m", OWN_VECTOR), \
    F_ST("rain_total", "rain.counter", QR, M, "rain", OWN_LAST), \
    F_ST("rain_rate", "rain.rate", QRR, M, "rain.rate", OWN_MEAN), \
    F_ST("uv", "solar.uvi", QUV, M, "uv", OWN_LAST), \
    F_ST("solar", "solar.irradiation", QN, M, "solar", OWN_LAST), \
    F_OFF("xtemp1", "extratemp[1].temperature", QT), F_OFF("xtemp2", "extratemp[2].temperature", QT), \
    F_OFF("xtemp3", "extratemp[3].temperature", QT), F_OFF("xtemp4", "extratemp[4].temperature", QT), \
    X_HUM(1, "extratemp[1].humidity"), X_HUM(2, "extratemp[2].humidity"), X_HUM(3, "extratemp[3].humidity"), X_HUM(4, "extratemp[4].humidity"), \
    X_SOIL(1, "soiltemp[1]"), X_SOIL(2, "soiltemp[2]"), X_SOIL(3, "soiltemp[3]"), X_SOIL(4, "soiltemp[4]"), \
    X_MOIST(1, "soilmoisture[1]"), X_MOIST(2, "soilmoisture[2]"), X_MOIST(3, "soilmoisture[3]"), X_MOIST(4, "soilmoisture[4]"), \
    X_LEAF(1, "leafwetness[1]"), X_LEAF(2, "leafwetness[2]"), \
    X_PM("pm25", "airquality[1].pm2p5"), X_PM("pm10", "airquality[1].pm10")
const OfField CMX1_FIELDS[] = { CMX_FIELDS_LIST };
const OfField CMX2_FIELDS[] = { CMX_FIELDS_LIST };

// The LoRaWAN payload: the slots (payload_fields.h BIN_FIELDS, cross-checked by test/firmware_outfields.cpp) and the custom fields.
// id, decoder key (shown as the wire name), quantities, kind, default `fixed`, flags.
#define LW_SLOT(id, key, q, kind) { id, key, q, kind, "fixed", OA_STATION, 0, OWN_LAST, OFF_LORA_SLOT }
#define LW_CUSTOM(n)              { "c" #n, "custom" #n, 0xFFFFFFFFu, VKIND_MEASUREMENT, "", OA_NONE, 0, OWN_LAST, OFF_LORA_CUSTOM }
constexpr uint32_t QV = ofQ(VQ_VOLTAGE), QA = ofQ(VQ_CURRENT), QE = ofQ(VQ_ENERGY) | ofQ(VQ_NUMBER);
const OfField LORAWAN_FIELDS[] = {
    LW_SLOT("wind_dir", "wind_direction_deg", QN, DIR), LW_SLOT("wind", "wind_speed_avg", QW, M), LW_SLOT("gust", "wind_gust", QW, M),
    LW_SLOT("rain_rate", "rain_rate_mmh", QRR, M), LW_SLOT("rain", "rain_cycle_mm", QR, M), LW_SLOT("rain_total", "rain_since_start_mm", QR, M),
    LW_SLOT("battery", "battery_v", QV, M), LW_SLOT("hum", "bme280_humidity_pct", QH, M),
    LW_SLOT("qnh", "bme280_pressure_qnh_hpa", QP, M), LW_SLOT("press", "bme280_pressure_abs_hpa", QP, M), LW_SLOT("temp", "bme280_temperature_c", QT, M),
    LW_SLOT("ds1", "ds18b20_0_c", QT, M), LW_SLOT("ds2", "ds18b20_1_c", QT, M), LW_SLOT("ds3", "ds18b20_2_c", QT, M),
    LW_SLOT("aux_v", "aux_analog_v", QV, M), LW_SLOT("aux_pulses", "aux_pulses", QN, M), LW_SLOT("aux_total", "aux_pulses_total", QN, M),
    LW_SLOT("fan_rpm", "fan_rpm", QN, M), LW_SLOT("ve_batt_v", "victron_battery_v", QV, M), LW_SLOT("ve_load", "victron_load_a", QA, M),
    LW_SLOT("wind2_dir", "wind2_direction_deg", QN, DIR), LW_SLOT("wind2", "wind2_speed_avg", QW, M), LW_SLOT("gust2", "wind2_gust", QW, M),
    LW_SLOT("uv_v", "uv_sensor_voltage_v", QV, M), LW_SLOT("uv", "uv_index", QUV, M), LW_SLOT("lux", "light_lux", QL, M),
    LW_SLOT("ve_batt_a", "victron_battery_a", QA, M), LW_SLOT("ve_pv_v", "victron_pv_v", QV, M), LW_SLOT("ve_pv_w", "victron_pv_w", ofQ(VQ_POWER), M),
    LW_SLOT("ve_yield", "victron_yield_today_kwh", QE, M), LW_SLOT("ve_soc", "victron_soc_pct", ofQ(VQ_PERCENT), M),
    LW_CUSTOM(1), LW_CUSTOM(2), LW_CUSTOM(3), LW_CUSTOM(4), LW_CUSTOM(5), LW_CUSTOM(6), LW_CUSTOM(7), LW_CUSTOM(8),
};
static_assert(sizeof(LORAWAN_FIELDS) / sizeof(LORAWAN_FIELDS[0]) == LW_ROWS, "LW_SLOT_ROWS + LW_CUSTOM_ROWS rows");
static_assert(LW_ROWS <= OF_FIELDS_MAX, "OF_FIELDS_MAX");

// The WeeWX archive record (plan C9): the ids are the WeeWX 5 wview_extended column names (so the driver can use them as they are),
// the wire name is the column too; METRICWX units (degC, %, hPa, m/s, mm, mm/h, W/m2, km). One slot of weewx_rec.h per field (<= 64);
// the slot is the field's place in this table, also in the records stored on flash: new fields are appended, never inserted.
// Every rule is the field's own over the record interval (the 10-min wind and the daily totals are not used: WeeWX aggregates itself):
// mean, gust = highest, direction = vector mean, rain = the increases of the rain counter, strikes = the increases of the sensor's
// counter, strike distance = the nearest. No gust direction: the node has no direction of the gust.
#define W_ST(id, q, kind, st, win)       { id, id, q, kind, "station." st, OA_STATION, 0, win, 0 }
#define W_AUTO(id, q, rule, n, win)      { id, id, q, VKIND_MEASUREMENT, "auto", rule, n, win, 0 }
#define W_OFF(id, q)                     { id, id, q, VKIND_MEASUREMENT, "", OA_NONE, 0, OWN_MEAN, 0 }
// Sensor status (GitHub #29, docs/design/weewx-sensor-status.md): the battery (highest = a single "low" in the interval makes it low)
// and the reception rate (mean) of a radio sensor. `auto` = the sensor behind the field `src` (its index in this table, checked by
// test/firmware_outfields.cpp); the numbered ones are off until a sensor is chosen. The column is the wire name (some are too long for an id).
#define W_BAT(id, col, src)              { id, col, ofQ(VQ_NUMBER), VKIND_MEASUREMENT, "auto", OA_STATUS, src, OWN_MAX, OFF_STATUS_BATT }
#define W_RX(id, col, src)               { id, col, ofQ(VQ_PERCENT), VKIND_MEASUREMENT, "auto", OA_STATUS, src, OWN_MEAN, OFF_STATUS_RX }
#define W_BATN(id)                       { id, id, ofQ(VQ_NUMBER), VKIND_MEASUREMENT, "", OA_NONE, 0, OWN_MAX, OFF_STATUS_BATT }
#define W_RXN(id)                        { id, id, ofQ(VQ_PERCENT), VKIND_MEASUREMENT, "", OA_NONE, 0, OWN_MEAN, OFF_STATUS_RX }
#define W_FREE(n)                        { "free" #n, "", 0xFFFFFFFFu, VKIND_MEASUREMENT, "", OA_NONE, 0, OWN_MEAN, OFF_WX_FREE }
constexpr uint8_t WX_F_OUTTEMP = 0, WX_F_WIND = 4, WX_F_RAIN = 7, WX_F_UV = 10;
const OfField WEEWX_FIELDS[] = {
    W_ST("outTemp", QT, M, "temp", OWN_MEAN),
    W_ST("outHumidity", QH, M, "hum", OWN_MEAN),
    W_ST("barometer", QP, M, "qnh", OWN_MEAN),
    W_ST("pressure", QP, M, "press", OWN_MEAN),
    W_ST("windSpeed", QW, WS, "wind", OWN_MEAN),
    W_ST("windGust", QW, WS, "gust", OWN_MAX),
    W_ST("windDir", QN, DIR, "dir", OWN_VECTOR),
    W_ST("rain", QR, M, "rain", OWN_COUNTER_SUM),
    W_ST("rainRate", QRR, M, "rain.rate", OWN_MEAN),
    W_ST("radiation", QN, M, "solar", OWN_MEAN),
    W_ST("UV", QUV, M, "uv", OWN_MEAN),
    W_OFF("inTemp", QT), W_OFF("inHumidity", QH),
    W_OFF("extraTemp1", QT), W_OFF("extraTemp2", QT), W_OFF("extraTemp3", QT),
    W_OFF("extraHumid1", QH), W_OFF("extraHumid2", QH), W_OFF("extraHumid3", QH),
    W_AUTO("soilTemp1", QT, OA_SOIL, 0, OWN_MEAN), W_AUTO("soilTemp2", QT, OA_SOIL, 1, OWN_MEAN),
    W_AUTO("soilTemp3", QT, OA_SOIL, 2, OWN_MEAN), W_AUTO("soilTemp4", QT, OA_SOIL, 3, OWN_MEAN),
    W_AUTO("soilMoist1", QPCT, OA_MOIST, 0, OWN_MEAN), W_AUTO("soilMoist2", QPCT, OA_MOIST, 1, OWN_MEAN),
    W_AUTO("soilMoist3", QPCT, OA_MOIST, 2, OWN_MEAN), W_AUTO("soilMoist4", QPCT, OA_MOIST, 3, OWN_MEAN),
    W_AUTO("leafWet1", QPCT, OA_LEAF, 0, OWN_MEAN), W_AUTO("leafWet2", QPCT, OA_LEAF, 1, OWN_MEAN),
    W_AUTO("pm2_5", QPM | QN, OA_AIR, 0, OWN_MEAN),
    // the ids stay below OF_ID_LEN; the WeeWX column is the wire name
    { "strikes", "lightning_strike_count", QN, M, "auto", OA_LIGHTNING, 0, OWN_COUNTER_SUM, 0 },
    { "strike_km", "lightning_distance", QN, M, "auto", OA_LIGHTNING, 0, OWN_MIN, 0 },
    W_RX("rxCheckPercent", "rxCheckPercent", WX_F_OUTTEMP), W_BAT("txBatteryStatus", "txBatteryStatus", WX_F_OUTTEMP),
    W_BAT("bat_out", "outTempBatteryStatus", WX_F_OUTTEMP), W_BAT("bat_wind", "windBatteryStatus", WX_F_WIND),
    W_BAT("bat_rain", "rainBatteryStatus", WX_F_RAIN), W_BAT("bat_uv", "uvBatteryStatus", WX_F_UV),
    W_RXN("signal1"), W_RXN("signal2"), W_RXN("signal3"), W_RXN("signal4"),
    W_RXN("signal5"), W_RXN("signal6"), W_RXN("signal7"), W_RXN("signal8"),
    W_BATN("batteryStatus1"), W_BATN("batteryStatus2"), W_BATN("batteryStatus3"), W_BATN("batteryStatus4"),
    W_BATN("batteryStatus5"), W_BATN("batteryStatus6"), W_BATN("batteryStatus7"), W_BATN("batteryStatus8"),
    // the free columns (TODO 107, weewx_free.h): the name and the rule per row are in the "wxfree" blob; the wire name is empty here.
    // New fixed columns go before them and take slots 54-63 (weewx_cfg.h wxFieldSlot).
    W_FREE(1), W_FREE(2), W_FREE(3), W_FREE(4), W_FREE(5), W_FREE(6), W_FREE(7), W_FREE(8),
    W_FREE(9), W_FREE(10), W_FREE(11), W_FREE(12), W_FREE(13), W_FREE(14), W_FREE(15), W_FREE(16),
    W_FREE(17), W_FREE(18), W_FREE(19), W_FREE(20), W_FREE(21), W_FREE(22), W_FREE(23), W_FREE(24),
};
static_assert(sizeof(WEEWX_FIELDS) / sizeof(WEEWX_FIELDS[0]) == WX_FIXED_FIELDS + WX_FREE_ROWS, "out_fields.h WX_FIXED_FIELDS, weewx_free.h WX_FREE_ROWS");
static_assert(WX_FIXED_FIELDS <= WX_FIXED_SLOTS && WX_FREE_ROWS <= WX_FREE_SLOTS, "weewx_rec.h: one slot per field");
static_assert(sizeof(WEEWX_FIELDS) / sizeof(WEEWX_FIELDS[0]) <= OF_FIELDS_MAX, "OF_FIELDS_MAX");

static_assert(sizeof(ECOWITT1_FIELDS) / sizeof(ECOWITT1_FIELDS[0]) <= 40 && sizeof(AWEKAS_FIELDS) / sizeof(AWEKAS_FIELDS[0]) <= 40,
              "wx_fields.h OF_FIELDS_MAX");
#define T(a) { a, (int)(sizeof(a) / sizeof(a[0])) }
const OfTable TABLES[OFT_COUNT] = { T(AWEKAS_FIELDS), T(WU_FIELDS), T(WCLOUD_FIELDS), T(WNETPRO_FIELDS), T(WINDY_FIELDS), T(OSEM_FIELDS),
                                    T(WOW_FIELDS), T(CWOP_FIELDS), T(ECOWITT1_FIELDS), T(ECOWITT2_FIELDS), T(LORAWAN_FIELDS), T(WEEWX_FIELDS), T(HWA_FIELDS), T(CMX1_FIELDS), T(CMX2_FIELDS) };

bool stationRefOk(const char* text)
{
    if (strncmp(text, "station.", 8)) return false;
    const StRef r = stRefParse(text + 8);
    return r.ok && ((r.row >= 0 && r.view == VW_NONE) || (r.base >= 0 && r.view != VW_NONE));   // a named row or a view of a base row
}

} // namespace

OfTable ofFields(int target) { return target >= 0 && target < OFT_COUNT ? TABLES[target] : OfTable{nullptr, 0}; }

int ofFieldIndex(int target, const char* id)
{
    const OfTable t = ofFields(target);
    for (int i = 0; id && i < t.n; i++) if (!strcmp(t.f[i].id, id)) return i;
    return -1;
}

const char* mdFieldRef(int target, const char* id)
{
    const int i = ofFieldIndex(target, id);
    return i < 0 ? nullptr : ofFields(target).f[i].def;
}

bool ofRefValid(int target, int field, const char* text)
{
    const OfTable t = ofFields(target);
    if (field < 0 || field >= t.n || !text) return false;
    if (!text[0]) return true;
    if (target == OFT_LORAWAN) {   // `fixed` for a slot, a value (no Auto, no bare sensor: there is no natural value of a sensor for a payload slot)
        if (!strcmp(text, "fixed")) return (t.f[field].flags & OFF_LORA_SLOT) != 0;
        if (stationRefOk(text)) return true;
        ValueRef r;
        return vrParse(text, r) && r.kind == VR_VALUE;
    }
    if (!strcmp(text, "auto")) return t.f[field].autoRule != OA_NONE && t.f[field].autoRule != OA_STATION;
    ValueRef r;
    if (t.f[field].flags & OFF_WX_FREE) return stationRefOk(text) || (vrParse(text, r) && r.kind == VR_VALUE);   // a value, not a bare sensor
    if (t.f[field].flags & OFF_STATUS) return vrParse(text, r) && r.kind == VR_SENSOR;   // a state of the sensor, not one of its values
    if (stationRefOk(text)) return true;
    return vrParse(text, r) && (r.kind == VR_SENSOR || r.kind == VR_VALUE);
}

const char* ofStatusRef(int target, int field, const char (*rows)[VR_TEXT_MAX])
{
    const OfTable t = ofFields(target);
    if (field < 0 || field >= t.n || !rows) return "";
    const OfField& f = t.f[field];
    if ((f.flags & OFF_STATUS) && f.autoRule == OA_STATUS && !strcmp(rows[field], "auto"))
        return f.autoN < t.n && !(t.f[f.autoN].flags & OFF_STATUS) ? rows[f.autoN] : "";
    return rows[field];
}

uint8_t ofWindowOf(int target, int field, const char* ref)
{
    const OfTable t = ofFields(target);
    if (field < 0 || field >= t.n) return OWN_LAST;
    const OfField& f = t.f[field];
    if (target == OFT_WEEWX) return f.window;
    // a station row is what the network wants as it is (the WMO 10-min wind, the daily totals): only a plain measurement
    // (temperature, humidity, pressure, rain rate) stays averaged over the upload window, as before
    if (!strncmp(ref, "station.", 8)) return f.window == OWN_MEAN && f.kind == VKIND_MEASUREMENT ? OWN_MEAN : OWN_LAST;
    return f.window;
}

const char* ofFallbackRef(int target, int field, const char* ref)
{
    const OfTable t = ofFields(target);
    if (field < 0 || field >= t.n || !ref || strcmp(ref, t.f[field].def) || strncmp(ref, "station.", 8)) return nullptr;
    // the WMO 10-minute views fall back to the cycle's value when the 10-minute window is not there (no wind yet)
    static const struct { const char* view; const char* base; } FB[] = { { "wind.avg10m", "station.wind" }, { "wind.gust10m", "station.gust" }, { "dir.avg10m", "station.dir" } };
    for (const auto& f : FB) if (!strcmp(ref + 8, f.view)) return f.base;
    return nullptr;
}

void ofRefOf(const OutRefs& t, int target, int field, char* out, size_t len)
{
    const OfTable tab = ofFields(target);
    if (!len) return;
    out[0] = '\0';
    if (field < 0 || field >= tab.n) return;
    for (int i = 0; i < t.n; i++)
        if (t.e[i].target == target && !strcmp(t.e[i].id, tab.f[field].id)) { strlcpy(out, t.e[i].ref, len); return; }
    strlcpy(out, tab.f[field].def, len);
}

bool ofSet(OutRefs& t, int target, int field, const char* text)
{
    const OfTable tab = ofFields(target);
    if (!ofRefValid(target, field, text)) return false;
    const char* id = tab.f[field].id;
    int at = -1;
    for (int i = 0; i < t.n; i++) if (t.e[i].target == target && !strcmp(t.e[i].id, id)) { at = i; break; }
    if (!strcmp(text, tab.f[field].def)) {
        if (at >= 0) { for (int i = at; i + 1 < t.n; i++) t.e[i] = t.e[i + 1]; t.n--; }
        return true;
    }
    if (at < 0) {
        if (t.n >= OF_REFS_MAX) return false;
        at = t.n++;
        t.e[at].target = (uint8_t)target;
        strlcpy(t.e[at].id, id, sizeof t.e[at].id);
    }
    strlcpy(t.e[at].ref, text, sizeof t.e[at].ref);
    return true;
}

int ofResetTarget(OutRefs& t, int target)
{
    int w = 0, removed = 0;
    for (int i = 0; i < t.n; i++) {
        if (t.e[i].target == target) { removed++; continue; }
        if (w != i) t.e[w] = t.e[i];
        w++;
    }
    t.n = w;
    return removed;
}

int ofPrune(OutRefs& t)
{
    int w = 0, dropped = 0;
    for (int i = 0; i < t.n; i++) {
        const int f = ofFieldIndex(t.e[i].target, t.e[i].id);
        if (f < 0 || !ofRefValid(t.e[i].target, f, t.e[i].ref) || !strcmp(t.e[i].ref, ofFields(t.e[i].target).f[f].def)) { dropped++; continue; }
        if (w != i) t.e[w] = t.e[i];
        w++;
    }
    t.n = w;
    return dropped;
}

size_t ofPack(const OutRefs& t, uint8_t* out, size_t len)
{
    size_t p = 3;
    if (len < p) return 0;
    out[0] = 1;
    out[1] = (uint8_t)(t.n & 0xFF);
    out[2] = (uint8_t)(t.n >> 8);
    for (int i = 0; i < t.n; i++) {
        const size_t il = strlen(t.e[i].id), rl = strlen(t.e[i].ref);
        if (p + 3 + il + rl > len) return 0;
        out[p++] = t.e[i].target;
        out[p++] = (uint8_t)il;
        memcpy(out + p, t.e[i].id, il); p += il;
        out[p++] = (uint8_t)rl;
        memcpy(out + p, t.e[i].ref, rl); p += rl;
    }
    return p;
}

bool ofUnpack(OutRefs& t, const uint8_t* in, size_t len)
{
    t.n = 0;
    if (len < 3 || in[0] != 1) return false;
    const int n = in[1] | (in[2] << 8);
    size_t p = 3;
    for (int i = 0; i < n; i++) {
        if (p + 2 > len) { t.n = 0; return false; }
        const uint8_t target = in[p++];
        const size_t il = in[p++];
        if (p + il + 1 > len) { t.n = 0; return false; }
        char id[OF_ID_LEN] = "";
        const bool idOk = il < OF_ID_LEN;
        if (idOk) { memcpy(id, in + p, il); id[il] = '\0'; }
        p += il;
        const size_t rl = in[p++];
        if (p + rl > len) { t.n = 0; return false; }
        char ref[VR_TEXT_MAX] = "";
        const bool refOk = rl < VR_TEXT_MAX;
        if (refOk) { memcpy(ref, in + p, rl); ref[rl] = '\0'; }
        p += rl;
        if (!idOk || !refOk) continue;
        const int f = ofFieldIndex(target, id);
        if (f >= 0 && ofRefValid(target, f, ref) && strcmp(ref, ofFields(target).f[f].def) && t.n < OF_REFS_MAX) {
            bool dup = false;
            for (int j = 0; j < t.n; j++) if (t.e[j].target == target && !strcmp(t.e[j].id, id)) dup = true;
            if (dup) continue;
            t.e[t.n].target = target;
            strlcpy(t.e[t.n].id, id, sizeof t.e[t.n].id);
            strlcpy(t.e[t.n].ref, ref, sizeof t.e[t.n].ref);
            t.n++;
        }
    }
    return true;
}

// The value of a sensor a bare "@iid" reference stands for: the fixed key the field is about (value_read.h RF_KEYS).
const char* ofSensorKey(int target, int field)
{
    const OfTable t = ofFields(target);
    if (field < 0 || field >= t.n) return "";
    const char* id = t.f[field].id;
    struct Map { const char* id; const char* key; };
    static const Map map[] = {
        { "temp", "temp" }, { "hum", "hum" }, { "press", "press" }, { "press_abs", "press" }, { "wind", "wind" }, { "gust", "gust" }, { "dir", "dir" },
        { "uv", "uv" }, { "lux", "lux" }, { "indoor_temp", "temp" }, { "indoor_hum", "hum" },
        { "xtemp1", "temp" }, { "xtemp2", "temp" }, { "xtemp3", "temp" }, { "xtemp4", "temp" },
        { "soil_temp1", "temp" }, { "soil_temp2", "temp" }, { "soil_temp3", "temp" }, { "soil_temp4", "temp" },
        { "hum1", "hum" }, { "hum2", "hum" }, { "hum3", "hum" }, { "hum4", "hum" },
        { "moist1", "moist" }, { "moist2", "moist" }, { "moist3", "moist" }, { "moist4", "moist" }, { "leaf1", "leaf" }, { "leaf2", "leaf" },
        { "pm1", "pm1" }, { "pm25", "pm25" }, { "pm10", "pm10" }, { "snow", "dist" },
        { "gust_max", "gust" },
        // WeeWX (the wview_extended column names)
        { "outTemp", "temp" }, { "outHumidity", "hum" }, { "barometer", "press" }, { "pressure", "press" },
        { "windSpeed", "wind" }, { "windGust", "gust" }, { "windDir", "dir" }, { "UV", "uv" },
        { "inTemp", "temp" }, { "inHumidity", "hum" }, { "extraTemp1", "temp" }, { "extraTemp2", "temp" }, { "extraTemp3", "temp" },
        { "extraHumid1", "hum" }, { "extraHumid2", "hum" }, { "extraHumid3", "hum" },
        { "soilTemp1", "temp" }, { "soilTemp2", "temp" }, { "soilTemp3", "temp" }, { "soilTemp4", "temp" },
        { "soilMoist1", "moist" }, { "soilMoist2", "moist" }, { "soilMoist3", "moist" }, { "soilMoist4", "moist" },
        { "leafWet1", "leaf" }, { "leafWet2", "leaf" }, { "pm2_5", "pm25" }, { "strikes", "strikes" }, { "strike_km", "lightning_km" },
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (!strcmp(map[i].id, id)) return map[i].key;
    return "";   // no natural value (rain totals and rates, tendency, solar, sunshine): the reference must name the value
}

bool lwIsV5(const char (*refs)[VR_TEXT_MAX])
{
    const OfTable t = ofFields(OFT_LORAWAN);
    for (int i = 0; i < t.n; i++) {
        const char* r = refs[i];
        if (t.f[i].flags & OFF_LORA_SLOT) { if (r[0] && strcmp(r, "fixed")) return true; }   // off is no remap
        else if (r[0]) return true;                                                           // a custom field is set
    }
    return false;
}
