// Network sensors (net_sensor.h, net_json.h): the host-tested part - topics,
// payloads, the field mapping, the preset, the table write.
#include "net_json.h"
#include "rf_table.h"
#include "lsensors.h"
#include "value_meta.h"
#include "net_uwn.h"
#include "psram.h"
#include "psram_json.h"
#include "rf_sensors.h"
#include "sources.h"
#include <Arduino.h>   // millis()
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static_assert(NET_TTN_META_SLOTS == NET_SLOTS, "net_uwn.h keeps the TTN custom-field meaning per slot");
NetSlotStatus gNetStatus[NET_SLOTS];
NetLiveStatus gNetLive[NET_SLOTS];

void netSanitize(NetSlotCfg& c)
{
    if (c.type >= NET_TYPE_COUNT) c.type = NET_OFF;
    if (c.type == NET_LINK) {   // UWN-Link: the fields hold the link's settings (net_sensor.h)
        c.format = NET_FMT_LINK;
        if (c.pollSec < UL_SF_MIN || c.pollSec > UL_SF_MAX) c.pollSec = UL_SF_DEFAULT;
        if (c.freshMin < 1 || c.freshMin > NET_FRESH_MIN_MAX) c.freshMin = NET_FRESH_MIN_DEFAULT;
        c.addr[NET_ADDR_LEN - 1] = '\0';
        c.ttn.apiKey[NET_TTN_KEY_LEN] = c.ttn.app[NET_TTN_ID_LEN] = c.ttn.dev[NET_TTN_ID_LEN] = '\0';
        c.ttn.cluster = NET_TTN_EU1;
        c.ttn.live = 0;
        return;
    }
    if (c.format == NET_FMT_LINK) c.format = NET_FMT_JSON;   // a format of the LINK type only
    if (c.format >= NET_FMT_COUNT || (netFormatMqttOnly(c.format) && c.type == NET_REST)) c.format = NET_FMT_JSON;
    if (c.format == NET_FMT_TTN && c.type == NET_MQTT) { c.format = NET_FMT_JSON; c.ttn = NetTtnCfg(); }   // TTN is a REST source
    if (c.freshMin < 1 || c.freshMin > NET_FRESH_MIN_MAX) c.freshMin = NET_FRESH_MIN_DEFAULT;
    if (c.pollSec < NET_POLL_SEC_MIN || c.pollSec > NET_POLL_SEC_MAX) c.pollSec = NET_POLL_SEC_DEFAULT;
    c.addr[NET_ADDR_LEN - 1] = '\0';
    c.ttn.apiKey[NET_TTN_KEY_LEN] = c.ttn.app[NET_TTN_ID_LEN] = c.ttn.dev[NET_TTN_ID_LEN] = '\0';
    if (c.ttn.cluster >= NET_TTN_CLUSTER_COUNT) c.ttn.cluster = NET_TTN_EU1;
    c.ttn.live = c.ttn.live ? 1 : 0;
}

const char* netFormatKey(uint8_t f)
{
    static const char* const keys[NET_FMT_COUNT] = { "json", "plain", "uwn", "ttn", "esphome", "link" };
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

// The prefix without a trailing '/': its length (0 = none).
size_t prefixLen(const char* a)
{
    size_t n = strlen(a);
    while (n && a[n - 1] == '/') n--;
    return n;
}
}

bool netSlotTopicsValid(const NetSlotCfg& c)
{
    if (c.type != NET_MQTT) return true;
    return c.addr[0] != '\0' && !hasMqttWildcard(c.addr) && (c.format != NET_FMT_ESPHOME || prefixLen(c.addr));
}

namespace {
// ESPHome's topics below the prefix (net_sensor.h NET_FMT_ESPHOME)
const char* const ESP_TOPICS[] = { "/sensor/+/state", "/binary_sensor/+/state", "/status" };

// "<object_id>/state" after "<prefix>/<domain>/": the object_id as a key. false = another topic.
bool espObjectKey(const char* rest, char* key)
{
    const char* slash = strchr(rest, '/');
    if (!slash || slash == rest || strcmp(slash, "/state")) return false;
    char id[VP_KEY_LEN * 2];
    const size_t n = (size_t)(slash - rest);
    if (n >= sizeof id) return false;
    memcpy(id, rest, n);
    id[n] = '\0';
    return vpMakeKey(id, key);
}
}

bool netTopicOf(const NetSlotCfg& c, int idx, char* out, size_t len)
{
    if (!len) return false;
    out[0] = '\0';
    if (c.type != NET_MQTT || !c.addr[0] || hasMqttWildcard(c.addr) || idx < 0) return false;
    const size_t la = strlen(c.addr);
    if (c.format == NET_FMT_ESPHOME) {
        const size_t lp = prefixLen(c.addr);
        if (!lp || idx >= (int)(sizeof ESP_TOPICS / sizeof ESP_TOPICS[0])) return false;
        const size_t ls = strlen(ESP_TOPICS[idx]);
        if (lp + ls + 1 > len) return false;
        memcpy(out, c.addr, lp);
        memcpy(out + lp, ESP_TOPICS[idx], ls + 1);
        return true;
    }
    if (idx > 0) return false;   // one topic
    if (c.format != NET_FMT_PLAIN) {
        if (la + 1 > len) return false;
        memcpy(out, c.addr, la + 1);
        return true;
    }
    const bool slash = c.addr[la - 1] == '/';
    if (la + (slash ? 1 : 2) + 1 > len) return false;
    memcpy(out, c.addr, la);
    size_t n = la;
    if (!slash) out[n++] = '/';
    out[n++] = '+';
    out[n] = '\0';
    return true;
}

int netMatchTopic(const NetSlotCfg cfg[NET_SLOTS], const char* topic, char* key, uint8_t* kind)
{
    if (key) key[0] = '\0';
    if (kind) *kind = NET_TK_MESSAGE;
    for (int i = 0; i < NET_SLOTS; i++) {
        const NetSlotCfg& c = cfg[i];
        if (c.type != NET_MQTT || !c.addr[0] || hasMqttWildcard(c.addr)) continue;
        if (c.format == NET_FMT_ESPHOME) {
            const size_t lp = prefixLen(c.addr);
            if (!lp || strncmp(topic, c.addr, lp) || topic[lp] != '/') continue;
            const char* rest = topic + lp;
            char k[VP_KEY_LEN];
            uint8_t tk;
            if (!strcmp(rest, "/status")) { k[0] = '\0'; tk = NET_TK_ESP_STATUS; }
            else if (!strncmp(rest, "/sensor/", 8) && espObjectKey(rest + 8, k)) tk = NET_TK_ESP_SENSOR;
            else if (!strncmp(rest, "/binary_sensor/", 15) && espObjectKey(rest + 15, k)) tk = NET_TK_ESP_BINARY;
            else continue;
            if (key) memcpy(key, k, VP_KEY_LEN);
            if (kind) *kind = tk;
            return i;
        }
        if (c.format != NET_FMT_PLAIN) {
            if (!strcmp(topic, c.addr)) return i;
            continue;
        }
        const size_t la = strlen(c.addr);
        const bool slash = c.addr[la - 1] == '/';
        if (strncmp(topic, c.addr, la) || (!slash && topic[la] != '/')) continue;
        const char* rest = topic + la + (slash ? 0 : 1);
        if (!*rest || strchr(rest, '/')) continue;   // one level only (the subscription is <prefix>/+)
        char k[VP_KEY_LEN];
        if (!vpMakeKey(rest, k)) continue;
        if (key) memcpy(key, k, VP_KEY_LEN);
        if (kind) *kind = NET_TK_NUMBER;
        return i;
    }
    return -1;
}

uint8_t netTopicPayload(uint8_t kind, const char* s, size_t len, float& out)
{
    char b[16];
    while (len && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) { s++; len--; }
    while (len && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) len--;
    size_t n = 0;   // a short word in lower case (ON / OFF / online / nan)
    if (len < sizeof b) { for (; n < len; n++) b[n] = (char)(s[n] >= 'A' && s[n] <= 'Z' ? s[n] - 'A' + 'a' : s[n]); }
    b[n] = '\0';
    const bool word = len < sizeof b;
    switch (kind) {
        case NET_TK_NUMBER:
            return netParseNumber(s, len, out) ? NET_PL_VALUE : NET_PL_BAD;
        case NET_TK_ESP_SENSOR:
            if (netParseNumber(s, len, out)) return NET_PL_VALUE;
            return !len || (word && (!strcmp(b, "nan") || !strcmp(b, "-nan"))) ? NET_PL_NONE : NET_PL_BAD;   // a sensor without a state
        case NET_TK_ESP_BINARY:
            if (!len) return NET_PL_NONE;
            if (word && !strcmp(b, "on"))  { out = 1.0f; return NET_PL_VALUE; }
            if (word && !strcmp(b, "off")) { out = 0.0f; return NET_PL_VALUE; }
            return NET_PL_BAD;
        case NET_TK_ESP_STATUS:
            if (word && !strcmp(b, "online"))  return NET_PL_ONLINE;
            if (word && !strcmp(b, "offline")) return NET_PL_OFFLINE;
            return NET_PL_BAD;
        default:
            return NET_PL_BAD;
    }
}

bool netToRfValues(const VsValues& in, RfValues& out)
{
    out = RfValues();
    auto has = [&in](int f) { return (in.has & (1u << f)) && isfinite(in.v[f]); };
    if (has(VF_TEMP)) { out.ok |= RF_VAL_TEMP; out.tempC = in.v[VF_TEMP]; }
    if (has(VF_HUM)) {
        const long h = lroundf(in.v[VF_HUM]);
        out.ok |= RF_VAL_HUM; out.humidity = (uint8_t)(h < 0 ? 0 : h > 100 ? 100 : h);
    }
    if (has(VF_PRESS)) { out.ok |= RF_VAL_PRESS; out.pressureHpa = in.v[VF_PRESS]; }
    if (has(VF_WIND)) {
        out.ok |= RF_VAL_WIND;
        out.windAvgMs  = in.v[VF_WIND];
        out.windGustMs = has(VF_GUST) ? in.v[VF_GUST] : out.windAvgMs;
        if (has(VF_DIR)) { const float d = fmodf(in.v[VF_DIR], 360.0f); out.windDirDeg = d < 0.0f ? d + 360.0f : d; }
    }
    if (has(VF_RAIN)) { out.ok |= RF_VAL_RAIN;  out.rainTotalMm = in.v[VF_RAIN]; }
    if (has(VF_UV))   { out.ok |= RF_VAL_UV;    out.uvIndex = in.v[VF_UV]; }
    if (has(VF_LUX))  { out.ok |= RF_VAL_LIGHT; out.lightLux = in.v[VF_LUX]; }
    return out.ok != 0;
}

NetExtra::NetExtra(int capacity)
{
    if (capacity < 1) capacity = 1;
    if (capacity > NET_VALUES_MAX) capacity = NET_VALUES_MAX;
    e = (NetValue*)bigAlloc(sizeof(NetValue) * (size_t)capacity);   // PSRAM (internal RAM without)
    if (e) cap = (uint16_t)capacity;
}
NetExtra::~NetExtra() { free(e); }

bool NetExtra::add(const char* key, float v, uint8_t quantity)
{
    if (!key || !key[0]) return false;
    for (int i = 0; i < n; i++) if (!strcmp(e[i].key, key)) { e[i].v = v; e[i].quantity = quantity; return true; }
    if (n >= cap) { if (dropped < 0xFFFF) dropped++; return false; }
    strlcpy(e[n].key, key, sizeof e[n].key);
    e[n].v = v;
    e[n].quantity = quantity;
    n++;
    return true;
}

// The custom keys of an uplink (entries that are no decoder field) into the slot's table (net_uwn.h); the others are forgotten.
namespace {
void ttnMetaSet(int slot, const NetExtra& x)
{
    int k = 0;
    for (int i = 0; i < x.n; i++) {
        if (x.e[i].quantity >= VQ_COUNT || netTtnField(x.e[i].key)) continue;
        if (netTtnCustomStore(slot, k, x.e[i].key, x.e[i].quantity)) k++;
    }
    netTtnCustomClearFrom(slot, k);
}
}

bool netApply(int slot, uint8_t type, const RfValues& v, unsigned long now, const NetPostMeta* meta, const NetExtra* extra)
{
    const bool extras = extra && extra->n;
    if (slot < 0 || slot >= NET_SLOTS || (!v.ok && !extras)) return false;
    const uint32_t id = netSensorId(slot);
    if (!rfIdAccepted(id)) return false;
    if (v.ok) {   // TTN: the fixed decoding into the radio table
        // the slot by the time now (millis()): `now` may be a TTN uplink's time, minutes in the past - the ages of the other
        // entries would underflow and evict a sensor heard a moment ago; the values below keep the uplink's time
        const int idx = rfSlotFor(id, millis(), SRC_RF_FRESH_MS, 0, rfStateOf(id) == RF_STATE_MINE);
        if (idx < 0) return false;
        RfWriter w(idx);
        RfSensorReading& r = *w;
        r.used      = true;
        r.id        = id;
        r.type      = 0;
        r.decoder   = 0;
        r.proto     = type == NET_LINK ? RF_PROTO_LINK : meta ? RF_PROTO_TTN : type == NET_REST ? RF_PROTO_REST : RF_PROTO_MQTT;
        r.rssi      = meta && meta->hasRssi ? meta->rssi : 0.0f;
        if (!meta || meta->hasBattery) r.batteryOk = meta ? meta->batteryOk : true;   // TTN: a flag the uplink left out keeps the last one
        r.packets++;
        unsigned long rainGapMs;
        const float rainDelta = rfStoreValues(r, v, now, rainGapMs);
        w.commit();
        srcRfPacket(idx, v.ok & RF_VAL_WIND, rainDelta, v.ok & RF_VAL_LIGHT, rainGapMs);
    }
    if (extras && meta) ttnMetaSet(slot, *extra);   // a TTN uplink: the custom fields' quantities
    if (extras) for (int i = 0; i < extra->n; i++) {
        if (isnan(extra->e[i].v)) vpPutNone(id, extra->e[i].key, (uint32_t)now);   // no number now (ESPHome "nan"): not the last one
        else vpPut(id, extra->e[i].key, vmCorrectOwner(id, extra->e[i].key, extra->e[i].v), (uint32_t)now);
    }
    if (extra) gNetStatus[slot].valuesDropped = extra->dropped;   // numbers of the last message beyond NET_VALUES_MAX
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

// the decoder's output unit -> metric (TTN, units.cpp the other way round)
float uwnToMetric(uint8_t field, float v, const char* unit)
{
    switch (field) {
        case VF_TEMP:  return netTtnToMetric(NTU_TEMP, v, unit);
        case VF_PRESS: return netTtnToMetric(NTU_PRESS, v, unit);
        case VF_WIND:
        case VF_GUST:  return netTtnToMetric(NTU_WIND, v, unit);
        case VF_RAIN:  return netTtnToMetric(NTU_RAIN, v, unit);
        default:       return v;
    }
}

} // namespace

bool netPath(JsonVariantConst root, const char* path, float& out)
{
    if (!path || !path[0]) return false;
    JsonVariantConst v = root;
    char seg[32];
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

namespace {
// A number into the values: the key from the path ("Soil.Moisture" -> soil_moisture); a clash after flattening ("pm2.5" / "pm2_5")
// gets a suffix _2 .. _9.
bool addPath(NetExtra& out, const char* path, float v)
{
    char key[VP_KEY_LEN];
    if (!vpMakeKey(path, key)) return false;
    for (int n = 2; n < 10; n++) {
        bool taken = false;
        for (int i = 0; i < out.n && !taken; i++) taken = !strcmp(out.e[i].key, key);
        if (!taken) break;
        char sfx[4];
        snprintf(sfx, sizeof sfx, "_%d", n);
        char base[VP_KEY_LEN];
        vpMakeKey(path, base);
        if (strlen(base) + strlen(sfx) >= VP_KEY_LEN) base[VP_KEY_LEN - 1 - strlen(sfx)] = '\0';
        const size_t bl = strlen(base);   // fits: cut above so base + sfx < VP_KEY_LEN
        memcpy(key, base, bl);
        memcpy(key + bl, sfx, strlen(sfx) + 1);
    }
    for (int i = 0; i < out.n; i++) if (!strcmp(out.e[i].key, key)) return false;
    return out.add(key, v);
}

constexpr int COLLECT_DEPTH = 6;
constexpr size_t COLLECT_PATH = 96;
void collect(JsonVariantConst v, char* path, size_t plen, int depth, NetExtra& out)
{
    if (depth > COLLECT_DEPTH) return;
    if (v.is<JsonObjectConst>()) {
        for (JsonPairConst kv : v.as<JsonObjectConst>()) {
            const char* k = kv.key().c_str();
            const size_t kl = strlen(k);
            if (!kl || plen + kl + 2 >= COLLECT_PATH) continue;
            size_t n = plen;
            if (n) path[n++] = '.';
            memcpy(path + n, k, kl); n += kl; path[n] = '\0';
            collect(kv.value(), path, n, depth + 1, out);
            path[plen] = '\0';
        }
    } else if (v.is<JsonArrayConst>()) {
        size_t i = 0;
        for (JsonVariantConst e : v.as<JsonArrayConst>()) {
            char idx[12];
            const int il = snprintf(idx, sizeof idx, "%u", (unsigned)i++);
            if (plen + (size_t)il + 2 >= COLLECT_PATH) continue;
            size_t n = plen;
            if (n) path[n++] = '.';
            memcpy(path + n, idx, (size_t)il); n += (size_t)il; path[n] = '\0';
            collect(e, path, n, depth + 1, out);
            path[plen] = '\0';
        }
    } else if (!v.is<bool>() && v.is<float>()) {
        const float f = v.as<float>();
        if (isfinite(f) && plen) addPath(out, path, f);
    }
}

// "Universal Weather Node": the other node's own names (net_uwn.h) and its units converted to metric.
NetUwnUnits uwnUnits(JsonVariantConst root)
{
    NetUwnUnits u;
    u.temp = root["tempUnit"].as<const char*>();         u.wind = root["windUnit"].as<const char*>();
    u.rain = root["rainUnit"].as<const char*>();         u.rainRate = root["rainRateUnit"].as<const char*>();
    u.press = root["pressureUnit"].as<const char*>();    u.cloudBase = root["cloudBaseUnit"].as<const char*>();
    u.windRun = root["windRunUnit"].as<const char*>();
    return u;
}

void uwnAdd(NetExtra& out, const char* key, float v, const NetUwnUnits& u)
{
    for (int i = 0; i < out.n; i++) if (!strcmp(out.e[i].key, key)) return;   // the first one of a name stays
    out.add(key, netUwnToMetric(key, v, u));
}

void uwnCollectObject(JsonVariantConst v, char* path, size_t plen, int depth, NetExtra& out, const NetUwnUnits& u)
{
    // the generic walk, with the keys of net_uwn.h (snake case) and the unit conversion
    if (depth > COLLECT_DEPTH) return;
    if (v.is<JsonObjectConst>()) {
        for (JsonPairConst kv : v.as<JsonObjectConst>()) {
            const char* k = kv.key().c_str();
            const size_t kl = strlen(k);
            if (!kl || plen + kl + 2 >= COLLECT_PATH) continue;
            size_t n = plen;
            if (n) path[n++] = '.';
            memcpy(path + n, k, kl); n += kl; path[n] = '\0';
            uwnCollectObject(kv.value(), path, n, depth + 1, out, u);
            path[plen] = '\0';
        }
    } else if (v.is<JsonArrayConst>()) {
        size_t i = 0;
        for (JsonVariantConst e : v.as<JsonArrayConst>()) {
            char idx[12];
            const int il = snprintf(idx, sizeof idx, "%u", (unsigned)i++);
            if (plen + (size_t)il + 2 >= COLLECT_PATH) continue;
            size_t n = plen;
            if (n) path[n++] = '.';
            memcpy(path + n, idx, (size_t)il); n += (size_t)il; path[n] = '\0';
            uwnCollectObject(e, path, n, depth + 1, out, u);
            path[plen] = '\0';
        }
    } else if (!v.is<bool>() && v.is<float>()) {
        const float f = v.as<float>();
        char key[VP_KEY_LEN];
        if (isfinite(f) && plen && netUwnPathKey(path, key)) uwnAdd(out, key, f, u);
    }
}

// rfSensors[]: one object per wireless sensor of the other node; its custom ID (else its radio ID) is the prefix of the keys.
void uwnCollectSensors(JsonArrayConst list, NetExtra& out, const NetUwnUnits& u)
{
    for (JsonObjectConst o : list) {
        const char* prefix = o["customId"].as<const char*>();
        if (!prefix || !prefix[0]) prefix = o["id"].as<const char*>();
        if (!prefix || !prefix[0]) continue;
        char p[LS_CUSTOM_ID_MAX + 1];
        { char k[VP_KEY_LEN]; if (!vpMakeKey(prefix, k)) continue; strlcpy(p, k, sizeof p); }
        for (JsonPairConst kv : o) {
            JsonVariantConst v = kv.value();
            if (v.is<bool>() || !v.is<float>()) continue;
            const float f = v.as<float>();
            char key[VP_KEY_LEN];
            if (isfinite(f) && netUwnSensorKey(p, kv.key().c_str(), key)) uwnAdd(out, key, f, u);
        }
    }
}

void uwnCollect(JsonVariantConst root, NetExtra& out)
{
    const NetUwnUnits u = uwnUnits(root);
    JsonObjectConst top = root.as<JsonObjectConst>();
    if (top.isNull()) return;
    char path[COLLECT_PATH] = "";
    for (JsonPairConst kv : top) {
        const char* k = kv.key().c_str();
        JsonVariantConst v = kv.value();
        if (!strcmp(k, "rfSensors")) continue;   // after the station's own values
        if (!strcmp(k, "davis") || !strcmp(k, "alarms")) continue;   // diagnostics and the active alarms, no values
        if (v.is<JsonObjectConst>() || v.is<JsonArrayConst>()) { strlcpy(path, k, sizeof path); uwnCollectObject(v, path, strlen(path), 1, out, u); }
        else if (!v.is<bool>() && v.is<float>()) {
            const float f = v.as<float>();
            char key[VP_KEY_LEN];
            if (isfinite(f) && netUwnTopKey(k, key)) uwnAdd(out, key, f, u);
        }
    }
    if (top["rfSensors"].is<JsonArrayConst>()) uwnCollectSensors(top["rfSensors"].as<JsonArrayConst>(), out, u);
}
} // namespace

void netCollect(JsonVariantConst root, NetExtra& out)
{
    out.clear();
    char path[COLLECT_PATH] = "";
    collect(root, path, 0, 0, out);
}

void netFilter(const NetSlotCfg& c, JsonDocument& filter)
{
    (void)c;
    filter.clear();
    filter.set(true);   // the whole message: every number is a value
}

void netExtract(const NetSlotCfg& c, JsonVariantConst root, NetExtra& out)
{
    out.clear();
    if (c.format == NET_FMT_UWN) uwnCollect(root, out);
    else netCollect(root, out);
}

uint8_t netParseJson(const NetSlotCfg& c, const uint8_t* json, size_t len, NetExtra& out)
{
    out.clear();
    JsonDocument doc(psramJsonAllocator());
    if (deserializeJson(doc, json, len)) return NET_ERR_JSON;
    netExtract(c, doc.as<JsonVariantConst>(), out);
    return out.n ? NET_ERR_NONE : NET_ERR_NO_VALUES;
}

uint8_t netRestResult(const NetSlotCfg& c, int httpCode, DeserializationError err, JsonVariantConst root, NetExtra& out)
{
    out.clear();
    if (httpCode != 200) return NET_ERR_HTTP;
    if (err) return NET_ERR_JSON;
    netExtract(c, root, out);
    return out.n ? NET_ERR_NONE : NET_ERR_NO_VALUES;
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
    up["uplink_message"]["decoded_payload"] = true;   // every field the decoder returned: the fixed keys, the others and the custom fields
    up["uplink_message"]["rx_metadata"][0]["rssi"] = true;   // the first element applies to every gateway
    up["uplink_message"]["rx_metadata"][0]["snr"] = true;
}

uint8_t netTtnExtract(JsonVariantConst res, VsValues& out, NetTtnUplink& up, NetExtra* extra)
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
    if (extra) {
        const JsonObjectConst o = dp.as<JsonObjectConst>();
        // the custom fields first: a name of the decoder's table is also a plain number next to the object, the object's quantity wins
        for (JsonPairConst kv : o) {
            const char* k = kv.key().c_str();
            JsonVariantConst val = kv.value();
            if (!val.is<JsonObjectConst>() || strncmp(k, "custom", 6) || k[6] < '1' || k[6] > '8' || k[7]) continue;
            if (!val["value"].is<float>() || val["value"].is<bool>()) continue;   // a {quantity, unit, value[, name]} of the decoder
            const float cv = val["value"].as<float>();
            if (!isfinite(cv)) continue;
            int q = vpQuantityByKey(val["quantity"].as<const char*>());
            if (q < 0) q = VQ_NUMBER;   // "code_<n>" of a newer firmware, anything unknown
            char key[VP_KEY_LEN];
            const char* name = val["name"].as<const char*>();
            if (!name || !vpMakeKey(name, key)) strlcpy(key, k, sizeof key);
            extra->add(key, cv, (uint8_t)q);
        }
        for (JsonPairConst kv : o) {
            const char* k = kv.key().c_str();
            bool fixed = !strcmp(k, "proto_version");   // the fixed keys travel as the station values above, the version is no value
            for (const TtnKey& t : TTN_KEYS) if (!strcmp(k, t.key)) fixed = true;
            JsonVariantConst val = kv.value();
            if (fixed || !val.is<float>() || val.is<bool>()) continue;   // text, booleans, blocks (status, io_status, sources, warnings, custom fields)
            const float fv = val.as<float>();
            char key[VP_KEY_LEN];
            if (!isfinite(fv) || !vpMakeKey(k, key)) continue;
            bool have = false;
            for (int i = 0; i < extra->n; i++) if (!strcmp(extra->e[i].key, key)) have = true;
            if (have) continue;   // a custom field's name
            const NetTtnField* f = netTtnField(k);
            // a name of the decoder's table for a fixed slot (uwn_names: name -> generic key): the generic key's unit and quantity
            if (!f) f = netTtnField(dp["uwn_names"][k].as<const char*>());
            const char* uk = f ? netTtnUnitKey(f->unit) : nullptr;
            extra->add(key, f ? netTtnToMetric(f->unit, fv, uk ? dp["status"][uk].as<const char*>() : nullptr) : fv, f ? f->quantity : (uint8_t)VQ_COUNT);   // not in the key table: a plain number (no quantity given)
        }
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
    return out.has || (extra && extra->n) ? NET_ERR_NONE : NET_ERR_NO_VALUES;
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

// ---- ESPHome over REST: the event stream (net_json.h) ----

bool netEspEntityKey(const char* id, char key[VP_KEY_LEN], bool& binary)
{
    key[0] = '\0';
    if (!id) return false;
    const char* rest = nullptr;
    if (!strncmp(id, "sensor/", 7)) { binary = false; rest = id + 7; }
    else if (!strncmp(id, "binary_sensor/", 14)) { binary = true; rest = id + 14; }
    else if (!strncmp(id, "sensor-", 7)) { binary = false; rest = id + 7; }
    else if (!strncmp(id, "binary_sensor-", 14)) { binary = true; rest = id + 14; }
    else return false;
    return vpMakeKey(rest, key);
}

bool netEspState(const char* json, size_t len, NetExtra& out)
{
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    const char* nid = doc["name_id"] | (const char*)nullptr;
    const char* id = nid && *nid ? nid : (doc["id"] | (const char*)nullptr);
    char key[VP_KEY_LEN];
    bool binary = false;
    if (!netEspEntityKey(id, key, binary)) return false;
    JsonVariantConst v = doc["value"];
    float f;
    if (binary) {
        if (!v.is<bool>()) return false;
        f = v.as<bool>() ? 1.0f : 0.0f;
    } else {
        if (!v.is<float>() && !v.is<long>()) return false;
        f = v.as<float>();
        if (!(f == f) || f > 3.4e38f || f < -3.4e38f) return false;   // NaN / inf: no reading
    }
    return out.add(key, f);
}

void NetEspEvents::feed(const char* s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        if (c == '\n' && lastCr_) { lastCr_ = false; continue; }   // the LF of a CRLF
        lastCr_ = c == '\r';
        if (c == '\r' || c == '\n') { line(); continue; }
        if (lineLen_ < sizeof(line_) - 1) line_[lineLen_++] = c;
        else lineOver_ = true;
    }
}

void NetEspEvents::line()
{
    line_[lineLen_] = '\0';
    const bool over = lineOver_;
    const size_t n = lineLen_;
    lineLen_ = 0;
    lineOver_ = false;
    if (!n) { dispatch(); return; }
    if (line_[0] == ':') return;   // a comment
    const char* colon = strchr(line_, ':');
    const size_t fl = colon ? (size_t)(colon - line_) : n;
    const char* val = colon ? colon + 1 : line_ + n;
    if (*val == ' ') val++;
    if (fl == 5 && !strncmp(line_, "event", 5)) strlcpy(event_, over ? "" : val, sizeof(event_));
    else if (fl == 4 && !strncmp(line_, "data", 4)) {
        if (over) { dataOver_ = true; return; }
        const size_t vl = strlen(val);
        if (hasData_) { if (dataLen_ + 1 < sizeof(data_)) data_[dataLen_++] = '\n'; else dataOver_ = true; }
        if (dataLen_ + vl < sizeof(data_)) { memcpy(data_ + dataLen_, val, vl); dataLen_ += vl; }
        else dataOver_ = true;
        hasData_ = true;
    }
}

void NetEspEvents::dispatch()
{
    if (hasData_ || event_[0]) {
        events_++;
        if (!dataOver_ && hasData_ && !strcmp(event_, "state") && netEspState(data_, dataLen_, out_)) states_++;
    }
    event_[0] = '\0';
    dataLen_ = 0;
    hasData_ = dataOver_ = false;
}
