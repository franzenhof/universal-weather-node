#pragma once
// One-time migration of the 4.0.x value-source settings (ivo step 4c-1): six numbers src0..src5 (+ the bound internal IDs
// srciid0..5) and the humidity's srchum / srchiid become the seven station value references sref0..sref6 (station_ref.h).
// Pure code (host-tested, test/firmware_configmigrate.cpp); config.cpp reads the old keys and writes the new ones,
// main.cpp runs it once after the sensor table and the air chips are known.
#include <stddef.h>
#include <ArduinoJson.h>
#include "air_chips.h"
#include "alarms.h"
#include "computed.h"
#include "lsensors.h"
#include "net_sensor.h"
#include "out_fields.h"
#include "series_def.h"
#include "station_ref.h"
#include "value_meta.h"

struct CmOldSources {
    int  sel[6] = { 0, 0, 0, 0, 0, 0 };            // srcSel of the groups temperature (+humidity), wind, rain, UV, light, pressure
    char iid[6][LS_INTERNAL_ID_LEN + 1] = {};      // the bound ★ sensor's internal ID ("" = by number)
    int  hum = 38;                                 // srchum (38 = same as the temperature)
    char humIid[LS_INTERNAL_ID_LEN + 1] = {};
};

// One station value: the reference for the old number (and bound internal ID); `out` is always set. tempRef = the
// temperature's converted reference (for the humidity's "same").
enum CmWhy : uint8_t { CMW_OK = 0, CMW_SAME_NO_HUM, CMW_NO_BOARD, CMW_NOT_LISTED, CMW_INVALID };
CmWhy cmOneRef(StationValue sv, int sel, const char* iid, const LogicalSensorTable& t, AirMask chips, const char* tempRef,
               char out[SV_REF_LEN]);

// Converts the old settings into out[SV_COUNT] (stored texts). Notes about what could not be carried over go into
// `notes` (one line each, '\n'-separated; may be nullptr). Returns the number of notes.
//   board, no chip found / the board's entry missing -> auto;  wireless n without a ★ entry, probe missing,
//   an invalid number -> off (for the number that cannot be converted).
//   temperature / humidity Auto with a board T/H chip found -> that chip's entry (4.0.x took the board first; Auto now takes
//   only ★ sensors), without a chip: Auto.
//   humidity "same as the temperature" -> the temperature's converted reference when that is Auto or a sensor, off for a probe.
int cmStationRefs(const CmOldSources& old, const LogicalSensorTable& t, AirMask chips, char out[SV_COUNT][SV_REF_LEN],
                  char* notes, size_t notesLen);

// The settings backup of version 1/2: "srcair, srcwind, srcrain, srcuv, srclight, srcpress, srchum" form fields (numbers or
// internal IDs) as the new "sv_<name>" fields; false when the object has none of them. Fields that cannot be
// converted are dropped. The set is changed in place.
// (cmBackupSources is in settings_backup.cpp.)

// ---- the 4.0.x computed sensors (four slots, nine fixed fields) -> computed values (step 4g) ----
// Slot j becomes group j (the same sourceId E2000001+j: its sensor table entry, custom ID and name stay; an entry that is
// missing is added). A field with a formula becomes the value <custom ID>.<key>:
//   temp -> temp / temperature, hum -> hum / humidity, press -> press / pressure, wind -> wind / wind speed,
//   gust -> gust / wind speed, dir -> dir / number, kind direction, rain -> rain / number, kind counter, uv -> uv / number,
//   lux -> lux / illuminance.
// Formulas that name another computed sensor's field in the old form (`gh_temp`) are rewritten to `gh.temp`; a result that
// does not fit keeps the old text (and is reported). Returns the number of notes (one line each in `notes`).
struct CmComputedField { const char* key; uint8_t quantity; uint8_t kind; };
extern const CmComputedField CM_COMPUTED_FIELDS[VF_COUNT];
int cmComputed(const CompSettingsV1& old, LogicalSensorTable& t, CompSettings& out, char* notes, size_t notesLen);
// The migrated values go to the free outputs (out flag on, their quantity kept).
void cmComputedMeta(const CompSettings& s, const LogicalSensorTable& t, ValueMetaTable& vm);
// An alarm on a measurement of a computed sensor is a value reference since the rules are read (alarms.h, ALR3 -> ALR4); an alarm on a state
// (silent / battery / reception / leak) never existed there: switched off. Returns the number of changed rules.
int cmComputedAlarms(AlarmRule* rules, const LogicalSensorTable& t, char* notes, size_t notesLen);
// A series on a fixed field of a computed sensor becomes the pool series of that value (SF_P_* + key); the history of
// such a series starts again when the stored key changes (seriesKey()). Returns the number of changed slots.
int cmComputedSeries(SeriesDef defs[SERIES_MAX], const LogicalSensorTable& t, char* notes, size_t notesLen);
// The settings backup of the 4.0.x computed sensors: the fields cs<n>on / cs<n>_<temp|hum|press|wind|gust|dir|rain|uv|lux>
// become cg<n>on and the value rows cv<i>... (group n, the key, the formula as the old fields held it); false when the
// object has none of them. Old fields are removed.
bool cmBackupComputed(JsonObject set);

// ---- the 4.0.x extra values (keys xsrc0..16) -> the fields of the fixed outputs (step 4c-2 D, out_fields.h) ----
// Every field the old slots stood for (indoor temperature / humidity, soil temperature, extra humidity, soil moisture, leaf wetness,
// PM, snow height) in every target that has it gets the reference of the slot: Auto stays Auto (the default of the field; a field
// without Auto keeps its empty default), off is an empty reference, a ★ sensor `@iid.<key>` (temp, hum, moist, leaf, pm1 / pm25 / pm10,
// dist), "board" the T/H chip's entry, "ds1".."ds3" the probe's entry (temperature only). Only fields that differ from the default
// are stored. ids: the internal IDs of the board's T/H chip and of the three probes ("" = not there: the field stays empty).
// Returns the number of fields set.
// The 17 slots of 4.0.x in their stored order (indoor, soil 1-4, extra humidity 1-4 at 5..8 as stored, leaf 1-2, air, snow, soil moisture
// 1-4): the stored values are "auto", a ★ sensor's internal ID, "board" (indoor only), "ds1".."ds3" (temperature slots) or "" = off.
enum CmExtraSlot : uint8_t { CMX_INDOOR = 0, CMX_SOIL1, CMX_SOIL2, CMX_SOIL3, CMX_SOIL4, CMX_HUM1, CMX_HUM2, CMX_HUM3, CMX_HUM4,
                             CMX_LEAF1, CMX_LEAF2, CMX_AIR, CMX_SNOW, CMX_MOIST1, CMX_MOIST2, CMX_MOIST3, CMX_MOIST4, CMX_COUNT };
extern const char* const CM_EXTRA_DEFAULTS[CMX_COUNT];   // "", "auto" x4, "" x4, "auto" x8 (4.0.x defaults)
bool cmExtraValid(int slot, const char* v);              // the stored forms above (a ★ internal ID: lsIsInternalId)
struct CmExtraIds {
    char board[LS_INTERNAL_ID_LEN + 1] = "";
    char probe[3][LS_INTERNAL_ID_LEN + 1] = {};
};
int cmExtraRefs(const char (*extraSrc)[8], const CmExtraIds& ids, OutRefs& out);

// ---- older name spellings (step U9, names.h) ----
// The stored texts that name values - formulas, virtual sensor sources, placeholder templates (alarm texts, webhook, custom
// uploads, OLED screens) - are rewritten ONCE (boot, backup restore) from the older spellings ("<custom ID>_<key>",
// "rf<ID>_<key>", "rf<N>_<key>", "@L3F9A2C_<key>", a virtual sensor's "ds1") to the current ones; idempotent. The result is
// the stored form for templates and sources ("@<internal ID>.<key>"), the custom ID form for formulas (a rename follows them
// as text). In a backup the same stored form goes into the fields (the restore takes it as typed).
enum CmNameText : uint8_t { CMN_TEMPLATE = 0, CMN_FORMULA, CMN_SOURCE };
// Rewrites text (cap bytes) in place; returns the number of names rewritten. A name that has no sensor to point at (an
// "rf<ID>_" of a received-only sensor, an "rf<N>_" of an empty slot) stays as it is, one line "<what>: <name>: ..." per
// text is appended to notes (may be nullptr). A result that does not fit cap leaves the text unchanged (and is noted).
int cmNamesRewrite(char* text, size_t cap, CmNameText kind, const LogicalSensorTable& t, const char* what, char* notes, size_t notesLen);
// The same on the fields of a settings backup: a<i>_msg / a<i>_cmsg, whurl, whbody,
// cu<i>url / cu<i>body, dc<k>t / dc<k>l<j>, vs<i>_<field>, cv<i>f. Returns the number of names rewritten.
int cmBackupNames(JsonObject set, const LogicalSensorTable& t, char* notes, size_t notesLen);

// ---- the 4.0.x network sensors (key fields in the slots, blob "netsens") -> values without key fields (step 4c-2 E, net_sensor.h) ----
// The old stored slot (the bytes of 4.0.x: the nine keys, or - format TTN - the TTN settings in the same bytes).
struct CmNetSlotV2 {
    uint8_t  type, format;
    uint16_t freshMin, pollSec;
    char     addr[NET_ADDR_LEN];
    union {
        char      key[VF_COUNT][32];
        NetTtnCfg ttn;
    };
};
static_assert(sizeof(CmNetSlotV2) == 454, "the layout of the 4.0.x blob 'netsens'");
// What a key field was: the slot, the field (VF_*), the fixed key of the radio table it filled (`from`: temp, hum, press, wind, gust, dir,
// rain, uv, lux) and the key of the value it is now (`to`: the key text in the form of vpMakeKey - the JSON path flattened with '_', for
// a plain topic its last level).
struct CmNetValue { uint8_t slot, field; char from[VP_KEY_LEN], to[VP_KEY_LEN]; };
constexpr int CM_NET_VALUES_MAX = NET_SLOTS * VF_COUNT;
// The slots without key fields + the list of the key fields. A plain topic with more than one level cannot be received by the new
// subscription (<prefix>/+): one note per such slot. Returns the number of values.
int cmNetSlots(const CmNetSlotV2 in[NET_SLOTS], NetSlotCfg out[NET_SLOTS], CmNetValue vals[CM_NET_VALUES_MAX], char* notes, size_t notesLen);
// The meaning of the converted values (quantity and kind of the field; the input unit stays the quantity's: a key field was metric),
// and the outputs they went to as radio values (the four legacy bits on) - a value whose new key is the fixed key keeps today's output.
void cmNetMeta(const CmNetValue* vals, int n, const LogicalSensorTable& t, ValueMetaTable& vm);
// Station values that named a network sensor as a whole (a sensor reference of the temperature, humidity, pressure, UV or light)
// name the value of the field now (`@iid.<new key>`): refs[sv] is rewritten when it changes. Returns the number changed.
int cmNetStationRefs(const CmNetValue* vals, int n, const LogicalSensorTable& t, char refs[SV_COUNT][SV_REF_LEN]);
