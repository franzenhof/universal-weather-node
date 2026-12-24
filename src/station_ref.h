#pragma once
// The station values (docs/design/inputs-values-outputs.md, "Station values" and step 4c-1): the seven places the
// station's own logic reads - temperature, humidity, pressure, wind, rain, UV, light - each holds a value reference
// (value_ref.h) that says which sensor or value feeds it. Pure code, host-tested (test/firmware_stationref.cpp).
//
// The stored forms of a station value's reference:
//   ""                   off
//   "auto"               pressure, light, wind, rain, UV: the first sensor that delivers it (board, then ★ order);
//                        temperature: the first ★ radio sensor with a temperature (never the board; maker-indoor IDs
//                        skipped); humidity: that of the sensor that delivers the temperature, else none
//   "@L3F9A2C"           a sensor by internal ID (a ★ / computed sensor, a board chip, a probe, a PCB input, a network sensor of the
//                        formats "Universal Weather Node" / TTN); a network sensor of the formats JSON / plain has no fixed values: one
//                        of its values (SVW_CHOOSE_VALUES)
//   "@L3F9A2C.temp"      one value of a sensor (any station value). Wind: the value is the speed; the gust and the direction are
//                        two more values (Config::windPartRef, optional: no gust = the speed, no direction = not reported).
//                        Rain: a running counter (the station counts the increase); UV: the index
// "station" and views are not allowed here (a station value is the thing "station" points to).
#include <stddef.h>
#include <stdint.h>
#include "air_chips.h"
#include "lsensors.h"
#include "value_pool.h"

// The StationValue order (sources.h) with the humidity appended: SV_x == (int)StationValue for the six groups, so the
// source API keeps its callers.
enum StationValue : uint8_t { SV_TEMP = 0, SV_WIND, SV_RAIN, SV_UV, SV_LIGHT, SV_PRESS, SV_HUM, SV_COUNT };
constexpr int SV_WIRE_COUNT = SV_HUM;   // the station values that have a place in the wire formats (payload source bits, JSON sources, parameters 45-49 / 54); the humidity has none
static_assert(SV_WIRE_COUNT == 6 && SV_PRESS == 5, "LoRaWAN source bits 0-9 and parameters 45-49 / 54 keep their meaning");
constexpr size_t SV_REF_LEN = 1 + LS_INTERNAL_ID_LEN + 1 + (VP_KEY_LEN - 1) + 1;   // "@L3F9A2C." + key + terminator (no view)
static_assert(SV_REF_LEN == 33, "Config::stationRef rows");

const char* svName(StationValue sv);          // "temp" "wind" "rain" "uv" "light" "press" "hum": the form field suffix, NVS key suffix
const char* svNaturalKey(StationValue sv);    // the key of the board / radio field it reads: temp, hum, press, wind, rain, uv, lux
uint8_t     svQuantity(StationValue sv);      // VpQuantity of the single value it takes (wind: the speed; rain: the running total)

enum SvWhy : uint8_t { SVW_OK = 0, SVW_FORM, SVW_FORBIDDEN, SVW_CHOOSE_VALUES, SVW_UNKNOWN, SVW_WRONG_KIND, SVW_QUANTITY,
               SVW_CYCLE };   // the value would depend on itself through the station (computed.h compStationCycleOk); path = the cycle
// Is `text` a valid reference for this station value? why = the reason when not. The tables are the sensor table / value metadata.
// path (optional): the cycle for SVW_CYCLE, "station.uv -> uvcalc.uv -> station.uv".
bool svRefCheck(StationValue sv, const char* text, SvWhy& why, char* path = nullptr, size_t pathLen = 0);

// Only the form (no tables): a stored text at start, before the sensor table is loaded. Auto / off / a sensor / (for
// temperature, humidity, pressure, light) one value; no "station", no view.
bool svRefCheckForm(StationValue sv, const char* text);

// Is this sensor offered as a whole for this station value (a sensor option of the Values tab's source select)? A whole
// sensor is read by its natural key (svNaturalKey). A JSON / plain network sensor has no natural values; a computed group
// only when one of its values has that key (else the pick would read nothing). Every other sensor: yes.
bool svWholeOffered(StationValue sv, uint32_t sourceId);

// The wind's gust (part 0) and direction (part 1) while the wind is a single value (Config::windPartRef): empty, or one value of a
// sensor ("@L3F9A2C.key", no view). Form only (a stored text at start) / with the tables (the sensor exists; the gust is a wind
// speed, the direction a plain number).
bool windPartFormOk(const char* text);
bool windPartCheck(int part, const char* text, SvWhy& why, char* path = nullptr, size_t pathLen = 0);

// The board entry (internal ID) that stands for "the board" of this station value: the chosen T/H chip (temperature,
// humidity), pressure chip, light chip, or the PCB input (wind: anemometer, rain: rain gauge, UV: UV input). false =
// none (no such chip found / the entry is missing). chips = the air chips found at start.
bool svBoardEntry(StationValue sv, const LogicalSensorTable& t, AirMask chips, char iid[LS_INTERNAL_ID_LEN + 1]);
// The same as a board table index (board_table.h), -1 = none: the station reads these values natively, not through the pool, so
// the entry's own correction is applied on that path (sources.cpp srcBoardCorr).
int  svBoardIndex(StationValue sv, AirMask chips);

// The 4.0.x number setting (sources.h SrcSel: 0 auto, 1 board, 2-33 wireless n, 34 off, 35-37 DS18B20 probe 1-3,
// 38 humidity "same as the temperature") and its bound internal ID as a reference. The numbers stay a write-only input
// (parameters 45-49, 54, 69 of the LoRaWAN downlink / MQTT commands, the migration of stored settings).
// tempRef: the temperature's reference already converted (for 38). false = refused (board with no entry, wireless n
// beyond the ★ list, a probe for anything but the temperature, an unknown number): `out` is then empty.
bool svRefFromOldSel(StationValue sv, int sel, const char* iid, const LogicalSensorTable& t, AirMask chips,
                     const char* tempRef, char out[SV_REF_LEN]);

// The humidity of another sensor than the temperature's: relative humidity belongs to the temperature it was measured at
// (dew point, QFF and feels-like combine the two). The pure decision for the *Values* tab hint: both picks resolved
// (internal ID non-empty), different entries, and the humidity's owner is not a computed group (that one is the user's own
// formula). humTempKey = the humidity entry's own temperature value ("temp"), "" = it has none (no conversion offered).
struct SvHumHint {
    bool mismatch = false;
    char humTempKey[VP_KEY_LEN] = "";
};
SvHumHint svHumMismatch(const char* tempIid, const char* humIid, const LogicalSensorTable& t);
