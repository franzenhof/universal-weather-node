// The field table and the table-driven encoder of the binary payload. See payload_fields.h.
#include "payload_fields.h"
#include "uv_calibration.h"
#include <math.h>
#include <string.h>

namespace {

enum Grp : uint8_t { G_DEBUG = 0, G_AUX_PULSES, G_AUX_ANALOG, G_SOURCES, G_LIGHT, G_UV, G_WIND2, G_FAN, G_OUTPUT, G_IO, G_VICTRON, G_LIPO,
                     G_DS2, G_DS1, G_DS0, G_BME, G_RAIN, G_WIND, G_COUNT };

constexpr uint32_t Q(int vq) { return 1u << vq; }
constexpr uint32_t QNONE = 0;
constexpr uint8_t M = VKIND_MEASUREMENT;

} // namespace

// Order = bit order of enum BinField (payload.h); checked by the static_assert below and the table test.
// id, decoder key, width, raw, scale, scaleImp, unit, quantities, kind, group, remappable
const BinFieldInfo BIN_FIELDS[BIN_FIELD_COUNT] = {
    /* 0  WIND_DIR      */ { "wind_dir",   "wind_direction_deg",       BW_U16, true,  1, 1,    BU_NONE,      Q(VQ_NUMBER), VKIND_DIRECTION, G_WIND, true },
    /* 1  WIND_SPEED    */ { "wind",       "wind_speed_avg",           BW_I16, false, 100, 100, BU_WIND,     Q(VQ_WIND_SPEED), M, G_WIND, true },
    /* 2  WIND_GUST     */ { "gust",       "wind_gust",                BW_I16, false, 100, 100, BU_WIND,     Q(VQ_WIND_SPEED), M, G_WIND, true },
    /* 3  RAIN_RATE     */ { "rain_rate",  "rain_rate_mmh",            BW_I16, false, 100, 100, BU_RAIN_RATE, Q(VQ_PRECIPITATION_RATE), M, G_RAIN, true },
    /* 4  RAIN_MM       */ { "rain",       "rain_cycle_mm",            BW_U16, false, 10, 1000, BU_RAIN,     Q(VQ_PRECIPITATION), M, G_RAIN, true },
    /* 5  RAIN_SINCE    */ { "rain_total", "rain_since_start_mm",      BW_U32, false, 10, 1000, BU_RAIN,     Q(VQ_PRECIPITATION), M, G_RAIN, true },
    /* 6  STATUS        */ { "status",     "status",                   BW_U8,  true,  1, 1,    BU_NONE,      QNONE, M, BIN_NO_GROUP, false },
    /* 7  BATTERY       */ { "battery",    "battery_v",                BW_U16, false, 100, 100, BU_NONE,     Q(VQ_VOLTAGE), M, G_LIPO, true },
    /* 8  BME_HUMIDITY  */ { "hum",        "bme280_humidity_pct",      BW_U8,  false, 2, 2,    BU_NONE,      Q(VQ_HUMIDITY), M, G_BME, true },
    /* 9  BME_PRESS_QNH */ { "qnh",        "bme280_pressure_qnh_hpa",  BW_U16, false, 10, 100, BU_PRESS,     Q(VQ_PRESSURE), M, G_BME, true },
    /* 10 BME_PRESS_ABS */ { "press",      "bme280_pressure_abs_hpa",  BW_U16, false, 10, 100, BU_PRESS,     Q(VQ_PRESSURE), M, G_BME, true },
    /* 11 BME_TEMP      */ { "temp",       "bme280_temperature_c",     BW_I16, false, 10, 10,  BU_TEMP,      Q(VQ_TEMPERATURE), M, G_BME, true },
    /* 12 DS18B20_0     */ { "ds1",        "ds18b20_0_c",              BW_I16, false, 10, 10,  BU_TEMP,      Q(VQ_TEMPERATURE), M, G_DS0, true },
    /* 13 DS18B20_1     */ { "ds2",        "ds18b20_1_c",              BW_I16, false, 10, 10,  BU_TEMP,      Q(VQ_TEMPERATURE), M, G_DS1, true },
    /* 14 DS18B20_2     */ { "ds3",        "ds18b20_2_c",              BW_I16, false, 10, 10,  BU_TEMP,      Q(VQ_TEMPERATURE), M, G_DS2, true },
    /* 15 DBG_CYCLE     */ { "dbg_cycle",  "debug_cycle_counter",      BW_U8,  true,  1, 1,    BU_NONE,      QNONE, M, G_DEBUG, false },
    /* 16 DBG_CPU_TEMP  */ { "dbg_cpu",    "debug_cpu_temperature_c",  BW_I16, false, 10, 10,  BU_TEMP,      QNONE, M, G_DEBUG, false },
    /* 17 DBG_FAIL      */ { "dbg_fail",   "debug_send_fail_count",    BW_U8,  true,  1, 1,    BU_NONE,      QNONE, M, G_DEBUG, false },
    /* 18 DBG_HEAP      */ { "dbg_heap",   "debug_free_heap_kib",      BW_U16, false, 1, 1,    BU_NONE,      QNONE, M, G_DEBUG, false },
    /* 19 DBG_UPTIME    */ { "dbg_uptime", "debug_uptime_h",           BW_U16, false, 10, 10,  BU_NONE,      QNONE, M, G_DEBUG, false },
    /* 20 IO_STATUS     */ { "io",         "io_status",                BW_U8,  true,  1, 1,    BU_NONE,      QNONE, M, G_IO, false },
    /* 21 AUX_AIN       */ { "aux_v",      "aux_analog_v",             BW_U16, false, 1000, 1000, BU_NONE,   Q(VQ_VOLTAGE), M, G_AUX_ANALOG, true },
    /* 22 AUX_PULSES    */ { "aux_pulses", "aux_pulses",               BW_U16, true,  1, 1,    BU_NONE,      Q(VQ_NUMBER), M, G_AUX_PULSES, true },
    /* 23 AUX_TOTAL     */ { "aux_total",  "aux_pulses_total",         BW_U32, true,  1, 1,    BU_NONE,      Q(VQ_NUMBER), M, G_AUX_PULSES, true },
    /* 24 OUTPUT_DUTY   */ { "duty",       "heater_duty_pct",          BW_U8X2, true, 1, 1,    BU_NONE,      QNONE, M, G_OUTPUT, false },
    /* 25 FAN_RPM       */ { "fan_rpm",    "fan_rpm",                  BW_U16, false, 1, 1,    BU_NONE,      Q(VQ_NUMBER), M, G_FAN, true },
    /* 26 VE_BATT_V     */ { "ve_batt_v",  "victron_battery_v",        BW_U16, false, 100, 100, BU_NONE,     Q(VQ_VOLTAGE), M, G_VICTRON, true },
    /* 27 VE_LOAD       */ { "ve_load",    "victron_load_a",           BW_I16, false, 100, 100, BU_NONE,     Q(VQ_CURRENT), M, G_VICTRON, true },
    /* 28 WIND2_DIR     */ { "wind2_dir",  "wind2_direction_deg",      BW_U16, true,  1, 1,    BU_NONE,      Q(VQ_NUMBER), VKIND_DIRECTION, G_WIND2, true },
    /* 29 WIND2_SPEED   */ { "wind2",      "wind2_speed_avg",          BW_I16, false, 100, 100, BU_WIND,     Q(VQ_WIND_SPEED), M, G_WIND2, true },
    /* 30 WIND2_GUST    */ { "gust2",      "wind2_gust",               BW_I16, false, 100, 100, BU_WIND,     Q(VQ_WIND_SPEED), M, G_WIND2, true },
    /* 31 UV_VOLTS      */ { "uv_v",       "uv_sensor_voltage_v",      BW_U16, false, 1000, 1000, BU_NONE,   Q(VQ_VOLTAGE), M, G_UV, true },
    /* 32 UV_INDEX      */ { "uv",         "uv_index",                 BW_U16, false, 100, 100, BU_NONE,     Q(VQ_UV_INDEX), M, G_UV, true },
    /* 33 SOURCES       */ { "sources",    "sources",                  BW_U16, true,  1, 1,    BU_NONE,      QNONE, M, G_SOURCES, false },
    /* 34 LIGHT         */ { "lux",        "light_lux",                BW_U32, false, 1, 1,    BU_NONE,      Q(VQ_ILLUMINANCE), M, G_LIGHT, true },
    /* 35 VE_BATT_A     */ { "ve_batt_a",  "victron_battery_a",        BW_I16, false, 100, 100, BU_NONE,     Q(VQ_CURRENT), M, G_VICTRON, true },
    /* 36 VE_PV_V       */ { "ve_pv_v",    "victron_pv_v",             BW_U16, false, 100, 100, BU_NONE,     Q(VQ_VOLTAGE), M, G_VICTRON, true },
    /* 37 VE_PV_W       */ { "ve_pv_w",    "victron_pv_w",             BW_U16, false, 1, 1,    BU_NONE,      Q(VQ_POWER), M, G_VICTRON, true },
    /* 38 VE_CS         */ { "ve_cs",      "victron_charge_state",     BW_U8,  true,  1, 1,    BU_NONE,      QNONE, M, G_VICTRON, false },
    /* 39 VE_ERR        */ { "ve_err",     "victron_error",            BW_U8,  true,  1, 1,    BU_NONE,      QNONE, M, G_VICTRON, false },
    /* 40 VE_YIELD      */ { "ve_yield",   "victron_yield_today_kwh",  BW_U16, false, 100, 100, BU_NONE,     Q(VQ_ENERGY) | Q(VQ_NUMBER), M, G_VICTRON, true },
    /* 41 VE_SOC        */ { "ve_soc",     "victron_soc_pct",          BW_U16, false, 10, 10,  BU_NONE,      Q(VQ_PERCENT), M, G_VICTRON, true },
};

static_assert(BIN_FIELD_COUNT == 42, "the table has one row per bit");
static_assert(BIN_FIELD_COUNT <= 63, "the presence mask is a uint64_t");
static_assert((int)BIN_VE_SOC == 41 && (int)BIN_VE_YIELD == 40 && (int)BIN_LIGHT == 34 && (int)BIN_DS18B20_2 == 14 && (int)BIN_WIND_DIR == 0,
              "row index = BinField bit");

// the drop order of dropNextGroup() (debug first; the custom fields come right after it)
namespace {
constexpr uint64_t b(int n) { return 1ULL << n; }
}
const BinGroup BIN_GROUPS[] = {
    /* G_DEBUG      */ { "debug", b(15) | b(16) | b(17) | b(18) | b(19) },
    /* G_AUX_PULSES */ { "AUX pulses", b(22) | b(23) },
    /* G_AUX_ANALOG */ { "AUX analog", b(21) },
    /* G_SOURCES    */ { "sources", b(33) },
    /* G_LIGHT      */ { "light", b(34) },
    /* G_UV         */ { "UV", b(31) | b(32) },
    /* G_WIND2      */ { "wind 2", b(28) | b(29) | b(30) },
    /* G_FAN        */ { "fan speed", b(25) },
    /* G_OUTPUT     */ { "output power", b(24) },
    /* G_IO         */ { "I/O status", b(20) },
    /* G_VICTRON    */ { "Victron", b(26) | b(27) | b(35) | b(36) | b(37) | b(38) | b(39) | b(40) | b(41) },
    /* G_LIPO       */ { "LiPo", b(7) },
    /* G_DS2        */ { "DS18B20 #2", b(14) },
    /* G_DS1        */ { "DS18B20 #1", b(13) },
    /* G_DS0        */ { "DS18B20 #0", b(12) },
    /* G_BME        */ { "temperature/humidity/pressure", b(8) | b(9) | b(10) | b(11) },
    /* G_RAIN       */ { "rain", b(3) | b(4) | b(5) },
    /* G_WIND       */ { "wind", b(0) | b(1) | b(2) },
};
const int BIN_GROUP_COUNT = (int)(sizeof(BIN_GROUPS) / sizeof(BIN_GROUPS[0]));
static_assert(sizeof(BIN_GROUPS) / sizeof(BIN_GROUPS[0]) == G_COUNT, "one BIN_GROUPS row per group");
static_assert(G_COUNT <= 32, "BinValues::groupOn is a uint32_t");

// value = raw * mul / 10^exp10 (docs/lorawan.md: the code table); code = the VpQuantity ordinal
const LwQuantity LW_QUANTITIES[] = {
    /* 0  number            */ { 2, 1, true },
    /* 1  temperature       */ { 1, 1, true },
    /* 2  humidity          */ { 1, 1, false },
    /* 3  pressure          */ { 1, 1, false },
    /* 4  voltage           */ { 2, 1, true },
    /* 5  current           */ { 2, 1, true },
    /* 6  power             */ { 0, 1, true },
    /* 7  soil_moisture     */ { 1, 1, false },
    /* 8  co2               */ { 0, 1, false },
    /* 9  pm                */ { 1, 1, false },
    /* 10 illuminance       */ { 0, 2, false },   // 2 lx steps: 2 bytes reach 131 070 lx
    /* 11 percent           */ { 1, 1, true },
    /* 12 wind_speed        */ { 2, 1, false },
    /* 13 distance          */ { 2, 1, true },
    /* 14 absolute_humidity */ { 2, 1, false },
    /* 15 vpd               */ { 2, 1, false },
    /* 16 precipitation     */ { 1, 1, false },
    /* 17 precipitation_rate*/ { 2, 1, false },
    /* 18 uv_index          */ { 1, 1, false },
    /* 19 energy            */ { 3, 1, false },
    /* 20 temp_delta        */ { 1, 1, true },
};
static_assert(sizeof(LW_QUANTITIES) / sizeof(LW_QUANTITIES[0]) == VQ_COUNT, "a quantity cannot be added without its wire scaling");

size_t binFieldSize(int bit)
{
    if (bit < 0 || bit >= BIN_FIELD_COUNT) return 0;
    switch (BIN_FIELDS[bit].width) {
        case BW_U8:  return 1;
        case BW_U32: return 4;
        default:     return 2;   // U8X2, U16, I16
    }
}

namespace {

long long clampLL(long long v, long long lo, long long hi) { return v < lo ? lo : (v > hi ? hi : v); }

bool customWide(const BinCustom& c) { return (c.code & 0x80) != 0; }
const LwQuantity& customQ(const BinCustom& c) { return LW_QUANTITIES[(c.code & 0x7F) < VQ_COUNT ? (int)(c.code & 0x7F) : (int)VQ_NUMBER]; }

size_t maskBytes(uint64_t mask)
{
    size_t n = 0;
    do { n++; mask >>= 7; } while (mask);
    return n;
}

// The raw value of a fixed field: the v4 arithmetic (float multiplication, rounded, clamped to the width).
long long fieldRaw(const BinFieldInfo& f, double v, bool imperial)
{
    long long r = f.raw ? llround(v) : llroundf((float)v * (imperial ? f.scaleImp : f.scale));
    switch (f.width) {
        case BW_U8: case BW_U8X2: return clampLL(r, 0, 255);
        case BW_I16:              return clampLL(r, -32768, 32767);
        case BW_U16:              return clampLL(r, 0, 65535);
        default:                  return clampLL(r, 0, 4294967295LL);
    }
}

void put16(uint8_t* out, size_t& n, uint16_t v) { out[n++] = (uint8_t)(v >> 8); out[n++] = (uint8_t)(v & 0xFF); }
void put32(uint8_t* out, size_t& n, uint32_t v) { put16(out, n, (uint16_t)(v >> 16)); put16(out, n, (uint16_t)(v & 0xFFFF)); }

bool imperialOf(const BinValues& bv) { return (bv.present & (1ULL << BIN_STATUS)) && (((unsigned)bv.v[BIN_STATUS]) & 0x40); }

int customPresent(const BinValues& bv)
{
    int n = 0;
    for (int i = 0; i < LW_CUSTOM_MAX; i++) if (bv.c[i].on && bv.c[i].has) n++;
    return n;
}

} // namespace

size_t binCustomSize(const BinCustom& c) { return customWide(c) ? 5 : 3; }

long long lwRaw(uint8_t code, double v)
{
    BinCustom c; c.code = code;
    const LwQuantity& q = customQ(c);
    double scale = 1.0;
    for (int i = 0; i < q.exp10; i++) scale *= 10.0;
    const long long r = llround(v * scale / q.mul);
    if (customWide(c)) return q.isSigned ? clampLL(r, -2147483648LL, 2147483647LL) : clampLL(r, 0, 4294967295LL);
    return q.isSigned ? clampLL(r, -32768, 32767) : clampLL(r, 0, 65535);
}

size_t lwPayloadSize(const BinValues& bv)
{
    size_t n = 1 + maskBytes(bv.present);
    for (int i = 0; i < BIN_FIELD_COUNT; i++) if (bv.present & (1ULL << i)) n += binFieldSize(i);
    if (customPresent(bv)) {
        n += 1;
        for (int i = 0; i < LW_CUSTOM_MAX; i++) if (bv.c[i].on && bv.c[i].has) n += binCustomSize(bv.c[i]);
    }
    return n;
}

void binPut(BinValues& bv, int bit, double v)
{
    if (bit < 0 || bit >= BIN_FIELD_COUNT) return;
    bv.v[bit] = v;
    bv.present |= 1ULL << bit;
    if (BIN_FIELDS[bit].group != BIN_NO_GROUP) bv.groupOn |= 1u << BIN_FIELDS[bit].group;
}

void binClear(BinValues& bv, int bit)
{
    if (bit >= 0 && bit < BIN_FIELD_COUNT) bv.present &= ~(1ULL << bit);
}

BinValues binFromMeasurements(const Measurements& m)
{
    BinValues bv;
    const bool uvVolts = m.hasUv && isfinite(m.uvSensorVolts) && m.uvSensorVolts >= 0.0f && m.uvSensorVolts <= 5.5f;
    const bool uvIndex = m.hasUv && isfinite(m.uvIndex) && m.uvIndex >= 0.0f;
    // a float field is left out when not finite (a failed read) instead of becoming a plausible number
    auto f = [&bv](int bit, float v) { if (isfinite(v)) binPut(bv, bit, v); };
    auto on = [&bv](int group, bool flag) { if (flag) bv.groupOn |= 1u << group; };

    on(G_WIND, m.hasWind);
    if (m.hasWind) { binPut(bv, BIN_WIND_DIR, m.windDirDeg); f(BIN_WIND_SPEED, m.windSpeed); f(BIN_WIND_GUST, m.windGust); }
    on(G_RAIN, m.hasRain);
    if (m.hasRain) { f(BIN_RAIN_RATE, m.rainRate); f(BIN_RAIN_MM, m.rainCycle); f(BIN_RAIN_SINCE, m.rainSinceStart); }

    binPut(bv, BIN_STATUS, m.status);

    on(G_LIPO, m.hasBattery);
    if (m.hasBattery) f(BIN_BATTERY, m.batteryV);

    on(G_BME, m.hasBme || m.hasPressure);
    if (m.hasBme && m.hasHumidity && isfinite(m.humidityPct)) binPut(bv, BIN_BME_HUMIDITY, m.humidityPct);
    if (m.hasPressure) { f(BIN_BME_PRESS_QNH, m.pressureQnh); f(BIN_BME_PRESS_ABS, m.pressureAbs); }
    if (m.hasBme) f(BIN_BME_TEMP, m.bmeTemp);

    for (int i = 0; i < 3; i++) {
        on(G_DS0 - i, m.hasDs18b20[i]);
        if (m.hasDs18b20[i]) f(BIN_DS18B20_0 + i, m.ds18b20[i]);
    }

    on(G_DEBUG, m.debug);
    if (m.debug) {
        binPut(bv, BIN_DBG_CYCLE, m.dbgCycle);
        f(BIN_DBG_CPU_TEMP, m.dbgCpuTemp);
        binPut(bv, BIN_DBG_FAIL_COUNT, m.dbgSendFail);
        f(BIN_DBG_FREE_HEAP, m.dbgHeapKib);
        f(BIN_DBG_UPTIME, m.dbgUptimeH);
    }

    on(G_IO, m.hasIoStatus);
    if (m.hasIoStatus) binPut(bv, BIN_IO_STATUS, m.ioStatus);
    on(G_AUX_ANALOG, m.hasAuxAin);
    if (m.hasAuxAin) f(BIN_AUX_AIN, m.auxAinV);
    on(G_AUX_PULSES, m.hasAuxPulses);
    if (m.hasAuxPulses) { binPut(bv, BIN_AUX_PULSES, m.auxPulses); binPut(bv, BIN_AUX_TOTAL, m.auxPulsesTotal); }
    on(G_OUTPUT, m.hasOutputs);
    if (m.hasOutputs) { binPut(bv, BIN_OUTPUT_DUTY, m.heaterDuty); bv.v2 = m.fanDuty; }
    on(G_FAN, m.hasFanRpm);
    if (m.hasFanRpm) f(BIN_FAN_RPM, m.fanRpm);
    on(G_VICTRON, m.hasVe);
    if (m.hasVe) {
        f(BIN_VE_BATT_V, m.veBattV);
        f(BIN_VE_LOAD, m.veLoadA);
    }
    on(G_WIND2, m.hasWind2);
    if (m.hasWind2) {
        if (m.hasWind2Dir) binPut(bv, BIN_WIND2_DIR, m.wind2DirDeg);
        f(BIN_WIND2_SPEED, m.wind2Speed);
        f(BIN_WIND2_GUST, m.wind2Gust);
    }
    on(G_UV, m.hasUv);
    if (uvVolts) f(BIN_UV_VOLTS, m.uvSensorVolts);
    if (uvIndex) f(BIN_UV_INDEX, fminf(m.uvIndex, UV_INDEX_REPORT_MAX));
    on(G_SOURCES, m.hasSources);
    if (m.hasSources) binPut(bv, BIN_SOURCES, m.sources);
    on(G_LIGHT, m.hasLight);
    if (m.hasLight) f(BIN_LIGHT, m.lightLux);
    if (m.hasVe) {
        f(BIN_VE_BATT_A, m.veBattA);
        f(BIN_VE_PV_V, m.vePvV);
        f(BIN_VE_PV_W, m.vePvW);
        if (m.veChargeState >= 0) binPut(bv, BIN_VE_CS, m.veChargeState);
        if (m.veError >= 0)       binPut(bv, BIN_VE_ERR, m.veError);
        f(BIN_VE_YIELD, m.veYieldKwh);
        f(BIN_VE_SOC, m.veSocPct);
    }
    return bv;
}

size_t encodeBinaryValues(const BinValues& bv, uint8_t* out)
{
    size_t n = 0;
    out[n++] = bv.version >= BIN_PROTO_VERSION_V5 ? BIN_PROTO_VERSION_V5 : BIN_PROTO_VERSION;
    // the mask, 7 bits per byte (bit 7 = more follows)
    uint64_t mask = bv.present;
    do {
        uint8_t b = (uint8_t)(mask & 0x7F);
        mask >>= 7;
        out[n++] = (uint8_t)(b | (mask ? 0x80 : 0x00));
    } while (mask);
    const bool imperial = imperialOf(bv);
    for (int i = 0; i < BIN_FIELD_COUNT; i++) {
        if (!(bv.present & (1ULL << i))) continue;
        const BinFieldInfo& f = BIN_FIELDS[i];
        const long long r = fieldRaw(f, bv.v[i], imperial);
        switch (f.width) {
            case BW_U8:   out[n++] = (uint8_t)r; break;
            case BW_U8X2: out[n++] = (uint8_t)r; out[n++] = (uint8_t)clampLL(llround(bv.v2), 0, 255); break;
            case BW_U32:  put32(out, n, (uint32_t)r); break;
            default:      put16(out, n, (uint16_t)r); break;   // U16, I16 (two's complement)
        }
    }
    if (bv.version >= BIN_PROTO_VERSION_V5 && customPresent(bv)) {
        uint8_t cmask = 0;
        for (int i = 0; i < LW_CUSTOM_MAX; i++) if (bv.c[i].on && bv.c[i].has) cmask |= (uint8_t)(1u << i);
        out[n++] = cmask;
        for (int i = 0; i < LW_CUSTOM_MAX; i++) {
            const BinCustom& c = bv.c[i];
            if (!(c.on && c.has)) continue;
            out[n++] = c.code;
            const long long r = lwRaw(c.code, c.v);
            if (customWide(c)) put32(out, n, (uint32_t)r); else put16(out, n, (uint16_t)r);
        }
    }
    return n;
}

const char* binDropNextGroup(BinValues& bv)
{
    auto drop = [&bv](int g) { bv.groupOn &= ~(1u << g); bv.present &= ~BIN_GROUPS[g].bits; };
    if (bv.groupOn & (1u << G_DEBUG)) { drop(G_DEBUG); return "debug"; }
    static const char* const CUSTOM[LW_CUSTOM_MAX] = { "custom 1", "custom 2", "custom 3", "custom 4", "custom 5", "custom 6", "custom 7", "custom 8" };
    for (int i = LW_CUSTOM_MAX - 1; i >= 0; i--)
        if (bv.c[i].on && bv.c[i].has) { bv.c[i].has = false; return CUSTOM[i]; }
    for (int g = 1; g < G_COUNT; g++)
        if (bv.groupOn & (1u << g)) { drop(g); return BIN_GROUPS[g].name; }
    return nullptr;
}

size_t encodeBinaryFittedValues(BinValues bv, uint8_t* out, size_t limit, char* dropped, size_t droppedSize)
{
    size_t used = 0;
    if (dropped && droppedSize) dropped[0] = '\0';
    size_t n = encodeBinaryValues(bv, out);
    while (n > limit) {
        const char* g = binDropNextGroup(bv);
        if (!g) break;                      // only the status byte left - nothing more to drop
        if (dropped && droppedSize) {
            // "a, b, c"; if the buffer is too small, the list ends in "..."
            size_t len = strlen(g);
            if (used + len + 2 + 4 < droppedSize) {
                if (used) { dropped[used++] = ','; dropped[used++] = ' '; }
                memcpy(dropped + used, g, len + 1);
                used += len;
            } else if (used + 4 < droppedSize && (used < 3 || strcmp(dropped + used - 3, "...") != 0)) {
                memcpy(dropped + used, "...", 4);
                used += 3;
            }
        }
        n = encodeBinaryValues(bv, out);
    }
    return n;
}
