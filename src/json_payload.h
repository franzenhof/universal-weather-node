#pragma once
#include "wind_window.h"

#include <ArduinoJson.h>
#include "rf_sensors.h"

// Builds the shared telemetry snapshot into `doc`, mirroring the same
// values/conditions as the CayenneLPP uplink (buildLppPacket() in main.cpp).
// Consumed by both the MQTT publish and the REST API (/api/data).
// pv: wind/rain of the sending path (MQTT window); nullptr = base cycle values.
void buildJsonPayload(JsonDocument& doc, const PathValues* pv = nullptr);

// One wireless sensor (the copy r of table entry idx, rf_table.h) as the rfSensors[] item
// of buildJsonPayload(); also the payload of the MQTT topic <prefix>/rf/<ID>.
void addRfSensorJson(JsonObject o, int idx, const RfSensorReading& r);   // idx: the entry r was copied from
