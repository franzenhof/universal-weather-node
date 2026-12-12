#pragma once
// Computed values (docs/design/inputs-values-outputs.md, "Computed values design", step 4g): a computed sensor is a
// GROUP - one entry of the sensor table (sourceId E2000001 .. E2000008, custom ID and name edited in the sensor list)
// holding a free list of named formulas. Each formula gives one value "<custom ID>.<key>" with a quantity and a
// kind; the result goes into the value pool like any other value (value_pool.h), so it can be a station source, go
// to the free outputs, a chart, an alarm or be read by another formula. Nothing is written into the radio sensor
// table any more.
//
// Formulas (formula.h) see every value of every sensor (<custom ID>.<key>[.age]), computed values of any group,
// `station.<key>` (the station's resolved values and derived values, COMP_STATION), `sunalt` and `hour`.
// Order of evaluation by DEPENDENCY (compOrder): stage A = the values that use no station.* (directly or through
// another value), then the station values are resolved, stage T = the values that use only station.temp (run after the
// temperature, before the humidity is resolved), stage B = the rest of the values that use station.*. A cycle refuses the
// save with the names spelt out; a station source pointing at a value that uses station.* is refused (a loop through the
// station), except the humidity's source on a stage-T value.
//
// The settings live in the PSRAM (~9 KB, not in Config), NVS blob "compvals". This header and computed.cpp are pure
// (test/firmware_computed.cpp); the device side is computed_run.cpp.
#include <stddef.h>
#include <stdint.h>
#include "formula.h"
#include "lsensors.h"
#include "value_meta.h"   // ValueKind
#include "value_pool.h"   // VP_KEY_LEN, VpQuantity
#include "vsensor.h"      // the 4.0.x value set VF_* (migration only)

constexpr int COMP_GROUPS = 8;
constexpr int COMP_VALUES = 40;   // >= 4.0.x's maximum 4 slots x 9 fields
constexpr uint32_t COMP_ID_BASE = 0xE2000000UL;
// j = group index, fixed for the life of the group
inline uint32_t compSensorId(int j) { return COMP_ID_BASE | (uint32_t)(j + 1); }
inline int compSlotOfId(uint32_t id)   // group index, -1 = not a computed group's ID
{
    const uint32_t n = id ^ COMP_ID_BASE;
    return n >= 1 && n <= (uint32_t)COMP_GROUPS ? (int)n - 1 : -1;
}
static_assert(COMP_VALUES >= 4 * 9, "the 4.0.x maximum must fit");
constexpr int COMP_GROUP_MAX = 32;   // values of one group (the pool takes up to VP_PER_OWNER per sensor)
static_assert(COMP_GROUP_MAX <= VP_PER_OWNER, "per-group limit");

// A value of a group. group 0xFF = free row.
struct CompValue {
    uint8_t group = 0xFF;
    uint8_t quantity = VQ_NUMBER;           // VpQuantity
    uint8_t kind = VKIND_MEASUREMENT;       // ValueKind (stored now, used by the counter / wind accumulation later)
    char    key[VP_KEY_LEN] = "";
    char    f[FORMULA_MAX_LEN + 1] = "";
    bool used() const { return group < COMP_GROUPS; }
};
struct CompSettings {
    uint8_t   on[COMP_GROUPS] = {};         // a group exists when its sensor table entry exists
    CompValue v[COMP_VALUES];               // used rows packed at the front, sorted by group, then page position
};
inline bool compAnyOn(const CompSettings& s)
{
    for (uint8_t o : s.on) if (o) return true;
    return false;
}
int compRowCount(const CompSettings& s);                                   // used rows
int compFindRow(const CompSettings& s, int group, const char* key);        // -1 = none
int compGroupRows(const CompSettings& s, int group);                       // rows of a group

// A key: 1-23 characters a-z 0-9 _, starting with a letter, vpMakeKey(key) == key.
bool compKeyCheck(const char* key);

// NVS blob "compvals": [version][on bitmask: 1 byte][rows n] then per row group quantity kind keyLen key formulaLen formula.
constexpr size_t COMP_ROW_MAX     = 3 + (VP_KEY_LEN - 1) + 1 + FORMULA_MAX_LEN;
constexpr size_t COMP_PACKED_MAX  = 2 + COMP_VALUES * COMP_ROW_MAX;
constexpr size_t COMP_BLOB_MAX    = 1 + COMP_PACKED_MAX;
size_t compPack(const CompSettings& s, uint8_t* out, size_t len);          // [version][payload], 0 = no room
bool   compFromPayload(const uint8_t* p, size_t len, CompSettings& s);     // false = damaged (s: defaults)

// ---- the 4.0.x layout (blob "compsens", read once by the migration) ----
constexpr int COMP_SLOTS_V1 = 4;
struct CompSlotV1 {
    uint8_t on = 0;
    char    f[VF_COUNT][FORMULA_MAX_LEN + 1] = {};
};
struct CompSettingsV1 { CompSlotV1 slot[COMP_SLOTS_V1]; };
constexpr size_t COMP_V1_PACKED_MAX = COMP_SLOTS_V1 * (1 + VF_COUNT * (1 + FORMULA_MAX_LEN));
bool compFromPayloadV1(const uint8_t* p, size_t len, CompSettingsV1& s);   // false = damaged

// ---- the station group (predefined, not deletable) ----
// `station.<key>`: the station's resolved values and derived values, computed by the existing station code (derived.h /
// derived_now.cpp, the sources); the formula shown is what that code does, written with the functions a formula can call
// ("" = comes from the sources / the station's bookkeeping, no formula equivalent).
// What a row's number stands for: a plain number; a text (the number is a code, stFormatText() makes the text); an epoch (UTC
// seconds, read through stReadTime()); a flag 0 / 1.
enum StationType : uint8_t { STY_NUMBER = 0, STY_TEXT, STY_TIME, STY_BINARY };
struct CompStationValue {
    const char* key;
    uint8_t     quantity;     // VpQuantity
    const char* formula;      // shown read-only, "" = none
    const char* placeholder;  // the live placeholder it is read through (ph_live.h); nullptr = derived below ("vpd", "cloudbase")
    uint8_t     kind;         // ValueKind (value_meta.h): what a history column does with it (mean, vector mean, increases ...)
    uint8_t     type;         // StationType
    const char* legacy;         // the key before step 4e (a view now): the wire / network-sensor key and the stored old spelling; nullptr = the same
};
extern const CompStationValue COMP_STATION[];   // station_table.cpp
extern const int COMP_STATION_COUNT;
constexpr const char* COMP_STATION_NAME = "station";
const CompStationValue* compStationFind(const char* key);   // nullptr = none
// "station.<key>" -> the key (case-insensitive prefix), nullptr when the name is not a station name.
const char* compStationKeyOf(const char* name);

// ---- order of evaluation ----
// order[0..n) = row indices in evaluation order (rows of groups without a table entry are left out), the first nA are
// stage A, then the next nT are stage T; stageB[row] = the row uses station.* (directly or through a value that does);
// stageT[row] = ... and only station.temp (it can run once the temperature is resolved, before the humidity).
struct CompPlan {
    uint8_t order[COMP_VALUES] = {};
    uint8_t stageB[COMP_VALUES] = {};
    uint8_t stageT[COMP_VALUES] = {};
    uint8_t n = 0, nA = 0, nT = 0;
};
// false = a cycle (also a value naming itself): why = "gh.a -> gh.b -> gh.a" in custom-ID names.
bool compOrder(const CompSettings& s, const LogicalSensorTable& t, CompPlan& plan, char* why, size_t whyLen);
// The computed row a formula name stands for ("<custom ID>.<key>[.age]"), -1 = none.
int  compRowOfName(const CompSettings& s, const LogicalSensorTable& t, const char* name);

// Checks a whole candidate list (the web page's atomic save): keys, duplicates, groups, quantity / kind, limits, then
// the order. false = refused: row = the offending row (-1 = the list), why = a text (English, for the log / tests; the
// page words the errors itself from `err`).
enum CompErr : uint8_t { CE_OK = 0, CE_KEY, CE_DUPLICATE, CE_GROUP, CE_QUANTITY, CE_KIND, CE_GROUP_FULL, CE_CYCLE };
struct CompIssue { CompErr err = CE_OK; int row = -1; char why[96] = ""; };
bool compValidate(const CompSettings& s, const LogicalSensorTable& t, CompPlan& plan, CompIssue& issue);

// A station source pointing at a value that uses station.* is a loop through the station: true = refused. tempOk (the
// humidity's source): a value that uses only station.temp is fine, the temperature is resolved first.
bool compStationLoop(const CompPlan& plan, const CompSettings& s, const LogicalSensorTable& t, const char* internalId, const char* key,
                     bool tempOk = false);

// ---- templates (the editor's "What" list; the formula is the truth, the template is not stored) ----
// CI_GLOBE / CI_AIR_TEMP / CI_AIR_HUM (WBGT): the black globe from a sensor, the outdoor air from the station by default (station.temp /
// station.hum preselected; picking a sensor fills only the globe)
// CI_PRESS / CI_RAIN: the value a unit template ("to_*": convert() out of the metric unit) converts.
enum CompInput : uint8_t { CI_TEMP = 0, CI_HUM, CI_WIND, CI_TEMP_MEASURED, CI_TEMP_TARGET, CI_LEAF_TEMP, CI_GLOBE, CI_AIR_TEMP, CI_AIR_HUM,
                           CI_PRESS, CI_RAIN, CI_COUNT };
struct CompTemplate {
    const char* id;           // "dewpoint"
    const char* textKey;      // i18n key suffix is derived in the page; the id is the key
    const char* key;          // proposed value key
    uint8_t     quantity;     // VpQuantity
    uint8_t     kind;         // ValueKind
    uint8_t     inputs[4];    // CompInput list, CI_COUNT = end
    const char* pattern;      // "dewpoint({t}, {rh})" with {t} {rh} {w} {tm} {tt} {tl} {tg} {ta} {ha} {p} {r}
};
extern const CompTemplate COMP_TEMPLATES[];
extern const int COMP_TEMPLATE_COUNT;
// Fills pattern with the names (one per input, in `inputs` order), out = formula; false = does not fit FORMULA_MAX_LEN.
bool compTemplateFormula(const CompTemplate& t, const char* const* names, int nNames, char* out, size_t len);

// ---- renames (step 4g, part 6) ----
// Rewrites the names `from.<rest>` of every formula to `to.<rest>` (names only, formula.h formulaRewriteNames); exact also
// replaces the bare name `from` (a key rename: from = "gh.old", to = "gh.new", "gh.old.age" follows as a prefix match;
// a custom-ID rename: from = "gh", to = "g2", exact = false). A rewrite that does not fit FORMULA_MAX_LEN leaves the
// row as it is and is counted in *notFit. Returns the number of rows changed.
int compRenameName(CompSettings& s, const char* from, const char* to, bool exact, int* notFit = nullptr);

// ---- device side (computed_run.cpp) ----
// The store is guarded by TablesGuard (tables_lock.h) - its entries and these rows belong together.
void compSettingsRead(CompSettings& out);       // a copy (~9 KB: use a heap copy)
// Replaces the store and the plan (the plan is recomputed; false = a cycle, nothing stored). Keys that disappeared from
// a group are removed from the pool.
bool compSettingsWrite(const CompSettings& in);
bool compOn();                                  // any group switched on
// Main loop, once per measurement cycle, in three phases: A (before the station values are resolved): the values that use
// no station.*; T (after srcUpdateCycle(): the temperature is in): the values that use only station.temp - a humidity
// source may be one of these; REST (after the humidity is resolved): the others. Returns the number of rows run.
enum CompPhase : int { CP_A = 0, CP_TEMP = 1, CP_REST = 2 };
int compCycle(int phase);
// Checks / evaluates one formula as the cycle would (settings page, live result): the same names and rules, with the
// current values. `extraNames` = comma-separated "customId.key" of rows that are only on the page so far.
FormulaResult compCheck(const char* formula, const char* extraNames = nullptr);
// Is (owner, key) a value a computed group defines? / its quantity.
bool compDefinesKey(uint32_t owner, const char* key);
bool compValueQuantity(uint32_t owner, const char* key, uint8_t& quantity);
bool compValueKind(uint32_t owner, const char* key, uint8_t& kind);   // ValueKind of a computed value (what its history column does)
// The last result of a row's formula in the cycle (FormulaErr, status page); 255 = not run yet.
uint8_t compLastErr(int row);
// What the computed value (owner, key) reads of the station: 0 nothing (stage A), 1 only station.temp, 2 more / unknown row.
int compStationUse(uint32_t owner, const char* key);
// `station.<key>` read now (metric): false = no value.
bool compStationRead(const char* key, float& v);
// A custom ID was renamed (settings save): the names in every computed formula follow (the stored form is text). Returns the
// number of formulas rewritten.
int compCustomIdRenamed(const char* oldId, const char* newId);
