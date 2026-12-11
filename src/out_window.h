#pragma once
// One field's window over an upload interval (docs/design/inputs-values-outputs.md, step 4c-2 K18): the weather networks send the
// mean of the cycles since the last upload (temperature, humidity, pressure, rain rate), the highest gust, the circular mean of a
// direction, or the last value (totals, UV, the 10-min wind). The rule per field is out_fields.h ofWindowOf(). 12 bytes; fed once
// per measurement cycle, taken (and cleared) at the upload. Pure code, host-tested (test/firmware_outwindow.cpp).
#include <math.h>
#include <stdint.h>
#include "out_fields.h"

struct FieldWindow {
    float    a = 0, b = 0;      // mean: sum | highest: max | circular: sum sin, sum cos | last: the value
    uint16_t n = 0;             // samples
    uint8_t  mode = OWN_LAST;   // the rule the samples were taken with (a changed rule starts over)
};

inline void fwAdd(FieldWindow& w, uint8_t mode, float v)
{
    if (w.mode != mode) { w = FieldWindow(); w.mode = mode; }
    switch (mode) {
        case OWN_MEAN:   w.a += v; break;
        case OWN_MAX:    w.a = w.n ? (v > w.a ? v : w.a) : v; break;
        case OWN_VECTOR: { const float rad = v * 0.017453292519943295f; w.a += sinf(rad); w.b += cosf(rad); break; }
        default:         w.a = v; break;
    }
    if (w.n < 0xFFFF) w.n++;
}

// The window's value; false = no sample (or no direction: the vectors cancel). Does not clear.
inline bool fwValue(const FieldWindow& w, float& v)
{
    if (!w.n) return false;
    switch (w.mode) {
        case OWN_MEAN: v = w.a / w.n; return true;
        case OWN_VECTOR: {
            if (w.a == 0.0f && w.b == 0.0f) return false;   // no direction vectors summed: unknown
            const int deg = (int)lroundf(atan2f(w.a / w.n, w.b / w.n) * 57.29577951308232f);
            v = (float)((deg % 360 + 360) % 360);
            return true;
        }
        default: v = w.a; return true;
    }
}
inline void fwClear(FieldWindow& w) { w = FieldWindow(); }

// A field with the raw-wind fallback (out_fields.h ofFallbackRef): the primary window holds only what the LATEST cycle delivered (a
// cycle without it clears it), so while the primary value is valid it is the result, as the old code used the 10-min wind whenever
// it was valid at the upload; otherwise the fallback window's own mean / highest / circular mean. Pure, host-tested.
struct FieldWindowFb {
    FieldWindow primary, fallback;
};
inline void fwFeedFb(FieldWindowFb& w, uint8_t fbMode, bool hasPrimary, float primary, bool hasFallback, float fallback)
{
    if (hasPrimary) fwAdd(w.primary, OWN_LAST, primary); else fwClear(w.primary);
    if (hasFallback) fwAdd(w.fallback, fbMode, fallback);
}
inline bool fwValueFb(const FieldWindowFb& w, float& v) { return fwValue(w.primary, v) || fwValue(w.fallback, v); }
inline void fwClearFb(FieldWindowFb& w) { fwClear(w.primary); fwClear(w.fallback); }
