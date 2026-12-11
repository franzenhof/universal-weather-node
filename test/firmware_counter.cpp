// The counter rule and calendar (src/counter.h, counter.cpp), step 4e V3.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <ctime>
#include "counter.h"

static bool near(float a, float b) { return std::fabs(a - b) < 0.001f; }
static struct tm tmAt(int y, int mo, int d)
{
    struct tm t = {};
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d; t.tm_hour = 12;
    time_t tt = timegm(&t);
    struct tm r; gmtime_r(&tt, &r);
    return r;
}

int main()
{
    // reset rule
    {
        CounterStep s;
        float inc = -1;
        assert(!ctStep(s, 100, 0, inc));                       // first reading = baseline
        assert(ctStep(s, 103, 0, inc) && inc == 3);
        assert(ctStep(s, 103, 0, inc) && inc == 0);
        assert(ctStep(s, 5, 0, inc) && inc == 5);              // reset to a lower value: the increase is the new reading
        assert(ctStep(s, 0, 0, inc) && inc == 0);              // reset to 0
        assert(ctStep(s, 2, 0, inc) && inc == 2);
        CounterStep w;
        assert(!ctStep(w, 255, 256, inc));
        assert(ctStep(w, 3, 256, inc) && inc == 4);            // wrap 255 -> 3
        CounterStep r;                                         // restore after a restart: the baseline from the store counts the rise
        r.last = 50; r.have = true;
        assert(ctStep(r, 57, 0, inc) && inc == 7);
    }
    // calendar: day, yesterday, week, month, year
    {
        CounterPeriods c = {};
        struct tm d = tmAt(2026, 12, 8);                       // Tuesday
        cpAdd(c, 1.0f, false, 0);                              // clock unknown: pending
        assert(near(c.pending, 1.0f) && c.today == 0.0f);
        assert(cpRoll(c, d));                                  // first known day: pending goes into today
        assert(c.pending == 0.0f && near(c.today, 1.0f) && near(c.p.weekMm, 1.0f) && near(c.p.yearMm, 1.0f) && c.ymd == 20261208);
        cpAdd(c, 2.0f, true, 1000);
        assert(near(c.today, 3.0f) && c.lastEpoch == 1000 && near(c.p.monthMm, 3.0f));
        cpAdd(c, -1.0f, true, 2000); cpAdd(c, 0.0f, true, 2000);   // nothing
        assert(c.lastEpoch == 1000 && near(c.today, 3.0f));
        assert(!cpRoll(c, d));                                 // same day: nothing
        d = tmAt(2026, 12, 9);
        assert(cpRoll(c, d) && c.today == 0.0f && near(c.yesterday, 3.0f) && c.prevYmd == 20261208 && near(c.p.weekMm, 3.0f));
        d = tmAt(2026, 12, 14);                                // Monday: a new ISO week, a gap of five days: yesterday unknown
        cpAdd(c, 1.0f, true, 3000);
        assert(cpRoll(c, d) && c.yesterday == 0.0f && c.prevYmd == 0 && c.p.weekMm == 0.0f && near(c.p.monthMm, 4.0f));
        d = tmAt(2026, 12, 31);
        cpRoll(c, d); cpAdd(c, 1.0f, true, 4000);
        d = tmAt(2027, 1, 1);                                  // Friday: the ISO week of 28 Dec continues, month and year start
        assert(cpRoll(c, d) && c.p.monthMm == 0.0f && c.p.yearMm == 0.0f && near(c.yesterday, 1.0f) && c.p.weekKey == 202653);
        // clock stepped back over midnight: stays on today
        d = tmAt(2026, 12, 31);
        assert(!cpRoll(c, d) && c.ymd == 20270101);
        // start values
        d = tmAt(2027, 1, 1);
        cpApplyStart(c, 2.0f, -1.0f, 7.0f, 70.0f);
        assert(near(c.today, 2.0f) && near(c.p.monthMm, 7.0f) && near(c.p.yearMm, 70.0f));
        CounterPeriods e = c;
        assert(cpEqual(c, e));
        e.pending = 1.0f;
        assert(!cpEqual(c, e));
    }
    printf("counter ok\n");
    return 0;
}
