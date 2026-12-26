#pragma once
// Home Assistant MQTT discovery of the node's own device (the station values, the board's sensors and I/O block, the system
// entities, the alarms): one retained config per entity, an empty retained config for an entity whose function is off.
// No WiFi / PubSubClient here (host-tested, test/firmware_outputs_golden.cpp): the caller passes the topics and a publish function.
#include <stddef.h>

struct HaDiscOut {
    const char* clientId;     // node_id / identifier of the node's HA device (mqttClientId())
    const char* prefix;       // MQTT topic prefix (topicPrefix())
    const char* dataTopic;    // <prefix>/data
    const char* availTopic;   // <prefix>/status (LWT)
    const char* cmdTopic;     // <prefix>/cmd
    // Sends one message; false = not sent.
    bool (*publish)(const char* topic, const char* payload, size_t len, bool retain, void* ctx);
    void* ctx;
};

// Every config of the node's device (announce / remove), all in one go. Idempotent. The device spreads the run over loop passes
// instead (haDiscoveryStart / haDiscoveryStep); the host tests call this.
void haDiscoveryPublish(const HaDiscOut& o);
// Starts a run (on every connect, when the selection changes): nothing is sent yet; the following haDiscoveryStep() calls publish it.
void haDiscoveryStart();
// One pass of a started run: at most `budget` configs (~10, so a pass of loop() stays short). true = the run goes on with the next call;
// false = no run under way or it finished. A run started again begins at the first config.
bool haDiscoveryStep(const HaDiscOut& o, int budget);
// Once per source cycle: a value group delivering for the first time, a source set to / from Off, a further I2C sensor seen
// for the first time -> a new run (haDiscoveryStart()).
void haDiscoveryCheck(const HaDiscOut& o);
