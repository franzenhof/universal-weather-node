#pragma once
// Value references (docs/design/inputs-values-outputs.md, "Value references"): what one field of an output (or a
// station value) points to. Stored as short text, resolved where the field is used.
//   ""                       off (nothing is reported)
//   "auto"                   the first sensor that delivers this field (board, then ★ order; indoor ones skipped)
//   "station"                the station value of that field (station.temp ...), the default of an output field
//   "@L3F9A2C"               a sensor by internal ID; the field follows from the place
//   "@L3F9A2C.soil_moisture" one value of a sensor, optionally "@L3F9A2C.rain.today" with a view
// The internal ID is stored (a rename breaks nothing); vrToShown / vrFromShown swap it for the custom ID.
// Pure code, host-tested (test/firmware_valueref.cpp).
#include <stddef.h>
#include <stdint.h>
#include "lsensors.h"
#include "value_pool.h"

enum VrKind : uint8_t { VR_OFF = 0, VR_AUTO, VR_STATION, VR_SENSOR, VR_VALUE };
constexpr size_t VR_VIEW_LEN = 16;
constexpr size_t VR_TEXT_MAX = 1 + LS_INTERNAL_ID_LEN + 1 + (VP_KEY_LEN - 1) + 1 + (VR_VIEW_LEN - 1) + 1;   // incl. terminator

struct ValueRef {
    VrKind kind = VR_OFF;
    char   internalId[LS_INTERNAL_ID_LEN + 1] = "";   // VR_SENSOR, VR_VALUE
    char   key[VP_KEY_LEN] = "";                      // VR_VALUE
    char   view[VR_VIEW_LEN] = "";                    // VR_VALUE, "" = the current value
};

// false = not a reference (r is then off).
bool   vrParse(const char* text, ValueRef& r);
// The stored text; 0 = does not fit.
size_t vrFormat(const ValueRef& r, char* out, size_t len);
inline bool vrValidText(const char* text) { ValueRef r; return vrParse(text, r); }

// The same with the custom ID in place of the internal ID ("@L3F9A2C.temp" <-> "innen.temp"); both tables
// (★ and board) are searched. vrFromShown: "auto" "station" "" pass through; false = the sensor is unknown.
size_t vrToShown(const char* stored, char* out, size_t len);
bool   vrFromShown(const char* shown, char* out, size_t len);
