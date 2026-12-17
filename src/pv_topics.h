#pragma once
// The option "one topic per value" of the MQTT output (src/wifi_mqtt.cpp): the number of each selected value under its own topic,
//   <prefix>/station/<key>                       <prefix>/sensors/<custom ID>/<key>[/<view>]
// and a description of it under a separate branch (not below the value topic: ioBroker would make a child of a state)
//   <prefix>/meta/station/<key>                  <prefix>/meta/sensors/<custom ID>/<key>[/<view>]
// a retained JSON {"name":"<sensor> <key>","unit":"°C","quantity":"temperature","type":"number","min":0,"max":100}; unit follows the
// Units setting (the unit of the number), min / max only where natural (humidity / percent / soil moisture 0..100, direction 0..360).
// The values are retained when Config::mqttPvRetain is on.
//
// Everything this module published retained is remembered (topic + hash of the payload, in PSRAM, in RAM only): a meta topic is
// published again only when its payload changed (units, name) or after a new connection; a remembered topic that no longer belongs
// to the selection (value deselected, sensor renamed or gone, option off) gets an empty retained message, so nothing stale stays in the broker.
// Not remembered over a restart: what was deselected before a restart keeps its retained meta until it is selected and deselected
// again. A value without a current number (weak sensor) keeps its topics: only `PvOut::selected` decides. Host-tested (test/firmware_pvtopics.cpp): the caller passes a publish function.
#include <stddef.h>
#include "value_out.h"

struct PvOut {
    const char* prefix;
    bool (*publish)(const char* topic, const char* payload, size_t len, bool retain, void* ctx);
    void* ctx;
    // Is the value (identity fields of an OutValue: internalId, sensor, key, view, station) still selected for MQTT, with its sensor
    // under that custom ID? Asked for a remembered topic whose value has no number now: a silent value keeps its topics.
    bool (*selected)(const OutValue& v, void* ctx);
};

// One telemetry cycle: pvBegin(); pvValue() for every value MQTT has selected (only when the option is on); pvEnd().
// perValue / retain = Config::mqttPerValue / mqttPvRetain at this cycle (pvEnd() clears what the options no longer want).
void pvBegin();
void pvValue(const PvOut& o, const OutValue& v, bool perValue, bool retain);
void pvEnd(const PvOut& o, bool perValue, bool retain);
// A new MQTT connection: every meta topic is published again.
void pvConnected();
// "<prefix>/station/<key>" etc.; view = VW_NONE for the value itself
void pvValueTopic(char* out, size_t len, const char* prefix, const OutValue& v);
void pvMetaTopic(char* out, size_t len, const char* prefix, const OutValue& v);
// false = does not fit
bool pvMetaJson(char* out, size_t len, const OutValue& v);
int  pvTrackedForTest();
void pvResetForTest();
