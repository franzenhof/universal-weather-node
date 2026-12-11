#pragma once

#include <stddef.h>
#include <stdint.h>
#include "hist_cfg.h"
#include "storage_layout.h"

// Three-tier in-RAM ring buffers of bucketed values, feeding the dashboard and /api/history. Kept across restarts by
// history_store.cpp (own NVS partition, wall-clock timestamps; restored once the clock is synced).
//
// Step 4f (docs/design/inputs-values-outputs.md): history is a property of the value. A tier is a spine (per entry the window
// end and the number of cycles) plus columns (one value per entry, same index): every recorded value - the station's too - is
// one column, or three with the band (mean, min, max). Which values are recorded is hist_cfg.h's HistCfg, handed to the engine
// as HistSpec[] (historyConfigure()); the sampler (hist_sample.cpp) pushes one number per recorded value per cycle.
//
// Classic RRDtool-style tiering:
//   fine    5-min buckets, 288 = 24 h       (detailed recent view, trends)
//   hourly  1-h buckets,   840 = 35 days    (7d / 30d views, "this week vs last week")
//   daily   local days,    731 = 2 years    (1y view, "this year vs last year")
// Each pushHistorySample() call merges the just-finished cycle's values into the fine and the hourly tier's bucket whose
// window contains the cycle's end time. Windows are fixed, back to back: (k x bucketSec, (k+1) x bucketSec] on the wall
// clock (epoch) once it is synced, on the uptime before. One ring entry per window, also for a window without any cycle or
// value (a gap: null in the JSON, never 0), so 288 entries are exactly 24 h whatever the cycle length. The open (current)
// bucket is served as the newest point (ageSec 0).
//
// The daily tier is fed from the hourly tier (each finished hour, weight 1), not from the cycles. Days are LOCAL calendar days
// (gCfg.timeZone; 23 / 25 h at the DST changes). A day closes as soon as its last hour has closed. After a restart the open
// day is rebuilt from the restored hourly entries and the open hour from the restored 5-min entries (each weighted by its
// number of cycles). Without a synced clock there are no days (the daily tier stays empty).
//
// Aggregation per column (hist_cfg.h): mean (weighted by cycles when entries merge), min, max, sum, and the vector mean of a
// direction (sums of sin / cos, stored as degrees, 0.05 degree steps). A counter is recorded as the increase per cycle
// (sampler) and summed. Encoding per column: int16 x step (quantity hstep) or float32 (hstep 0); a gap is INT16_MIN / NaN.
//
// Memory (all bigAlloc(): PSRAM on the V4): spine 1859 entries x 6 B = 11 KB; a column 3.7 KB (int16) or 7.4 KB (float), x3
// with the band; limits HIST_VALUES_MAX values and HIST_BUDGET bytes (hist_cfg.h).
enum HistoryTier : uint8_t { HT_FINE = 0, HT_HOURLY, HT_DAILY, HT_COUNT };
constexpr size_t HISTORY_FINE_CAPACITY          = 288;   // 288 x 5 min = 24 h
constexpr unsigned long HISTORY_FINE_BUCKET_SEC   = 300;
constexpr size_t HISTORY_HOURLY_CAPACITY        = 840;   // 840 x 1 h   = 35 days
constexpr unsigned long HISTORY_HOURLY_BUCKET_SEC = 3600;
constexpr size_t HISTORY_DAILY_CAPACITY         = 731;   // 731 days    = 2 years
constexpr unsigned long HISTORY_DAILY_BUCKET_SEC  = 86400;   // nominal: local days
static_assert(HISTORY_FINE_CAPACITY + HISTORY_HOURLY_CAPACITY + HISTORY_DAILY_CAPACITY == HIST_ENTRIES, "hist_cfg.h HIST_ENTRIES");
// /api/history returns at most this many finished points per value; longer ranges are downsampled on the node
// (consecutive buckets merged).
constexpr size_t HISTORY_MAX_POINTS = 400;
constexpr int    HISTORY_COLS_MAX = HIST_VALUES_MAX * 3;

// /api/history?range=24h|7d|30d|1y[&end=<unix s>][&res=5m|1h|1d]
struct HistoryRangeDef { const char* name; uint32_t sec; };
constexpr int HISTORY_RANGE_COUNT = 4;
extern const HistoryRangeDef HISTORY_RANGES[HISTORY_RANGE_COUNT];   // 24h, 7d, 30d, 1y
extern const char* const HISTORY_TIER_NAMES[HT_COUNT];              // "5m", "1h", "1d"
struct HistoryQuery {
    const char* range = "24h";   // one of HISTORY_RANGES (static string)
    uint32_t rangeSec = 86400;
    int64_t  endEpoch = 0;       // window end (unix s); 0 = now
    int8_t   res = -1;           // HistoryTier to read; -1 = auto
};
// Parses the query parameters (nullptr or "" = absent). An unknown range is 24h (as before); false = a malformed end or an
// unknown res (HTTP 400).
bool historyParseQuery(const char* range, const char* end, const char* res, HistoryQuery& q);
// Which tier serves a range and how many of its buckets make one point: res, else the finest tier whose capacity reaches back
// depthSec (= now - end + range); group = ceil(range / bucket / HISTORY_MAX_POINTS).
void historyPlan(uint32_t rangeSec, uint32_t depthSec, int res, int& tier, uint32_t& group);
uint32_t historyTierBucketSec(int tier);
size_t   historyTierCapacity(int tier);
// Largest number of points (finished, without the open one) a range returns at end = now.
size_t   historyRangeMaxPoints(uint32_t rangeSec);

// ---- configuration ----
// The recorded values, in config order: allocates / frees / rescales columns under the history mutex. A column keeps its data
// when its ref, part and aggregation stay; a changed quantity (step / encoding) rescales it in place, a changed aggregation
// restarts it (cleared), a new one starts empty, a removed one is freed. Web task (after a settings save / restore) and at boot.
// Values the memory does not allow are left off (their columns stay unallocated; historyColumnsBytes() shows what is there).
void historyConfigure(const HistSpec* specs, int n);
// A value key was renamed: the column ids (RAM) follow, the data stays. Web task.
void historyRenameRef(const char* from, const char* to);
// How a column is named in a stored tier blob (step 4e names: until they are saved the old spelling, so the previous build still
// imports the blob; an import takes both). nullptr = as they are. Set once at start.
typedef void (*HistRefMapFn)(const char* in, char* out, size_t len);
void historySetRefMapper(HistRefMapFn toDisk, HistRefMapFn fromDisk);
// Allocates the spine (PSRAM if active, psram.h) - once in setup(), after the core has started the PSRAM; every other call also
// does it on first use.
void historyAllocate();
size_t historyColumnsBytes();   // bytes of columns allocated now
int    historyColumnCount();    // physical columns (value, min, max)

// Once per completed measurement cycle: v[i] / ok[i] for the i-th spec of the last historyConfigure() (the sampler,
// hist_sample.cpp, builds them). A counter's v is the increase of the cycle.
void pushHistorySample(const float* v, const bool* ok);

// ---- reading for the API ----
// The points of q's window, oldest first: ages (seconds, 0 = the open bucket) and per selected value its values (NaN = gap)
// and, with a band, min and max. Points are the buckets whose end lies in (end - range, end]; with more than
// HISTORY_MAX_POINTS of them, `group` consecutive buckets (aligned on the wall clock) are merged into one point. The open
// bucket only at end = now. end needs the synced clock (ignored without). Built under the history mutex into one PSRAM block;
// historySnapshotFree() releases it. Metric / stored units (the API converts).
struct HistSnapshotValue {
    char   ref[HIST_REF_LEN];
    float* v;     // points entries
    float* mn;    // nullptr without a band
    float* mx;
};
struct HistSnapshot {
    size_t   points = 0;
    uint32_t bucketSec = 0;     // of a point
    int      tier = 0;
    uint32_t* age = nullptr;    // points entries
    int      n = 0;             // values
    HistSnapshotValue val[HIST_VALUES_MAX];
    void*    mem = nullptr;
    bool     synced = false;
    int64_t  nowEpoch = 0;
};
// refs = nullptr / nRefs = 0: every recorded value. false = out of memory. Unknown refs are skipped.
bool historySnapshot(const HistoryQuery& q, const char* const* refs, int nRefs, HistSnapshot& out);
void historySnapshotFree(HistSnapshot& s);

// ---- consumers (the trend, the rain sums, the records) ----
// Lookups in the fine tier (5-min buckets, 24 h) for trends and rolling sums. Value of a recorded value about ageSec ago (closest
// non-gap bucket ending between ageSec - 5 min and ageSec + 10 min ago); false = not recorded or no data that old yet (e.g. less
// than about 3 h since start for the pressure tendency, 1 h for the temperature trend).
bool historyAgo(const char* ref, uint32_t ageSec, float& v);
// The sum of a recorded counter (station.rain) over the last windowSec at most: finished buckets lying completely within the
// window plus the open one, so it may miss up to one 5-min bucket at the old end, but never covers more; since start if the node
// runs shorter. 0 for a value that is not recorded.
float historySum(const char* ref, uint32_t windowSec);
// The value is a recorded column (its history can answer a view).
bool historyRecorded(const char* ref);

// Persistence: one tier as a blob with wall-clock (epoch) bucket ends, version 5 ("UWH" 5): header 13 bytes (u16 count, u16 bucket
// minutes, u32 saved epoch, u8 columns), the spine (count x u32 end epoch + u16 cycles), then per column u8 refLen, ref, u8 part
// (0 value, 1 min, 2 max), u8 agg, u8 enc (0 int16, 1 float32), f32 step, count entries. Little endian.
constexpr size_t HISTORY_BLOB_HEADER = 13;
// Largest blob of the current configuration (from the columns allocated now).
size_t historyBlobMaxSize(HistoryTier tier);
// Bytes written to out; 0 = clock not synced yet, tier empty or cap too small.
size_t historyExport(HistoryTier tier, uint8_t* out, size_t cap);
// Puts saved windows in front of this run's entries (gaps in between); needs the synced clock. A column is taken when its ref,
// part and aggregation match a configured column, and rescaled when step / encoding differ; anything else is dropped. Returns the
// number of restored entries, -1 = invalid blob (also one of an older format: dropped) or no clock.
int historyImport(HistoryTier tier, const uint8_t* in, size_t n);
// What a stored tier's "UWH" + version header says (storage_layout.h): STORED_NEWER = a newer firmware's tier (kept, never
// overwritten by this one), STORED_MIGRATE = an older one (the hook), STORED_TAKE = this version or no history header at all.
StoredVersionAction historyBlobVersionAction(const uint8_t* in, size_t n);
// A blob of this version that historyImport() would take for the tier (header, bucket size, count, column sections) - for the
// history backup, before anything is written. No clock needed, nothing changed.
bool historyBlobCheck(HistoryTier tier, const uint8_t* in, size_t n);
// Changes with every new entry of the tier (and an import / clear / configure): the store saves a tier only when this differs.
uint32_t historyGeneration(HistoryTier tier);

// ---- Removing wrong values (dashboard: mark a range of a chart, remove) ----
// Makes the value (all its columns) "no value" in every entry of all three tiers whose window overlaps [fromEpoch, toEpoch]
// (unix s). Coarser entries (hour, day) are rebuilt from what remains in the finer tier when that holds the whole window (same
// aggregation as normal), else the value is cleared in them. The open buckets lose the accumulated values in the range.
// Returns the number of changed entries, -1 = the clock is not synced (the windows sit on the wall clock), -2 = no such recorded
// value. The changed tiers' generation moves: historySaveSoon() makes the store write them at the next cycle. Rain
// (station.rain) is not removable (rain statistics live in other stores): the web layer refuses it.
int historyRemove(const char* ref, int64_t fromEpoch, int64_t toEpoch);
// The lowest / highest bucket extreme of a recorded value over the buckets ending in (fromEpoch, toEpoch]: the max column (or the
// min column) of its band, else the value column; stored units. The finest tier that reaches back to fromEpoch (else the daily
// one), plus the open buckets. t = the bucket's end (the open bucket: now). false = no value in the range / not recorded.
bool historyExtreme(const char* ref, bool wantMax, int64_t fromEpoch, int64_t toEpoch, float& v, int64_t& t);

// history_store.cpp (device): historyStoreCycle() once per cycle before pushHistorySample() - restores after the clock sync,
// then saves every 30 min the tiers that changed; historyStoreFlush() before a planned restart.
void historyStoreCycle();
void historyStoreFlush();
// Settings -> System: delete the chart history (all tiers, RAM and flash). Only a request (web task); done by the next
// historyStoreCycle() in the loop.
bool historyRestored();   // the stored tiers are back (or there were none): today's extremes can be refilled from them
void historyClearRequest();
// After historyRemove(): the changed tiers are saved at the next historyStoreCycle() instead of up to 30 min later.
void historySaveSoon();
// Empties all rings (history.cpp; called from the loop).
void historyClear();
