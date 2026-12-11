#pragma once
// The views of a value (docs/design/inputs-values-outputs.md, step 4e V1): what a kind of value offers besides its current number,
// under one name form <id>.<key>.<view>. One closed list: the id is one byte in every store, and the parser, the UI, Home
// Assistant and the history rules all read this table. Pure, host-tested (test/firmware_views.cpp).
//
//   measurement, wind speed: avg10m avg1h min_today max_today min24h max24h trend1h trend3h age (wind speed also gust10m)
//   counter:                 total delta rate 10m 1h 24h today yesterday week month year last age
//   direction:               avg10m (vector mean) age
#include <stddef.h>
#include <stdint.h>
#include "placeholders.h"   // PhKind
#include "value_meta.h"     // ValueKind

enum ViewId : uint8_t {
    VW_NONE = 0,
    VW_AVG10M, VW_AVG1H, VW_MIN_TODAY, VW_MAX_TODAY, VW_MIN24H, VW_MAX24H, VW_TREND1H, VW_TREND3H, VW_GUST10M,
    VW_TOTAL, VW_DELTA, VW_RATE, VW_10M, VW_1H, VW_24H, VW_TODAY, VW_YESTERDAY, VW_WEEK, VW_MONTH, VW_YEAR, VW_LAST,
    VW_AGE,
    VW_COUNT };
// The ordinals are STORED (the view selection "vwmeta", the announced Home Assistant entities "haann" version 2): a new view is appended
// before VW_COUNT, nothing is renumbered or removed.
static_assert(VW_AVG10M == 1 && VW_AVG1H == 2 && VW_MIN_TODAY == 3 && VW_MAX_TODAY == 4 && VW_MIN24H == 5 && VW_MAX24H == 6 &&
              VW_TREND1H == 7 && VW_TREND3H == 8 && VW_GUST10M == 9 && VW_TOTAL == 10 && VW_DELTA == 11 && VW_RATE == 12 &&
              VW_10M == 13 && VW_1H == 14 && VW_24H == 15 && VW_TODAY == 16 && VW_YESTERDAY == 17 && VW_WEEK == 18 &&
              VW_MONTH == 19 && VW_YEAR == 20 && VW_LAST == 21 && VW_AGE == 22, "ViewId ordinals are persisted: append only");

// Where a view is answered from (V4): cheap state (always, no switch), a sliding window only, or a sliding window when the value
// has one, else the history (the value is recorded).
enum ViewBacking : uint8_t { VWB_CHEAP = 0, VWB_WINDOW, VWB_WINDOW_OR_HISTORY };
// What the result is, from the value's own quantity: the same, a rate (per hour), a difference, an epoch, seconds.
enum ViewResult : uint8_t { VWR_SAME = 0, VWR_RATE, VWR_DIFF, VWR_TIME, VWR_SECONDS };
// Home Assistant state_class / device_class of the result.
enum ViewHa : uint8_t { VWH_MEASUREMENT = 0, VWH_TOTAL_INCREASING, VWH_NONE, VWH_TIMESTAMP, VWH_DURATION };

constexpr uint8_t VWK_MEASUREMENT = 1 << VKIND_MEASUREMENT, VWK_COUNTER = 1 << VKIND_COUNTER,
                  VWK_DIRECTION = 1 << VKIND_DIRECTION, VWK_WIND = 1 << VKIND_WIND_SPEED;

struct ViewDef {
    const char* name;
    uint8_t     kinds;      // bit mask of 1 << ValueKind
    ViewBacking backing;
    ViewResult  result;
    ViewHa      ha;
};
constexpr size_t VIEW_NAME_MAX = 9;   // "min_today" (VR_VIEW_LEN 16 holds it)

const ViewDef& viewDef(ViewId v);                 // VW_NONE / out of range: the empty entry
ViewId viewByName(const char* name);              // case-insensitive, VW_NONE = unknown
const char* viewName(ViewId v);                   // "" for VW_NONE
bool viewOffered(uint8_t kind /* ValueKind */, ViewId v);
// The views a kind offers, in table order; returns the count (<= n).
int  viewsOfKind(uint8_t kind, ViewId* out, int n);
// The kind a view's result has, from the value's own kind: rate of a depth = PK_RATE, of anything else plain; a difference of a
// temperature = PK_TEMP_DELTA; time / seconds = plain; the same = the same.
PhKind viewResultKind(ViewId v, PhKind source);
