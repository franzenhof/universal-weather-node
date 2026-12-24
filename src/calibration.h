#pragma once
// Calibration: every value is corrected once, at its sensor (the value table's correction, Values tab: a radio sensor's when a
// packet is stored, a board / network sensor's when it is written to the pool, the board's native path in sources.cpp
// srcBoardCorr). The station has no correction of its own (TODO 87): the old station corrections are moved to the sensor
// that feeds the row (calMoveStationCorr). Also the 4.0.x per-sensor list (rfCal: WN20 preset, soil moisture), its migration,
// and the parameters 59-63. Host-tested (test/firmware_calibration.cpp).
#include <stddef.h>
#include <stdint.h>
#include "wind_window.h"

// A correction s (factor fs, offset os) on top of (f, o), as one: s(t(v)) = fs * (f * v + o) + os. counter: the factor only.
void calCompose(float fs, float os, float& f, float& o, bool counter);

// Per wireless sensor: list "ID:t:h[:rain:wind:uv:lux[:flags]],..." (hex ID,
// offsets in 0.1 K and 0.1 %, gains in thousandths, flags bit 0 = WN20
// preset; entries without gains = 1.000). T / H offsets and the wind / UV /
// light gains apply when a packet is stored (rfSensors, MQTT, HA and the
// value sources see corrected values); the rain gain applies to the counter's
// increments (main rain path and per-sensor rain today / 1 h), never to the
// raw counter shown. The WN20 preset (Ecowitt wiki correction) replaces the
// plain rain gain: 0.908 up to 5 mm/h, 0.773 above (measured up to 10 mm/h).
struct RfCal {
    int      t10 = 0, h10 = 0;
    uint16_t rain = 1000, wind = 1000, uv = 1000, lux = 1000;
    bool     wn20 = false;   // flags bit 0: WN20 preset (Ecowitt wiki)
    bool     wh40 = false;   // flags bit 1: WH40 preset x1.016 (0.1016 mm tips reported as 0.1 mm)
    uint16_t ad0 = 0, ad100 = 0;   // soil moisture two-point calibration (raw AD at 0 % / 100 %), ad0 == ad100 = off
};
// Soil moisture % from the raw AD with the two-point calibration (clamped 0-100); false = not calibrated
bool rfCalMoisture(const RfCal& c, uint16_t ad, uint8_t& pct);
bool rfCalGet(const char* list, uint32_t id, RfCal& out);   // false = no entry (defaults)
bool rfCalLookup(const char* list, uint32_t id, int& t10, int& h10);
// Settings text "ID:temp:hum[:rain:wind:uv:lux[:wn20|:wh40][:ad=A0-A100]], ..."
// (hex ID, offsets in K and %, gains 0.5-2, hum and the gains optional,
// -10..10 K / -20..20 %, at most RF_CAL_MAX entries) -> list; false =
// invalid (out unchanged).
constexpr int RF_CAL_MAX = 32;
constexpr size_t RF_CAL_LIST_LEN = 1024;   // = sizeof(Config::rfCal)
bool rfCalParseText(const char* in, char* out, size_t len);
// list -> "A1B2C3D4:+0.5:-2.0[:1.000:1.050:1.000:1.000[:wn20]], ..." for the settings field
void rfCalFormatText(const char* list, char* out, size_t len);
// The settings page's per-sensor fields (sensor table, "Correction"): one
// sensor's entry replaced in the list (in place, else at the end). f = the
// field texts, "" or nullptr = default (offset 0, factor 1, AD off); only
// plain numbers are taken; preset 0 none / 1 WN20 / 2 WH40; the AD pair both
// or none. Same checks and stored form as rfCalParseText(), which does the
// work; false = invalid (out unchanged). All defaults remove the entry.
enum { RFCF_T, RFCF_H, RFCF_RAIN, RFCF_WIND, RFCF_UV, RFCF_LUX, RFCF_AD0, RFCF_AD100, RFCF_N };
bool rfCalSetFields(const char* list, uint32_t id, const char* const f[RFCF_N], int preset, char* out, size_t len);
// The old corrections become the corrections of the value table (Values tab): the entries of the list (stored form) lose their offsets and gains
// - those of a ★ sensor are set as corrections of its values (temp, hum offsets; rain with WH40 x1.016, wind and gust, uv, lux factors), those
// of a sensor that is not ★ are dropped; the WN20 preset and the soil moisture calibration stay in the list. Returns the ★ sensors converted.
int  calMigrateRfList(char* list, size_t len);
// The old box (Config::cal*: temperature, humidity, pressure offsets, rain and wind factors) becomes the corrections of the station rows
// (temp, hum, press, rain, wind + gust); the fields are reset to identity. calMoveStationCorr() then moves them to the sensors.
void calMigrateStationBox();
// The station rows' corrections (owner `station`: from 4.1.15 and older, the old box, a restored backup) moved to the sensor value that
// feeds each row (sources.h srcStationValueRef), composed with a correction already set there, so the station's numbers stay the same;
// the station row is cleared. A row whose source is not known yet (Auto before the first packet) waits for the next call (every
// cycle). Returns how many were moved.
int  calMoveStationCorr();
// One part of the correction of the sensor value that feeds a station row (key temp / hum / press / rain / wind / gust; parameters
// 59-63): the factor (factor = true) or the offset; the other part stays. false = no source / refused.
bool calSetStation(const char* key, bool factor, float v);
float rfWn20Gain(float rateMmH);                  // the WN20 preset's factor at that rain rate
float rfRainGain(const RfCal& c, float rateMmH);  // the factor for a rain increment
