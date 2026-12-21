#pragma once
// The binary payload of LoRaWAN FPort 3 (payload.h) decoded on the node itself: a port of parseBin() and addDerived() of
// chirpstack/decoder.js (the reference), every version it reads (1 to 5). The output has the field names and values of the
// decoder's `data`, so a network sensor takes it exactly like a TTN uplink's decoded_payload (net_sensor.cpp netTtnExtract).
// The optional name table of the node's /decoder (UWN_NAMES) is not applied: custom fields keep their custom<n> keys.
// Pure code, host-tested against decoder.js itself (test/payload_decode.test.js).
#include <ArduinoJson.h>
#include <stddef.h>
#include <stdint.h>

// parseBin + addDerived into `out` (an object). false = not decodable; *error then names why (the decoder's text).
bool plDecodeBinary(const uint8_t* bytes, size_t len, JsonObject out, const char** error);
// addDerived alone (wind direction text, feels like, dew point, cloud base, warnings).
void plAddDerived(JsonObject r);
