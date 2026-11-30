// Network sensors (net_sensor.h, net_json.h): the host-tested part - topics,
// payloads, the field mapping, the preset, the table write.
#include "net_json.h"
#include "psram_json.h"
#include "rf_sensors.h"
#include "sources.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

NetSlotStatus gNetStatus[NET_SLOTS];
NetLiveStatus gNetLive[NET_SLOTS];

void netSanitize(NetSlotCfg& c)
{
    if (c.type >= NET_TYPE_COUNT) c.type = NET_OFF;
    if (c.format >= NET_FMT_COUNT || (c.format == NET_FMT_PLAIN && c.type == NET_REST)) c.format = NET_FMT_JSON;
    if (c.format == NET_FMT_TTN && c.type == NET_MQTT) { c.format = NET_FMT_JSON; memset(c.key, 0, sizeof(c.key)); }   // TTN is a REST source
    if (c.freshMin < 1 || c.freshMin > NET_FRESH_MIN_MAX) c.freshMin = NET_FRESH_MIN_DEFAULT;
    if (c.pollSec < NET_POLL_SEC_MIN || c.pollSec > NET_POLL_SEC_MAX) c.pollSec = NET_POLL_SEC_DEFAULT;
    c.addr[NET_ADDR_LEN - 1] = '\0';
    if (c.format == NET_FMT_TTN) {   // the key area holds the TTN settings
        c.ttn.apiKey[NET_TTN_KEY_LEN] = c.ttn.app[NET_TTN_ID_LEN] = c.ttn.dev[NET_TTN_ID_LEN] = '\0';
        if (c.ttn.cluster >= NET_TTN_CLUSTER_COUNT) c.ttn.cluster = NET_TTN_EU1;
        c.ttn.live = c.ttn.live ? 1 : 0;
    } else {
        for (int f = 0; f < VF_COUNT; f++) c.key[f][NET_KEY_LEN - 1] = '\0';
    }
}

const char* netFormatKey(uint8_t f)
{
    static const char* const keys[NET_FMT_COUNT] = { "json", "plain", "uwn", "ttn" };
    return f < NET_FMT_COUNT ? keys[f] : "";
}

const char* netErrKey(uint8_t e)
{
    static const char* const keys[] = { "", "http", "json", "noValues", "refused", "wait", "tls", "old" };
    return e < sizeof(keys) / sizeof(keys[0]) ? keys[e] : "";
}

bool netParseNumber(const char* s, size_t len, float& out)
{
    char b[32];
    while (len && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) { s++; len--; }
    while (len && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) len--;
    if (!len || len >= sizeof(b)) return false;
    memcpy(b, s, len);
    b[len] = '\0';
    char* end = nullptr;
    const float v = strtof(b, &end);
    if (end == b || *end || !isfinite(v)) return false;
    out = v;
    return true;
}

namespace {
bool hasMqttWildcard(const char* s) { return strpbrk(s, "+#") != nullptr; }
}

bool netSlotTopicsValid(const NetSlotCfg& c)
{
    if (c.type != NET_MQTT) return true;
    if (hasMqttWildcard(c.addr)) return false;
    if (c.format != NET_FMT_PLAIN) return c.addr[0] != '\0';
    for (int f = 0; f < VF_COUNT; f++) if (hasMqttWildcard(c.key[f])) return false;
    return true;
}

bool netTopicOf(const NetSlotCfg& c, int field, char* out, size_t len)
{
    if (c.type != NET_MQTT || !len) return false;
    out[0] = '\0';
    if (hasMqttWildcard(c.addr)) return false;
    if (c.format == NET_FMT_PLAIN) {
        if (field < 0 || field >= VF_COUNT || !c.key[field][0] || hasMqttWildcard(c.key[field])) return false;
        const size_t la = strlen(c.addr), lk = strlen(c.key[field]);
        if (la + lk + 1 > len) return false;
        memcpy(out, c.addr, la);
        memcpy(out + la, c.key[field], lk + 1);
        return true;
    }
    if (field != -1 || !c.addr[0] || strlen(c.addr) + 1 > len) return false;
    strcpy(out, c.addr);
    return true;
}

int netMatchTopic(const NetSlotCfg cfg[NET_SLOTS], const char* topic, int* field)
{
    for (int i = 0; i < NET_SLOTS; i++) {
        const NetSlotCfg& c = cfg[i];
        if (c.type != NET_MQTT) continue;
        if (c.format != NET_FMT_PLAIN) {
            if (c.addr[0] && !strcmp(topic, c.addr)) { if (field) *field = -1; return i; }
            continue;
        }
        const size_t la = strlen(c.addr);
        if (strncmp(topic, c.addr, la)) continue;
        for (int f = 0; f < VF_COUNT; f++)
            if (c.key[f][0] && !strcmp(topic + la, c.key[f])) { if (field) *field = f; return i; }
    }
    return -1;
}

bool netToRfValues(uint8_t format, const VsValues& in, NetWindMemo& slotMemo, RfValues& out)
{
    out = RfValues();
    NetWindMemo thisMessageOnly;
    NetWindMemo& memo = format == NET_FMT_PLAIN ? slotMemo : thisMessageOnly;
    auto has = [&in](int f) { return (in.has & (1u << f)) && isfinite(in.v[f]); };
    if (has(VF_TEMP)) { out.ok |= RF_VAL_TEMP; out.tempC = in.v[VF_TEMP]; }
    if (has(VF_HUM)) {
        const long h = lroundf(in.v[VF_HUM]);
        out.ok |= RF_VAL_HUM; out.humidity = (uint8_t)(h < 0 ? 0 : h > 100 ? 100 : h);
    }
    if (has(VF_PRESS)) { out.ok |= RF_VAL_PRESS; out.pressureHpa = in.v[VF_PRESS]; }
    if (has(VF_GUST))  { memo.gust = in.v[VF_GUST]; memo.gustKnown = true; }
    if (has(VF_DIR))   { float d = fmodf(in.v[VF_DIR], 360.0f); memo.dir = d < 0.0f ? d + 360.0f : d; memo.dirKnown = true; }
    if (has(VF_WIND)) {
        out.ok |= RF_VAL_WIND;
        out.windAvgMs  = in.v[VF_WIND];
        out.windGustMs = memo.gustKnown ? memo.gust : out.windAvgMs;
        out.windDirDeg = memo.dirKnown ? memo.dir : 0.0f;
    }
    if (has(VF_RAIN)) { out.ok |= RF_VAL_RAIN;  out.rainTotalMm = in.v[VF_RAIN]; }
    if (has(VF_UV))   { out.ok |= RF_VAL_UV;    out.uvIndex = in.v[VF_UV]; }
    if (has(VF_LUX))  { out.ok |= RF_VAL_LIGHT; out.lightLux = in.v[VF_LUX]; }
    return out.ok != 0;
}

bool netApply(int slot, uint8_t type, const RfValues& v, unsigned long now, const NetPostMeta* meta)
{
    if (slot < 0 || slot >= NET_SLOTS || !v.ok) return false;
    const uint32_t id = netSensorId(slot);
    if (!rfIdAccepted(id)) return false;
    const int idx = rfSlotFor(id, now, SRC_RF_FRESH_MS, 0, rfStateOf(id) == RF_STATE_MINE);
    if (idx < 0) return false;
    RfSensorReading& r = gRfSensors[idx];
    r.used      = true;
    r.id        = id;
    r.type      = 0;
    r.decoder   = 0;
    r.proto     = meta ? RF_PROTO_TTN : type == NET_REST ? RF_PROTO_REST : RF_PROTO_MQTT;
    r.rssi      = meta && meta->hasRssi ? meta->rssi : 0.0f;
    if (!meta || meta->hasBattery) r.batteryOk = meta ? meta->batteryOk : true;   // TTN: a flag the uplink left out keeps the last one
    r.packets++;
    unsigned long rainGapMs;
    const float rainDelta = rfStoreValues(r, v, now, rainGapMs);
    srcRfPacket(idx, v.ok & RF_VAL_WIND, rainDelta, v.ok & RF_VAL_LIGHT, rainGapMs);
    return true;
}

// ---- JSON ----

namespace {
bool digits(const char* s)
{
    if (!*s) return false;
    for (; *s; s++) if (*s < '0' || *s > '9') return false;
    return true;
}

// The preset: what another node of this firmware puts into <prefix>/data and
// /api/data (json_payload.cpp), and the unit field of each value.
struct UwnKey { uint8_t field; const char* key; const char* unitKey; };
const UwnKey UWN_KEYS[] = {
    { VF_TEMP,  "temp",           "tempUnit" },
    { VF_HUM,   "humidityPct",    nullptr },
    { VF_PRESS, "pressureAbs",    "pressureUnit" },
    { VF_WIND,  "windSpeed",      "windUnit" },
    { VF_GUST,  "windGust",       "windUnit" },
    { VF_DIR,   "windDirDeg",     nullptr },
    { VF_RAIN,  "rainSinceStart", "rainUnit" },
    { VF_UV,    "uvIndex",        nullptr },
    { VF_LUX,   "lightLux",       nullptr },
};

// another node's output unit -> metric (units.cpp, the other way round)
float uwnToMetric(uint8_t field, float v, const char* unit)
{
    if (!unit) return v;
    switch (field) {
        case VF_TEMP:  return !strcmp(unit, "F") ? (v - 32.0f) / 1.8f : v;
        case VF_PRESS: return !strcmp(unit, "inHg") ? v * 33.8639f : v;
        case VF_WIND:
        case VF_GUST:  return !strcmp(unit, "km/h") ? v / 3.6f : !strcmp(unit, "mph") ? v / 2.23694f : v;
        case VF_RAIN:  return !strcmp(unit, "in") ? v * 25.4f : v;
        default:       return v;
    }
}

void filterPath(JsonDocument& filter, const char* path)
{
    if (!path || !path[0]) return;
    if (filter.isNull()) filter.to<JsonObject>();
    JsonVariant v = filter.as<JsonVariant>();
    char seg[NET_KEY_LEN];
    for (const char* p = path; *p;) {
        if (v.is<bool>()) return;   // a shorter path keeps this whole part already
        const char* dot = strchr(p, '.');
        const size_t n = dot ? (size_t)(dot - p) : strlen(p);
        if (!n || n >= sizeof(seg)) return;
        memcpy(seg, p, n);
        seg[n] = '\0';
        JsonVariant child;
        if (digits(seg)) {   // an array index: the filter's first element applies to every element
            JsonArray a = v.is<JsonArray>() ? v.as<JsonArray>() : v.to<JsonArray>();
            child = a.size() ? a[0].as<JsonVariant>() : a.add<JsonVariant>();
        } else {             // existing parts are kept (two keys under "main")
            JsonObject o = v.is<JsonObject>() ? v.as<JsonObject>() : v.to<JsonObject>();
            child = o[(const char*)seg].as<JsonVariant>();
            if (child.isUnbound()) child = o[(const char*)seg].to<JsonVariant>();
        }
        v = child;
        if (!dot) break;
        p = dot + 1;
    }
    v.set(true);
}
} // namespace

bool netPath(JsonVariantConst root, const char* path, float& out)
{
    if (!path || !path[0]) return false;
    JsonVariantConst v = root;
    char seg[NET_KEY_LEN];
    for (const char* p = path; *p;) {
        const char* dot = strchr(p, '.');
        const size_t n = dot ? (size_t)(dot - p) : strlen(p);
        if (!n || n >= sizeof(seg)) return false;
        memcpy(seg, p, n);
        seg[n] = '\0';
        if (v.is<JsonArrayConst>() && digits(seg)) v = v[(size_t)strtoul(seg, nullptr, 10)];
        else if (v.is<JsonObjectConst>()) v = v[(const char*)seg];
        else return false;
        if (v.isNull()) return false;
        if (!dot) break;
        p = dot + 1;
        if (!*p) return false;
    }
    if (v.is<bool>()) return false;
    if (v.is<float>()) {
        const float f = v.as<float>();
        if (!isfinite(f)) return false;
        out = f;
        return true;
    }
    const char* s = v.as<const char*>();
    return s && netParseNumber(s, strlen(s), out);
}

void netFilter(const NetSlotCfg& c, JsonDocument& filter)
{
    filter.clear();
    if (c.format == NET_FMT_UWN) {
        for (const UwnKey& k : UWN_KEYS) {
            filter[k.key] = true;
            if (k.unitKey) filter[k.unitKey] = true;
        }
        return;
    }
    for (int f = 0; f < VF_COUNT; f++) filterPath(filter, c.key[f]);
}

void netExtract(const NetSlotCfg& c, JsonVariantConst root, VsValues& out)
{
    out = VsValues();
    float v;
    if (c.format == NET_FMT_UWN) {
        for (const UwnKey& k : UWN_KEYS) {
            if (!netPath(root, k.key, v)) continue;
            out.v[k.field] = uwnToMetric(k.field, v, k.unitKey ? root[k.unitKey].as<const char*>() : nullptr);
            out.has |= (uint16_t)(1u << k.field);
        }
        return;
    }
    for (int f = 0; f < VF_COUNT; f++)
        if (c.key[f][0] && netPath(root, c.key[f], v)) { out.v[f] = v; out.has |= (uint16_t)(1u << f); }
}

uint8_t netParseJson(const NetSlotCfg& c, const uint8_t* json, size_t len, VsValues& out)
{
    out = VsValues();
    JsonDocument filter(psramJsonAllocator()), doc(psramJsonAllocator());
    netFilter(c, filter);
    if (deserializeJson(doc, json, len, DeserializationOption::Filter(filter))) return NET_ERR_JSON;
    netExtract(c, doc.as<JsonVariantConst>(), out);
    return out.has ? NET_ERR_NONE : NET_ERR_NO_VALUES;
}

uint8_t netRestResult(const NetSlotCfg& c, int httpCode, DeserializationError err, JsonVariantConst root, VsValues& out)
{
    out = VsValues();
    if (httpCode != 200) return NET_ERR_HTTP;
    if (err) return NET_ERR_JSON;
    netExtract(c, root, out);
    return out.has ? NET_ERR_NONE : NET_ERR_NO_VALUES;
}

// ---- The Things Network (Storage Integration) ----

bool netTtnIdValid(const char* s)
{
    const size_t n = strlen(s);
    if (n < 1 || n > NET_TTN_ID_LEN || s[0] == '-' || s[n - 1] == '-') return false;
    for (const char* p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-')) return false;
    return true;
}

bool netTtnKeyValid(const char* s)
{
    const size_t n = strlen(s);
    if (n < 1 || n > NET_TTN_KEY_LEN) return false;
    for (const char* p = s; *p; p++) if (*p <= ' ' || *p >= 0x7F) return false;   // goes into a header
    return true;
}

bool netTtnCfgValid(const NetSlotCfg& c)
{
    return c.type == NET_REST && c.format == NET_FMT_TTN && c.ttn.cluster < NET_TTN_CLUSTER_COUNT &&
           netTtnIdValid(c.ttn.app) && netTtnIdValid(c.ttn.dev) && netTtnKeyValid(c.ttn.apiKey);
}

const char* netTtnHost(uint8_t cluster)
{
    static const char* const hosts[NET_TTN_CLUSTER_COUNT] = { "eu1.cloud.thethings.network", "nam1.cloud.thethings.network",
                                                              "au1.cloud.thethings.network" };
    return cluster < NET_TTN_CLUSTER_COUNT ? hosts[cluster] : hosts[NET_TTN_EU1];
}

const char* netTtnClusterKey(uint8_t cluster)
{
    static const char* const keys[NET_TTN_CLUSTER_COUNT] = { "eu1", "nam1", "au1" };
    return cluster < NET_TTN_CLUSTER_COUNT ? keys[cluster] : keys[NET_TTN_EU1];
}

bool netTtnUrl(const NetSlotCfg& c, const char* after, char* out, size_t len)
{
    if (!out || !len) return false;
    out[0] = '\0';
    if (!netTtnCfgValid(c)) return false;
    // received_at as TTN sent it: digits, '-', ':', '.', 'T', 'Z' only (never anything that breaks the query)
    for (const char* p = after ? after : ""; *p; p++)
        if (!((*p >= '0' && *p <= '9') || *p == '-' || *p == ':' || *p == '.' || *p == 'T' || *p == 'Z')) return false;
    const int n = snprintf(out, len,
        "https://%s/api/v3/as/applications/%s/devices/%s/packages/storage/uplink_message"
        "?limit=1&order=-received_at%s%s"
        "&field_mask=up.uplink_message.decoded_payload,up.uplink_message.rx_metadata",
        netTtnHost(c.ttn.cluster), c.ttn.app, c.ttn.dev, after && after[0] ? "&after=" : "", after ? after : "");
    return n > 0 && (size_t)n < len;
}

bool netRfc3339Epoch(const char* s, int64_t& out)
{
    // YYYY-MM-DDTHH:MM:SS[.f...]Z (UTC; the fraction is dropped)
    int v[6];
    static const int pos[6] = { 0, 5, 8, 11, 14, 17 }, width[6] = { 4, 2, 2, 2, 2, 2 };
    static const char sep[] = "-- ::";
    if (!s || strlen(s) < 20) return false;
    for (int i = 0; i < 6; i++) {
        v[i] = 0;
        for (int k = 0; k < width[i]; k++) {
            const char ch = s[pos[i] + k];
            if (ch < '0' || ch > '9') return false;
            v[i] = v[i] * 10 + (ch - '0');
        }
        if (i < 5 && s[pos[i] + width[i]] != (i == 2 ? 'T' : sep[i])) return false;
    }
    const char* t = s + 19;
    if (*t == '.') { t++; if (*t < '0' || *t > '9') return false; while (*t >= '0' && *t <= '9') t++; }
    if (t[0] != 'Z' || t[1]) return false;
    const int Y = v[0], M = v[1], D = v[2];
    if (Y < 1970 || M < 1 || M > 12 || D < 1 || D > 31 || v[3] > 23 || v[4] > 59 || v[5] > 60) return false;
    // days from civil (Howard Hinnant)
    const int y = M <= 2 ? Y - 1 : Y;
    const int era = y / 400, yoe = y - era * 400;
    const int doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = (int64_t)era * 146097 + doe - 719468;
    out = days * 86400 + v[3] * 3600 + v[4] * 60 + v[5];
    return true;
}

uint32_t netTtnAgeSec(int64_t nowEpoch, int64_t receivedEpoch)
{
    return nowEpoch > receivedEpoch ? (uint32_t)(nowEpoch - receivedEpoch) : 0;
}

namespace {
// The decoder's output (chirpstack/decoder.js) per value; the unit is the
// string in status.<unitKey>, the same ones as the UWN preset's.
struct TtnKey { uint8_t field; const char* key; const char* unitKey; };
const TtnKey TTN_KEYS[] = {
    { VF_TEMP,  "bme280_temperature_c",    "temperature_unit" },
    { VF_HUM,   "bme280_humidity_pct",     nullptr },
    { VF_PRESS, "bme280_pressure_abs_hpa", "pressure_unit" },
    { VF_WIND,  "wind_speed_avg",          "wind_speed_unit" },
    { VF_GUST,  "wind_gust",               "wind_speed_unit" },
    { VF_DIR,   "wind_direction_deg",      nullptr },
    { VF_RAIN,  "rain_since_start_mm",     "rain_unit" },
    { VF_UV,    "uv_index",                nullptr },
    { VF_LUX,   "light_lux",               nullptr },
};
}

void netTtnFilter(JsonDocument& filter, bool wrapped)
{
    filter.clear();
    JsonObject up = wrapped ? filter["result"].to<JsonObject>() : filter.to<JsonObject>();
    up["received_at"] = true;
    JsonObject dp = up["uplink_message"].to<JsonObject>()["decoded_payload"].to<JsonObject>();
    for (const TtnKey& k : TTN_KEYS) {
        dp[k.key] = true;
        if (k.unitKey) dp["status"][k.unitKey] = true;
    }
    dp["wireless_battery_low"] = true;
    up["uplink_message"]["rx_metadata"][0]["rssi"] = true;   // the first element applies to every gateway
    up["uplink_message"]["rx_metadata"][0]["snr"] = true;
}

uint8_t netTtnExtract(JsonVariantConst res, VsValues& out, NetTtnUplink& up)
{
    out = VsValues();
    up = NetTtnUplink();
    const char* at = res["received_at"].as<const char*>();
    int64_t e;
    if (!at || strlen(at) >= sizeof(up.receivedAt) || !netRfc3339Epoch(at, e)) return NET_ERR_JSON;
    strcpy(up.receivedAt, at);
    up.epoch = e;
    JsonVariantConst msg = res["uplink_message"];
    JsonVariantConst dp = msg["decoded_payload"];
    float v;
    for (const TtnKey& k : TTN_KEYS) {
        if (!netPath(dp, k.key, v)) continue;
        out.v[k.field] = uwnToMetric(k.field, v, k.unitKey ? dp["status"][k.unitKey].as<const char*>() : nullptr);
        out.has |= (uint16_t)(1u << k.field);
    }
    JsonVariantConst low = dp["wireless_battery_low"];
    if (low.is<bool>()) { up.hasBattery = true; up.batteryOk = !low.as<bool>(); }
    JsonArrayConst gw = msg["rx_metadata"].as<JsonArrayConst>();
    up.gateways = (uint8_t)(gw.size() > 255 ? 255 : gw.size());
    for (JsonVariantConst g : gw) {   // the best gateway: highest RSSI, its SNR
        if (!g["rssi"].is<float>() || !isfinite(g["rssi"].as<float>())) continue;
        const float r = g["rssi"].as<float>();
        if (up.hasSignal && r <= up.rssi) continue;
        up.hasSignal = true;
        up.rssi = r;
        up.snr = g["snr"].is<float>() ? g["snr"].as<float>() : 0.0f;
    }
    return out.has ? NET_ERR_NONE : NET_ERR_NO_VALUES;
}

// ---- TTN live delivery (MQTT) ----

bool netTtnMqttUser(const NetSlotCfg& c, char* out, size_t len)
{
    if (!out || !len) return false;
    out[0] = '\0';
    if (!netTtnCfgValid(c)) return false;
    const int n = snprintf(out, len, "%s@ttn", c.ttn.app);
    if (n > 0 && (size_t)n < len) return true;
    out[0] = '\0';
    return false;
}

bool netTtnMqttTopic(const NetSlotCfg& c, char* out, size_t len)
{
    if (!out || !len) return false;
    out[0] = '\0';
    if (!netTtnCfgValid(c)) return false;
    const int n = snprintf(out, len, "v3/%s@ttn/devices/%s/up", c.ttn.app, c.ttn.dev);
    if (n > 0 && (size_t)n < len) return true;
    out[0] = '\0';
    return false;
}

unsigned long netTtnMqttBackoffMs(unsigned fails)
{
    static const unsigned long ms[] = { 0, 10000UL, 30000UL, 60000UL, 300000UL };
    return ms[fails < 4 ? fails : 4];
}

uint8_t netTtnMqttErr(int st, int tlsError)
{
    if (tlsError) return NLE_TLS;   // certificate / handshake (the stack's code)
    switch (st) {
        case 0:  return NLE_NONE;
        case -4: return NLE_TIMEOUT;
        case -3: return NLE_LOST;
        case -2: return NLE_CONNECT;
        case -1: return NLE_LOST;
        case 4:  return NLE_CREDENTIALS;
        case 5:  return NLE_UNAUTHORIZED;
        case 1: case 2: case 3: return NLE_SERVER;
        default: return NLE_CONNECT;
    }
}

const char* netTtnMqttErrKey(uint8_t e)
{
    static const char* const keys[] = { "", "tls", "connect", "timeout", "credentials", "unauthorized", "server", "lost", "wait" };
    return e < sizeof(keys) / sizeof(keys[0]) ? keys[e] : "";
}

int netRfc3339Cmp(const char* a, const char* b)
{
    int64_t ea, eb;
    if (!netRfc3339Epoch(a, ea) || !netRfc3339Epoch(b, eb)) return 2;
    if (ea != eb) return ea < eb ? -1 : 1;
    const char* fa = a + 19;
    const char* fb = b + 19;
    if (*fa == '.') fa++; else fa = "";
    if (*fb == '.') fb++; else fb = "";
    for (;;) {   // fraction digits, a missing digit is 0
        const bool ha = *fa >= '0' && *fa <= '9', hb = *fb >= '0' && *fb <= '9';
        if (!ha && !hb) return 0;
        const char da = ha ? *fa : '0', db = hb ? *fb : '0';
        if (da != db) return da < db ? -1 : 1;
        if (ha) fa++;
        if (hb) fb++;
    }
}
