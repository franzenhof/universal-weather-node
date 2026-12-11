#pragma once
// The selection of the telemetry outputs (docs/design/inputs-values-outputs.md, step 4c-2 K12): buildJsonPayload() builds the
// whole document (the REST API /api/data is the node's read contract and stays unfiltered); the outputs that are selected value by
// value - MQTT <prefix>/data and <prefix>/rf/<custom ID>, Loxone - take the fields their selection says out of it.
// A field is kept when at least one output in `bits` has the value on (value_meta.h vmOutOn(): the entry's decision, else today's
// output), so the preset leaves the document as it is. MQTT keeps what Home Assistant selected too: its entities read this document.
// Pure apart from the value table (host-tested, test/firmware_outfilter.cpp).
#include <stdint.h>
#include <ArduinoJson.h>
#include "out_names.h"

// Station fields (named by out_names.h) and the rfSensors[] items of the document. A unit field whose values are all gone goes too.
void outFilterTelemetry(JsonDocument& doc, uint16_t bits);
// One wireless sensor's object (an rfSensors[] item, also the payload of <prefix>/rf/<ID>): its fixed-key fields. A ★ sensor has
// "internalId"; a sensor that is only received has none and stays as it is (the per-output switch for those comes with the trees).
void outFilterRfObject(JsonObject o, uint16_t bits);
// The generic part: "values": {"<sensor>": {"<key>": number}} from the values decided ON for the outputs in `bits` (value_out.h),
// station rows as sensor "station". Nothing selected / no current value = no member.
void outAddValues(JsonDocument& doc, uint16_t bits);
