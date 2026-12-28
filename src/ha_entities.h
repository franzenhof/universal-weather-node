#pragma once
// The Home Assistant side of the free outputs as tables (docs/design/inputs-values-outputs.md, step 4c-2 K13): what an entity is
// called, its unit, device class, state class and value template, and under which unique ID it is announced. The discovery code
// (ha_discovery.cpp: the node's device, ha_rf.cpp: a device per ★ wireless sensor, value_ha.cpp: the other selected values) only walks
// these tables. Pure apart from the unit system of gCfg (host-tested, test/firmware_haentities.cpp).
#include <stddef.h>
#include <stdint.h>

// Units of an entity, in the node's unit system (gCfg.unitSystem, windUnitMs, pressure unit).
enum HaUnit : uint8_t {
    HU_NONE, HU_TEMP, HU_TDELTA, HU_WIND, HU_RAIN, HU_RAINRATE, HU_PRESS, HU_DEG, HU_PCT, HU_LX, HU_WM2, HU_V, HU_A, HU_W, HU_KWH,
    HU_KM, HU_KMMI, HU_MFT, HU_DBM, HU_S, HU_MIN, HU_H, HU_UV, HU_UGM3, HU_PPM, HU_USCM, HU_MM, HU_KPA, HU_BFT, HU_KIB, HU_RPM, HU_GM3,
};
const char* haUnitText(HaUnit u);   // nullptr = no unit

// The value template of an entity reading the node's telemetry document.
enum HaTpl : uint8_t {
    HT_PLAIN,    // "{{ value_json.<field> | default(None) }}" (field may be "i2c.skyTemp")
    HT_NESTED,   // "<parent>.<child>" in an object that may be missing as a whole
    HT_FLAG,     // "<parent>.<child>" a flag: binary sensor ON / OFF
};
void haTemplate(char* out, size_t len, HaTpl t, const char* field);

// When an entity of the node's device is announced (else its config is removed). Evaluated by ha_discovery.cpp.
enum HaCond : uint8_t {
    HC_ALWAYS, HC_WIND, HC_RAIN, HC_TEMP, HC_HUM, HC_PRESS, HC_LIGHT, HC_UV, HC_SKY, HC_CO2, HC_POWER, HC_LIPO,
    HC_UVIN, HC_WIND2, HC_WIND2DIR, HC_AUXAIN, HC_AUXPULSE, HC_HEATER, HC_FAN, HC_TACHO, HC_VICTRON, HC_DEBUG, HC_ASTRO,
    HC_COUNT
};

// One entity of the node's own device.
struct HaNodeEntity {
    int8_t      row;           // a station row (StationKey): key = its Home Assistant name, field = its telemetry name (out_names.h);
                               // -1 = key and field below
    const char* key;           // entity key: unique ID <client>_<key>, config topic homeassistant/<component>/<client>/<key>/config
    const char* field;         // telemetry field the template reads
    const char* name;
    HaUnit      unit;
    const char* deviceClass;
    const char* stateClass;
    HaTpl       tpl;
    HaCond      cond;
};
// The values of the node's device: the station's rows and the board's sensors and I/O block (today's entities, kept by unique ID).
extern const HaNodeEntity HA_NODE[];
extern const int HA_NODE_COUNT;
// The system entities (K13 HA_SYSTEM): not values - CPU temperature, last restart, heap, uptime, cycle, sun and moon, send failures.
extern const HaNodeEntity HA_SYSTEM[];
extern const int HA_SYSTEM_COUNT;
const char* haNodeKey(const HaNodeEntity& e);     // the entity key
const char* haNodeField(const HaNodeEntity& e);   // the telemetry field

// The unique ID of a value's entity (K13 haUniqueKey): reproduces the IDs of the entities announced before the outputs were folded,
// so Home Assistant keeps its registry entries (names, areas, statistics).
//  - a station row with a Home Assistant name: <client>_<name> ("garden-node_wind_speed")
//  - a fixed key of a ★ wireless sensor with a name: <client>_rf_<internal ID>_<name>
//  - a further entity of a ★ wireless sensor (battery, signal, ...): the same with its entity key (ha_rf.cpp)
//  - anything else: <client>_val_<internal ID>_<key>
enum HaIdKind : uint8_t { HID_NODE, HID_RF, HID_VALUE };
void haUniqueKey(char* out, size_t len, HaIdKind kind, const char* clientId, const char* internalId, const char* key);
// The 32-bit hash of a unique ID (FNV-1a): the announced set is stored as these (haann).
uint32_t haIdHash(const char* uniqueId);
