#pragma once
// The station value table (docs/design/inputs-values-outputs.md, step 4c-2 K3): what the station currently measures, in one
// place - the resolved source values (SrcValues: temperature, humidity, pressure, UV, light, battery flag) and the base cycle's
// wind and rain (PathValues) with the rain total since the start. One writer path (the loop task: srcUpdateCycle() /
// srcRecompute() and the end of the measurement cycle publish it; the few other writers go through stUpdate(), serialised by a
// mutex), any number of readers on any task (web, upload, MQTT, display) copy it without a lock (SeqBox, seqlock.h).
// Replaces the loose globals gSrc, windSpeedMs, windGustMs, windDirection, windCycleValid, rainMM, rainRateMmH and
// rainMMSinceStart. The per-path wind / rain windows (PathValues of the send paths, srcRfWind(path)) stay where they are.
#include <type_traits>
#include <stddef.h>
#include "computed.h"
#include "sources.h"
#include "views.h"
#include "wind_window.h"

// The rows of the station table, in the order of COMP_STATION (station_table.cpp; a static_assert per row checks the key). A row
// is what `station.<key>` names: formulas, the history, value selects, and the free outputs (4c-2 session C) read it.
enum StationKey : uint8_t {
    SK_TEMP, SK_HUM, SK_PRESS, SK_QNH, SK_WIND, SK_GUST, SK_DIR, SK_UV, SK_LUX, SK_DEW, SK_FEELS, SK_VPD, SK_CLOUDBASE, SK_PTEND3H,
    SK_WIND_10M, SK_GUST_10M, SK_BFT, SK_RAIN, SK_RAIN_DAY, SK_RAIN_1H, SK_RAIN_24H, SK_RAIN_RATE, SK_RAIN_TOTAL,
    // what today's outputs send beyond that (K4)
    SK_SOLAR, SK_DIR_10M, SK_TEMP_MIN_TODAY, SK_TEMP_MAX_TODAY, SK_GUST_MAX_TODAY, SK_WIND_RUN_TODAY,
    SK_RAIN_YESTERDAY, SK_RAIN_WEEK, SK_RAIN_MONTH, SK_RAIN_YEAR, SK_RAIN_EVENT, SK_SUN_TODAY, SK_SUN_YESTERDAY, SK_TEMP_TREND,
    SK_DIR_TEXT, SK_PTEND_TEXT, SK_WEATHER_TREND,       // texts: the number is a code (stFormatText())
    SK_LAST_RAIN, SK_RAIN_EVENT_START,                  // epochs (stReadTime())
    SK_WARN_FROST, SK_WARN_FOG, SK_WARN_SULTRY,         // flags 0 / 1
    SK_ABSHUM, SK_ET0_RATE, SK_ET0_DAY,                 // absolute humidity, reference evapotranspiration now and today (4.2.4)
    // base rows of counters that only exist through their views (station.sun.month, station.wind_run.week): no number of their own,
    // no wire names (step 4e/5b)
    SK_SUN, SK_WIND_RUN,
    SK_COUNT };
int stKeyIndex(const char* key);   // the row of a key ("temp", "rain.year"), -1 = none
// The key a row had before step 4e (CompStationValue::legacy; the same key for a row that did not change): what the wire formats of
// the pool's network sensors and the /metrics label still use, and the old spelling the stored settings may hold. -1 = none.
const char* stLegacyKey(int row);
int         stKeyIndexLegacy(const char* legacyKey);

// The part of a station name after "station." (step 4e V12): one parser for every place that takes a station ref. A row key is
// `row` (view VW_NONE); "<base>.<view>" splits at the last dot into the base row and a known view of the base row's kind.
// ok = the text is one of the two forms; base / row are -1 while the base key is no row (the reader decides).
struct StRef {
    bool   ok = false;
    int    row = -1;               // the named row (a whole key), else -1
    int    base = -1;              // the base row of "<base>.<view>"
    ViewId view = VW_NONE;
    char   key[24] = "";           // the base key (or the whole row key)
};
StRef stRefParse(const char* text);
// A row as (base key, view): "rain.today" -> "rain" + VW_TODAY; a row without a view in its key ("temp", "rain") -> itself + VW_NONE.
ViewId stRowView(int row, char base[24]);
// Is `v` a view of the station's base row? The row's kind offers it, except total / delta / rate of the counters other than the rain
// (sun, wind_run keep only their calendar periods and sliding windows: no reading to take a total, a delta or a rate from).
bool stViewOffered(int row, ViewId v);
// A base row without a number of its own (sun, wind_run: the counters other than the rain): only its views are values. Such a row goes to
// no output by itself (value_meta.cpp vmOutOnIn: MQTT, Home Assistant, InfluxDB, /metrics, Loxone), is not recorded, and a value
// select offers it only with a view (GitHub #32).
bool stBaseOnly(int row);
bool stBaseOnlyKey(const char* key);

// The text of a STY_TEXT row's code: dir_text 0..15 = N .. NNW; ptend_text = PressureTendency (-4 .. 4); weather_trend = index in
// WEATHER_TRENDS. false = not a text row / code out of range.
bool stFormatText(int key /* StationKey */, float code, char* out, size_t len);
// A station row's number in metric units now (a fresh snapshot of the derived values, ph_live.cpp); false = none now / not linked.
bool stReadNumber(const char* key, float& v);
// Every STY_NUMBER row that has a number now, from ONE snapshot (the feed of the station's views, view_state.cpp): fn(row, v, ctx).
typedef void (*StNumberFn)(int row, float v, void* ctx);
void stNumbersEach(StNumberFn fn, void* ctx);
int  stTrendCode(const char* weatherTrend);   // weatherTrendText() -> code, -1 = unknown

struct StationSnap : SrcValues {
    PathValues base;            // the base cycle's wind (valid, speed, gust, direction) and rain (the cycle's mm, rate); see windOk()
    float      rainTotalMm = 0.0f;   // the running total since the start (rainSinceStartMm(), sensors.h)
    // The base cycle has a usable wind: the source delivers it (live: srcActive) and the cycle had a valid sample. One place
    // for the check every output makes.
    bool windOk() const { return base.windValid && srcActive(SV_WIND); }
};

// A station row's number as the outputs read it (/metrics, InfluxDB): the selected sources and the wind / rain validity of the
// snapshot for the plain rows, the station table's reader (a fresh snapshot of the derived and daily values) for the others.
// false = the row has none now.
inline bool stationRowNumber(const StationSnap& s, int row, float& v)
{
    switch (row) {
        case SK_TEMP:       v = s.tempC;                     return s.tempValid;
        case SK_HUM:        v = s.humidity;                  return s.humValid;   // its own source: also without a temperature
        case SK_PRESS:      v = s.pressAbsHpa;               return s.pressValid;
        case SK_QNH:        v = s.pressSeaHpa;               return s.qnhValid;
        case SK_WIND:       v = s.base.windSpeedMs;          return s.windOk();
        case SK_GUST:       v = s.base.windGustMs;           return s.windOk();
        case SK_DIR:        v = (float)s.base.windDirDeg;    return s.windOk();
        case SK_RAIN_RATE:  v = s.base.rainRateMmH;          return srcActive(SV_RAIN);
        case SK_RAIN_TOTAL: v = s.rainTotalMm;               return srcActive(SV_RAIN);   // running total since the start
        case SK_UV:         v = s.uvIndex;                   return s.uvIndexValid;
        case SK_LUX:        v = s.lightLux;                  return s.lightValid;
        default:            return stReadNumber(COMP_STATION[row].key, v);
    }
}

// A consistent copy (all fields from one cycle). A reader never blocks; in the (rare) case that the writer stays inside, the
// copy is empty: "nothing measured" this time.
StationSnap stSnap();

// A change: f(StationSnap&) runs between the two counter increments, under the writer mutex. Keep f short (no I/O, no waiting).
void stUpdateImpl(void (*f)(StationSnap&, void*), void* ctx);
template <class F>
void stUpdate(F&& f)
{
    stUpdateImpl([](StationSnap& s, void* c) { (*static_cast<typename std::remove_reference<F>::type*>(c))(s); }, &f);
}

// The base cycle's wind and rain as the values of one send path (the JSON / LoRaWAN payloads of a path without windows).
PathValues stBasePath();

#ifdef UWN_HOST_TEST_ACCESS
// Host tests: the stored snapshot itself, written directly (single thread, no bracket).
StationSnap& stTestSnap();
#endif
