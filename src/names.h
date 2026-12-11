#pragma once
// ONE name parser for every field that names a value (step U9, docs/design/inputs-values-outputs.md "Step U design"):
// computed-value formulas, virtual sensor sources, alarm texts, custom / weather uploads, OLED screens, the placeholder list.
// nameParse() accepts only the CURRENT forms:
//   a built-in name           temp  rain_day  time_local ... (PH_LIVE_NAMES) and rain_total
//   station.<key>             the station's resolved values (computed.h COMP_STATION)
//   <custom ID>.<key>[.<view>]   any sensor's value, custom ID in any case
//   @<internal ID>.<key>[.<view>]   the stored form of the same (a rename breaks nothing)
// The older spellings ("<custom ID>_<key>", "rf<ID>_<key>", "rf<N>_<key>", "@L3F9A2C_<key>", the virtual sensors' "ds1") live
// only in nameOldSpelling(): the boot / restore rewrite (config_migrate_ivo.cpp cmNamesRewrite) and the hint when a form
// types one. Reading a NameRef is nameRead() in ph_live.h. Pure code, host-tested (test/firmware_names.cpp).
#include <stddef.h>
#include <stdint.h>
#include "lsensors.h"
#include "value_pool.h"
#include "value_ref.h"

enum NameKind : uint8_t { NK_NONE = 0, NK_BUILTIN, NK_STATION, NK_VALUE };

struct NameRef {
    NameKind kind = NK_NONE;
    uint8_t  builtin = 0;                          // NK_BUILTIN: index into PH_LIVE_NAMES, PH_LIVE_NAME_COUNT = rain_total
    uint32_t owner = 0;                            // NK_VALUE: the sensor's source ID (value_read.h owner)
    char     iid[LS_INTERNAL_ID_LEN + 1] = "";     // NK_VALUE
    char     key[VP_KEY_LEN] = "";                 // NK_VALUE / NK_STATION (lower case for a value)
    char     view[VR_VIEW_LEN] = "";               // NK_VALUE / NK_STATION (the base row's view): "" = the current value / the named row
};

extern const char* const PH_LIVE_NAMES[];
extern const int         PH_LIVE_NAME_COUNT;
constexpr const char*    NAME_RAIN_TOTAL = "rain_total";   // the station's running rain total (virtual sensors, uploads)
const char* nameBuiltin(uint8_t index);                    // the spelling of a NK_BUILTIN index

// A built-in name only (no table needed).
bool nameBuiltinOf(const char* text, NameRef& out);
// false = not a current form (out is then NK_NONE). A sensor part that is not in the table is not a name.
bool nameParse(const char* text, const LogicalSensorTable& t, NameRef& out);

// The older spellings. NO_REWRITE: text is one and the sensor is in the table, out = the current spelling (stored = the
// "@<internal ID>.<key>" form, else "<custom ID>.<key>"). NO_LOST: an "rf<ID>_" / "rf<N>_" name whose sensor is not in the table
// (a received-only sensor, an empty slot): no current spelling exists, it stays as text. bareProbe: "ds1".."ds3" (a virtual
// sensor's source) means the probe's temperature.
enum NameOld : uint8_t { NO_NONE = 0, NO_REWRITE, NO_LOST };
NameOld nameOldSpelling(const LogicalSensorTable& t, const char* text, bool bareProbe, bool stored, char* out, size_t len);

// Placeholder templates ("{name}" / "{name:suffix}"). Typed / shown -> stored form: every current name becomes
// "{@<internal ID>.<key>}". An older spelling is NOT rewritten: the first one is reported in *old / *use (the spelling to write
// instead) when given, and the text stays as typed. false = the result did not fit (out cut).
struct NameHint { char old[48] = ""; char use[48] = ""; };
bool namesToStored(const LogicalSensorTable& t, const char* in, char* out, size_t len, NameHint* hint = nullptr);
// Stored -> shown form: "{@<internal ID>.<key>}" -> "{<custom ID>.<key>}"; unknown internal IDs stay. false = cut.
bool namesToShown(const LogicalSensorTable& t, const char* in, char* out, size_t len);
// The one-time rewrite (cmNamesRewrite): every older spelling in a template -> the stored form. *changed = how many names,
// *lost = how many NO_LOST names were met, the first of them copied to lostName (when given). false = cut.
bool namesMigrateTemplate(const LogicalSensorTable& t, const char* in, char* out, size_t len, int* changed, int* lost,
                          char* lostName, size_t lostLen);
