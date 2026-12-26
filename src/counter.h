#pragma once
// The counter rule of the views (docs/design/inputs-values-outputs.md, step 4e V3): one reset rule and one calendar for every
// counter-kind value. Pure code, host-tested (test/firmware_counter.cpp).
//
// Reset rule (ctStep): the first reading is the baseline (nothing counted); cur >= last -> the increase is cur - last; cur < last
// -> with a wrap modulus (strikes: 8 bit, 256) cur + wrap - last, else a reset (battery change, meter restart): the increase is
// cur. A source that computes its own increase (radio rain through its filter, the station's rain / sunshine / wind run) feeds
// the increase directly into CounterPeriods (cpAdd) and does not use ctStep, so nothing is counted twice.
#include <stdint.h>
#include <time.h>
#include "rain_stats.h"
#include "views.h"

struct CounterStep { float last = 0; bool have = false; };
// false = baseline (first reading), nothing to count; true = `increase` (>= 0) is valid.
// factor / offset: the value's correction (value_meta.h) when cur is the corrected reading (a board or network counter is
// corrected where it enters the pool: cur = raw x factor + offset). The increases scale with the factor by themselves; the wrap
// modulus counts raw steps, so it is scaled too, and after a reset the counter starts again from its raw zero, which reads
// `offset` - so neither the wrap nor a reset is judged on the corrected number as if it were raw.
inline bool ctStep(CounterStep& s, float cur, uint32_t wrap, float& increase, float factor = 1.0f, float offset = 0.0f)
{
    const bool had = s.have;
    const float old = s.last;
    s.last = cur;
    s.have = true;
    if (!had) return false;
    if (cur >= old) increase = cur - old;
    else if (wrap && factor > 0.0f) increase = cur + (float)wrap * factor - old;
    else increase = cur > offset ? cur - offset : 0.0f;
    return true;
}

// Increases by the local calendar: today / yesterday, ISO week (Monday), month, year, the last increase (UTC), and what was
// collected while the clock was unknown (pending: goes into today at the first known day). Plain aggregate (RTC RAM / NVS).
struct CounterPeriods {
    int32_t ymd;        // local date (yyyymmdd) of `today`; 0 = not known yet
    int32_t prevYmd;    // date of `yesterday`; 0 = unknown
    float   today, yesterday;
    RainPeriods p;      // week / month / year keys and sums
    float   pending;
    int64_t lastEpoch;  // UTC time of the last increase, 0 = unknown
};

// Rolls onto the local date lt: day (yesterday only after exactly one day), week / month / year (rain_stats.h rules), then the
// pending increase goes into today and the periods. A clock that stepped back over midnight stays on today. true = changed.
bool cpRoll(CounterPeriods& c, const struct tm& lt);
// An increase (> 0 counts). clockKnown false: into pending.
void cpAdd(CounterPeriods& c, float inc, bool clockKnown, int64_t epoch);
// Start values typed in (< 0 = keep): the current day / week / month / year totals (cpRoll first).
void cpApplyStart(CounterPeriods& c, float today, float week, float month, float year);
bool cpEqual(const CounterPeriods& a, const CounterPeriods& b);
// The period views of the (rolled) periods: today yesterday week month year last. false = no value (yesterday not the day before today,
// no increase yet for last, another view).
bool cpView(const CounterPeriods& c, ViewId view, float& v);
