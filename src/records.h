#pragma once
// Records (extremes) per value: minimum / maximum with time for today, yesterday, this month, this year and all time, for every
// value whose *Records* tick is set (Settings -> Values; 4.1.0, decision 9), plus the largest daily rain of the month, year and all
// time. Day / month / year roll over at local midnight like the rain statistics (needs the clock).
//
// The station's temperature, humidity, pressure (QNH), gust and rain rate are entries like any other, ticked by default and locked
// (today's extremes of the station, /api/data and the dashboard read them); gust and rain rate keep the maximum only. The
// station's part is also served in the old layout `Records` (/api/records' fixed keys, json_payload, ph_live, the history backup
// file's HB_RECORDS section).
//
// Pure part (RecStore, roll-over, update, blob, migration from v1, JSON) host-tested in test/firmware_records.cpp; the device part
// (records_store.cpp) updates them every base cycle, keeps them in NVS (namespace "records": "v2" = the store; at most hourly, at
// the day change and before planned restarts) and serves GET /api/records. The 4.0.x key "v1" (the station's part) is only read:
// the first start converts it, the first save of "v2" removes it (a restored 4.0.x history backup writes it again: converted the
// same way). A RecStore is ~4 KB: callers keep it in the PSRAM, never on a task's stack.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <ArduinoJson.h>
#include "config.h"
#include "placeholders.h"   // PhKind

enum RecQty    : uint8_t { RQ_TEMP = 0, RQ_HUM, RQ_PRESS, RQ_GUST, RQ_RAINRATE, RQ_COUNT };
enum RecPeriod : uint8_t { RP_TODAY = 0, RP_YESTERDAY, RP_MONTH, RP_YEAR, RP_ALL, RP_COUNT };
constexpr bool recHasMin(uint8_t q) { return q <= RQ_PRESS; }   // gust / rain rate: maximum only
// The station's references of RecQty (records' own entries, history columns)
extern const char* const REC_STATION_REFS[RQ_COUNT];   // station.temp station.hum station.qnh station.gust station.rain.rate

struct RecVal { float v; uint32_t t; };   // t: UTC seconds, 0 = none

// ---- the store ----
constexpr int    REC_VALUES_MAX = 32;   // values with records, the station's five included (~4 KB of PSRAM, ~3.9 KB of NVS)
constexpr size_t REC_REF_LEN = 40;      // "@L3F9A2C.<key>" / "station.<key>" incl. terminator

struct RecSet { RecVal mn[RP_COUNT]; RecVal mx[RP_COUNT]; };
struct RecEntry {
    char    ref[REC_REF_LEN];
    uint8_t maxOnly;                      // gust / rain rate of the station: no minimum
    RecSet  s;
};
struct RecStore {
    uint32_t ymd = 0;                     // local date "today" belongs to (yyyymmdd), 0 = never set
    RecVal   rainDay[3] = {};             // largest daily rain: month, year, all time (t = local date yyyymmdd)
    int      n = 0;
    RecEntry e[REC_VALUES_MAX];
    RecStore() { memset(e, 0, sizeof e); }
};

void recClear(RecStore& s);                          // empty, in place (no temporary: s is ~4 KB)
bool recLocked(const char* ref);                     // one of the station's five: always on
int  recFind(const RecStore& s, const char* ref);    // entry index, -1 = none
// Adds an empty entry (true also when it is there already); false = full or the reference too long.
bool recAdd(RecStore& s, const char* ref);
bool recRemove(RecStore& s, const char* ref);        // false = none / locked
void recDefaults(RecStore& s);                       // the station's five, empty
// A value key renamed (internal ID iid, from -> to): "@iid.from" becomes "@iid.to". Returns how many changed.
int  recRename(RecStore& s, const char* iid, const char* from, const char* to);

// New local date: yesterday = today, today cleared; a new month / year clears those periods. Returns true if anything changed.
bool recRoll(RecStore& s, const struct tm& local);
// One value of entry i at UTC time t into today, month, year and all time.
// tol: a new extreme must beat the stored one by more than this (the refill from the history passes the history's
// rounding, so a value that came back rounded keeps the exact time of the live record).
void recUpdate(RecStore& s, int i, float v, uint32_t t, float tol = 0.0f);
constexpr float REC_PRIME_TOL = 0.06f;   // above the history's finest step (0.1 of a unit, rounded to the nearest 0.05)
// Today's rain so far (mm, monotonic within the day): the daily-rain maxima (their t = the local date yyyymmdd).
void recDailyRain(RecStore& s, float mm);
// allTime = false: today ... this year; true: everything. The entries stay.
void recReset(RecStore& s, bool allTime);

// After values were removed from the history (history.h historyRemove()): the extreme of entry i's value over [from, to] (unix s),
// wantMax / min, base units, t = the time it is attributed to; false = no value in the range.
typedef bool (*RecExtremeFn)(const char* ref, bool wantMax, int64_t from, int64_t to, RecVal& out, void* ctx);
// Every record of entry i (min and max, all periods) whose time lies in [from, to] is recomputed over its period with fn (bounds
// from the local date `nowLocal` and nowEpoch: today / yesterday / month / year from local midnight, all time from 0), or becomes
// "none" (t = 0) if no value remains. Records outside the range stay. The history keeps no moment inside a bucket, so a recomputed
// record carries the bucket's end time. Returns the number of records changed. Rain is not removable (history.h) and not here.
int recRebuild(RecStore& s, int i, int64_t from, int64_t to, const struct tm& nowLocal, int64_t nowEpoch, RecExtremeFn fn, void* ctx);

// ---- the stored forms ----
// "v2": magic "REC2", ymd, rainDay, n, per entry refLen ref maxOnly RecSet, FNV-1a. A blob of a newer firmware ("REC3" and up,
// any length) is kept untouched until the user resets all records (storage_layout.h).
constexpr size_t REC_BLOB_MAX = 4 + 4 + sizeof(RecVal) * 3 + 1 + (size_t)REC_VALUES_MAX * (1 + (REC_REF_LEN - 1) + 1 + sizeof(RecSet)) + 4;
size_t recEncode(const RecStore& s, uint8_t* out, size_t len);    // 0 = does not fit
bool   recDecode(const uint8_t* in, size_t len, RecStore& out);   // in place; false = not a valid blob (out untouched)
bool   recBlobIsNewer(const uint8_t* in, size_t len);

// The station's part in the layout of 4.0 / the "v1" blob (records of the five station values + the daily rain).
struct Records {
    uint32_t ymd = 0;
    RecVal   mn[RQ_COUNT][RP_COUNT] = {};
    RecVal   mx[RQ_COUNT][RP_COUNT] = {};
    RecVal   rainDay[3] = {};
};
void recToLegacy(const RecStore& s, Records& out);
// The first start with per-value records: the station's five with the data of the "v1" blob (nothing lost).
void recFromLegacy(const Records& r, RecStore& out);
constexpr size_t RECORDS_BLOB_SIZE = sizeof(Records) + 8;
void recordsEncode(const Records& r, uint8_t* out);                // RECORDS_BLOB_SIZE bytes
bool recordsDecode(const uint8_t* in, size_t len, Records& out);   // false = not a valid blob
bool recordsBlobIsNewer(const uint8_t* in, size_t len);            // "REC2" and up in the "v1" key

// GET /api/records (docs/api/schemas/records.schema.json), units as configured: the station's fixed keys, then `values` - every
// other entry with its name, quantity, unit and periods. info(ref) describes a value (its quantity's row of value_pool.h
// VP_QUANTITIES); false = not resolvable now (left out). nullptr = no `values`.
struct RecInfo {
    char        name[48] = "";       // as shown: "garten.temp"
    const char* quantity = "number"; // quantity key
    const char* unit = "";           // the quantity's metric unit ("" = none)
    PhKind      kind = PK_PLAIN;     // how it converts to the configured units (units.h)
    uint8_t     decimals = 1;
};
typedef bool (*RecInfoFn)(const char* ref, RecInfo& out, void* ctx);
void recordsJson(JsonDocument& doc, const RecStore& s, const Config& c, bool clockValid, RecInfoFn info = nullptr, void* ctx = nullptr);

// ---- device part (records_store.cpp) ----
void recordsSetup();                // load the NVS copy (or migrate "v1"); no memory for the store: records off, said on the serial log / status page
bool recordsAvailable();            // false = the store could not be allocated at start (records off until the next restart)
void recordsCycle();                // every base cycle (main loop)
void recordsFlush();                // before a planned restart (systemRestart())
void recordsResetRequest(bool allTime);
// After a removal from the history (web task): rebuild the records of ref whose time lies in [from, to] at the next cycle
// (several requests merge). A ref without records: nothing.
void recordsRebuildRequest(const char* ref, int64_t from, int64_t to);
void recordsSnapshot(Records& out);       // the station's part
void recordsStoreSnapshot(RecStore& out); // everything (~4 KB: callers keep it off the stack)
// The station's records while the clock is valid and today is known (else false); for /api/data.
bool recordsToday(Records& out);
// The ticks of the Values tab (web task): on = add an empty entry; false = full (REC_VALUES_MAX). Off drops the entry and its
// data (a locked one stays). Saved at once.
bool recordsSetOn(const char* ref, bool on);
void recordsRename(const char* iid, const char* from, const char* to);
// Drops the entries of values that no longer resolve (sensor deleted); the settings POST after histPrune(). Returns how many.
int  recordsPrune();
