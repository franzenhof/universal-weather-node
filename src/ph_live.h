#pragma once
// Placeholder values from the live measurements (placeholders.h) - for the
// custom uploads and the alarm webhook / messages. Names (metric unless a
// unit suffix is given, see placeholders.h; docs/weather-networks.md):
//   temp hum dew feels qnh press ptend3h wind gust dir rain_day rain_1h
//   rain_24h rain_rate uv lux solar time_utc time_local epoch station lat lon
//   <custom ID>.<key>[.<view>] a sensor's value (names.h: the one parser), station.<key>
//   (the fixed keys of a wireless sensor: temp hum press wind gust dir rain uv lux batt moist leaf pm1 pm25 pm10 co2 dist)
#include "placeholders.h"
#include "value_read.h"
#include "derived_now.h"
#include "wind_window.h"
#include "sources.h"
#include "names.h"
#include "views.h"

struct PhLive {
    DerivedNow d;
    SrcValues  live;        // the scalar sources (temp/hum/press/uv/light); = the station table (cycle) unless liveScalars
    bool       windValid = false;
    float      windMs = 0, gustMs = 0;
    int        dirDeg = 0;
    float      rainMm = 0, rainRateMmH = 0, rainTotalMm = 0;   // the cycle's rain (an increase), its rate, the total since the start
    char       timeUtc[24] = "", timeLocal[24] = "", epoch[16] = "";
};

// Snapshot now. wind10: the 10-min WMO wind for uploads (nullptr = the last
// cycle's wind). liveScalars true (the display) reads the newest per-packet
// source values (srcLive()); false (uploads, alarms, API) keeps the cycle
// station table snapshot — derived values (dew, feels, tendency, rain, records) always
// stay on the cycle.
void phLiveInit(PhLive& l, const WindStats* wind10, bool liveScalars = false);
bool phLiveLookup(const char* name, PhValue& out, void* ctx);   // ctx = PhLive*
// station.<key> (computed.h COMP_STATION): the station's resolved values and derived values as one group, read from the
// snapshot l (the station code is unchanged: this only names its numbers). false = unknown key or no value now.
bool phStationLookup(const char* key, PhValue& out, const PhLive& l);
// A view of a base row that is no named row (station.hum.max24h, station.sun.month): through the view engine (view_state.h, owner
// VW_STATION_OWNER). false = no value now.
bool phStationViewRead(const char* key, ViewId view, PhValue& out);
// The epoch (UTC seconds) of a STY_TIME row (station_table.h: last_rain, rain_event_start); false = none.
bool stReadTime(int key /* StationKey */, const PhLive& l, int64_t& epoch);

// The names above, for the settings page's list of placeholders
// (GET /api/placeholders): main values, and the fields of a ★ sensor (<custom ID>.<field>).
// The value names of the board sensors (board_sensors.h) found now: "<id>.temp" …; returns the count.
#include "board_sensors.h"
int phBoardNames(char names[][BS_ID_MAX + 8], int max);

// PH_LIVE_NAMES / PH_LIVE_NAME_COUNT: names.h (the built-in names, the placeholder list shows them)
// PH_RF_FIELD_COUNT / phRfField(i): value_read.h (the fixed keys of a radio sensor and "batt")

// The chain behind every name (names.h): built-in -> the snapshot `live`; station.<key> -> phStationLookup; a sensor's value ->
// the radio entry's fixed field, else the value pool through vrdRead(); view ".age". live may be nullptr (formulas): the built-in
// and station names then have no value. *known (optional, NK_VALUE): the name is a value the sensor has or can have - true
// with false returned = known, no value now (silent, stale, not received); formulas must not fail on it.
bool nameRead(const NameRef& r, const PhLive* live, PhValue& out, bool* known = nullptr);
