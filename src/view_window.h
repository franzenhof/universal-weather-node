#pragma once
// Sliding windows of the views (docs/design/inputs-values-outputs.md, step 4e V6): per switched-on value one ring in three
// resolutions - 11 x 1 min (10 min), 13 x 5 min (1 h, and the value an hour ago), 25 x 1 h (24 h, and 3 h ago). A bucket holds the
// sum / count / min / max of what was fed during its time slot; a sliding sum or mean over a span takes the buckets that cover the
// span, the oldest weighted by its overlap. A window younger than its span answers over what it holds. Pure, host-tested
// (test/firmware_viewwindow.cpp); time is a plain seconds counter (monotonic, not the wall clock).
#include <stdint.h>

constexpr int VWIN_B1 = 11, VWIN_B5 = 13, VWIN_BH = 25;

struct VwBucket {
    uint32_t stamp;     // slot number (seconds / resolution) + 1; 0 = empty
    float    sum;       // measurement / wind: sum of values; counter: sum of increases; direction: sum of sin
    float    aux;       // direction: sum of cos
    float    mn, mx;
    uint16_t n;
};
struct VwWindow {
    VwBucket b1[VWIN_B1], b5[VWIN_B5], bh[VWIN_BH];
};
constexpr int VW_WINDOW_BYTES = (int)(sizeof(VwBucket) * (VWIN_B1 + VWIN_B5 + VWIN_BH));

struct VwStat {
    float sum = 0.0f;       // sum (counter: increases)
    float n = 0.0f;         // weighted count
    float mn = 0.0f, mx = 0.0f;
    float aux = 0.0f;       // direction: sum of cos
    bool  any = false;
};

void vwClear(VwWindow& w);
void vwFeed(VwWindow& w, uint32_t nowSec, float v);            // a measurement / wind speed value (min / max kept)
void vwFeedIncrease(VwWindow& w, uint32_t nowSec, float inc);  // a counter's increase (>= 0)
void vwFeedAngle(VwWindow& w, uint32_t nowSec, float deg);     // a direction: sin / cos sums
// The buckets covering the last spanSec (<= 24 h): resolution by span (<= 11 min: 1 min, <= 65 min: 5 min, else 1 h).
VwStat vwSpan(const VwWindow& w, uint32_t nowSec, uint32_t spanSec);
// Mean of the bucket that holds the time ageSec ago (3600 -> 5-min buckets, else 1-h buckets); false = no data there (younger window).
bool vwAgo(const VwWindow& w, uint32_t nowSec, uint32_t ageSec, float& mean);
// Vector mean of a direction over the span (degrees 0..360); false = nothing fed / no net direction.
bool vwAngleMean(const VwStat& s, float& deg);
