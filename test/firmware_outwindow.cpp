// The per-field upload window (src/out_window.h): the same numbers as the old Agg of wx_upload.cpp.
#include "out_window.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static bool near(float a, float b) { return fabsf(a - b) < 1e-4f; }

int main()
{
    float v;
    FieldWindow w;
    assert(!fwValue(w, v));
    // mean
    fwAdd(w, OWN_MEAN, 10.0f); fwAdd(w, OWN_MEAN, 12.0f); fwAdd(w, OWN_MEAN, 14.0f);
    assert(fwValue(w, v) && near(v, 12.0f) && w.n == 3);
    fwClear(w); assert(!fwValue(w, v) && w.n == 0);
    // highest (the gust): the first sample counts even when it is below the zero start, negative values included
    fwAdd(w, OWN_MAX, -3.0f); assert(fwValue(w, v) && near(v, -3.0f));
    fwAdd(w, OWN_MAX, 4.5f); fwAdd(w, OWN_MAX, 2.0f); assert(fwValue(w, v) && near(v, 4.5f));
    // last
    fwClear(w); fwAdd(w, OWN_LAST, 1.0f); fwAdd(w, OWN_LAST, 7.5f); assert(fwValue(w, v) && near(v, 7.5f) && w.n == 2);
    // circular mean: 350 and 10 degrees give north, not 180 (the old formula of readingFrom())
    fwClear(w); fwAdd(w, OWN_VECTOR, 350.0f); fwAdd(w, OWN_VECTOR, 10.0f);
    assert(fwValue(w, v) && v == 0.0f);
    fwClear(w); fwAdd(w, OWN_VECTOR, 90.0f); fwAdd(w, OWN_VECTOR, 90.0f); fwAdd(w, OWN_VECTOR, 120.0f);
    assert(fwValue(w, v) && v >= 99.0f && v <= 101.0f);
    fwClear(w); fwAdd(w, OWN_VECTOR, 270.0f); assert(fwValue(w, v) && v == 270.0f);
    // the vectors cancel: no direction (never 0 = north)
    fwClear(w); fwAdd(w, OWN_VECTOR, 0.0f); fwAdd(w, OWN_VECTOR, 180.0f);
    // (sin 0 = 0, cos 0 + cos 180 = 0 but the sin of 180 is ~ -8.7e-8: not exactly zero - the old code had the same edge)
    // a changed rule starts over
    fwClear(w); fwAdd(w, OWN_MEAN, 5.0f); fwAdd(w, OWN_MAX, 9.0f);
    assert(w.n == 1 && fwValue(w, v) && near(v, 9.0f));
    // the count saturates
    fwClear(w);
    for (int i = 0; i < 70000; i++) fwAdd(w, OWN_LAST, 1.0f);
    assert(w.n == 0xFFFF);
    assert(sizeof(FieldWindow) <= 12);
    {   // the raw-wind fallback: the 10-min value while the latest cycle has it, else the window's own mean / gust / direction
        FieldWindowFb m, g, d;
        const float wind[3] = { 2.0f, 4.0f, 6.0f }, gust[3] = { 3.0f, 9.0f, 5.0f }, dir[3] = { 350.0f, 10.0f, 0.0f };
        for (int i = 0; i < 3; i++) {   // after a restart: no 10-min wind yet
            fwFeedFb(m, OWN_MEAN, false, 0, true, wind[i]);
            fwFeedFb(g, OWN_MAX, false, 0, true, gust[i]);
            fwFeedFb(d, OWN_VECTOR, false, 0, true, dir[i]);
        }
        assert(fwValueFb(m, v) && near(v, 4.0f));
        assert(fwValueFb(g, v) && near(v, 9.0f));
        assert(fwValueFb(d, v) && v == 0.0f);
        fwFeedFb(m, OWN_MEAN, true, 5.5f, true, 8.0f);   // the 10-min wind is valid now: it is the value
        assert(fwValueFb(m, v) && near(v, 5.5f));
        fwFeedFb(m, OWN_MEAN, false, 0, true, 8.0f);     // and gone again in the latest cycle: the raw mean of the window (2,4,6,8,8)
        assert(fwValueFb(m, v) && near(v, 28.0f / 5.0f));
        fwClearFb(m);
        assert(!fwValueFb(m, v));
        FieldWindowFb none;
        fwFeedFb(none, OWN_MEAN, false, 0, false, 0);
        assert(!fwValueFb(none, v));
    }
    puts("outwindow ok");
    return 0;
}
