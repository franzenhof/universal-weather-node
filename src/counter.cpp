#include "counter.h"
#include "time_source.h"
#include <math.h>

bool cpRoll(CounterPeriods& c, const struct tm& lt)
{
    const int32_t ymd = rainYmd(lt);
    if (ymdSteppedBack(ymd, c.ymd)) return false;
    bool changed = rainPeriodsRoll(c.p, lt);
    if (c.ymd != ymd) {
        if (c.ymd != 0) {
            if (rainYmdDayNumber(ymd) - rainYmdDayNumber(c.ymd) == 1) { c.prevYmd = c.ymd; c.yesterday = c.today; }
            else { c.prevYmd = 0; c.yesterday = 0.0f; }
            c.today = 0.0f;
        }
        c.ymd = ymd;
        changed = true;
    }
    if (c.pending != 0.0f) {
        if (c.pending > 0.0f) { c.today += c.pending; rainPeriodsAdd(c.p, c.pending); }
        c.pending = 0.0f;
        changed = true;
    }
    return changed;
}

void cpAdd(CounterPeriods& c, float inc, bool clockKnown, int64_t epoch)
{
    if (!(inc > 0.0f) || !isfinite(inc)) return;
    if (!clockKnown) { c.pending += inc; return; }
    c.today += inc;
    c.lastEpoch = epoch;
    rainPeriodsAdd(c.p, inc);
}

void cpApplyStart(CounterPeriods& c, float today, float week, float month, float year)
{
    if (today >= 0.0f) c.today = today;
    rainPeriodsApplyStart(c.p, week, month, year);
}

bool cpView(const CounterPeriods& c, ViewId view, float& v)
{
    switch (view) {
        case VW_TODAY: v = c.today; return true;
        case VW_YESTERDAY:
            if (c.prevYmd == 0 || c.ymd == 0 || rainYmdDayNumber(c.ymd) - rainYmdDayNumber(c.prevYmd) != 1) return false;
            v = c.yesterday;
            return true;
        case VW_WEEK: v = c.p.weekMm; return true;
        case VW_MONTH: v = c.p.monthMm; return true;
        case VW_YEAR: v = c.p.yearMm; return true;
        case VW_LAST: if (c.lastEpoch <= 0) return false; v = (float)c.lastEpoch; return true;
        default: return false;
    }
}

bool cpEqual(const CounterPeriods& a, const CounterPeriods& b)
{
    return a.ymd == b.ymd && a.prevYmd == b.prevYmd && a.today == b.today && a.yesterday == b.yesterday &&
           rainPeriodsEqual(a.p, b.p) && a.pending == b.pending && a.lastEpoch == b.lastEpoch;
}
