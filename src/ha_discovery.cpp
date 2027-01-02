// Home Assistant discovery of the node's own device (ha_discovery.h); moved out of wifi_mqtt.cpp unchanged, the MQTT client
// replaced by the caller's publish function.
#include "ha_discovery.h"
#include "ha_rf.h"
#include "ha_groups.h"
#include "psram_json.h"
#include "out_status.h"
#include "astro.h"
#include "alarms.h"
#include "globals.h"
#include "config.h"
#include "board_io.h"
#include "sources.h"
#include "station_table.h"
#include "uv_calibration.h"
#include "units.h"
#include "serial_log.h"
#include "out_names.h"
#include "board_table.h"
#include "value_meta.h"
#include "rf_table.h"
#include "sensors.h"
#include "i2c_extra.h"
#include "gh_update.h"
#include "ha_entities.h"
#include "ha_announced.h"
#include <ArduinoJson.h>
#include <climits>
#include <memory>
#include <new>
#include <stdio.h>
#include <string.h>

#if __has_include("generated_version.h")
#include "generated_version.h"
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

namespace {

const HaDiscOut* gOut = nullptr;   // the caller's output while a run is in progress (loop task only)
const HaDiscOut& O() { return *gOut; }

bool haDiscoveryFailed = false;   // one config of the current discovery run failed (out_status.h)

// One run is spread over loop passes (haDiscoveryStep): every publish takes a slot. The slots of the earlier passes are skipped (their
// entities went out already), a pass stops publishing when its budget is used up. The tables are walked again in each pass, which is cheap:
// no JSON is built for a skipped slot. A new run (haDiscoveryStart) begins at the first slot again, so a changed condition never leaves a gap.
bool discPending = false;      // a run is under way
int  discDone = 0;             // slots published by the earlier passes of the run
int  discPos = 0;              // slot counter of this pass
int  discBudget = 0;           // slots this pass may still publish
bool discMore = false;         // this pass met a slot without budget: the run goes on
bool discSeriesDue = false;    // the one-time removal of the old custom series is part of this run (NVS flag not set yet)
bool discSlot()
{
    if (++discPos <= discDone) return false;
    if (discBudget <= 0) { discMore = true; return false; }
    discBudget--;
    return true;
}

// Entities of a function that is switched off are removed (an empty retained
// config), not just left without values: while a DiscoveryCondition that is
// false is in scope, publishDiscoveryEntity() clears the entity's config.
// Conditions nest (an inner one only counts while the outer one holds).
bool discoveryWanted = true;
struct DiscoveryCondition {
    explicit DiscoveryCondition(bool wanted) : outer_(discoveryWanted) { discoveryWanted = outer_ && wanted; }
    ~DiscoveryCondition() { discoveryWanted = outer_; }
    DiscoveryCondition(const DiscoveryCondition&) = delete;
    DiscoveryCondition& operator=(const DiscoveryCondition&) = delete;
private:
    bool outer_;
};

const char* discoveryStateTopic = nullptr;   // != nullptr: the entity's own state topic, no value template

// The stored form of one of the node's entities (ha_announced.h): what its config topic needs to be removed again.
HaAnn nodeAnn(const char* key, uint8_t flags)
{
    HaAnn a;
    a.kind = HAK_NODE; a.flags = flags;
    snprintf(a.key, sizeof a.key, "%s", key);
    return a;
}
uint8_t nodeFlags(bool binary, bool seen) { return (uint8_t)((binary ? HAF_BINARY : 0) | (seen ? HAF_SEEN : 0)); }

// An empty retained config: HA removes the entity (and the node forgets it: `a`).
void publishDiscoveryRemove(const char* configTopic, const HaAnn* a = nullptr)
{
    if (!O().publish(configTopic, "", 0, /*retain=*/true, O().ctx)) {
        outReport(OUT_HA, false, 0, "publish failed");
        haDiscoveryFailed = true;
        return;
    }
    if (a) haAnnDrop(*a);   // the flags are not part of the identity: drop by key
}

// Adds availability and the shared HA "device" (all entities group together)
// to `doc` and publishes it retained on `configTopic`.
bool publishDiscoveryDoc(const char* configTopic, const char* key, JsonDocument& doc)
{
    doc["availability_topic"]    = O().availTopic;
    doc["payload_available"]     = "online";
    doc["payload_not_available"] = "offline";
    JsonObject device = doc["device"].to<JsonObject>();
    JsonArray  ids     = device["identifiers"].to<JsonArray>();
    ids.add(O().clientId);
    device["name"]         = gCfg.deviceName[0] != '\0' ? gCfg.deviceName : O().clientId;
    device["manufacturer"] = "DIY";
    device["model"]        = "Universal Weather Node";
    device["sw_version"]   = FIRMWARE_VERSION;

    // measured first: serializeJson() into a too small buffer silently cuts
    // the JSON off, and HA would reject the truncated config.
    constexpr size_t PAYLOAD_MAX = 1024;
    size_t len = measureJson(doc);
    if (doc.overflowed() || len >= PAYLOAD_MAX) {
        dbgSerial.printf("MQTT discovery '%s': config too large (%u bytes), skipped\n", key, (unsigned)len);
        outReport(OUT_HA, false, 0, "config too large");
        haDiscoveryFailed = true;
        return false;
    }
    std::unique_ptr<char[]> payload(new (std::nothrow) char[len + 1]);   // not on the loop task's stack
    const size_t n = payload ? serializeJson(doc, payload.get(), len + 1) : 0;
    if (!payload || n != len || !O().publish(configTopic, payload.get(), n, /*retain=*/true, O().ctx)) {
        outReport(OUT_HA, false, 0, "publish failed");
        haDiscoveryFailed = true;
        return false;
    }
    return true;
}

// Publishes one Home Assistant MQTT-discovery config (retained) for a sensor
// entity that reads `valueTemplate` out of the shared telemetry JSON on topicData.
void publishDiscoveryEntity(const char* key, const char* name, const char* unit,
                             const char* deviceClass, const char* valueTemplate, bool binary = false,
                             const char* stateClass = nullptr, bool seen = false)
{
    if (!discSlot()) return;
    char configTopic[160];
    snprintf(configTopic, sizeof(configTopic), "%s/%s/%s/%s/config",
             HA_DISCOVERY_PREFIX, binary ? "binary_sensor" : "sensor", O().clientId, key);
    // switched off - the function, or the station value deselected for Home Assistant (out_names.h: the entity key's row) - the
    // entity is removed (an empty retained config; the unique ID stays what it was when the value is selected again)
    const int row = onStationRowOfHa(key);
    const HaAnn ann = nodeAnn(key, nodeFlags(binary, seen));
    if (!discoveryWanted || (row >= 0 && !vmOutOn(VM_STATION, COMP_STATION[row].key, OB_HA))) { publishDiscoveryRemove(configTopic, &ann); return; }

    char uniqueId[80];
    haUniqueKey(uniqueId, sizeof(uniqueId), HID_NODE, O().clientId, nullptr, key);

    JsonDocument doc(psramJsonAllocator());
    doc["name"]                 = name;
    doc["unique_id"]            = uniqueId;
    doc["state_topic"]          = discoveryStateTopic ? discoveryStateTopic : O().dataTopic;
    if (valueTemplate) doc["value_template"] = valueTemplate;
    if (unit && unit[0])        doc["unit_of_measurement"] = unit;
    if (binary) { doc["payload_on"] = "ON"; doc["payload_off"] = "OFF"; }
    if (deviceClass && deviceClass[0]) doc["device_class"] = deviceClass;
    if (stateClass && stateClass[0])   doc["state_class"]  = stateClass;
    if (publishDiscoveryDoc(configTopic, key, doc)) haAnnAdd(ann);
}

// The HA `update` entity "Firmware" (GitHub issue #4): installed / latest
// version out of the telemetry JSON's firmwareUpdate. With MQTT commands on,
// HA's Install sends {"cmd":"installUpdate"}: the node installs the offered
// GitHub release (SHA-256 checked) like the web page's button.
void publishUpdateEntity()
{
    if (!discSlot()) return;
    char configTopic[160];
    snprintf(configTopic, sizeof(configTopic), "%s/update/%s/firmware/config", HA_DISCOVERY_PREFIX, O().clientId);
    const HaAnn ann = nodeAnn("firmware", HAF_UPDATE);
    if (!discoveryWanted) { publishDiscoveryRemove(configTopic, &ann); return; }

    char uniqueId[80];
    snprintf(uniqueId, sizeof(uniqueId), "%s_firmware", O().clientId);
    char repo[GH_REPO_LEN] = "";
    ghRepoFromUpdateUrl(gCfg.updateUrl, repo, sizeof(repo));
    char tpl[384];
    snprintf(tpl, sizeof(tpl),
             "{%% set l = value_json.firmwareUpdate | default('') %%}"
             "{\"installed_version\":\"%s\",\"latest_version\":\"{{ l if l else '%s' }}\""
             "%s%s%s}",
             FIRMWARE_VERSION, FIRMWARE_VERSION,
             repo[0] ? "{% if l %},\"release_url\":\"https://github.com/" : "",
             repo,
             repo[0] ? "/releases/tag/{{ l }}\"{% endif %}" : "");

    JsonDocument doc(psramJsonAllocator());
    doc["name"]           = "Firmware";
    doc["unique_id"]      = uniqueId;
    doc["device_class"]   = "firmware";
    doc["state_topic"]    = O().dataTopic;
    doc["value_template"] = tpl;
    if (gCfg.mqttCtrlEn) {
        doc["command_topic"]   = O().cmdTopic;
        doc["payload_install"] = "{\"cmd\":\"installUpdate\"}";
    }
    if (publishDiscoveryDoc(configTopic, "firmware", doc)) haAnnAdd(ann);
}

// Publishes discovery configs for every entity whose function is currently
// enabled (and removes those of disabled functions), so HA doesn't show
// entities for hardware that isn't in use. Safe/idempotent to call again on
// every reconnect (retained). Entities that depend only on a detected sensor
// (BME280) are not removed when it is missing at a reconnect - they show as
// unavailable until it is back.
// Value groups for the discovery (ha_groups.h): seen (NVS, loaded once) and
// the wanted set the last discovery run announced.
int16_t  haSeen = -1;            // -1 = not initialised yet (initSeen())
uint8_t  haWantedAnnounced = 0;
uint32_t haGroupsCycle = 0;      // gSrcCycleCount of the last check

void startDiscovery();

// The group / I2C bit an entity is announced by once it has been seen (0 = none): the wireless value groups (ha_groups.h HG_*) and the
// further I2C sensors (bits: sky, CO2, power, inputs 1-4 as i2cSeen).
uint8_t groupBitOf(HaCond c)
{
    switch (c) {
        case HC_WIND: return HG_WIND;  case HC_RAIN: return HG_RAIN;   case HC_TEMP: return HG_TEMP;  case HC_HUM: return HG_HUM;
        case HC_PRESS: return HG_PRESS; case HC_LIGHT: return HG_LIGHT; case HC_UV: return HG_UV;
        default: return 0;
    }
}
uint8_t i2cBitOf(HaCond c) { return c == HC_SKY ? 1 : c == HC_CO2 ? 2 : c == HC_POWER ? 4 : 0; }

// What was seen, from the stored entities (ha_announced.h): an entity announced because its group / chip had been seen keeps it
// seen across a restart, until it is removed (the source set to Off, the value deselected, the feature off).
void seedSeen(uint8_t& groups, uint8_t& i2c)
{
    groups = 0; i2c = 0;
    HaAnn a;
    for (int k = 0; haAnnAt(HAK_NODE, k, a); k++) {
        if (!(a.flags & HAF_SEEN)) continue;
        for (int i = 0; i < HA_NODE_COUNT; i++)
            if (!strcmp(haNodeKey(HA_NODE[i]), a.key)) { groups |= groupBitOf(HA_NODE[i].cond); i2c |= i2cBitOf(HA_NODE[i].cond); }
        if (!strncmp(a.key, "analog_", 7) && a.key[7] >= '1' && a.key[7] < '1' + ADS_CHANNELS) i2c |= (uint8_t)(8 << (a.key[7] - '1'));
    }
}

uint8_t i2cSeen = 0;
void initSeen()
{
    if (haSeen >= 0) return;
    uint8_t g, i;
    if (haAnnConverted(HAK_NODE)) { seedSeen(g, i); i2cSeen |= i; }
    else g = loadHaGroupsSeen();   // the first run after the update: what the previous build stored (it is converted with that run)
    haSeen = g;
}

uint8_t haGroupsWantedNow()
{
    initSeen();
    bool off[SV_WIRE_COUNT];
    for (int g = 0; g < SV_WIRE_COUNT; g++) off[g] = !gCfg.stationRef[g][0];   // the reference is empty = off
    haSeen = haGroupsWanted((uint8_t)haSeen, off);   // a source set to Off is explicitly unwanted: its group is forgotten
    return (uint8_t)haSeen;
}


// Further I2C sensors (sensors.h I2cExtra) seen: their entities are announced when one answers for the first time and stay (an
// unplugged one shows as unavailable; stored, so also across a restart). Bits: sky, CO2, power, inputs 1-4.
uint8_t i2cNowBits()
{
    uint8_t b = (gI2c.skyOk ? 1 : 0) | (gI2c.co2Ok ? 2 : 0) | (gI2c.powerOk ? 4 : 0);
    for (int ch = 0; ch < ADS_CHANNELS; ch++) if (gI2c.ainOk[ch]) b |= (uint8_t)(8 << ch);
    return b;
}

// Once per source cycle: a group delivering for the first time is stored and
// announced at once (a new wireless sensor with more values, a source set back
// from Off); a source set to Off removes its group.
void haGroupsCheck()
{
    const StationSnap stn = stSnap();
    if (gSrcCycleCount == haGroupsCycle) return;
    haGroupsCycle = gSrcCycleCount;
    initSeen();
    HaGroupsNow n;
    n.temp = stn.tempValid;  n.hum = stn.humValid;
    n.wind = srcActive(SV_WIND);  n.rain = srcActive(SV_RAIN);
    n.uv = stn.uvBoard || stn.uvIndexValid;  n.light = stn.lightValid;  n.press = stn.pressValid || stn.qnhValid;
    haSeen = (uint8_t)haSeen | haGroupsDelivering(n);   // announced and stored with the entities of the group (publishHomeAssistantDiscovery)
    const uint8_t i2c = i2cSeen | i2cNowBits();
    if (haGroupsWantedNow() != haWantedAnnounced || i2c != i2cSeen) startDiscovery();
}

// Is condition c of an entity of the node's device true now? Wireless groups: announced once a source delivered them (ha_groups.h,
// sticky in NVS - not removed while a sensor is silent or before the first packet after a start), not while their source is Off.
// The further I2C sensors (sensors.h I2cExtra): once one answered since the start (an unplugged one shows as unavailable).
bool condOn(HaCond c, bool rf, uint8_t wanted)
{
    auto rfHas = [&](uint8_t bit) { return rf && (wanted & bit); };
    switch (c) {
        case HC_WIND:     return gCfg.windEn || rfHas(HG_WIND);
        case HC_RAIN:     return gCfg.rainEn || rfHas(HG_RAIN);
        case HC_TEMP:     return boardThPresent || rfHas(HG_TEMP);
        case HC_HUM:      return (boardThPresent || rfHas(HG_TEMP)) && (boardThPresent || rfHas(HG_HUM));   // humidity and what is derived from it
        case HC_PRESS:    return boardPressPresent || rfHas(HG_PRESS);
        case HC_LIGHT:    return boardLightPresent || rfHas(HG_LIGHT);
        case HC_UV:       // from a wireless sensor, or from the V4 Full UV input when calibrated
            return rfHas(HG_UV) || (!rf && ioFull() && ioUvActive() && gCfg.uvIndexEn == 1 &&
                                    uvCalibrationValid(gCfg.uvCalibrated == 1, gCfg.uvIndexSlope, gCfg.uvIndexOffset));
        case HC_SKY:      return (i2cSeen & 1) != 0;
        case HC_CO2:      return (i2cSeen & 2) != 0;
        case HC_POWER:    return (i2cSeen & 4) != 0;
        case HC_LIPO:     return gCfg.lipoEn != 0;
        case HC_UVIN:     return ioFull() && ioUvActive();
        case HC_WIND2:    return ioFull() && gCfg.wind2Mode != 0;
        case HC_WIND2DIR: return ioFull() && gCfg.wind2Mode != 0 && ioWind2DirActive();
        case HC_AUXAIN:   return ioFull() && ioAuxAinActive();
        case HC_AUXPULSE: return ioFull() && gCfg.auxPulseEn && !gCfg.wind2Mode;
        case HC_HEATER:   return ioFull() && gCfg.heaterMode != 0;
        case HC_FAN:      return ioFull() && gCfg.fanMode != 0;
        case HC_TACHO:    return ioFull() && gCfg.tachoEn != 0;
        case HC_VICTRON:  return ioFull() && gCfg.veDirectEn != 0;
        case HC_DEBUG:    return gCfg.debugMode != 0;
        case HC_ASTRO:    { double lat, lon; return astroLocation(lat, lon); }   // /api/data "astro": left out until the clock is set
        default:          return true;
    }
}

// A board value's entity (sky, CO2, power, an analog input, a probe, the I/O block) follows the selection of the board entry's value
// like every other value: removed once the value is deselected for Home Assistant (no entry = today's output = on). Two chips deliver
// the power values (INA219 / INA226): one deselected is enough. An entity that is no board value is always selected.
bool boardValueSelected(const char* haKey)
{
    int idx[2]; const char* key = nullptr;
    const int n = onBoardOfHa(haKey, idx, &key);
    for (int i = 0; i < n; i++) {
        LogicalSensor ls;
        if (btGet(idx[i], ls) && !vmOutOn(ls.internalId, key, OB_HA)) return false;
    }
    return true;
}

// One entity of the tables (ha_entities.h).
void publishTableEntity(const HaNodeEntity& e, bool wanted)
{
    wanted = wanted && (e.row >= 0 || boardValueSelected(e.key));
    char tpl[128];
    haTemplate(tpl, sizeof tpl, e.tpl, haNodeField(e));
    const char* name = e.row == SK_QNH && gCfg.pressReduction == 1 ? "Pressure (QFF)" : e.name;
    const DiscoveryCondition c(wanted);
    // announced because its group / chip was seen (and not by a board input): remembered as seen across a restart
    const bool seen = wanted && (i2cBitOf(e.cond) || (groupBitOf(e.cond) && !condOn(e.cond, false, 0)));
    publishDiscoveryEntity(haNodeKey(e), name, haUnitText(e.unit), e.deviceClass, tpl, e.tpl == HT_FLAG, e.stateClass, seen);
}

void startDiscovery()
{
    // discovery off (Config::haDiscEn) and nothing of the node announced any more: no run, nothing is sent (an MQTT-only setup
    // never sees a homeassistant/ topic). Until then a run removes every entity, as for a function switched off.
    if (!gCfg.haDiscEn && haAnnConverted(HAK_NODE) && haAnnCount(HAK_NODE) == 0) { discPending = false; return; }
    discPending = true;
    discDone = 0;
    haDiscoveryFailed = false;
    discSeriesDue = !haLegacySeriesDone();
}

// One pass of the run: publishes up to `budget` configs.
void discoveryPass(int budget)
{
    discPos = 0;
    discBudget = budget;
    discMore = false;
    discoveryWanted = gCfg.haDiscEn != 0;   // off: every condition below is false, every entity is removed
    const bool rf = rfTableOn();
    const uint8_t wanted = haGroupsWantedNow();
    haWantedAnnounced = wanted;
    i2cSeen |= i2cNowBits();
    // the air values only with a board air sensor or wireless sensors at all (else neither announced nor removed)
    const bool air = boardThPresent || boardPressPresent || rf;

    // the node's values: the station's rows and the board (ha_entities.h)
    for (int i = 0; i < HA_NODE_COUNT; i++) {
        const HaNodeEntity& e = HA_NODE[i];
        if (!air && (e.cond == HC_TEMP || e.cond == HC_HUM || e.cond == HC_PRESS)) continue;
        publishTableEntity(e, condOn(e.cond, rf, wanted));
    }
    char tmpl[160];   // 123 with a one-digit channel; room so GCC sees no truncation
    for (int ch = 0; ch < ADS_CHANNELS; ch++) {   // the analog inputs of the ADS1115, named in the settings
        AinDef d;
        ainParse(gCfg.ain[ch], d);
        char key[12], name[40];
        snprintf(key, sizeof(key), "analog_%d", ch + 1);
        const DiscoveryCondition ain((i2cSeen & (8 << ch)) && d.on() && boardValueSelected(key));
        snprintf(name, sizeof(name), "%s", d.on() ? d.name : key);
        snprintf(tmpl, sizeof(tmpl), "{{ (value_json.i2c.analog | default([]) | selectattr('input', 'eq', %d) | map(attribute='value') | first) | default(None) }}", ch + 1);
        publishDiscoveryEntity(key, name, d.unit[0] ? d.unit : nullptr, nullptr, tmpl, false, "measurement", true);
    }
    // DS18B20 probes are hot-pluggable and only auto-detected once per uplink
    // cycle, so all 3 slots are always published; an unconnected probe just
    // shows as unavailable in HA instead of flapping the entity list (the
    // array itself is left out of the JSON while no probe is found).
    // (3 matches MAX_SENSORS_PER_BUS in main.cpp.)
    constexpr int kMaxDs18b20 = 3;
    for (int i = 0; i < kMaxDs18b20; i++) {
        char key[16], name[24];
        snprintf(key,  sizeof(key),  "ds18b20_%d", i);
        snprintf(name, sizeof(name), "Temperature Probe %d", i);
        snprintf(tmpl, sizeof(tmpl), "{{ (value_json.ds18b20 | default([]))[%d] | default(None) }}", i);
        const DiscoveryCondition probe(boardValueSelected(key));
        publishDiscoveryEntity(key, name, haUnitText(HU_TEMP), "temperature", tmpl, false, "measurement");
    }

    // the system entities (not values): CPU temperature, restart, debug values, sun and moon, send failures; the firmware update
    for (int i = 0; i < HA_SYSTEM_COUNT; i++) publishTableEntity(HA_SYSTEM[i], gCfg.haSystemEn && condOn(HA_SYSTEM[i].cond, rf, wanted));
    {
        const DiscoveryCondition updateCheck(gCfg.updateCheckEn);
        publishUpdateEntity();
    }
    {   // up to 4.0.11 a sensor; now the update entity above
        const DiscoveryCondition gone(false);
        publishDiscoveryEntity("firmware_update", "Firmware Update", nullptr, nullptr, nullptr);
    }
    if (discSeriesDue) {   // the custom series of 4.0.x are values now (val_<iid>_<key>): their retained entities are removed, once per device
        char topic[160];
        for (int i = 1; i <= 32; i++) {
            if (!discSlot()) continue;
            snprintf(topic, sizeof(topic), "%s/sensor/%s/series_%d/config", HA_DISCOVERY_PREFIX, O().clientId, i);
            O().publish(topic, "", 0, true, O().ctx);
        }
    }
    {   // one binary sensor per alarm rule (alarms.h): state <prefix>/alarm/<n> ON / OFF
        std::unique_ptr<AlarmRule[]> rules(new (std::nothrow) AlarmRule[ALARM_RULES]);   // ~2 KB while announcing
        if (rules) alarmsSnapshot(rules.get(), nullptr);
        char key[24], name[40], topic[96];
        for (int i = 0; rules && i < ALARM_RULES; i++) {
            snprintf(key, sizeof(key), "alarm_%d", i + 1);
            if (rules[i].src == AS_OFF) {   // a deleted rule: entity removed
                snprintf(topic, sizeof(topic), "%s/binary_sensor/%s/%s/config", HA_DISCOVERY_PREFIX, O().clientId, key);
                const HaAnn gone = nodeAnn(key, HAF_BINARY);
                if (discSlot()) publishDiscoveryRemove(topic, &gone);
                continue;
            }
            snprintf(name, sizeof(name), "Alarm %s", rules[i].name[0] ? rules[i].name : alarmSrcKey(rules[i].src));
            snprintf(topic, sizeof(topic), "%s/alarm/%d", O().prefix, i + 1);
            discoveryStateTopic = topic;
            publishDiscoveryEntity(key, name, nullptr, "problem", nullptr, true);
            discoveryStateTopic = nullptr;
        }
    }
    if (discMore) { discDone += budget - discBudget; return; }   // the next pass goes on
    discPending = false;
    if (!haDiscoveryFailed) {
        outReport(OUT_HA, true);
        haAnnMarkConverted(HAK_NODE);   // the first complete run after the update: the groups seen are in the stored set now
        if (discSeriesDue) haLegacySeriesMarkDone();
    }
    haAnnSave();
}
} // namespace

void haDiscoveryPublish(const HaDiscOut& o)
{
    gOut = &o;
    startDiscovery();
    if (discPending) discoveryPass(INT_MAX);
    gOut = nullptr;
}

void haDiscoveryStart() { startDiscovery(); }

bool haDiscoveryStep(const HaDiscOut& o, int budget)
{
    if (!discPending) return false;
    gOut = &o;
    discoveryPass(budget);
    gOut = nullptr;
    return discPending;
}

void haDiscoveryCheck(const HaDiscOut& o)
{
    gOut = &o;
    haGroupsCheck();
    gOut = nullptr;
}
