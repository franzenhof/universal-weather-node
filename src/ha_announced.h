#pragma once
// The Home Assistant entities the node has announced (docs/design/inputs-values-outputs.md, step 4c-2 haann): ONE stored set for
// the node's own entities, a ★ wireless sensor's entities and the selected values. An entry is what the config topic needs to be
// removed again - kind, owner (a ★ sensor's / value's internal ID, "" for the node), entity key - so an entity can be removed after
// a restart, also when its sensor or value is gone from the tables. Replaces the NVS keys harfids (sensors announced) and haseen
// (value groups seen).
//
// The rule: an announced entity stays wanted until it is explicitly unwanted - the user deselects it, switches its feature / system
// switch / source off, or deletes the sensor or value - never because a sensor, group or chip is silent or not received since the
// start. The paths (ha_discovery.cpp, ha_rf.cpp, value_ha.cpp) announce and remove; this module only remembers (add / drop), makes
// the topic, and stores. NVS blob "haann" (PSRAM copy while running), written when it changed.
// Pure code, host-tested (test/firmware_haann.cpp); the NVS side (config.cpp) is three functions the host tests replace.
#include <stddef.h>
#include <stdint.h>

enum HaAnnKind : uint8_t { HAK_NODE = 0, HAK_RF, HAK_VALUE };
constexpr int HA_ANN_MAX = 512;   // 35 B each: 18 KB blob worst case
enum : uint8_t { HAF_BINARY = 1, HAF_SEEN = 2, HAF_UPDATE = 4 };   // binary_sensor; "seen" (a value group or I2C chip delivered: stays until unwanted); update entity
struct HaAnn {
    uint8_t kind = HAK_NODE;
    uint8_t flags = 0;        // HAF_*: the component, and whether a node entity was announced only because its group / chip had been seen
    char    owner[9] = "";    // internal ID "L3F9A2C" (7), a radio ID of an earlier build (8 hex); "" for the node
    uint8_t view = 0;         // ViewId of a value entity of a view (HAK_VALUE; 0 = the value itself): topic ".../val_<owner>_<key>_<view>/config"
    char    key[24] = "";     // the entity key ("temp", "wind_speed", "soil_moisture"); "*" = every entity of the owner (converted from harfids)
};

// "homeassistant/<sensor|binary_sensor|update>/<client>/<key>/config" (node), ".../rf_<owner>_<key>/config" (rf; sensor / binary_sensor), ".../val_<owner>_<key>/config" or ".../val_<owner>_<key>_<view>/config" (value; always sensor)
void haAnnTopic(char* out, size_t len, const char* clientId, const HaAnn& e);

bool haAnnHas(const HaAnn& e);                                         // kind + owner + key
bool haAnnHasOwner(HaAnnKind kind, const char* owner);                 // any entry of the owner
bool haAnnAdd(const HaAnn& e);                                         // false = full (the entity is announced, but not remembered)
void haAnnDrop(const HaAnn& e);
void haAnnDropOwner(HaAnnKind kind, const char* owner);
int  haAnnCount(HaAnnKind kind);
// The entries of one kind in the order they were added (i = 0 ..); false past the end.
bool haAnnAt(HaAnnKind kind, int i, HaAnn& out);

// The stored form is read once (lazily); `haAnnConverted(kind)` says the kind was seeded from the old NVS keys (see below).
// A path that finds its kind unconverted seeds the set from the old key (rf: the harfids list as "*" entries; node: the old
// groups-seen byte starts the run) and calls haAnnMarkConverted(kind). The old keys are erased only after a save of the new form
// succeeded (a rollback to the previous firmware still finds them until then).
bool haAnnConverted(HaAnnKind kind);
void haAnnMarkConverted(HaAnnKind kind);
// Writes the blob when it changed; false = write failed (retried). The old keys go once it is stored (config_oldkeys.h).
bool haAnnSave();
// Host tests: forget the RAM copy (the next access reads the blob again = a restart); true = also clear the stored blob.
void haAnnResetForTest(bool clearStore);

// NVS side (config.cpp on the device; weak RAM stand-ins in ha_announced.cpp for host builds): the blob.
size_t haAnnLoadBlob(uint8_t* out, size_t cap);   // bytes read, 0 = none
bool   haAnnSaveBlob(const uint8_t* data, size_t len);
