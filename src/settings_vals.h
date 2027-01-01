#pragma once
// The values of the settings page as data (step 4c-2, K26): the page carries one array of all values (VALS, SENS, QU, QN) and a
// small script builds the value list, the dashboard editor's selects and the like from it - instead of repeating every value in
// HTML in every place. The helpers shared with web_api.cpp live here too: which entries are listed, their custom IDs and keys,
// the current number of a value as text. Host-tested (test/firmware_settingsvals.cpp: the size budget with a full fixture).
#include <Arduino.h>
#include <string>
#include "air_chips.h"
#include "lsensors.h"
#include "board_table.h"
#include "value_pool.h"
#include "hist_cfg.h"

AirMask boardAirMask();   // the I2C chips found on the board

// The values of one entry of the sensor list (a heap object: 32 keys).
struct VrdKeyList { char k[VP_PER_OWNER][VP_KEY_LEN]; };
bool svCorrectable(const char* internalId, const char* key, bool station);   // has the value a correction (Values tab)
bool pcbListed(int k);                                                  // a PCB entry (BtPcb): its input / function is on
bool entryListed(const LogicalSensor& e);                                // a board entry only while it exists
void entryCustomId(const LogicalSensor& e, char out[BS_ID_MAX + 1]);     // the effective custom ID (a board entry's stored or default one)
int  entryValueKeys(const LogicalSensor& e, AirMask mask, VrdKeyList& out);

std::string svValueText(float v, uint8_t q);                             // a number with its unit, in the configured units
std::string svValueTextOf(float v, uint8_t q, const char* key);   // the same, a wind direction (dir) in whole degrees
std::string svValueNow(uint32_t owner, const char* key, uint8_t q);      // the same for a value of the pool, "-" when none / stale
const char* quantityName(uint8_t q);                                     // in the page language
void svJsonStr(std::string& out, const char* s);                         // "..." with \" \\ control characters and < escaped

// Where the page data goes (the page's HtmlOut, or a string in the host test).
struct SvSink { virtual void put(const char* s) = 0; virtual ~SvSink() {} };

// Flags of a VALS entry (index 4).
enum SvFlag : uint32_t {
    SVF_HIST = 1, SVF_LOCKED = 2, SVF_OUT = 4, SVF_QEDIT = 8, SVF_BAND_OK = 16, SVF_BAND_ON = 32, SVF_RECORDABLE = 64, SVF_STATION = 128, SVF_COMPUTED = 256, SVF_FORMULA = 512, SVF_NETIN = 1024, SVF_CORR = 2048,
    SVF_KIND_SHIFT = 12 /* bits 12-13: the value's ValueKind */, SVF_VWIN = 1 << 14 /* a sliding window is switched on */, SVF_VIEWS = 1 << 15 /* the value offers views */,
    SVF_REC = 1 << 16 /* records ticked (records.h) */, SVF_REC_LOCK = 1 << 17 /* records always on (the station's five) */,
    SVF_SRC = 1 << 18 /* a station base row: the sensor value it takes ("@iid.key") follows the correction place */   // FORMULA: the note is a formula (shown as code)
    , SVF_BASE_ONLY = 1 << 19 /* a station base row without a number of its own (stBaseOnly): only its views go out */
};
// <script>var VALS=[...],SENS=[...],QU={...},QN={...};</script>
//   VALS: [ref, key, sensor index, quantity key, flags, history cost KB, now (html), stored aggregation (-1 = default), allowed
//          aggregations (bit mask), note (a station value's formula or note), the outputs (bit mask), and with SVF_NETIN (a network
//          sensor's value of the formats JSON / plain: its kind and input unit are set here) the kind (ValueKind) and the input unit (UnitId)]
//          With SVF_CORR (a value that has a correction: the station's temp hum press wind gust rain, the values of board and network
//          sensors, the radio keys the receiver corrects; never a station row) the correction comes first after the outputs: "factor|offset", '' = none;
//          with SVF_SRC (a station base row: temp hum press wind gust dir uv lux rain.delta) the sensor value it takes, "@iid.key" (its correction
//          is set there); then kind and unit]
//          Flags 12-15: the kind (2 bits, SVF_KIND_SHIFT), SVF_VWIN (window ticked), SVF_VIEWS (offers views; not a named station view or a text row).
//          Flags 16-17: SVF_REC (records ticked), SVF_REC_LOCK (the station's five: always on).
//   VIEWS: [[view name, kinds mask (1 << ValueKind), backing (ViewBacking), label], ...] (every view once; the view select, the Views list and the output trees);
//   VSEL: {"<id>.<view>": output mask} the views selected for outputs (view_meta.h), id as the value's valsId ("<internal ID>_<key>", station "station_<key>").
//   SENS: [custom ID, "custom ID . name"] (0 = the station);  QU / QN: unit and name by quantity key.
struct RecStore;
// rec: the values with records (records.h; nullptr = none ticked)
void svRenderVals(SvSink& out, const HistCfg& hist, const RecStore* rec = nullptr);
const char* svViewLabel(uint8_t view);   // the view's text in the page language (set_vw_<name>)
