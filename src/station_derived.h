#pragma once
// The station's derived fields (docs/design/station-graph.md, C10 step 5): dew point, feels-like, VPD, cloud base, QNH, absolute
// humidity and the reference evapotranspiration ET0. Each
// field is a formula of the formula language (formula.h) - its predefined formula with the inputs put in, or an own value
// instead - and the formula engine computes it; the text the page shows is the text that is computed ("no magic").
//
//   field       predefined formula          inputs (default)
//   dew         dewpoint({t}, {rh})         station.temp, station.hum
//   feels       feelslike({t}, {rh}, {w})   station.temp, station.hum, station.wind
//   vpd         vpd({t}, {rh})              station.temp, station.hum
//   cloudbase   cloudbase({t}, {rh})        station.temp, station.hum
//   qnh         qnh({p}, <altitude>)        station.press; the altitude is the setting. With QFF (Config::pressReduction) the
//                                           field stays built in (sources.cpp, the 12 h temperature): no formula
//   abshum      abshum({t}, {rh})           station.temp, station.hum
//   et0_rate    et0({t}, {rh}, {wind}, {solar}, {press})
//                                           station.temp, station.hum, station.wind, station.solar (the W/m2 of the light
//                                           source: no W/m2 = no ET0, nothing converted from lux), station.press
//
// The references (Config::derivedRef, NVS keys dfo0..dfo6 / dfi0..dfi16):
//   own[field]  ""  = the predefined formula; "@L3F9A2C.key" = one value of a sensor (a sensor that measures the dew point
//               itself, an own formula "mydew.dew") taken as it is
//   in[slot]    ""  = the default station field; "station.<key>" = a base field of the station (temp hum press wind uv lux);
//               "@L3F9A2C.key" = one value of a sensor. No views; no derived field as an input (no chains between them).
//               station.solar is only a default (no base field: it follows the light source)
// Pure but for dfEval() (the pool, the sensor table); host-tested (test/firmware_stationderived.cpp).
#include <stddef.h>
#include <stdint.h>
#include "station_ref.h"

struct SrcValues;

// appended only: the index is the NVS key's number (dfo<field>, dfi<slot>)
enum DerivedField : uint8_t { DF_DEW = 0, DF_FEELS, DF_VPD, DF_CLOUDBASE, DF_QNH, DF_ABSHUM, DF_ET0, DF_COUNT };
constexpr int DF_MAX_INPUTS  = 5;
constexpr int DF_INPUT_SLOTS = 17;   // the inputs of all fields, in field order (DfInfo::slot)

// The station fields as nodes of the dependency graph (computed.h compOrder): the base fields SV_* (0 .. SV_COUNT-1), then
// the derived fields (STF_DERIVED + DerivedField).
constexpr int STF_DERIVED = SV_COUNT;
constexpr int STF_COUNT   = SV_COUNT + DF_COUNT;
constexpr uint16_t stfBit(int sf) { return (uint16_t)(1u << sf); }
constexpr uint16_t STFB_ALL = (uint16_t)((1u << STF_COUNT) - 1);

struct DfInfo {
    const char* key;                      // station key: "dew"
    const char* pattern;                  // "dewpoint({t}, {rh})"; {alt} = the altitude setting (qnh)
    uint8_t     quantity;                 // VpQuantity of the field (an own value must have it)
    uint8_t     nIn;                      // inputs
    const char* inName[DF_MAX_INPUTS];    // the placeholders of the pattern: "t", "rh", "w", "p" (the form field suffix)
    const char* inDefault[DF_MAX_INPUTS]; // the default station field: "temp", "hum", "wind", "press", "solar"
    uint8_t     inQuantity[DF_MAX_INPUTS];// VpQuantity an input must have
    uint8_t     slot;                     // its first row in DfRefs::in
};
extern const DfInfo DF_INFO[DF_COUNT];
int dfOfKey(const char* stationKey);
const char* dfBaseKey(int sv);            // the station key of a base field ("temp" "lux" ...), nullptr = no derived field takes it      // DF_* of a station key ("dew"), -1 = none

struct DfRefs {
    char own[DF_COUNT][SV_REF_LEN] = {};
    char in[DF_INPUT_SLOTS][SV_REF_LEN] = {};
};

// The form of a stored text (no tables): an input / an own value. At load, a text that fails is the default.
bool dfInputFormOk(const char* text);
bool dfOwnFormOk(const char* text);
// The station base field an input names ("station.temp" -> SV_TEMP), -1 = none / not a station input.
int dfInputStationField(const char* text);

// The formula a field computes, from refs: the own value's name, or the pattern with the inputs put in (sensor values by
// their custom ID, from t). qnh with qff: false (built in). false also = does not fit / a sensor that is gone (out = "").
bool dfFormulaOf(int df, const DfRefs& refs, const LogicalSensorTable& t, bool qff, int altitudeM, char* out, size_t len);
// The same from the stored references (Config::derivedRef, pressReduction, altitudeM) and the sensor table now.
bool dfFormula(int df, char* out, size_t len);
// true = the field computes the predefined formula with its default inputs (what the station did before 4.1.6).
bool dfIsDefault(int df);
// true = the field is an own value (a sensor's value taken as it is) instead of the predefined formula.
bool dfHasOwnValue(int df);

// The field's value now: the formula engine with station.<base> from `src` (station.wind = windMs while windOn: the wind of
// the caller's path, as before; station.solar = solarWm2 while solarOn) and the sensor values from the pool. false = no value
// (an input without a value, QFF; et0: no site, formula.h formulaSiteNow).
struct DfSource {
    const SrcValues* src = nullptr;
    float windMs = 0.0f;
    bool  windOn = false;
    float solarWm2 = 0.0f;
    bool  solarOn = false;
};
bool dfEval(int df, const DfSource& s, float& v);

// The value input i of field df has now (the default station field or the chosen one), like dfEval reads it. false = none.
// The status page needs it to tell wind chill from heat index for the inputs the feels-like really takes.
bool dfInputNow(int df, int input, const DfSource& s, float& v);

// Save check of one reference (input = 0 .. nIn-1, -1 = the own value): form, the sensor exists, the quantity, and no cycle
// through the station (computed.h compDerivedCycleOk: path = "station.dew -> mydew.dew -> station.dew"). The reasons are
// station_ref.h SvWhy (SVW_FORM, SVW_UNKNOWN, SVW_QUANTITY, SVW_CYCLE).
bool dfRefCheck(int df, int input, const char* text, SvWhy& why, char* path = nullptr, size_t pathLen = 0);
// Would the candidate references close a cycle through the station (computed_run.cpp, the graph of computed.h compOrder)? true =
// fine; false: path = the cycle. A cycle the stored references already have is not the candidate's fault (fine).
bool compDerivedCycleOk(const DfRefs& candidate, char* path, size_t pathLen);
// The only way to change Config::derivedRef while the tasks run (under the tables lock). input -1 = the own value.
void dfSetRef(int df, int input, const char* text);
