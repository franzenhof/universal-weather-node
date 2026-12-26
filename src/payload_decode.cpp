#include "payload_decode.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {
struct Bytes {
    const uint8_t* b;
    size_t n;
    uint8_t at(size_t i) const { return i < n ? b[i] : 0; }   // like the decoder: past the end reads as 0, the length check follows
    uint16_t u16(size_t i) const { return (uint16_t)(at(i) << 8 | at(i + 1)); }
    int16_t i16(size_t i) const { return (int16_t)u16(i); }
    uint32_t u32(size_t i) const { return (uint32_t)at(i) << 24 | (uint32_t)at(i + 1) << 16 | (uint32_t)at(i + 2) << 8 | at(i + 3); }
    int32_t i32(size_t i) const { return (int32_t)u32(i); }
    uint32_t u32le(size_t i) const { return (uint32_t)at(i + 3) << 24 | (uint32_t)at(i + 2) << 16 | (uint32_t)at(i + 1) << 8 | at(i); }
};

double roundTo(double v, int decimals)
{
    double f = 1;
    for (int i = 0; i < decimals; i++) f *= 10;
    return floor(v * f + 0.5) / f;   // Math.round
}

enum { PB_WIND_DIR = 0, PB_WIND_SPEED, PB_WIND_GUST, PB_RAIN_RATE, PB_RAIN_MM, PB_RAIN_SINCE, PB_STATUS, PB_BATTERY, PB_BME_HUMIDITY, PB_BME_PRESS_QNH, PB_BME_PRESS_ABS, PB_BME_TEMP,
       PB_DS18B20_0, PB_DS18B20_1, PB_DS18B20_2, PB_DBG_CYCLE, PB_DBG_CPU_TEMP, PB_DBG_FAIL_COUNT, PB_DBG_FREE_HEAP, PB_DBG_UPTIME,
       PB_IO_STATUS, PB_AUX_AIN, PB_AUX_PULSES, PB_AUX_TOTAL, PB_OUTPUT_DUTY, PB_FAN_RPM, PB_VE_DIRECT, PB_VE_LOAD, PB_WIND2_DIR, PB_WIND2_SPEED, PB_WIND2_GUST, PB_UV,
       PB_UV_INDEX, PB_SOURCES, PB_LIGHT, PB_VE_BATT_A, PB_VE_PV_V, PB_VE_PV_W, PB_VE_CS, PB_VE_ERR, PB_VE_YIELD, PB_VE_SOC };

void decodeStatus(JsonObject o, uint8_t b)
{
    const bool imperial = (b & 0x40) != 0;
    o["bme280_present"] = (b & 0x01) != 0;
    o["bus1_has_sensors"] = (b & 0x02) != 0;
    o["send_fail_count"] = (b >> 2) & 0x0F;
    o["wind_speed_unit"] = imperial ? "mph" : ((b & 0x80) != 0 ? "m/s" : "km/h");
    o["temperature_unit"] = imperial ? "F" : "C";
    o["rain_unit"] = imperial ? "in" : "mm";
    o["rain_rate_unit"] = imperial ? "in/h" : "mm/h";
    o["pressure_unit"] = imperial ? "inHg" : "hPa";
}

void decodeIoStatus(JsonObject o, uint8_t b)
{
    o["heater_on"] = (b & 0x01) != 0;
    o["fan_on"] = (b & 0x02) != 0;
    o["fan_stalled"] = (b & 0x04) != 0;
    o["battery_low_lockout"] = (b & 0x08) != 0;
    o["vedirect_no_data"] = (b & 0x10) != 0;
}

void setChargeState(JsonObject r, uint8_t cs)
{
    r["victron_charge_state"] = cs;
    const char* t = nullptr;
    switch (cs) {
        case 0: t = "off"; break; case 2: t = "fault"; break; case 3: t = "bulk"; break; case 4: t = "absorption"; break;
        case 5: t = "float"; break; case 7: t = "equalize"; break; case 245: t = "starting up"; break;
        case 247: t = "auto equalize"; break; case 252: t = "external control"; break;
        default: break;
    }
    if (t) r["victron_charge_state_text"] = t;
}

void decodeSources(JsonObject r, uint16_t v)
{
    static const char* const names[] = { "temp_humidity", "wind", "rain", "uv", "light", "pressure" };
    static const char* const kinds[] = { "none", "board", "wireless", "unknown" };
    JsonObject s = r["sources"].to<JsonObject>();
    for (int g = 0; g < 6; g++) s[names[g]] = kinds[(v >> (2 * g)) & 3];
    r["wireless_battery_low"] = (v & 0x8000) != 0;
}

// what a custom field's quantity code means on air (decoder.js UWN_QUANTITIES)
struct Quantity { const char* key; const char* unit; int exp10; int mul; bool isSigned; };
const Quantity QUANTITIES[] = {
    { "number", "", 2, 1, true }, { "temperature", "\xC2\xB0" "C", 1, 1, true }, { "humidity", "%", 1, 1, false }, { "pressure", "hPa", 1, 1, false },
    { "voltage", "V", 2, 1, true }, { "current", "A", 2, 1, true }, { "power", "W", 0, 1, true }, { "soil_moisture", "%", 1, 1, false },
    { "co2", "ppm", 0, 1, false }, { "pm", "\xC2\xB5g/m\xC2\xB3", 1, 1, false }, { "illuminance", "lx", 0, 2, false }, { "percent", "%", 1, 1, true },
    { "wind_speed", "m/s", 2, 1, false }, { "distance", "m", 2, 1, true }, { "absolute_humidity", "g/m\xC2\xB3", 2, 1, false }, { "vpd", "kPa", 2, 1, false },
    { "precipitation", "mm", 1, 1, false }, { "precipitation_rate", "mm/h", 2, 1, false }, { "uv_index", "", 1, 1, false }, { "energy", "kWh", 3, 1, false },
    { "temp_delta", "K", 1, 1, true },
};
const int QUANTITY_COUNT = (int)(sizeof(QUANTITIES) / sizeof(QUANTITIES[0]));

// the custom part of a version 5 payload from byte i; false = truncated
bool parseCustom(const Bytes& b, size_t& i, JsonObject result)
{
    const uint8_t cmask = b.at(i++);
    for (int n = 0; n < 8; n++) {
        if (!((cmask >> n) & 1)) continue;
        if (i >= b.n) return false;
        const uint8_t code = b.at(i++);
        const bool wide = (code & 0x80) != 0;
        const int qi = code & 0x7F;
        const size_t size = wide ? 4 : 2;
        if (i + size > b.n) return false;
        const Quantity* q = qi < QUANTITY_COUNT ? &QUANTITIES[qi] : nullptr;
        double raw;
        if (wide) raw = (q && q->isSigned) ? (double)b.i32(i) : (double)b.u32(i);
        else      raw = (q && q->isSigned) ? (double)b.i16(i) : (double)b.u16(i);
        i += size;
        char key[12];
        snprintf(key, sizeof key, "custom%d", n + 1);
        JsonObject c = result[key].to<JsonObject>();
        if (q) {
            double div = 1;
            for (int e = 0; e < q->exp10; e++) div *= 10;
            c["quantity"] = q->key;
            c["unit"] = q->unit;
            c["value"] = raw * q->mul / div;
        } else {
            char qs[16];
            snprintf(qs, sizeof qs, "code_%d", qi);   // a newer firmware's quantity
            c["quantity"] = qs;
            c["unit"] = "";
            c["value"] = raw;
        }
    }
    return true;
}
} // namespace

bool plDecodeBinary(const uint8_t* bytes, size_t len, JsonObject result, const char** error)
{
    static char versionError[64];
    const Bytes b = { bytes, len };
    const char* dummy;
    if (!error) error = &dummy;
    *error = nullptr;
    const uint8_t version = b.at(0);
    if (!len || version < 1 || version > 5) {
        snprintf(versionError, sizeof versionError, "unsupported binary protocol version %u (expected 1 to 5)", (unsigned)version);
        *error = versionError;
        return false;
    }
    result["proto_version"] = version;
    bool bits[96] = {};
    int nbits = 0;
    size_t i;
    if (version >= 4) {
        i = 1;
        bool more = true;
        while (more) {
            if (i >= len || nbits + 7 > (int)sizeof(bits)) { *error = "truncated binary payload header"; return false; }
            const uint8_t mb = b.at(i++);
            for (int k = 0; k < 7; k++) bits[nbits++] = (mb >> k) & 1;
            more = (mb & 0x80) != 0;
        }
    } else {
        if (len < 5) { *error = "truncated binary payload header"; return false; }
        const uint32_t mask = b.u32le(1);
        for (int k = 0; k < 32; k++) bits[nbits++] = (mask >> k) & 1;
        i = 5;
    }
    const bool v4 = version >= 4;
    auto has = [&](int bit) { return bit < nbits && bits[bit]; };

    bool haveRainCycle = false, haveRainSince = false, havePressQnh = false, havePressAbs = false;
    uint32_t rainCycleRaw = 0, rainSinceRaw = 0, pressQnhRaw = 0, pressAbsRaw = 0;

    if (has(PB_WIND_DIR))       { result["wind_direction_deg"] = b.u16(i); i += 2; }
    if (has(PB_WIND_SPEED))     { result["wind_speed_avg"] = b.i16(i) / 100.0; i += 2; }
    if (has(PB_WIND_GUST))      { result["wind_gust"] = b.i16(i) / 100.0; i += 2; }
    if (has(PB_RAIN_RATE))      { result["rain_rate_mmh"] = b.i16(i) / 100.0; i += 2; }
    if (has(PB_RAIN_MM))        { rainCycleRaw = b.u16(i); haveRainCycle = true; i += 2; }
    if (has(PB_RAIN_SINCE)) {
        if (version >= 2) { rainSinceRaw = b.u32(i); i += 4; }
        else              { rainSinceRaw = b.u16(i); i += 2; }
        haveRainSince = true;
    }
    if (has(PB_STATUS))         { decodeStatus(result["status"].to<JsonObject>(), b.at(i)); i += 1; }
    if (has(PB_BATTERY))        { result["battery_v"] = b.u16(i) / 100.0; i += 2; }
    if (has(PB_BME_HUMIDITY))   { result["bme280_humidity_pct"] = b.at(i) / 2.0; i += 1; }
    if (has(PB_BME_PRESS_QNH))  { pressQnhRaw = b.u16(i); havePressQnh = true; i += 2; }
    if (has(PB_BME_PRESS_ABS))  { pressAbsRaw = b.u16(i); havePressAbs = true; i += 2; }
    if (has(PB_BME_TEMP))       { result["bme280_temperature_c"] = b.i16(i) / 10.0; i += 2; }
    if (has(PB_DS18B20_0))      { result["ds18b20_0_c"] = b.i16(i) / 10.0; i += 2; }
    if (has(PB_DS18B20_1))      { result["ds18b20_1_c"] = b.i16(i) / 10.0; i += 2; }
    if (has(PB_DS18B20_2))      { result["ds18b20_2_c"] = b.i16(i) / 10.0; i += 2; }
    if (has(PB_DBG_CYCLE))      { result["debug_cycle_counter"] = b.at(i); i += 1; }
    if (has(PB_DBG_CPU_TEMP))   { result["debug_cpu_temperature_c"] = b.i16(i) / 10.0; i += 2; }
    if (has(PB_DBG_FAIL_COUNT)) { result["debug_send_fail_count"] = b.at(i); i += 1; }
    if (has(PB_DBG_FREE_HEAP))  { result["debug_free_heap_kib"] = b.u16(i); i += 2; }
    if (has(PB_DBG_UPTIME))     { result["debug_uptime_h"] = b.u16(i) / 10.0; i += 2; }
    if (has(PB_IO_STATUS))      { decodeIoStatus(result["io_status"].to<JsonObject>(), b.at(i)); i += 1; }
    if (has(PB_AUX_AIN))        { result["aux_analog_v"] = b.u16(i) / 1000.0; i += 2; }
    if (has(PB_AUX_PULSES))     { result["aux_pulses"] = b.u16(i); i += 2; }
    if (has(PB_AUX_TOTAL))      { result["aux_pulses_total"] = b.u32(i); i += 4; }
    if (has(PB_OUTPUT_DUTY))    { result["heater_duty_pct"] = b.at(i); result["fan_duty_pct"] = b.at(i + 1); i += 2; }
    if (has(PB_FAN_RPM))        { result["fan_rpm"] = b.u16(i); i += 2; }
    if (v4 && has(PB_VE_DIRECT)) { result["victron_battery_v"] = b.u16(i) / 100.0; i += 2; }
    else if (has(PB_VE_DIRECT)) {
        // fields the device does not send are marked 0xFFFF / 0x8000 / 0xFF
        const uint16_t bv = b.u16(i), ba = b.u16(i + 2), pv = b.u16(i + 4), pw = b.u16(i + 6), yd = b.u16(i + 10), soc = b.u16(i + 12);
        const uint8_t cs = b.at(i + 8), er = b.at(i + 9);
        if (bv != 0xFFFF) result["victron_battery_v"] = bv / 100.0;
        if (ba != 0x8000) result["victron_battery_a"] = b.i16(i + 2) / 100.0;
        if (pv != 0xFFFF) result["victron_pv_v"] = pv / 100.0;
        if (pw != 0xFFFF) result["victron_pv_w"] = pw;
        if (cs != 0xFF)   setChargeState(result, cs);
        if (er != 0xFF)   result["victron_error"] = er;
        if (yd != 0xFFFF) result["victron_yield_today_kwh"] = yd / 100.0;
        if (soc != 0xFFFF) result["victron_soc_pct"] = soc / 10.0;
        i += 14;
    }
    if (has(PB_VE_LOAD))        { result["victron_load_a"] = b.i16(i) / 100.0; i += 2; }
    if (has(PB_WIND2_DIR))      { result["wind2_direction_deg"] = b.u16(i); i += 2; }
    if (has(PB_WIND2_SPEED))    { result["wind2_speed_avg"] = b.i16(i) / 100.0; i += 2; }
    if (has(PB_WIND2_GUST))     { result["wind2_gust"] = b.i16(i) / 100.0; i += 2; }
    if (v4) {
        if (has(PB_UV))         { result["uv_sensor_voltage_v"] = b.u16(i) / 1000.0; i += 2; }
        if (has(PB_UV_INDEX))   { result["uv_index"] = b.u16(i) / 100.0; i += 2; }
        if (has(PB_UV) || has(PB_UV_INDEX)) {
            result["uv_sensor_enabled"] = has(PB_UV);          // board PB_UV voltage
            result["uv_index_calibrated"] = has(PB_UV_INDEX);  // calibrated board index or wireless sensor
        }
        if (has(PB_SOURCES))    { decodeSources(result, b.u16(i)); i += 2; }
        if (has(PB_LIGHT))      { result["light_lux"] = b.u32(i); i += 4; }
        if (has(PB_VE_BATT_A))  { result["victron_battery_a"] = b.i16(i) / 100.0; i += 2; }
        if (has(PB_VE_PV_V))    { result["victron_pv_v"] = b.u16(i) / 100.0; i += 2; }
        if (has(PB_VE_PV_W))    { result["victron_pv_w"] = b.u16(i); i += 2; }
        if (has(PB_VE_CS))      { setChargeState(result, b.at(i)); i += 1; }
        if (has(PB_VE_ERR))     { result["victron_error"] = b.at(i); i += 1; }
        if (has(PB_VE_YIELD))   { result["victron_yield_today_kwh"] = b.u16(i) / 100.0; i += 2; }
        if (has(PB_VE_SOC))     { result["victron_soc_pct"] = b.u16(i) / 10.0; i += 2; }
    } else if (has(PB_UV)) {
        if (version < 3) { *error = "UV field requires binary protocol version 3"; return false; }
        if (len < i + 5) { *error = "truncated binary UV field"; return false; }
        const uint16_t uvVoltsRaw = b.u16(i), uvIndexRaw = b.u16(i + 2);
        const uint8_t uvFlags = b.at(i + 4);
        i += 5;
        const bool enabled = (uvFlags & 0x01) != 0;
        result["uv_sensor_enabled"] = enabled;   // board PB_UV voltage
        if (enabled && uvVoltsRaw != 0xFFFF) result["uv_sensor_voltage_v"] = uvVoltsRaw / 1000.0;
        const bool calibrated = (uvFlags & 0x02) != 0 && uvIndexRaw != 0xFFFF;   // calibrated board index or a wireless sensor's index
        result["uv_index_calibrated"] = calibrated;
        if (calibrated) result["uv_index"] = uvIndexRaw / 100.0;
    }

    if (i > len) { *error = "truncated binary payload"; return false; }
    if (version >= 5 && i < len && !parseCustom(b, i, result)) { *error = "truncated binary custom fields"; return false; }
    if (!result["uv_sensor_voltage_v"].isNull()) result["uv_sensor_voltage_unit"] = "V";
    if (!result["uv_index"].isNull()) result["uv_index_unit"] = "index";

    const bool imperialV2 = version >= 2 && !result["status"].isNull() && !strcmp(result["status"]["rain_unit"] | "", "in");
    const double rainDiv = imperialV2 ? 1000.0 : 10.0, pressDiv = imperialV2 ? 100.0 : 10.0;
    if (haveRainCycle) result["rain_cycle_mm"] = roundTo(rainCycleRaw / rainDiv, 3);
    if (haveRainSince) result["rain_since_start_mm"] = roundTo(rainSinceRaw / rainDiv, 3);
    if (havePressQnh)  result["bme280_pressure_qnh_hpa"] = roundTo(pressQnhRaw / pressDiv, 2);
    if (havePressAbs)  result["bme280_pressure_abs_hpa"] = roundTo(pressAbsRaw / pressDiv, 2);
    plAddDerived(result);
    return true;
}

void plAddDerived(JsonObject r)
{
    JsonObject st = r["status"];
    const bool tf = !st.isNull() && !strcmp(st["temperature_unit"] | "", "F");
    const bool hasT = r["bme280_temperature_c"].is<float>(), hasH = r["bme280_humidity_pct"].is<float>();
    const double t = r["bme280_temperature_c"] | 0.0, h = r["bme280_humidity_pct"] | 0.0;
    auto toC = [tf](double v) { return tf ? (v - 32) / 1.8 : v; };
    auto fromC = [tf](double v) { return tf ? v * 1.8 + 32 : v; };
    if (r["wind_direction_deg"].is<float>()) {
        static const char* const names[] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
        const double d = r["wind_direction_deg"].as<double>();
        const double m = fmod(fmod(d, 360) + 360, 360);   // ((d % 360) + 360) % 360
        r["wind_direction_text"] = names[(int)floor((m + 11.25) / 22.5) % 16];
    }
    if (!hasT) return;
    const double tc = toC(t);
    bool haveWind = false;
    double windMs = 0;
    if (r["wind_speed_avg"].is<float>()) {
        const char* wu = st["wind_speed_unit"] | "";
        const double w = r["wind_speed_avg"].as<double>();
        windMs = !strcmp(wu, "mph") ? w * 0.44704 : !strcmp(wu, "m/s") ? w : w / 3.6;
        haveWind = true;
    }
    double feels = tc;
    if (haveWind && tc <= 10 && windMs * 3.6 > 4.8) {
        const double v = pow(windMs * 3.6, 0.16);
        const double wc = 13.12 + 0.6215 * tc - 11.37 * v + 0.3965 * tc * v;
        feels = tc < wc ? tc : wc;
    } else if (hasH && tc >= 26.7) {
        const double f = tc * 1.8 + 32;
        double hi = 0.5 * (f + 61 + (f - 68) * 1.2 + h * 0.094);
        if ((hi + f) / 2 >= 80) {
            hi = -42.379 + 2.04901523 * f + 10.14333127 * h - 0.22475541 * f * h - 0.00683783 * f * f
                 - 0.05481717 * h * h + 0.00122874 * f * f * h + 0.00085282 * f * h * h - 0.00000199 * f * f * h * h;
            if (h < 13 && f <= 112) hi -= (13 - h) / 4 * sqrt((17 - fabs(f - 95)) / 17);
            else if (h > 85 && f <= 87) hi += (h - 85) / 10 * (87 - f) / 5;
        }
        feels = (hi - 32) / 1.8;
    }
    r["feels_like"] = roundTo(fromC(feels), 1);
    bool fog = false, sultry = false;
    if (hasH) {
        const double rh = h < 1 ? 1 : h > 100 ? 100 : h;
        const double g = log(rh / 100) + 17.62 * tc / (243.12 + tc);
        const double td = 243.12 * g / (17.62 - g);
        r["dew_point"] = roundTo(fromC(td), 1);
        const double cb = 125 * (tc - td);
        r["cloud_base_m"] = floor((cb > 0 ? cb : 0) + 0.5);
        fog = tc - td <= 1 && h >= 95;
        sultry = td >= 16;
    }
    JsonObject warn = r["warnings"].to<JsonObject>();
    warn["frost"] = tc <= 0;
    warn["fog"] = fog;
    warn["sultry"] = sultry;
}
