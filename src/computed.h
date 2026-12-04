#pragma once
// Computed sensors (TODO 41, docs/settings.md#computed-sensors): a ★ sensor
// whose values come from formulas (formula.h) over other sensors' values. It
// enters the sensor table once per measurement cycle like a network sensor
// (net_sensor.h), so everything that reads the table takes it as it is -
// value sources, extra values, alarms, series, virtual sensors, placeholders,
// Home Assistant, the status page.
//
// Formulas see sensor variables only - ★ sensors by custom ID, board sensors,
// computed sensors with a lower number - plus `sunalt` and `hour`; no main
// values (`temp`, `hum` ...), because a computed sensor may itself be a value
// source: no loops. All values metric.
//
// IDs: slot n (0-based) is the table ID COMP_ID_BASE + n + 1 (E2000001 ..
// E2000004), next to the network sensors' E1 range (no radio family uses it,
// rf_sensors.cpp idAccepted()).
//
// The settings live in the PSRAM (~7 KB, not in Config), NVS blob "compsens"
// (storage_layout.h STORED_COMPUTED_SENSORS_VERSION). This header and
// computed.cpp are pure (test/firmware_computed.cpp); the device side is
// computed_run.cpp.
#include <stddef.h>
#include <stdint.h>
#include "formula.h"
#include "vsensor.h"   // the value set VF_* (temperature, humidity, pressure, wind, gust, direction, rain total, UV, light)

constexpr int COMP_SLOTS = 4;
constexpr uint32_t COMP_ID_BASE = 0xE2000000UL;
inline uint32_t compSensorId(int slot) { return COMP_ID_BASE | (uint32_t)(slot + 1); }
inline int compSlotOfId(uint32_t id)
{
    const uint32_t n = id ^ COMP_ID_BASE;
    return n >= 1 && n <= (uint32_t)COMP_SLOTS ? (int)n - 1 : -1;
}

struct CompSlotCfg {
    uint8_t on = 0;
    char    f[VF_COUNT][FORMULA_MAX_LEN + 1] = {};   // "" = this value is not delivered
};
struct CompSettings {
    CompSlotCfg slot[COMP_SLOTS];
};
inline bool compAnyOn(const CompSettings& s)
{
    for (const auto& c : s.slot) if (c.on) return true;
    return false;
}

// NVS payload: per slot the on byte, per value a length byte and the formula.
constexpr size_t COMP_PACKED_MAX = COMP_SLOTS * (1 + VF_COUNT * (1 + FORMULA_MAX_LEN));
constexpr size_t COMP_BLOB_MAX   = 1 + COMP_PACKED_MAX;
size_t compPack(const CompSettings& s, uint8_t* out, size_t len);            // [version][payload], 0 = no room
bool   compFromPayload(const uint8_t* p, size_t len, CompSettings& s);       // false = damaged (s: defaults)

// The values of one slot: out.has / out.v (metric) for each formula that gives
// a value; err[f] = its FormulaErr (FE_EMPTY for an empty field). A formula
// with an error gives no value.
void compEvalSlot(const CompSlotCfg& c, const FormulaEnv& env, VsValues& out, uint8_t err[VF_COUNT]);

// ---- device side (computed_run.cpp) ----
void compSettingsRead(CompSettings& out);       // a copy (~7 KB: use a heap copy, compSettingsCopy())
void compSettingsWrite(const CompSettings& in);
void compSlotRead(int slot, CompSlotCfg& out);   // one slot (1.8 KB) into the caller's buffer (not a stack temporary)
bool compOn();                                  // any slot switched on
// Main loop, once per measurement cycle before the value sources: computes
// the switched-on slots in order and writes their values into the table.
void compCycle();
// Checks / evaluates one formula as slot `slot` would (settings page, live
// result): the same names and rules as the cycle, with the current values.
FormulaResult compCheck(int slot, const char* formula);
