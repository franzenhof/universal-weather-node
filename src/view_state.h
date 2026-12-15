#pragma once
// The engine of the views of table sensors' values (docs/design/inputs-values-outputs.md, step 4e V4-V6, V17, V18):
//  - cheap state per pool slot: today's minimum / maximum (RAM, no switch, SeqBox copy for readers)
//  - sliding windows (view_window.h) of the values switched on in the list ViewCfg (NVS blob "vwcfg"), allocated at the first
//    sample, counted against the budget; a switched-on value serves 10m / 1h / 24h sums, avg10m / avg1h, gust10m, min24h / max24h,
//    trend1h / trend3h
//  - vwRead(): one source per view - the window when the value has one, else the history when it records the value, else none
// The counter views total delta rate today yesterday week month year last come from the counter store (counter_store.h); a counter's windows sum
// its increases (the store's delta). A value without an entry (store full, no reading yet) says VWY_NO_COUNTER_STORE.
// Pure code on the pool and the tables, host-tested (test/firmware_viewread.cpp).
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "lsensors.h"
#include "value_pool.h"
#include "views.h"

// The owner of the station's values in the engine (a ViewCfg ref "station.<key>", vwRead(VW_STATION_OWNER, "hum", VW_MAX24H)): no
// sensor has this source ID. The station's named rows (station.rain.today ...) keep their readers; this serves every other view
// of a base row (station.hum.max24h, station.temp.avg1h, station.sun.month) with the same windows, budget and cheap state.
constexpr uint32_t VW_STATION_OWNER = 0xFFFFFFFDu;
constexpr int    VW_MAX = 96;
constexpr int    VW_REF_LEN = 1 + (int)LS_INTERNAL_ID_LEN + 1 + (int)VP_KEY_LEN;   // "@L3F9A2C.<key>" / "station.<key>"
constexpr size_t VW_BUDGET = 48 * 1024;           // bytes of windows (PSRAM)
constexpr size_t VW_BUDGET_NO_PSRAM = 8 * 1024;

struct ViewCfg {
    char ref[VW_MAX][VW_REF_LEN];
    int  n = 0;
    ViewCfg() { memset(ref, 0, sizeof ref); }
};
size_t vwBudget();
size_t vwCost();                                    // bytes of one window
int    vwCfgFind(const ViewCfg& c, const char* ref);
size_t vwCfgPack(const ViewCfg& c, uint8_t* out, size_t len);   // [version][n] + per row refLen ref; 0 = buffer too small
bool   vwCfgUnpack(ViewCfg& c, const uint8_t* in, size_t len);
constexpr size_t VW_BLOB_MAX = 2 + (size_t)VW_MAX * (1 + VW_REF_LEN);
// The defaults: the rain and strikes values of every table sensor of the radio families (the sums of the ★ sensors' hour views).
void mdViews(ViewCfg& c, const LogicalSensorTable& t);

void   vwCfgRead(ViewCfg& out);
void   vwCfgWrite(const ViewCfg& c);                // takes over; windows of dropped refs are freed, new ones fill from the next cycle
size_t vwWindowBytes();                             // allocated now

// Where a view answers from (for /api/views and the UI) and why it has no value.
enum ViewSource : uint8_t { VWS_NONE = 0, VWS_CHEAP, VWS_WINDOW, VWS_HISTORY, VWS_COUNTER };
enum ViewWhy : uint8_t { VWY_OK = 0, VWY_NO_VALUE, VWY_NEEDS_WINDOW, VWY_CLOCK, VWY_NO_COUNTER_STORE };
// ageMs: how old the value the view is built on is (a window / cheap view follows its source: a stale base value gives no view;
// a counter's calendar views are exempt - they are records, not readings); 0 for the station.
struct ViewLine { ViewId view; bool ok; float v; ViewSource source; ViewWhy why; uint32_t ageMs; };

// Loop task, once per base cycle (phase VC_SENSORS: after the sensors' values are in the pool): the cheap state and the windows.
// nowSec = a monotonic seconds counter, ymd = the local date (yyyymmdd, 0 = clock not known).
// VC_DERIVED: after the computed values of the cycle (the last compCycle level): the cheap state and the windows of the computed values, which are
// not in the pool before; a computed value's counter stays with VC_SENSORS (the counter store closes its cycle once).
enum ViewPhase : uint8_t { VC_SENSORS = 0, VC_DERIVED };
void viewsCycle(int phase, uint32_t nowSec, int32_t ymd);
uint32_t vwClockSec();                              // the monotonic seconds counter (device: esp_timer; host: millis())
bool vwKindOf(uint32_t owner, const char* key, char iid[LS_INTERNAL_ID_LEN + 1], uint8_t& kind);   // false = unknown owner
// The value of a view of (owner, key). false = no value (see vwWhy).
bool vwRead(uint32_t owner, const char* key, ViewId view, float& v, uint32_t& atMs);
// The period views of the station's counters `rain`, `sun`, `wind_run` (the rain record, wx_upload.h): today yesterday week month year
// last. The station's named views (step 4e/4) read through this.
bool vwStationRead(const char* key, ViewId view, float& v);
// Every view of the value's kind with its value / source / reason (the /api/views line), max entries; returns the count.
int  vwDescribe(uint32_t owner, const char* key, ViewLine* out, int max);
// What a /api/views name asks about: a sensor value (with or without a view), a station row or a station view -> the engine's
// (owner, key) of the BASE value (station.rain.today -> VW_STATION_OWNER, "rain"). false = not a value / unknown station row.
bool vwApiResolve(const char* name, uint32_t& owner, char* key, size_t keyLen);
// The value's kind for the page (what ViewLine is about): ValueKind, from vmKind().
// Hosts only: back to the empty state.
void vwClearAll();
