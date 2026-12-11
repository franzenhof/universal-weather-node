#pragma once
// The recorded values (docs/design/inputs-values-outputs.md, step 4f): history is a property of the value. A recorded value is
// a reference (`station.<key>` or `@<internal ID>.<key>`), an aggregation and a band flag; the history engine (history.h)
// keeps one column of the three tiers per recorded value (three with the band: mean, min, max). This file is the pure part:
// the configuration, its checks, costs, stored form and the defaults. Host-tested (test/firmware_histcfg.cpp).
#include <stddef.h>
#include <stdint.h>
#include "counter.h"
#include "lsensors.h"
#include "value_meta.h"
#include "value_pool.h"
#include "value_ref.h"
#include "views.h"

constexpr int    HIST_VALUES_MAX = 64;
// "@L3F9A2C." + key 23 + "." + view 9 + NUL (49), "station." + base key + "." + view (step 4e/5c: was 33 without a view). The stored forms
// (histvals, the tier blobs, dash) are length-prefixed: refs of up to 32 characters give the same bytes as before.
constexpr int    HIST_REF_LEN = 50;
static_assert(HIST_REF_LEN >= (int)VR_TEXT_MAX, "a recorded view ref is at most a value ref with its view");
constexpr size_t HIST_BUDGET = 256 * 1024;           // bytes of columns (PSRAM)
constexpr size_t HIST_BUDGET_NO_PSRAM = 96 * 1024;   // without a running PSRAM: the station defaults and about three more
// Entries of the three tiers (history.h: 288 fine + 840 hourly + 731 daily)
constexpr size_t HIST_ENTRIES = 288 + 840 + 731;

// Aggregation: the numbering of the old custom series' SeriesAgg, so a migration maps one to one.
enum HistAgg : uint8_t { HAGG_MEAN = 0, HAGG_SUM, HAGG_MIN, HAGG_MAX, HAGG_COUNT, HAGG_DEFAULT = 0xFF };
extern const char* const HIST_AGG_KEYS[HAGG_COUNT];   // "mean", "sum", "min", "max"
int histAggByKey(const char* key);                    // -1 = unknown

struct HistValue {
    char    ref[HIST_REF_LEN] = "";
    uint8_t agg = HAGG_DEFAULT;   // HistAgg; HAGG_DEFAULT = histDefaultAgg(kind, key)
    uint8_t band = 0;             // two more columns, min and max (a measurement with the mean only)
};
struct HistCfg {
    HistValue v[HIST_VALUES_MAX];
    int n = 0;                    // used rows, packed at the front, config order
};

struct HcRef {
    bool    station = false;
    char    iid[LS_INTERNAL_ID_LEN + 1] = "";
    char    key[VP_KEY_LEN] = "";    // a station row, or the base key of a view
    uint8_t view = VW_NONE;          // ViewId: the recorded view of the base (hcViewAllowed()), VW_NONE = the value itself
};
// `station.<key>` / `@L3F9A2C.<key>`, with a view of a base row / value that is no named row: `station.hum.avg10m`,
// `@L3F9A2C.rain.rate` (step 4e V15). false = not a reference of a recorded value.
bool   hcRefParse(const char* ref, HcRef& r);
size_t hcRefFormat(const HcRef& r, char* out, size_t len);   // 0 = does not fit
// The views a history may record (V15): `rate` of a counter (rain intensity), `avg10m` (the WMO wind, the vector mean of a
// direction), `gust10m` of a wind speed, `trend1h` / `trend3h` of a measurement or wind speed. The others are derivable (the
// chart sums, the band, the value itself).
bool hcViewAllowed(uint8_t kind, uint8_t view);

// What a reference means: the quantity (unit, decimals, column encoding), the kind (what the aggregation does), the wrap of a
// counter, the value pool owner (0 = station).
struct HcInfo {
    bool     valid = false;
    bool     station = false;
    uint8_t  quantity = VQ_NUMBER;
    uint8_t  kind = VKIND_MEASUREMENT;   // ValueKind
    uint32_t wrap = 0;                   // counter: modulus a decrease wraps at (strikes 256), 0 = a decrease is a reset
    uint32_t owner = 0;
    uint8_t  view = VW_NONE;             // the recorded view: kind / quantity are those of its result
    char     iid[LS_INTERNAL_ID_LEN + 1] = "";
    char     key[VP_KEY_LEN] = "";       // the base key of a view
};
typedef bool (*HcResolveFn)(const HcRef& r, HcInfo& out);
// The resolver of the node: the node's sensor table and value metadata (TablesGuard), station keys from COMP_STATION.
bool hcResolve(const HcRef& r, HcInfo& out);
bool hcResolveText(const char* ref, HcInfo& out, HcResolveFn fn = hcResolve);

// The aggregations a kind allows: measurement mean / min / max / sum, wind speed mean / min / max, direction mean (the vector
// mean), counter sum (the increases per bucket). The band (min / max columns) only for a measurement or wind speed with the mean.
bool    hcAggAllowed(uint8_t kind, uint8_t agg);
bool    hcBandAllowed(uint8_t kind, uint8_t agg);
// The default: gust / gust_10m max, lightning_km min, a counter sum, everything else mean.
uint8_t histDefaultAgg(uint8_t kind, const char* key);
inline uint8_t hcDefaultAgg(const HcInfo& i) { return i.view == VW_GUST10M ? (uint8_t)HAGG_MAX : histDefaultAgg(i.kind, i.key); }
inline uint8_t hcEffectiveAgg(const HistValue& v, const HcInfo& i) { return v.agg == HAGG_DEFAULT ? hcDefaultAgg(i) : v.agg; }

// Column encoding: int16 x step, or float32 (step 0) for a quantity whose hstep is 0; a direction is always int16 x 0.05
// (int16 x 0.1 would end at 327.6 degrees).
struct HcEnc { bool f32 = false; float step = 0.1f; };
constexpr float HC_DIR_STEP = 0.05f;
HcEnc hcEncoding(const HcInfo& i);
// What the history engine needs of a recorded value (history.h historyConfigure()): no tables, no quantities.
struct HistSpec {
    char    ref[HIST_REF_LEN] = "";
    uint8_t agg = HAGG_MEAN;   // effective: HAGG_MEAN / SUM / MIN / MAX (a counter: SUM)
    uint8_t vec = 0;           // a direction: the mean is the vector mean
    uint8_t band = 0;          // plus a min and a max column
    uint8_t f32 = 0;           // float32 column, else int16 x step
    float   step = 0.1f;
};
bool hcSpec(const HistValue& v, const HcInfo& i, HistSpec& out);                    // false = not allowed for the kind (nothing set)
int  hcSpecs(const HistCfg& c, HistSpec* out, int max, HcResolveFn fn = hcResolve);   // the resolvable rows in order; returns the count
int   hcColumns(const HistValue& v);                                  // 1, or 3 with the band
size_t hcCost(const HistValue& v, const HcInfo& i);                   // bytes of the three tiers' columns
size_t hcBudget(const HistCfg& c, HcResolveFn fn = hcResolve);        // sum over the rows (an unresolvable row counts as int16)

// A counter's increase per cycle (the sampler, hist_sample.cpp): the first value after start (or after a gap in the reading
// that this state does not see) is the baseline - nothing counted. A smaller value is a reset (battery change): the increase is
// the new value, or `new + wrap - old` for a counter with a wrap modulus (strikes: 8 bit, 256).
typedef CounterStep HcCounter;   // the reset rule: counter.h ctStep() (false = baseline, nothing to record)

// The station values that are always recorded (trends, rain sums, records, dashboard cards): their History tick is locked on.
bool hcLocked(const char* ref);

enum HcErr : uint8_t { HCE_OK = 0, HCE_REF, HCE_DUPLICATE, HCE_AGG, HCE_BAND, HCE_COUNT, HCE_BUDGET, HCE_LOCKED };
struct HcIssue { HcErr err = HCE_OK; int row = -1; char why[96] = ""; };
// A whole candidate list: refs valid, unique, aggregation / band allowed for the kind, count <= HIST_VALUES_MAX, budget <=
// `budget` bytes, every locked station value present. false = refused (issue says what).
bool hcCheck(const HistCfg& c, size_t budget, HcIssue& issue, HcResolveFn fn = hcResolve);
int  hcFind(const HistCfg& c, const char* ref);   // row of a reference, -1 = none

// Drops the rows of sensors that are in no table any more (station values always stay); returns the number removed.
int  hcPrune(HistCfg& c, HcResolveFn fn = hcResolve);
// A value key was renamed: the refs `@iid.from` become `@iid.to`. Returns the number of rows changed.
int  hcRename(HistCfg& c, const char* iid, const char* from, const char* to);

// Stored form (NVS blob "histvals"): [version][n] + per row refLen ref agg band. 0 = buffer too small.
constexpr uint8_t HC_BLOB_VERSION = 1;
constexpr size_t  HC_BLOB_MAX = 2 + HIST_VALUES_MAX * (1 + (HIST_REF_LEN - 1) + 2);
size_t hcPack(const HistCfg& c, uint8_t* out, size_t len);
bool   hcUnpack(HistCfg& c, const uint8_t* in, size_t len);   // false = not this layout (c is then empty); bad rows dropped

// The default set (H8): the locked station values and the free defaults whose source is there (presentMask bits). Refs of board
// entries come from t (internal IDs). Replaces c.
enum HcPresent : uint8_t { HMP_BATTERY = 1, HMP_UVINPUT = 2, HMP_DS1 = 4, HMP_DS2 = 8, HMP_DS3 = 16 };
void mdHistory(HistCfg& c, uint8_t presentMask, const LogicalSensorTable& t);
