#pragma once
// The fixed outputs through value references (docs/design/inputs-values-outputs.md, step 4c-2 K14): one field table per target
// (the weather networks and the Ecowitt protocol upload of each custom slot). Every field of a request - the temperature of
// Weather Underground, the soil temperature 2 of AWEKAS - is a value reference whose default is what the target sends today
// (`station.temp`, `station.wind_10m`, `auto` for the extra values, empty for the indoor and extra humidity fields). The
// user's choices are stored as a list of the fields that differ from the default (NVS blob "orefs"). Pure code, host-tested
// (test/firmware_outfields.cpp).
//
// Stored reference forms of a field (ofRefValid): "" (off), "auto" (only fields with an Auto rule), "station.<key>" (a row of
// the station table), "@L3F9A2C" (a sensor by internal ID; the field says which of its values) and "@L3F9A2C.key[.view]" (one
// value of a sensor).
#include <stddef.h>
#include <stdint.h>
#include "value_meta.h"
#include "value_ref.h"

// The targets. The first eight are the weather networks in the order of wx_upload.cpp's TargetIdx; the numbers are stored (the
// "orefs" blob keeps the target as a number), so new targets are appended - never inserted. HetWeerActueel is a weather network
// that came later (OFT_HWA): wxTargetOf() / wxIndexOf() map between the upload index and the target. The Ecowitt protocol upload
// and the CumulusMX JSON upload belong to a custom-upload slot.
enum OfTarget : uint8_t { OFT_AWEKAS = 0, OFT_WU, OFT_WCLOUD, OFT_WNETPRO, OFT_WINDY, OFT_OSEM, OFT_WOW, OFT_CWOP,
                          OFT_ECOWITT1, OFT_ECOWITT2,
                          OFT_LORAWAN,   // the slots and custom fields of the binary LoRaWAN payload (payload_fields.h, no weather network, no windows)
                          OFT_WEEWX,     // the archive record fields of the WeeWX output (plan C9), named like the WeeWX wview_extended columns, METRICWX units
                          OFT_HWA,       // HetWeerActueel (weather network no. 9, after the others were stored): Weather Underground's fields plus grass temperature, solar, rain periods
                          OFT_CMX1, OFT_CMX2,   // the CumulusMX JSON upload of each custom slot (cmx_json.h); the wire name of a field is its place in the JSON
                          OFT_COUNT };
// The nine weather networks of wx_upload.cpp (upload index 0-8: AWEKAS, WU, Weathercloud, Wetternetzwerk.pro, Windy, openSenseMap,
// WOW, CWOP, HWA) and their field-table target.
constexpr int OF_WX_COUNT = 9;
constexpr int wxTargetOf(int wxIdx) { return wxIdx <= OFT_CWOP ? wxIdx : OFT_HWA; }
// The upload index of a weather network's target, -1 = not a weather network (Ecowitt, LoRaWAN, WeeWX).
constexpr int wxIndexOf(int target) { return target <= OFT_CWOP ? target : target == OFT_HWA ? 8 : -1; }
extern const char* const OF_TARGET_KEYS[OFT_COUNT];   // "awekas" "wu" "wcloud" "wnetpro" "windy" "osem" "wow" "cwop" "ecowitt1" "ecowitt2" "lorawan" "weewx" "hwa" "cmx1" "cmx2"
int ofTargetByKey(const char* key);                    // -1 = unknown

// How a field's Auto picks its sensor: the n-th ★ sensor (★ order) that delivers the kind of value, never a neighbour's.
enum OfAuto : uint8_t { OA_NONE = 0,   // no Auto (indoor, extra humidity)
                        OA_SOIL,       // a soil temperature sensor: its `temp`
                        OA_LEAF,       // a leaf wetness sensor: `leaf`
                        OA_AIR,        // the first sensor with PM2.5: its pm1 / pm25 / pm10
                        OA_SNOW,       // a distance sensor (LDS01): `dist`
                        OA_MOIST,      // a soil moisture sensor: `moist`
                        OA_LIGHTNING,  // a lightning sensor: `strikes` (counter) / `lightning_km`
                        OA_STATION,    // not an Auto field: the default is a station row
                        OA_STATUS };   // a sensor status field (OFF_STATUS_*): the sensor that delivers field autoN of the same table (ofStatusRef)
// How a value is taken over the upload window: the mean of the cycles, the highest, the circular (vector) mean, the last one;
// OWN_COUNTER_SUM (the sum of a counter's increases) and OWN_MIN (the lowest: the nearest strike) are used only by the WeeWX
// table: its record builder (weewx_rec.h WxBuilder) applies them, the network windows (out_window.h) never see them.
// New rules are appended, so stored values stay stable.
enum OfWindow : uint8_t { OWN_LAST = 0, OWN_MEAN, OWN_MAX, OWN_VECTOR, OWN_COUNTER_SUM, OWN_MIN };
enum OfFlags : uint8_t { OFF_SNOW = 1,         // the field is a snow height: (Config::extraSnowZeroMm - distance) / 10 cm
                         OFF_LORA_SLOT = 2,    // a fixed slot of the LoRaWAN payload: the keyword `fixed` (the slot's standard content) is valid
                         OFF_LORA_CUSTOM = 4,  // a custom field of the LoRaWAN payload (any quantity, default off)
                         OFF_STATUS_BATT = 8,  // the battery state of a radio sensor (1 = low, 0 = OK), not a value: `auto` or a bare `@iid`
                         OFF_STATUS_RX = 16,   // the reception rate of a radio sensor (%), as OFF_STATUS_BATT
                         OFF_WX_FREE = 32 };   // a free WeeWX column (weewx_free.h): any value (a station row or one value of a sensor), default off
constexpr uint8_t OFF_STATUS = OFF_STATUS_BATT | OFF_STATUS_RX;

struct OfField {
    const char* id;          // stored form and form field name ("temp", "soil_temp2")
    const char* wire;        // the request's name for it ("tempf", "soiltemp2f"), for the settings page
    uint32_t    quantities;  // bit per VpQuantity the field accepts
    uint8_t     kind;        // ValueKind of the field (direction = circular mean when a sensor value is windowed)
    const char* def;         // the default reference
    uint8_t     autoRule;    // OfAuto (OA_STATION: none)
    uint8_t     autoN;       // 0-based ordinal among the fields of the same rule
    uint8_t     window;      // OfWindow of the field (ofWindowOf(): a station row is taken as it is unless it is a plain measurement)
    uint8_t     flags;       // OfFlags
};
struct OfTable { const OfField* f; int n; };
OfTable ofFields(int target);                                    // {nullptr, 0} for an unknown target
int     ofFieldIndex(int target, const char* id);                // -1 = none
constexpr uint32_t ofQ(int vq) { return 1u << vq; }
// The default reference of a field (mapping_defaults: "Default mapping" = every field back to this).
const char* mdFieldRef(int target, const char* id);              // nullptr = unknown field

// The key of a sensor's value a bare "@iid" reference stands for in this field ("temp" for a soil temperature, "pm25" ...); "" = none.
const char* ofSensorKey(int target, int field);
// What a stored reference text may be for the field (form only; the sensor tables are not read).
bool ofRefValid(int target, int field, const char* text);
// The reference a field is read with: a status field (OFF_STATUS) on `auto` reads the status of the sensor behind the reference of its
// source field (OfField::autoN: the outdoor temperature, the wind ...), every other field its own. rows = every field's reference.
const char* ofStatusRef(int target, int field, const char (*rows)[VR_TEXT_MAX]);
// The window rule for a field and its reference: a station row is what the network wants as it is (the WMO 10-min wind, daily
// totals) and only temperature, humidity, pressure and the rain rate are averaged over the upload window, as before; a sensor's
// value is taken by the field's own rule. The WeeWX target has no 10-min or daily rows to protect: it always takes the field's own rule.
uint8_t ofWindowOf(int target, int field, const char* ref);

// The raw-wind fallback of the WMO wind (as before): while the 10-min station wind is not valid yet (after a restart) a field that
// reads the default `station.<x>_10m` takes the cycle's own `station.<x>` (mean / highest gust / circular mean over the upload window).
// nullptr = no fallback (another reference, or not a 10-min row). The window rule of the fallback is the field's own (OfField::window).
const char* ofFallbackRef(int target, int field, const char* ref);

// ---- the LoRaWAN payload (target OFT_LORAWAN, docs/design/inputs-values-outputs.md step 5) ----
// Rows: the 31 remappable slots of the binary payload in bit order (default `fixed` = the slot's content as in version 4, `` = off, or a
// value of the slot's quantity), then the custom fields c1 .. c8 (default `` = off, any quantity).
constexpr int LW_SLOT_ROWS = 31, LW_CUSTOM_ROWS = 8, LW_ROWS = LW_SLOT_ROWS + LW_CUSTOM_ROWS;
// True when the configuration needs payload version 5: a slot holds a reference other than `fixed` / off, or a custom field is set
// (off for a slot is no remap: the payload stays version 4). refs = orefsTargetRefs(OFT_LORAWAN) rows.
bool lwIsV5(const char (*refs)[VR_TEXT_MAX]);

// ---- the store: the fields that differ from the default ----
// The WeeWX table: the fixed columns (one record slot each, slot = place), then the free rows (weewx_free.h WX_FREE_ROWS = 24).
constexpr int WX_FIXED_FIELDS = 54;
constexpr int OF_FIELDS_MAX = 78;   // the longest table (out_fields.cpp checks): WeeWX, 54 fixed + 24 free
constexpr int OF_REFS_MAX = 448;   // more than every field of every target together (test); the store is in PSRAM (~30 KB)
constexpr size_t OF_ID_LEN = 16;
struct OfEntry {
    uint8_t target = 0;
    char    id[OF_ID_LEN] = "";
    char    ref[VR_TEXT_MAX] = "";
};
struct OutRefs {
    OfEntry e[OF_REFS_MAX];
    int     n = 0;
};
// The effective reference text of a field: the entry, else the default. out must hold VR_TEXT_MAX.
void ofRefOf(const OutRefs& t, int target, int field, char* out, size_t len);
// Sets a field; a text equal to the default removes the entry. false = unknown field, invalid text, or the store is full.
bool ofSet(OutRefs& t, int target, int field, const char* text);
// Every field of the target back to its default; returns the entries removed.
int  ofResetTarget(OutRefs& t, int target);
// Drops the entries whose field no longer exists or whose text is no longer valid (after a restore); returns how many.
int  ofPrune(OutRefs& t);

// NVS blob "orefs": byte 0 = version (1), bytes 1-2 = entries (little endian), per entry target(1) idLen(1) id refLen(1) ref.
constexpr size_t OF_BLOB_MAX = 3 + OF_REFS_MAX * (3 + OF_ID_LEN + VR_TEXT_MAX);
size_t ofPack(const OutRefs& t, uint8_t* out, size_t len);        // 0 = buffer too small
bool   ofUnpack(OutRefs& t, const uint8_t* in, size_t len);       // false = damaged / unknown version (t is then empty); bad entries are dropped
