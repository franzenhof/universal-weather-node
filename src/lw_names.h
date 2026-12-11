#pragma once
// The names of the LoRaWAN payload's remapped slots and custom fields for the decoder (chirpstack/decoder.js UWN_NAMES): generated
// from the stored references, never on air (docs/design/inputs-values-outputs.md, step 5 L13 / L14). Pure code, host-tested
// (test/firmware_lwnames.cpp).
#include <stddef.h>
#include "out_fields.h"

struct LwNameResolver {
    bool  (*customId)(const char* internalId, char* out, size_t len, void* ctx);   // the sensor's custom ID; false = unknown
    void* ctx;
};
// `@L3F9A2C.temp.avg10m` -> `garten_temp_avg10m`, `station.wind.avg10m` -> `station_wind_avg10m` (vpMakeKey rules); false = no name.
bool lwName(const char* ref, const LwNameResolver& r, char out[VP_KEY_LEN]);
// The block between the markers of decoder.js (markers included): `var UWN_NAMES = {...};` with an entry per remapped slot (generic
// key = its decoder key) and per custom field (`custom<n>`); a clash gets _2 .. _9. refs = the LW_ROWS rows. Returns the length, 0 = out too small.
size_t lwNamesBlock(const char (*refs)[VR_TEXT_MAX], const LwNameResolver& r, char* out, size_t len);
// js with the block between its markers replaced (the file's own empty table); 0 = out too small or markers missing.
size_t lwDecoderText(const char* js, const char* block, char* out, size_t len);
