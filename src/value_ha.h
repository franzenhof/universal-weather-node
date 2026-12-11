#pragma once
// Home Assistant discovery for the values the free outputs send (value_out.h; docs/design/inputs-values-outputs.md,
// step 3): one `sensor` entity per selected value under the node's own HA device, reading the node's MQTT data
// topic (JSON object "values": {"<sensor custom ID>": {"<key>": number}}).
//  - unique ID <node>_val_<internal ID>_<key>: stable (the custom ID can be renamed; a rename only changes the
//    entity name and the template), config topic homeassistant/sensor/<node>/val_<internal ID>_<key>/config.
//  - A value no longer selected (or its sensor removed) gets an empty retained payload, like ha_rf.h. What was
//    announced is remembered in RAM only: after a restart every selected value is announced again, but a value
//    deselected before the restart keeps its retained config (HA shows it as unknown) until it is selected and
//    deselected again.
// No WiFi / PubSubClient here (host-tested, test/firmware_valueha.cpp): the caller passes a publish function.
#include <stddef.h>
#include <string>
#include "value_out.h"

struct VhOut {
    const char* clientId;      // node_id / identifier of the node's HA device
    const char* deviceName;    // the device's name
    const char* swVersion;
    const char* stateTopic;    // the node's MQTT data topic
    const char* availTopic;    // the node's availability topic (LWT)
    bool (*publish)(const char* topic, const char* payload, size_t len, bool retain, void* ctx);
    void* ctx;
};

// A selected view (view_meta.h) is an entity of its own: unique ID <node>_val_<internal ID>_<key>_<view>, config topic
// .../val_<internal ID>_<key>_<view>/config, value template views[sensor][key][view] of the data topic, state_class by the view
// (views.h ViewHa: total, today .. year = total_increasing; sliding sums, delta, rate, averages, extremes, trends = measurement;
// yesterday = none; last = timestamp; age = duration, diagnostic). The value itself of a counter is total_increasing.
void vhConfigTopic(char* out, size_t len, const char* clientId, const char* internalId, const char* key, ViewId view = VW_NONE);
// "<key>" or "<key>_<view>": the entity key of a value / view (unique ID suffix, config topic, the stored announcement)
void vhEntityKey(char* out, size_t len, const char* key, ViewId view);
// The discovery config of v; false = does not fit / invalid.
bool vhConfigJson(std::string& out, const VhOut& o, const OutValue& v);

// A new MQTT connection: everything is announced again.
void vhConnected();
// Clears the configs of values no longer selected, announces the selected ones not announced yet (or whose sensor
// name changed), at most `budget` config publishes (removals are not limited). Returns the messages published.
int vhPoll(const VhOut& o, const OutValue* sel, int n, int budget);
