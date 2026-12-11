// The sliding window ring of the views (src/view_window.h), step 4e V6.
#include <cassert>
#include <cmath>
#include <cstdio>
#include "view_window.h"

static bool near(float a, float b, float e = 0.01f) { return std::fabs(a - b) < e; }

int main()
{
    assert(VW_WINDOW_BYTES == (int)sizeof(VwWindow) && sizeof(VwWindow) < 1300);
    // a measurement fed once a minute for 70 minutes: value = minute number
    {
        VwWindow w;
        vwClear(w);
        for (uint32_t m = 0; m < 70; m++) vwFeed(w, 1000 + m * 60, (float)m);
        const uint32_t now = 1000 + 69 * 60;
        VwStat s = vwSpan(w, now, 600);   // the last 10 minutes: minutes 59..69 (the 59 one half weighted: it ends 60 s after the span start... )
        assert(s.any && s.mx == 69.0f && s.mn >= 58.0f && s.mn <= 60.0f);
        assert(near(s.sum / s.n, 64.5f, 1.0f));
        s = vwSpan(w, now, 3600);         // 5-min buckets
        assert(s.any && near(s.sum / s.n, 39.5f, 2.0f) && s.mx == 69.0f && s.mn >= 8.0f);
        s = vwSpan(w, now, 86400);        // a window younger than its span holds what it has
        assert(s.any && s.mn == 0.0f && s.mx == 69.0f && near(s.sum / s.n, 34.5f, 1.0f));
        float ago;
        assert(vwAgo(w, now, 3600, ago) && near(ago, 9.0f, 3.0f));   // the bucket an hour ago
        assert(!vwAgo(w, now, 10800, ago));                          // nothing three hours back
    }
    // a counter: increases summed
    {
        VwWindow w;
        vwClear(w);
        for (uint32_t m = 0; m < 30; m++) vwFeedIncrease(w, 500 + m * 60, 0.2f);
        const uint32_t now = 500 + 29 * 60;
        assert(near(vwSpan(w, now, 3600).sum, 6.0f, 0.001f));
        assert(near(vwSpan(w, now, 600).sum, 2.2f, 0.45f));
        vwFeedIncrease(w, now, -1.0f);   // never negative
        assert(near(vwSpan(w, now, 3600).sum, 6.0f, 0.001f));
    }
    // a direction: the vector mean of 350 and 10 is 0 (not 180)
    {
        VwWindow w;
        vwClear(w);
        vwFeedAngle(w, 100, 350.0f);
        vwFeedAngle(w, 110, 10.0f);
        float d;
        assert(vwAngleMean(vwSpan(w, 120, 600), d) && (d < 0.5f || d > 359.5f));
        VwWindow e;
        vwClear(e);
        assert(!vwAngleMean(vwSpan(e, 120, 600), d));
        vwFeedAngle(e, 10, 90.0f);
        vwFeedAngle(e, 11, 270.0f);
        assert(!vwAngleMean(vwSpan(e, 12, 600), d));   // opposite: no net direction
    }
    // old buckets expire: a ring slot reused after the ring length
    {
        VwWindow w;
        vwClear(w);
        vwFeed(w, 0, 5.0f);
        vwFeed(w, 20 * 60, 7.0f);
        const VwStat s = vwSpan(w, 20 * 60, 600);
        assert(s.any && s.mn == 7.0f && s.mx == 7.0f);
        assert(!vwSpan(w, 100 * 3600, 3600).any);      // all of it is older than the span
    }
    printf("viewwindow ok\n");
    return 0;
}
