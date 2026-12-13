#include "alarms.h"
#include "json_copy.h"
#include "lsensors.h"
#include <stddef.h>
#include "units.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

AlarmEvent alarmStep(const AlarmRule& r, AlarmState& s, bool valid, float v, uint32_t now)
{
    s.valid = valid;
    if (!r.enabled || r.src == AS_OFF) {
        const bool was = s.active;
        s = AlarmState();
        return was ? AE_CLEAR : AE_NONE;
    }
    if (!valid || !isfinite(v)) {   // no data: neither raise nor clear; a pending raise starts over
        s.pendingSince = 0;
        if (s.active && r.src == AS_VALUE) {   // ... but a value that is gone for good must not hold the alarm: clear after the hold time
            if (!s.noValueSince) s.noValueSince = now ? now : 1;
            if (now - s.noValueSince >= ALARM_NO_VALUE_CLEAR_SEC) { s.active = false; s.noValueSince = 0; return AE_CLEAR; }
        }
        return AE_NONE;
    }
    s.noValueSince = 0;
    s.value = v;
    const bool raiseCond = r.above ? v > r.raise : v < r.raise;
    const bool clearCond = r.above ? v <= r.clear : v >= r.clear;
    if (!s.active) {
        if (!raiseCond) { s.pendingSince = 0; return AE_NONE; }
        if (!s.pendingSince) s.pendingSince = now ? now : 1;
        if (now - s.pendingSince < (uint32_t)r.minDurationMin * 60U) return AE_NONE;
        s.active = true;
        s.since = s.lastNotify = now;
        s.pendingSince = 0;
        return AE_RAISE;
    }
    if (clearCond) {
        s.active = false;
        s.pendingSince = 0;
        return AE_CLEAR;
    }
    if (r.repeatMin && now - s.lastNotify >= (uint32_t)r.repeatMin * 60U) {
        s.lastNotify = now;
        return AE_REPEAT;
    }
    return AE_NONE;
}

PhKind alarmKind(const AlarmRule& r)
{
    if (r.src == AS_VALUE) return r.valueQuantity < VQ_COUNT ? VP_QUANTITIES[r.valueQuantity].kind : PK_PLAIN;
    return PK_PLAIN;
}

const char* alarmSrcKey(uint8_t src)
{
    static const char* const k[AS_COUNT] = { "off", "value", "status", "frost", "fog", "sultry" };
    return src < AS_COUNT ? k[src] : "off";
}

const char* alarmStatusKey(uint8_t f)
{
    static const char* const k[AST_COUNT] = { "silentMin", "batteryLow", "receptionPct", "leak" };
    return f < AST_COUNT ? k[f] : "silentMin";
}

const char* alarmChannelKey(uint8_t c)
{
    static const char* const k[AC_COUNT] = { "ntfy", "pushover", "telegram", "mqtt", "webhook" };
    return c < AC_COUNT ? k[c] : "";
}

uint8_t alarmStatusMask(bool radio, bool leak)
{
    uint8_t m = (1u << AST_SILENT_MIN) | (1u << AST_BATTERY_LOW);
    if (radio) m |= 1u << AST_RECEPTION_PCT;
    if (leak)  m |= 1u << AST_LEAK;
    return m;
}

namespace {
struct StRow { const char* key; uint8_t quantity; };
const StRow STATION_ROWS[] = {
    { "temp", VQ_TEMPERATURE }, { "feels", VQ_TEMPERATURE }, { "hum", VQ_HUMIDITY }, { "dew", VQ_TEMPERATURE }, { "qnh", VQ_PRESSURE },
    { "qnh.trend3h", VQ_PRESSURE }, { "wind", VQ_WIND_SPEED }, { "gust", VQ_WIND_SPEED }, { "rain.rate", VQ_PRECIPITATION_RATE },
    { "rain.today", VQ_PRECIPITATION }, { "rain.1h", VQ_PRECIPITATION }, { "uv", VQ_UV_INDEX } };
}

uint8_t alarmStationQuantity(const char* key)
{
    for (size_t i = 0; key && i < sizeof STATION_ROWS / sizeof STATION_ROWS[0]; i++) if (!strcmp(STATION_ROWS[i].key, key)) return STATION_ROWS[i].quantity;
    return VQ_NUMBER;
}

bool alarmTemplate(int tpl, AlarmRule& r, const char* lightningIid)
{
    if (tpl == ALARM_TPL_THUNDER && (!lightningIid || !lightningIid[0])) return false;
    r = AlarmRule();
    r.enabled = 1;
    r.above = 1;
    r.allClear = 1;
    r.raise = 0.5f; r.clear = 0.5f;
    switch (tpl) {
        case 0: r.src = AS_FROST;  strcpy(r.name, "Frost");  break;
        case 1: r.src = AS_FOG;    strcpy(r.name, "Fog");    break;
        case 2: r.src = AS_SULTRY; strcpy(r.name, "Sultry"); break;
        case 3: r.src = AS_VALUE; strcpy(r.ref, "station.qnh.trend3h"); r.valueQuantity = VQ_PRESSURE;
                r.above = 0; r.raise = -6.0f; r.clear = -3.0f; r.priority = 4; strcpy(r.name, "Storm"); break;
        case 4: r.src = AS_VALUE; strcpy(r.ref, "station.rain.rate"); r.valueQuantity = VQ_PRECIPITATION_RATE;
                r.raise = 0.1f; r.clear = 0.0f; r.allClear = 0; strcpy(r.name, "Rain"); break;
        case ALARM_TPL_THUNDER:   // the distance of the last strike; after the storm the value goes away and the alarm clears (ALARM_NO_VALUE_CLEAR_SEC)
                r.src = AS_VALUE; snprintf(r.ref, sizeof r.ref, "@%s.lightning_km", lightningIid); r.valueQuantity = VQ_NUMBER;
                r.above = 0; r.raise = 10.0f; r.clear = 15.0f; r.priority = 4; strcpy(r.name, "Thunderstorm"); break;
        default: return false;
    }
    return true;
}

float alarmToDisplay(PhKind k, float m, const Config& c) { return unitOut(k, m, c); }
float alarmFromDisplay(PhKind k, float d, const Config& c) { return unitIn(k, d, c); }

const char* alarmUnit(const AlarmRule& r, const Config& c)
{
    if (r.src == AS_STATUS) return r.status == AST_RECEPTION_PCT ? "%" : r.status == AST_SILENT_MIN ? "min" : "";
    if (r.src != AS_VALUE) return "";
    const PhKind k = alarmKind(r);
    if (k != PK_PLAIN) return unitLabelOf(k, "", c);   // "C" / "km/h" ...: units.h
    return r.valueQuantity < VQ_COUNT ? VP_QUANTITIES[r.valueQuantity].unit : "";
}

namespace {
constexpr uint32_t ALARM_MAGIC    = 0x414C5234;   // "ALR4": value references (step 4c-2 D)
constexpr uint32_t ALARM_MAGIC_V3 = 0x414C5233;   // "ALR3": sensorInternalId (A5c) + valueKey (AS_VALUE), the per-value sources
constexpr uint32_t ALARM_MAGIC_V2 = 0x414C5232;   // "ALR2": no valueKey
constexpr uint32_t ALARM_MAGIC_V1 = 0x414C5231;   // "ALR1": uint32_t rfId where sensorInternalId is

// The 4.0.x rule (ALR3), as it was stored: its own source and wireless-sensor field numbering.
enum OldSrc : uint8_t { O_OFF = 0, O_TEMP, O_FEELS, O_HUM, O_DEW, O_QNH, O_PTEND, O_WIND, O_GUST, O_RAINRATE, O_RAINDAY, O_RAIN1H, O_UV,
                        O_FROST, O_FOG, O_SULTRY, O_RF, O_VALUE, O_COUNT };
enum OldField : uint8_t { OF_TEMP = 0, OF_HUM, OF_WIND, OF_GUST, OF_UV, OF_LUX, OF_LEAK, OF_LIGHTNING_KM, OF_MOISTURE, OF_CO2, OF_PM25,
                          OF_SILENT_MIN, OF_BATTERY_LOW, OF_RECEPTION_PCT, OF_COUNT };
struct OldRule {
    uint8_t  src = 0, enabled = 0, rfField = 0, above = 1, priority = 3, channels = 0, allClear = 0, valueQuantity = VQ_NUMBER;
    char     sensorInternalId[8] = "";
    char     valueKey[VP_KEY_LEN] = "";
    float    raise = 0.0f, clear = 0.0f;
    uint16_t minDurationMin = 0, repeatMin = 0;
    char     name[24] = "", msg[72] = "", clearMsg[48] = "";
};
constexpr size_t OLD_ID_AT   = offsetof(OldRule, sensorInternalId);
constexpr size_t OLD_KEY_AT  = offsetof(OldRule, valueKey);
constexpr size_t OLD_TAIL_AT = offsetof(OldRule, raise);
constexpr size_t OLD_TAIL    = sizeof(OldRule) - OLD_TAIL_AT;
static_assert(OLD_KEY_AT == OLD_ID_AT + sizeof(OldRule::sensorInternalId) && OLD_TAIL_AT == OLD_KEY_AT + sizeof(OldRule::valueKey), "layout of the 4.0.x AlarmRule");
constexpr size_t ALARM_V3_BLOB = 4 + sizeof(OldRule) * ALARM_RULES + 4;
constexpr size_t ALARM_V2_RULE = OLD_ID_AT + sizeof(OldRule::sensorInternalId) + OLD_TAIL;   // "ALR2" rule
constexpr size_t ALARM_V2_BLOB = 4 + ALARM_V2_RULE * ALARM_RULES + 4;
constexpr size_t ALARM_V1_RULE = OLD_ID_AT + 4 + OLD_TAIL;   // "ALR1" rule: the 4-byte radio ID
constexpr size_t ALARM_V1_BLOB = 4 + ALARM_V1_RULE * ALARM_RULES + 4;
static_assert(ALARM_BLOB_SIZE <= ALARM_BLOB_READ_MAX && ALARM_V3_BLOB <= ALARM_BLOB_READ_MAX, "alarm blobs beyond the loader's read ceiling");

uint32_t fnv1a(const uint8_t* p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

// One 4.0.x rule -> the current one.
void convertOld(const OldRule& o, AlarmRule& r)
{
    r = AlarmRule();
    r.enabled = o.enabled; r.above = o.above; r.priority = o.priority; r.channels = o.channels; r.allClear = o.allClear;
    r.raise = o.raise; r.clear = o.clear; r.minDurationMin = o.minDurationMin; r.repeatMin = o.repeatMin;
    memcpy(r.name, o.name, sizeof r.name); memcpy(r.msg, o.msg, sizeof r.msg); memcpy(r.clearMsg, o.clearMsg, sizeof r.clearMsg);
    static const char* const STATION[] = { nullptr, "temp", "feels", "hum", "dew", "qnh", "qnh.trend3h", "wind", "gust", "rain.rate", "rain.today", "rain.1h", "uv" };
    const bool idOk = lsIsInternalId(o.sensorInternalId);
    switch (o.src) {
        case O_FROST: r.src = AS_FROST; break;
        case O_FOG:   r.src = AS_FOG; break;
        case O_SULTRY: r.src = AS_SULTRY; break;
        case O_VALUE:
            if (idOk && o.valueKey[0]) {
                r.src = AS_VALUE;
                snprintf(r.ref, sizeof r.ref, "@%s.%s", o.sensorInternalId, o.valueKey);
                r.valueQuantity = o.valueQuantity < VQ_COUNT ? o.valueQuantity : (uint8_t)VQ_NUMBER;
            }
            break;   // a rule without a value to watch is dropped (as before)
        case O_RF: {
            static const char* const KEY[OF_COUNT] = { "temp", "hum", "wind", "gust", "uv", "lux", nullptr, "lightning_km", "moist", "co2", "pm25", nullptr, nullptr, nullptr };
            const uint8_t f = o.rfField < OF_COUNT ? o.rfField : (uint8_t)OF_TEMP;
            if (KEY[f]) {
                if (!idOk) break;   // a measurement of no sensor: nothing to watch
                r.src = AS_VALUE;
                snprintf(r.ref, sizeof r.ref, "@%s.%s", o.sensorInternalId, KEY[f]);
            } else {
                r.src = AS_STATUS;
                r.status = f == OF_LEAK ? AST_LEAK : f == OF_BATTERY_LOW ? AST_BATTERY_LOW : f == OF_RECEPTION_PCT ? AST_RECEPTION_PCT : AST_SILENT_MIN;
                if (idOk) memcpy(r.statusIid, o.sensorInternalId, sizeof r.statusIid);
            }
            break;
        }
        default:
            if (o.src >= O_TEMP && o.src <= O_UV) {
                r.src = AS_VALUE;
                snprintf(r.ref, sizeof r.ref, "station.%s", STATION[o.src]);
                r.valueQuantity = alarmStationQuantity(STATION[o.src]);
            }
            break;
    }
}
}

void alarmsEncode(const AlarmRule* rules, uint8_t* out)
{
    const uint32_t m = ALARM_MAGIC;
    memcpy(out, &m, 4);
    memcpy(out + 4, rules, sizeof(AlarmRule) * ALARM_RULES);
    const uint32_t h = fnv1a(out, ALARM_BLOB_SIZE - 4);
    memcpy(out + ALARM_BLOB_SIZE - 4, &h, 4);
}

bool alarmsDecode(const uint8_t* in, size_t len, AlarmRule* rules, bool* converted)
{
    if (converted) *converted = false;
    if (len != ALARM_BLOB_SIZE && len != ALARM_V3_BLOB && len != ALARM_V2_BLOB && len != ALARM_V1_BLOB) return false;
    uint32_t m, h;
    memcpy(&m, in, 4);
    memcpy(&h, in + len - 4, 4);
    if (h != fnv1a(in, len - 4)) return false;
    if (len == ALARM_BLOB_SIZE && m == ALARM_MAGIC) {
        memcpy(rules, in + 4, sizeof(AlarmRule) * ALARM_RULES);
    } else if ((len == ALARM_V3_BLOB && m == ALARM_MAGIC_V3) || (len == ALARM_V2_BLOB && m == ALARM_MAGIC_V2) || (len == ALARM_V1_BLOB && m == ALARM_MAGIC_V1)) {
        const bool v1 = len == ALARM_V1_BLOB, v3 = len == ALARM_V3_BLOB;   // v1 (before A5c): the radio ID is dropped
        const size_t rec = v3 ? sizeof(OldRule) : v1 ? ALARM_V1_RULE : ALARM_V2_RULE;
        for (int i = 0; i < ALARM_RULES; i++) {
            const uint8_t* r = in + 4 + rec * i;
            OldRule old;
            uint8_t* o = reinterpret_cast<uint8_t*>(&old);
            if (v3) memcpy(o, r, sizeof(OldRule));
            else {
                memset(o, 0, sizeof(OldRule));
                memcpy(o, r, OLD_ID_AT);
                if (!v1) memcpy(o + OLD_ID_AT, r + OLD_ID_AT, sizeof(OldRule::sensorInternalId));
                memcpy(o + OLD_TAIL_AT, r + rec - OLD_TAIL, OLD_TAIL);
            }
            old.sensorInternalId[sizeof old.sensorInternalId - 1] = '\0';
            old.valueKey[sizeof old.valueKey - 1] = '\0';
            old.name[sizeof old.name - 1] = old.msg[sizeof old.msg - 1] = old.clearMsg[sizeof old.clearMsg - 1] = '\0';
            convertOld(old, rules[i]);
        }
        if (converted) *converted = true;
    } else {
        return false;
    }
    for (int i = 0; i < ALARM_RULES; i++) {   // never trust stored strings / enums
        AlarmRule& r = rules[i];
        r.name[sizeof(r.name) - 1] = r.msg[sizeof(r.msg) - 1] = r.clearMsg[sizeof(r.clearMsg) - 1] = '\0';
        r.ref[sizeof(r.ref) - 1] = '\0';
        r.statusIid[sizeof(r.statusIid) - 1] = '\0';
        if (!lsIsInternalId(r.statusIid)) r.statusIid[0] = '\0';
        if (r.valueQuantity >= VQ_COUNT) r.valueQuantity = VQ_NUMBER;
        if (r.src >= AS_COUNT) r.src = AS_OFF;
        if (r.src == AS_VALUE) {   // a rule needs a value to watch: a station row or a sensor's value
            const bool station = !strncmp(r.ref, "station.", 8) && r.ref[8];
            bool sensor = r.ref[0] == '@' && strlen(r.ref) > 1 + LS_INTERNAL_ID_LEN + 1 && r.ref[1 + LS_INTERNAL_ID_LEN] == '.';
            if (sensor) { char iid[LS_INTERNAL_ID_LEN + 1]; memcpy(iid, r.ref + 1, LS_INTERNAL_ID_LEN); iid[LS_INTERNAL_ID_LEN] = '\0'; sensor = lsIsInternalId(iid); }
            if (!station && !sensor) r.src = AS_OFF;
        }
        if (r.status >= AST_COUNT) r.status = AST_SILENT_MIN;
        if (r.priority < 1 || r.priority > 5) r.priority = 3;
    }
    return true;
}

void alarmsJson(JsonDocument& doc, const AlarmRule* rules, const AlarmState* st, const AlarmChannels& ch,
                const Config& c, uint32_t now, uint32_t (*sensorOf)(const char* internalId, char* customId),
                size_t (*shownOf)(const char* stored, char* out, size_t len))
{
    doc.clear();
    doc["apiVersion"] = 1;
    JsonArray active = doc["active"].to<JsonArray>();
    JsonArray arr = doc["rules"].to<JsonArray>();
    auto round2 = [](float v) { return roundf(v * 100.0f) / 100.0f; };
    for (int i = 0; i < ALARM_RULES; i++) {
        const AlarmRule& r = rules[i];
        if (r.src == AS_OFF) continue;
        const PhKind k = alarmKind(r);
        const char* unit = alarmUnit(r, c);
        JsonObject o = arr.add<JsonObject>();
        o["n"]       = i + 1;
        o["name"]    = jcopy(r.name);
        o["enabled"] = r.enabled != 0;
        o["value"]   = alarmSrcKey(r.src);
        if (r.src == AS_VALUE) {   // the value reference as stored, and with the custom ID of its sensor
            o["ref"] = jcopy(r.ref);
            char shown[VR_TEXT_MAX + 8] = "";
            if (!strncmp(r.ref, "station.", 8)) o["refName"] = jcopy(r.ref);
            else if (shownOf && shownOf(r.ref, shown, sizeof shown) && shown[0]) o["refName"] = jcopy(shown);
        }
        if (r.src == AS_STATUS) {   // the sensor: its custom ID, and its current radio ID (compatibility)
            char customId[17] = "";
            const uint32_t rid = sensorOf && r.statusIid[0] ? sensorOf(r.statusIid, customId) : 0;
            if (rid) {
                char id[12];
                snprintf(id, sizeof(id), "%08lX", (unsigned long)rid);
                o["sensorId"] = jcopy(id);
            }
            if (customId[0]) o["customId"] = jcopy(customId);
            o["status"] = alarmStatusKey(r.status);
        }
        o["compare"]  = r.above ? ">" : "<";
        o["raise"]    = round2(alarmToDisplay(k, r.raise, c));
        o["clear"]    = round2(alarmToDisplay(k, r.clear, c));
        o["unit"]     = unit;
        o["minDurationMin"] = r.minDurationMin;
        o["repeatMin"] = r.repeatMin;
        o["priority"] = r.priority;
        JsonArray chs = o["channels"].to<JsonArray>();
        for (uint8_t b = 0; b < AC_COUNT; b++) if (r.channels & (1 << b)) chs.add(alarmChannelKey(b));
        o["allClear"] = r.allClear != 0;
        o["active"]   = st[i].active;
        if (st[i].active) {
            o["activeSec"] = now - st[i].since;
            active.add(i + 1);
        }
        if (st[i].valid) o["current"] = round2(alarmToDisplay(k, st[i].value, c));
    }
    // configured channels (booleans only - never addresses or tokens)
    JsonObject cc = doc["channels"].to<JsonObject>();
    cc["ntfy"]     = ch.ntfyTopic[0] != '\0';
    cc["pushover"] = ch.poToken[0] && ch.poUser[0];
    cc["telegram"] = ch.tgToken[0] && ch.tgChat[0];
    cc["mqtt"]     = ch.mqttEn != 0;
    cc["webhook"]  = ch.whUrl[0] != '\0';
}
