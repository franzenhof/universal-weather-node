#include "net_uwn.h"
#include "computed.h"
#include "station_table.h"
#include "out_names.h"
#include "units.h"
#include "value_meta.h"
#include "value_read.h"
#include <atomic>
#include <ctype.h>
#include <string.h>

namespace {
// camelCase -> snake_case into out (lower case, `_` before a capital that follows a lower-case letter or digit, '.' = a path segment end);
// then the key rules of vpMakeKey (a-z 0-9 and `_`, no repeats, at most VP_KEY_LEN - 1).
void snake(const char* in, char* out, size_t len)
{
    size_t n = 0;
    char prev = '\0';
    for (const char* p = in; *p && n + 2 < len; p++) {
        const char c = *p;
        if (isupper((unsigned char)c) && (islower((unsigned char)prev) || isdigit((unsigned char)prev))) out[n++] = '_';
        out[n++] = (char)tolower((unsigned char)c);
        prev = c;
    }
    out[n] = '\0';
}

bool finish(const char* text, char out[VP_KEY_LEN]) { return vpMakeKey(text, out); }

// The station key whose JSON name is `jsonName`, nullptr = none.
const char* stationKeyOfJson(const char* jsonName)
{
    for (int i = 0; i < COMP_STATION_COUNT; i++) {
        const char* j = onName(OB_MQTT, OCL_STATION, COMP_STATION[i].key);
        if (j && !strcmp(j, jsonName)) return stLegacyKey(i);   // the pool's key stays the wire key (no dots in a value key)
    }
    return nullptr;
}

// The fixed key of a radio sensor whose JSON name is `leaf` (rfSensors[] item), nullptr = none.
const char* radioKeyOfJson(const char* leaf)
{
    for (int k = 0; k < VK_COUNT; k++) {
        const char* j = onName(OB_MQTT, OCL_RADIO, RF_KEYS[k].key);
        if (j && !strcmp(j, leaf)) return RF_KEYS[k].key;
    }
    return nullptr;
}

// Values a sensor entry carries besides its fixed keys that have a meaning (suffix of the key -> quantity).
struct Suffix { const char* sfx; uint8_t quantity; };
const Suffix SENSOR_EXTRA[] = { { "_rain_today", VQ_PRECIPITATION }, { "_rain1h", VQ_PRECIPITATION } };

UnitId unitOf(PhKind k, const NetUwnUnits& u)
{
    const char* s = k == PK_TEMP ? u.temp : k == PK_SPEED ? u.wind : k == PK_RAIN ? u.rain : k == PK_RATE ? u.rainRate : k == PK_PRESS ? u.press : nullptr;
    if (!s) return UNIT_METRIC;
    switch (k) {
        case PK_TEMP:  return !strcmp(s, "F") ? UNIT_F : UNIT_METRIC;
        case PK_SPEED: return !strcmp(s, "km/h") ? UNIT_KMH : !strcmp(s, "mph") ? UNIT_MPH : !strcmp(s, "kn") ? UNIT_KN : UNIT_METRIC;
        case PK_RAIN: case PK_RATE: return !strcmp(s, "in") || !strcmp(s, "in/h") ? UNIT_IN : UNIT_METRIC;
        case PK_PRESS: return !strcmp(s, "inHg") ? UNIT_INHG : UNIT_METRIC;
        default:       return UNIT_METRIC;
    }
}
}

bool netUwnTopKey(const char* jsonName, char out[VP_KEY_LEN])
{
    if (!jsonName || !jsonName[0]) return false;
    if (!strcmp(jsonName, "apiVersion") || !strcmp(jsonName, "nextCycleInSec")) return false;
    if (!strcmp(jsonName, "rainSinceStart")) return finish("rain", out);        // the key of 4.0.x: the running total
    if (!strcmp(jsonName, "rain")) return finish("rain_cycle", out);            // the cycle's own amount
    const char* st = stationKeyOfJson(jsonName);
    if (st) return finish(st, out);
    char s[VP_KEY_LEN + 16];
    snake(jsonName, s, sizeof s);
    return finish(s, out);
}

bool netUwnSensorKey(const char* prefix, const char* leaf, char out[VP_KEY_LEN])
{
    if (!prefix || !prefix[0] || !leaf || !leaf[0]) return false;
    if (!strcmp(leaf, "slot") || !strcmp(leaf, "type") || !strcmp(leaf, "channel") || !strcmp(leaf, "ageSec")) return false;
    const char* rk = radioKeyOfJson(leaf);
    char s[64], tail[VP_KEY_LEN + 16];
    if (rk) strlcpy(tail, rk, sizeof tail); else snake(leaf, tail, sizeof tail);
    snprintf(s, sizeof s, "%s_%s", prefix, tail);
    return finish(s, out);
}

bool netUwnPathKey(const char* path, char out[VP_KEY_LEN])
{
    char s[96];
    size_t n = 0;
    for (const char* seg = path; *seg && n + 3 < sizeof s;) {
        const char* dot = strchr(seg, '.');
        const size_t len = dot ? (size_t)(dot - seg) : strlen(seg);
        char one[48];
        if (len >= sizeof one) return false;
        memcpy(one, seg, len); one[len] = '\0';
        char sn[64];
        snake(one, sn, sizeof sn);
        if (n) s[n++] = '_';
        const size_t l = strlen(sn);
        if (n + l + 1 >= sizeof s) break;
        memcpy(s + n, sn, l); n += l;
        if (!dot) break;
        seg = dot + 1;
    }
    s[n] = '\0';
    return finish(s, out);
}

bool netUwnMeta(const char* key, uint8_t& quantity, uint8_t& kind)
{
    if (!key) return false;
    if (!strcmp(key, "rain_cycle")) { quantity = VQ_PRECIPITATION; kind = VKIND_COUNTER; return true; }   // as the station's own `rain` row
    if (vrdIsFixedKey(key)) { quantity = vrdFixedQuantity(key); kind = vrdFixedKind(key); return true; }   // temp, hum, wind, rain (the total) ...
    const int sr = stKeyIndexLegacy(key);   // a station row by the key it had (the network value keeps that key)
    if (sr >= 0) { quantity = COMP_STATION[sr].quantity; kind = COMP_STATION[sr].kind; return true; }
    const size_t kl = strlen(key);
    size_t best = 0;
    const char* bestKey = nullptr;
    for (int k = 0; k < VK_COUNT; k++) {   // a wireless sensor's value: <custom ID>_<fixed key>, the longest key that fits
        const size_t l = strlen(RF_KEYS[k].key);
        if (l + 2 <= kl && l > best && key[kl - l - 1] == '_' && !strcmp(key + kl - l, RF_KEYS[k].key)) { best = l; bestKey = RF_KEYS[k].key; }
    }
    if (bestKey) { quantity = vrdFixedQuantity(bestKey); kind = vrdFixedKind(bestKey); return true; }
    for (const Suffix& s : SENSOR_EXTRA) {
        const size_t l = strlen(s.sfx);
        if (kl > l && !strcmp(key + kl - l, s.sfx)) { quantity = s.quantity; kind = VKIND_MEASUREMENT; return true; }
    }
    return false;
}

float netUwnToMetric(const char* key, float v, const NetUwnUnits& u)
{
    if (!strcmp(key, "temp_trend")) return u.temp && !strcmp(u.temp, "F") ? v / 1.8f : v;                     // a change of temperature: no offset
    if (!strcmp(key, "ptend3h"))    return u.press && !strcmp(u.press, "inHg") ? v * 33.8639f : v;
    if (!strcmp(key, "cloudbase"))  return u.cloudBase && !strcmp(u.cloudBase, "ft") ? v / 3.28084f : v;     // m
    if (!strcmp(key, "wind_run_today")) return v * (u.windRun && !strcmp(u.windRun, "mi") ? 1609.344f : 1000.0f);   // km / mi -> m (a distance)
    uint8_t q, kind;
    if (!netUwnMeta(key, q, kind) || q >= VQ_COUNT) return v;
    const PhKind k = VP_QUANTITIES[q].kind;
    return unitToMetric(k, v, unitOf(k, u));
}

// ---- the decoder fields of a TTN slot ----
namespace {
const NetTtnField TTN_FIELDS[] = {
    { "rain_rate_mmh", VQ_PRECIPITATION_RATE, VKIND_MEASUREMENT, NTU_RATE }, { "rain_cycle_mm", VQ_PRECIPITATION, VKIND_MEASUREMENT, NTU_RAIN },
    { "battery_v", VQ_VOLTAGE, VKIND_MEASUREMENT, NTU_NONE }, { "bme280_pressure_qnh_hpa", VQ_PRESSURE, VKIND_MEASUREMENT, NTU_PRESS },
    { "ds18b20_0_c", VQ_TEMPERATURE, VKIND_MEASUREMENT, NTU_TEMP }, { "ds18b20_1_c", VQ_TEMPERATURE, VKIND_MEASUREMENT, NTU_TEMP },
    { "ds18b20_2_c", VQ_TEMPERATURE, VKIND_MEASUREMENT, NTU_TEMP }, { "debug_cpu_temperature_c", VQ_TEMPERATURE, VKIND_MEASUREMENT, NTU_TEMP },
    { "aux_analog_v", VQ_VOLTAGE, VKIND_MEASUREMENT, NTU_NONE }, { "aux_pulses_total", VQ_NUMBER, VKIND_COUNTER, NTU_NONE },
    { "heater_duty_pct", VQ_PERCENT, VKIND_MEASUREMENT, NTU_NONE }, { "fan_duty_pct", VQ_PERCENT, VKIND_MEASUREMENT, NTU_NONE },
    { "victron_battery_v", VQ_VOLTAGE, VKIND_MEASUREMENT, NTU_NONE }, { "victron_load_a", VQ_CURRENT, VKIND_MEASUREMENT, NTU_NONE },
    { "victron_battery_a", VQ_CURRENT, VKIND_MEASUREMENT, NTU_NONE }, { "victron_pv_v", VQ_VOLTAGE, VKIND_MEASUREMENT, NTU_NONE },
    { "victron_pv_w", VQ_POWER, VKIND_MEASUREMENT, NTU_NONE }, { "victron_yield_today_kwh", VQ_ENERGY, VKIND_MEASUREMENT, NTU_NONE },
    { "victron_soc_pct", VQ_PERCENT, VKIND_MEASUREMENT, NTU_NONE }, { "wind2_direction_deg", VQ_NUMBER, VKIND_DIRECTION, NTU_NONE },
    { "wind2_speed_avg", VQ_WIND_SPEED, VKIND_WIND_SPEED, NTU_WIND }, { "wind2_gust", VQ_WIND_SPEED, VKIND_WIND_SPEED, NTU_WIND },
    { "uv_sensor_voltage_v", VQ_VOLTAGE, VKIND_MEASUREMENT, NTU_NONE }, { "feels_like", VQ_TEMPERATURE, VKIND_MEASUREMENT, NTU_TEMP },
    { "dew_point", VQ_TEMPERATURE, VKIND_MEASUREMENT, NTU_TEMP }, { "cloud_base_m", VQ_DISTANCE, VKIND_MEASUREMENT, NTU_NONE },
};

// FNV-1a of a key, 24 bits: the custom fields' keys of the last uplink (a name from the decoder's table or custom<n>) with their quantity
// in a lock-free table (written by the loop task, read by every task that asks for a value's meaning).
uint32_t keyHash(const char* k)
{
    uint32_t h = 2166136261u;
    for (; *k; k++) { h ^= (uint8_t)*k; h *= 16777619u; }
    return h & 0xFFFFFFu;
}
std::atomic<uint32_t> gTtnCustom[NET_TTN_META_SLOTS][NET_TTN_CUSTOM];   // (hash << 8) | (quantity + 1); 0 = free
}

const NetTtnField* netTtnField(const char* key)
{
    if (!key) return nullptr;
    for (const NetTtnField& f : TTN_FIELDS) if (!strcmp(f.key, key)) return &f;
    return nullptr;
}

float netTtnToMetric(uint8_t unit, float v, const char* u)
{
    if (!u) return v;
    switch (unit) {
        case NTU_TEMP: return !strcmp(u, "F") ? (v - 32.0f) / 1.8f : v;
        case NTU_PRESS: return !strcmp(u, "inHg") ? v * 33.8639f : v;
        case NTU_WIND: return !strcmp(u, "km/h") ? v / 3.6f : !strcmp(u, "mph") ? v / 2.23694f : v;
        case NTU_RAIN: case NTU_RATE: return !strcmp(u, "in") ? v * 25.4f : v;
        default: return v;
    }
}

const char* netTtnUnitKey(uint8_t unit)
{
    switch (unit) {
        case NTU_TEMP: return "temperature_unit";
        case NTU_PRESS: return "pressure_unit";
        case NTU_WIND: return "wind_speed_unit";
        case NTU_RAIN: case NTU_RATE: return "rain_unit";
        default: return nullptr;
    }
}

bool netTtnKeyMeta(const char* key, uint8_t& quantity, uint8_t& kind)
{
    const NetTtnField* f = netTtnField(key);
    if (!f) return false;
    quantity = f->quantity;
    kind = f->kind;
    return true;
}

bool netTtnMeta(int slot, const char* key, uint8_t& quantity, uint8_t& kind)
{
    if (slot < 0 || slot >= NET_TTN_META_SLOTS || !key) return false;
    const uint32_t h = keyHash(key);
    for (int i = 0; i < NET_TTN_CUSTOM; i++) {
        const uint32_t e = gTtnCustom[slot][i].load(std::memory_order_relaxed);
        if (e && (e >> 8) == h) { quantity = (uint8_t)((e & 0xFF) - 1); kind = VKIND_MEASUREMENT; return true; }
    }
    return netTtnKeyMeta(key, quantity, kind);
}

bool netTtnCustomStore(int slot, int idx, const char* key, uint8_t quantity)
{
    if (slot < 0 || slot >= NET_TTN_META_SLOTS || idx < 0 || idx >= NET_TTN_CUSTOM || !key || quantity >= VQ_COUNT) return false;
    gTtnCustom[slot][idx].store((keyHash(key) << 8) | ((uint32_t)quantity + 1), std::memory_order_relaxed);
    return true;
}

void netTtnCustomClearFrom(int slot, int idx)
{
    if (slot < 0 || slot >= NET_TTN_META_SLOTS) return;
    for (int i = idx < 0 ? 0 : idx; i < NET_TTN_CUSTOM; i++) gTtnCustom[slot][i].store(0, std::memory_order_relaxed);
}
