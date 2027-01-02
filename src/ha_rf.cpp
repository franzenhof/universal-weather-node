// Home Assistant discovery per wireless sensor (see ha_rf.h).
#include "lsensors.h"
#include "psram_json.h"
#include "ha_rf.h"
#include "ha_announced.h"
#include "value_out.h"
#include "rf_names.h"
#include "globals.h"
#include "units.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "sources.h"
#include "json_payload.h"
#include "net_sensor.h"
#include "computed.h"
#include "out_filter.h"
#include "value_meta.h"
#include "ha_entities.h"
#include "out_names.h"
#include "value_read.h"

#include <ArduinoJson.h>
#include <memory>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#if __has_include("generated_version.h")
#include "generated_version.h"
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif


namespace {


struct EntityDef {
    int8_t      vk;           // a radio fixed key (VrdKey): key and field are its Home Assistant / telemetry names (out_names.h); -1 = below
    const char* key;          // unique_id / config topic suffix
    const char* name;         // entity name (HA prefixes the device name)
    bool        binary;
    HaUnit      unit;
    const char* deviceClass;
    const char* stateClass;
    const char* field;        // rfSensors[] key
    const char* staleGroup;   // rfSensors[].stale group; nullptr = none
    bool        diagnostic;   // entity_category diagnostic, node availability only
};

// Order = mask bit; never reorder (only appended), the keys are the unique IDs.
const EntityDef ENTITIES[HA_RF_ENTITY_COUNT] = {
    { VK_TEMP, nullptr, "Temperature",        false, HU_TEMP, "temperature",     "measurement",      nullptr,            "temp",     false },
    { VK_HUM, nullptr, "Humidity",           false, HU_PCT,  "humidity",        "measurement",      nullptr,     "humidity", false },
    { VK_WIND, nullptr, "Wind Speed",         false, HU_WIND, "wind_speed",      "measurement",      nullptr,       "wind",     false },
    { VK_GUST, nullptr, "Wind Gust",          false, HU_WIND, "wind_speed",      "measurement",      nullptr,        "wind",     false },
    { VK_DIR, nullptr, "Wind Direction",     false, HU_DEG,  nullptr,           nullptr,            nullptr,      "wind",     false },
    // the sensor's own counter: a decrease (battery change) = new meter cycle
    { VK_RAIN, nullptr, "Rain Total",         false, HU_RAIN, "precipitation",   "total_increasing", nullptr,       "rain",     false },
    { VK_UV, nullptr, "UV Index",           false, HU_UV,   nullptr,           "measurement",      nullptr,         "uv",       false },
    { VK_LUX, nullptr, "Illuminance",        false, HU_LX,   "illuminance",     "measurement",      nullptr,        "light",    false },
    { -1, "solar", "Solar Radiation",    false, HU_WM2,  "irradiance",      "measurement",      "solarWm2",        nullptr,    false },
    { VK_MOIST, nullptr, "Soil Moisture",      false, HU_PCT,  "moisture",        "measurement",      nullptr, nullptr,    false },
    // the sensor's 8-bit counter summed past 255 (rfLightningCountStep(), field lightningTotal); diagnostic (strikes: lightning_today)
    { VK_STRIKES, nullptr, "Lightning Counter",  false, HU_NONE, nullptr,           "total_increasing", "lightningTotal", nullptr, true  },
    { VK_LIGHTNING_KM, nullptr, "Lightning Distance", false, HU_KM,   "distance",        "measurement",      nullptr, nullptr,    false },
    { VK_SUPERCAP, nullptr, "Supercap Voltage",   false, HU_V,    "voltage",         "measurement",      nullptr,       nullptr,    true  },
    { -1, "battery", "Battery",            true,  HU_NONE, "battery",         nullptr,            "batteryOk",       nullptr,    true  },
    { -1, "rssi", "Signal Strength",    false, HU_DBM,  "signal_strength", "measurement",      "rssi",            nullptr,    true  },
    { -1, "age", "Last Packet Age",    false, HU_S,    "duration",        "measurement",      "ageSec",          nullptr,    true  },
    // Fine Offset air quality, leak, leaf wetness, EC, pressure sensors
    { VK_PRESS, nullptr, "Pressure",           false, HU_PRESS, "atmospheric_pressure", "measurement", nullptr,        "pressure", false },
    { VK_PM25, nullptr, "PM2.5",              false, HU_UGM3, "pm25",            "measurement",      nullptr,            nullptr,    false },
    { VK_PM10, nullptr, "PM10",               false, HU_UGM3, "pm10",            "measurement",      nullptr,            nullptr,    false },
    { VK_PM1, nullptr, "PM1",                false, HU_UGM3, "pm1",             "measurement",      nullptr,             nullptr,    false },
    { -1, "pm4", "PM4",                false, HU_UGM3, nullptr,           "measurement",      "pm4",             nullptr,    false },
    { VK_CO2, nullptr, "CO2",                false, HU_PPM,  "carbon_dioxide",  "measurement",      nullptr,          nullptr,    false },
    { -1, "leak", "Leak",               true,  HU_NONE, "moisture",        nullptr,            "leak",            nullptr,    false },
    { VK_LEAF, nullptr, "Leaf Wetness",       false, HU_PCT,  "moisture",        "measurement",      nullptr,  nullptr,    false },
    { VK_EC, nullptr, "Soil Conductivity",  false, HU_USCM, "conductivity",    "measurement",      nullptr, nullptr,   false },
    // rf_stats.h: from the counters' increments, reset at local midnight (a decrease = new cycle)
    { -1, "rain_today", "Rain Today",         false, HU_RAIN, "precipitation",   "total_increasing", "rainToday",       nullptr,    false },
    { -1, "lightning_today", "Lightning Strikes Today", false, HU_NONE, nullptr,      "total_increasing", "lightningToday",  nullptr,    false },
    { -1, "last_lightning", "Last Lightning",     false, HU_NONE, "timestamp",       nullptr,            "lastLightning",   nullptr,    false },
    // LDS01 laser distance (air gap); heat-on count wraps at 256 -> total_increasing sees a new cycle
    { VK_DIST, nullptr, "Distance",           false, HU_MM,   "distance",        "measurement",      nullptr,      nullptr,    false },
    { -1, "heat_count", "Heater-On Count",    false, HU_NONE, nullptr,           "total_increasing", "heatCount",       nullptr,    true  },
    // reception watchdog (reception_window.h): % of the expected packets in the last hour; null = unknown;
    // attribute id_collision: two transmitters suspected on this radio ID
    { -1, "reception", "Reception",          false, HU_PCT,  nullptr,           "measurement",      "reception",       nullptr,    true  },
    // 0-5 bars of the Ecowitt app (WH55, air quality sensors): no device_class battery, a % would pretend precision
    { -1, "battery_level", "Battery level (of 5)", false, HU_NONE, nullptr,         "measurement",      "batteryLevel",    nullptr,    true  },
};
enum : int { E_TEMP, E_HUM, E_WSPD, E_WGUST, E_WDIR, E_RAIN, E_UV, E_LIGHT, E_SOLAR, E_SOIL, E_LCOUNT, E_LDIST,
             E_SUPERCAP, E_BATTERY, E_RSSI, E_AGE, E_PRESS, E_PM25, E_PM10, E_PM1, E_PM4, E_CO2, E_LEAK, E_LEAF, E_EC,
             E_RAINDAY, E_LTODAY, E_LLAST, E_DISTANCE, E_HEATCOUNT, E_RECEPTION, E_BATTLEVEL };
static_assert(E_BATTLEVEL + 1 == HA_RF_ENTITY_COUNT && HA_RF_ENTITY_COUNT <= 32, "one mask bit per entity");

// The entity key and the rfSensors[] field of entity n: a radio fixed key's names come from out_names.h.
const char* entKey(int n)
{
    const EntityDef& e = ENTITIES[n];
    return e.vk >= 0 ? onName(OB_HA, OCL_RADIO, RF_KEYS[e.vk].key) : e.key;
}
const char* entField(int n)
{
    const EntityDef& e = ENTITIES[n];
    return e.vk >= 0 && !e.field ? onName(OB_MQTT, OCL_RADIO, RF_KEYS[e.vk].key) : e.field;   // a field of its own: not the value pool's
}


// Device name: the logical sensor's name, else "<model> <custom ID>" (the model or
// a description of the Bresser / IT+ type).
void deviceName(char* out, size_t len, const RfSensorReading& r, const LogicalSensor& e)
{
    const char* what = r.model;
    if (!what) {
        if (r.proto == RF_PROTO_ITPLUS17 || r.proto == RF_PROTO_ITPLUS9) what = "IT+ thermo-hygro";
        else switch (r.type) {
            case 0: case 1: case 12: case 13: what = "Bresser weather station"; break;
            case 2:  what = "Bresser thermo-hygro"; break;
            case 3:  what = "Bresser pool thermometer"; break;
            case 4:  what = "Bresser soil sensor"; break;
            case 5:  what = "Bresser leak sensor"; break;
            case 9:  what = "Bresser rain/lightning"; break;
            default: what = "Bresser sensor"; break;
        }
    }
    if (e.displayName[0]) snprintf(out, len, "%s", e.displayName);   // user-defined name (lsensors.h)
    else           snprintf(out, len, "%s %s", what, e.customId);
}

const char* manufacturer(const RfSensorReading& r)
{
    switch (r.proto) {
        case RF_PROTO_FINEOFFSET: return "Fine Offset (Ecowitt / Froggit)";
        case RF_PROTO_ITPLUS17:
        case RF_PROTO_ITPLUS9:    return "LaCrosse / TFA (IT+)";
        case RF_PROTO_DAVIS:      return "Davis";
        case RF_PROTO_VEVOR:      return "VEVOR";
        case RF_PROTO_TTN:        return "The Things Network";
        case RF_PROTO_LINK:       return "UWN-Link (LoRa)";
        // network sensors (net_sensor.h): the source, not a radio family
        case RF_PROTO_MQTT:
        case RF_PROTO_REST: {
            const int s = netSlotOfId(r.id);
            if (s >= 0 && gCfg.net[s].format == NET_FMT_UWN) return "Universal Weather Node";
            if (s >= 0 && gCfg.net[s].format == NET_FMT_ESPHOME) return "ESPHome";
            return r.proto == RF_PROTO_MQTT ? "MQTT source" : "REST source";
        }
        default:                  return "Bresser";
    }
}

// sensor: the internal ID (lsensors.h) - or, for configs of builds before
// A5c, the radio ID as 8 hex digits (only ever cleared)
void configTopic(char* out, size_t len, const char* clientId, const char* sensor, int n)
{
    snprintf(out, len, "%s/%s/%s/rf_%s_%s/config", HA_DISCOVERY_PREFIX, haRfEntityComponent(n), clientId,
             sensor, entKey(n));
}

bool publishDoc(const HaRfOut& out, const char* topic, JsonDocument& doc, bool retain)
{
    if (doc.overflowed()) return false;
    size_t n = measureJson(doc);
    std::unique_ptr<char[]> buf(new (std::nothrow) char[n + 1]);
    if (!buf || serializeJson(doc, buf.get(), n + 1) != n) return false;
    return out.publish(topic, buf.get(), n, retain, out.ctx);
}

// One entity of logical sensor ls (received as r). unique_id and device on
// the internal ID: they survive a custom ID change and a battery change (re-bind);
// the state topic follows the custom ID.
bool publishConfig(const HaRfOut& out, const RfSensorReading& r, const LogicalSensor& ls, int n)
{
    const EntityDef& e = ENTITIES[n];
    char topic[160], uid[96], state[112], tmpl[160], dev[64], devId[64];
    configTopic(topic, sizeof(topic), out.clientId, ls.internalId, n);
    haUniqueKey(uid, sizeof(uid), HID_RF, out.clientId, ls.internalId, entKey(n));
    snprintf(devId, sizeof(devId), "%s_rf_%s", out.clientId, ls.internalId);
    haRfStateTopic(state, sizeof(state), out.prefix, ls.customId);
    if (n == E_BATTERY)    // battery: on = low
        snprintf(tmpl, sizeof(tmpl), "{{ 'OFF' if value_json.%s else 'ON' }}", entField(n));
    else if (e.binary)     // leak: on = water detected
        snprintf(tmpl, sizeof(tmpl), "{{ 'ON' if value_json.%s else 'OFF' }}", entField(n));
    else if (e.staleGroup) // a value not received for > 5 min reads as unknown
        snprintf(tmpl, sizeof(tmpl), "{{ None if '%s' in (value_json.stale | default([])) else value_json.%s | default(None) }}",
                 e.staleGroup, entField(n));
    else
        snprintf(tmpl, sizeof(tmpl), "{{ value_json.%s | default(None) }}", entField(n));

    JsonDocument doc(psramJsonAllocator());
    doc["name"]           = e.name;
    doc["unique_id"]      = uid;
    doc["state_topic"]    = state;
    doc["value_template"] = tmpl;
    JsonArray avail = doc["availability"].to<JsonArray>();
    JsonObject node = avail.add<JsonObject>();
    node["topic"] = out.availTopic;
    node["payload_available"] = "online";
    node["payload_not_available"] = "offline";
    if (!e.diagnostic) {
        // the sensor itself: offline once not heard for its freshness window (per family, rf_sensors.h)
        char at[96];
        snprintf(at, sizeof(at), "{{ 'online' if (value_json.ageSec | int(999999)) <= %lu else 'offline' }}",
                 rfFreshMs(r) / 1000);
        JsonObject self = avail.add<JsonObject>();
        self["topic"] = state;
        self["value_template"] = at;
        doc["availability_mode"] = "all";
    }
    const char* unit = haUnitText(e.unit);
    if (unit)          doc["unit_of_measurement"] = unit;
    if (e.deviceClass) doc["device_class"] = e.deviceClass;
    if (e.stateClass)  doc["state_class"]  = e.stateClass;
    if (e.binary)      { doc["payload_on"] = "ON"; doc["payload_off"] = "OFF"; }
    if (e.diagnostic)  doc["entity_category"] = "diagnostic";
    if (n == E_RECEPTION) {   // two transmitters on this radio ID (reception_window.h): an attribute, the state reads unknown then
        doc["json_attributes_topic"]    = state;
        doc["json_attributes_template"] = "{{ {'id_collision': value_json.idCollision | default(false)} | tojson }}";
    }

    JsonObject d = doc["device"].to<JsonObject>();
    d["identifiers"].to<JsonArray>().add(devId);
    deviceName(dev, sizeof(dev), r, ls);
    d["name"]         = dev;
    d["manufacturer"] = manufacturer(r);
    d["model"]        = r.model ? r.model : rfProtoName(r.proto);
    d["via_device"]   = out.clientId;
    d["sw_version"]   = FIRMWARE_VERSION;   // the node's firmware decodes it
    return publishDoc(out, topic, doc, true);
}

// What was published for each ★ sensor in this connection. What was announced altogether is the stored set (ha_announced.h): per
// entity (kind RF, owner = the internal ID, key = the entity key); an entry "*" of an owner stands for every entity of it (converted from
// the list of an earlier build). Radio IDs as owners come from a build before A5c (one device per radio ID): their configs are cleared once.
struct InternalId { char s[LS_INTERNAL_ID_LEN + 1]; };
struct Published {
    InternalId      internalId;
    char     customId[LS_CUSTOM_ID_MAX + 1];    // state topic the configs point to
    char     displayName[LS_DISPLAY_NAME_MAX + 1];  // device name they carry
    uint32_t radioId;                // the reading they describe (model, freshness)
    uint32_t mask;
    uint32_t cleared;                // entities deselected for Home Assistant whose config was removed in this connection
};
std::vector<Published> published;

HaAnn annOf(const char* owner, int n)
{
    HaAnn a;
    a.kind = HAK_RF;
    a.flags = ENTITIES[n].binary ? (uint8_t)HAF_BINARY : (uint8_t)0;
    snprintf(a.owner, sizeof a.owner, "%s", owner);
    snprintf(a.key, sizeof a.key, "%s", entKey(n));
    return a;
}

// The first poll after the update: the sensors the previous build had announced (NVS "harfids", internal IDs and radio IDs) become
// "every entity" entries, so a sensor that left the ★ list is cleared as before; nothing else is removed.
void convertOld()
{
    if (haAnnConverted(HAK_RF)) return;
    char buf[HA_RF_IDS_LEN] = "";
    loadHaRfIds(buf, sizeof(buf));
    for (char* p = buf; *p;) {
        char* comma = strchr(p, ',');
        if (comma) *comma = '\0';
        while (*p == ' ') p++;
        HaAnn a;
        a.kind = HAK_RF;
        snprintf(a.key, sizeof a.key, "*");
        if (lsIsInternalId(p)) { snprintf(a.owner, sizeof a.owner, "%.*s", (int)sizeof a.owner - 1, p); haAnnAdd(a); }
        else if (*p) {
            char* end = nullptr;
            const unsigned long v = strtoul(p, &end, 16);
            if (v && end != p) { snprintf(a.owner, sizeof a.owner, "%08X", (unsigned)(v & 0xFFFFFFFFUL)); haAnnAdd(a); }
        }
        if (!comma) break;
        p = comma + 1;
    }
    haAnnMarkConverted(HAK_RF);
}

Published& publishedFor(const char* internalId)
{
    for (Published& p : published) if (!strcmp(p.internalId.s, internalId)) return p;
    Published p{};
    snprintf(p.internalId.s, sizeof p.internalId.s, "%s", internalId);
    published.push_back(p);
    return published.back();
}

void forgetPublished(const char* internalId)
{
    for (size_t k = 0; k < published.size(); k++)
        if (!strcmp(published[k].internalId.s, internalId)) { published.erase(published.begin() + k); return; }
}

// The entities of a ★ sensor that the entries have not deselected for Home Assistant (out_names.h: the entity key's radio key);
// entities that are no values of the table (age, signal, battery, reception ...) are always selected.
uint32_t selectedMask(const char* internalId)
{
    uint32_t m = ~0u;
    for (int n = 0; n < HA_RF_ENTITY_COUNT; n++) {
        const char* k = ENTITIES[n].vk >= 0 ? RF_KEYS[ENTITIES[n].vk].key : nullptr;
        if (k && !vmOutOn(internalId, k, OB_HA)) m &= ~(1UL << n);
    }
    return m;
}

// The entities of the sensor in the stored set.
uint32_t storedMask(const char* internalId)
{
    uint32_t m = 0;
    HaAnn a;
    for (int k = 0; haAnnAt(HAK_RF, k, a); k++) {
        if (strcmp(a.owner, internalId)) continue;
        for (int n = 0; n < HA_RF_ENTITY_COUNT; n++) if (!strcmp(a.key, entKey(n))) m |= 1UL << n;
    }
    return m;
}

// Empty retained payloads on every possible config of `sensor`; false = not all sent.
bool clearConfigs(const HaRfOut& out, const char* sensor, int& sent)
{
    bool ok = true;
    for (int n = 0; n < HA_RF_ENTITY_COUNT; n++) {
        char topic[160];
        configTopic(topic, sizeof(topic), out.clientId, sensor, n);
        if (out.publish(topic, "", 0, true, out.ctx)) sent++;
        else ok = false;
    }
    return ok;
}

} // namespace

// Bit mask of the entities the entry has values for.
static uint32_t haRfEntityMaskOf(const RfSensorReading& r)
{
    uint32_t m = 1UL << E_AGE;
    // radio sensors only: battery flag, signal strength, reception watchdog
    // (a network sensor reports none of them; TTN's signal is its last uplink at the best gateway)
    if (!rfNoRadio(r.proto)) m |= (1UL << E_BATTERY) | (1UL << E_RSSI) | (1UL << E_RECEPTION);
    else if (r.proto == RF_PROTO_TTN || r.proto == RF_PROTO_LINK) m |= 1UL << E_RSSI;
    // the values: what the sensor published to the value pool (value_read.h; a stale one keeps its entity); leak and the heater
    // count are receiver diagnostics of the entry
    auto has = [&r](VrdKey k) { float v; bool fresh; return vrdPeek(r.id, RF_KEYS[k].key, v, fresh); };
    if (has(VK_TEMP))   m |= 1UL << E_TEMP;
    if (has(VK_HUM))    m |= 1UL << E_HUM;
    if (has(VK_WIND))   m |= (1UL << E_WSPD) | (1UL << E_WGUST) | (1UL << E_WDIR);
    if (has(VK_RAIN))   m |= (1UL << E_RAIN) | (1UL << E_RAINDAY);
    if (has(VK_UV))     m |= 1UL << E_UV;
    if (has(VK_LUX))    m |= 1UL << E_LIGHT;
    if (has(VK_SOLAR))  m |= 1UL << E_SOLAR;
    if (has(VK_MOIST))  m |= 1UL << E_SOIL;
    if (has(VK_STRIKES)) m |= (1UL << E_LCOUNT) | (1UL << E_LDIST) | (1UL << E_LTODAY) | (1UL << E_LLAST);
    if (has(VK_SUPERCAP)) m |= 1UL << E_SUPERCAP;
    if (has(VK_PRESS))  m |= 1UL << E_PRESS;
    if (has(VK_PM25))   m |= 1UL << E_PM25;
    if (has(VK_PM10))   m |= 1UL << E_PM10;
    if (has(VK_PM1))    m |= 1UL << E_PM1;
    if (has(VK_PM4))    m |= 1UL << E_PM4;
    if (has(VK_CO2))    m |= 1UL << E_CO2;
    if (r.hasLeak)      m |= 1UL << E_LEAK;
    if (has(VK_LEAF))   m |= 1UL << E_LEAF;
    if (has(VK_EC))     m |= 1UL << E_EC;
    if (has(VK_DIST))   m |= 1UL << E_DISTANCE;
    if (r.hasHeatCount)    m |= 1UL << E_HEATCOUNT;
    if (r.batteryLevel != 0xFF) m |= 1UL << E_BATTLEVEL;
    return m;
}

uint32_t haRfEntityMask(int idx)
{
    RfSensorReading r;
    return rfRead(idx, r) ? haRfEntityMaskOf(r) : 0;
}

const char* haRfEntityKey(int n)       { return n >= 0 && n < HA_RF_ENTITY_COUNT ? entKey(n) : nullptr; }
const char* haRfEntityComponent(int n)
{
    return n >= 0 && n < HA_RF_ENTITY_COUNT ? (ENTITIES[n].binary ? "binary_sensor" : "sensor") : nullptr;
}

void haRfStateTopic(char* out, size_t len, const char* prefix, const char* sensor)
{
    snprintf(out, len, "%s/rf/%s", prefix, sensor);
}

void haRfConnected()
{
    published.clear();
}

int haRfPoll(const HaRfOut& out, int budget)
{
    convertOld();
    int sent = 0;
    // ★ sensors = logical sensors, copied entry by entry (lsensors.h): the web task may change the table meanwhile
    std::vector<LogicalSensor> mine;
    mine.reserve(LS_MINE_MAX);
    lsForEach(LSK_RADIO | LSK_NETWORK | LSK_COMPUTED, [&mine](int, const LogicalSensor& e) { mine.push_back(e); });
    // computed groups (computed.h) are no HA devices: their values reach HA as value entities (value_ha.h) when selected.
    // Left out here, an old per-sensor config of one is cleared once by step 1 like any sensor that is no longer a device.
    for (size_t k = 0; k < mine.size();) {
        if (compSlotOfId(mine[k].sourceId) >= 0) mine.erase(mine.begin() + (long)k); else k++;
    }
    if (!gCfg.haDiscEn) mine.clear();   // discovery off (Config::haDiscEn): no sensor is a device, step 1 clears the announced ones
    auto listed = [&mine](const char* internalId) {
        for (const LogicalSensor& e : mine) if (!strcmp(e.internalId, internalId)) return true;
        return false;
    };

    // 1. Configs of logical sensors no longer ★ and of an earlier build (by radio ID): clear every possible config (an empty retained
    // payload deletes the entity; for one never announced it is a no-op).
    struct Owner { char s[9]; };   // an internal ID, or the 8 hex digits of a radio ID
    std::vector<Owner> owners;
    {
        HaAnn a;
        for (int k = 0; haAnnAt(HAK_RF, k, a); k++) {
            bool seen = false;
            for (const Owner& o : owners) seen |= !strcmp(o.s, a.owner);
            if (seen) continue;
            Owner o;
            snprintf(o.s, sizeof o.s, "%s", a.owner);
            owners.push_back(o);
        }
    }
    for (const Owner& x : owners) {
        char owner[9];
        snprintf(owner, sizeof owner, "%s", x.s);
        if (lsIsInternalId(owner) && listed(owner)) continue;
        if (!clearConfigs(out, owner, sent)) continue;   // try again on the next call
        haAnnDropOwner(HAK_RF, owner);
        forgetPublished(owner);
    }
    haAnnSave();

    // 2. ★ sensors being received: announce the entities they have values for.
    // A new custom ID, name or radio ID (battery change) re-announces every entity of
    // the device under the same unique_id - HA keeps the entities and their
    // history and follows the new state topic.
    for (const LogicalSensor& e : mine) {
        if (!e.sourceId) continue;
        RfSensorReading r;
        if (!rfReadById(e.sourceId, r)) continue;
        Published& p = publishedFor(e.internalId);
        if (strcmp(p.customId, e.customId) || strcmp(p.displayName, e.displayName) || p.radioId != e.sourceId) {
            if (p.customId[0] && strcmp(p.customId, e.customId)) {
                // the old state topic: nothing retained is published there,
                // but clear it in case a broker / bridge kept a copy
                char old[112];
                haRfStateTopic(old, sizeof(old), out.prefix, p.customId);
                if (out.publish(old, "", 0, true, out.ctx)) sent++;
            }
            snprintf(p.customId, sizeof p.customId, "%s", e.customId);
            snprintf(p.displayName, sizeof p.displayName, "%s", e.displayName);
            p.radioId = e.sourceId;
            p.mask = 0;
            p.cleared = 0;
        }
        // the selection: an entity deselected for Home Assistant is removed once (an empty retained config; the unique ID is the
        // same when it is selected again), the others are announced
        const uint32_t present = haRfEntityMaskOf(r), sel = selectedMask(e.internalId);
        p.cleared &= ~sel;
        // an entity the entries deselected is removed whether or not the sensor has the value now (it may have been announced before
        // a restart): present, or in the stored set
        const uint32_t stored = storedMask(e.internalId);
        for (int n = 0; n < HA_RF_ENTITY_COUNT; n++) {
            const uint32_t bit = 1UL << n;
            if (!((present | stored) & ~sel & ~p.cleared & bit)) continue;
            char topic[160];
            configTopic(topic, sizeof(topic), out.clientId, e.internalId, n);
            if (out.publish(topic, "", 0, true, out.ctx)) { p.cleared |= bit; p.mask &= ~bit; haAnnDrop(annOf(e.internalId, n)); sent++; }
        }
        const uint32_t todo = present & sel & ~p.mask;
        if (!todo) { haAnnSave(); continue; }
        for (int n = 0; n < HA_RF_ENTITY_COUNT; n++)   // stored before the first config goes out
            if (todo & (1UL << n)) haAnnAdd(annOf(e.internalId, n));
        haAnnSave();
        for (int n = 0; n < HA_RF_ENTITY_COUNT; n++) {
            if (!(todo & (1UL << n))) continue;
            if (budget <= 0) return sent;
            budget--;
            if (publishConfig(out, r, e, n)) { p.mask |= 1UL << n; sent++; }
        }
    }
    return sent;
}

int haRfPublishStates(const HaRfOut& out, uint32_t only)
{
    int sent = 0;
    rfForEach([&](int i, const RfSensorReading& r) {
        if (only && r.id != only) return;
        // <prefix>/rf/<custom ID> for a ★ sensor, <prefix>/rf/rf<radio ID> for a received-only one
        const RfLabel l = rfLabelOf(r.id);
        if (!outRxAllows(obMask(OB_MQTT) | obMask(OB_HA), l.mine())) return;
        char topic[112];
        haRfStateTopic(topic, sizeof(topic), out.prefix, l.customId);
        JsonDocument doc(psramJsonAllocator());
        JsonObject o = doc.to<JsonObject>();
        addRfSensorJson(o, i, r);
        outFilterRfObject(o, obMask(OB_MQTT) | obMask(OB_HA));   // the selection (out_filter.h): the preset leaves it whole
        o["radioId"] = (const char*)l.radio;   // = id; named for clarity next to "sensor" (the custom ID)
        if (publishDoc(out, topic, doc, false)) sent++;
    });
    return sent;
}

void haRfDeviceNameForTest(char* out, size_t len, const RfSensorReading& r)
{
    LogicalSensor e;
    if (!lsGetBySourceId(r.id, e)) snprintf(e.customId, sizeof e.customId, "%08lX", (unsigned long)r.id);
    deviceName(out, len, r, e);
}
