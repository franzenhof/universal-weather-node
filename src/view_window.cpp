#include "view_window.h"
#include <math.h>
#include <string.h>

namespace {
constexpr float DEG = 0.017453292519943295f;

VwBucket& slot(VwBucket* b, int n, uint32_t res, uint32_t nowSec)
{
    const uint32_t num = nowSec / res + 1;   // +1: 0 = empty
    VwBucket& x = b[(num - 1) % (uint32_t)n];
    if (x.stamp != num) { x = VwBucket(); x.stamp = num; x.mn = INFINITY; x.mx = -INFINITY; }
    return x;
}
template <class F> void each(VwWindow& w, uint32_t nowSec, F&& f)
{
    f(slot(w.b1, VWIN_B1, 60, nowSec));
    f(slot(w.b5, VWIN_B5, 300, nowSec));
    f(slot(w.bh, VWIN_BH, 3600, nowSec));
}
}

void vwClear(VwWindow& w) { memset(&w, 0, sizeof w); }

void vwFeed(VwWindow& w, uint32_t nowSec, float v)
{
    if (!isfinite(v)) return;
    each(w, nowSec, [&](VwBucket& b) {
        b.sum += v; if (b.n < 0xFFFF) b.n++;
        if (v < b.mn) b.mn = v;
        if (v > b.mx) b.mx = v;
    });
}

void vwFeedIncrease(VwWindow& w, uint32_t nowSec, float inc)
{
    if (!isfinite(inc) || inc < 0.0f) return;
    each(w, nowSec, [&](VwBucket& b) { b.sum += inc; if (b.n < 0xFFFF) b.n++; });
}

void vwFeedAngle(VwWindow& w, uint32_t nowSec, float deg)
{
    if (!isfinite(deg)) return;
    each(w, nowSec, [&](VwBucket& b) { b.sum += sinf(deg * DEG); b.aux += cosf(deg * DEG); if (b.n < 0xFFFF) b.n++; });
}

namespace {
void add(VwStat& s, const VwBucket& b, uint32_t res, uint32_t nowSec, uint32_t spanSec)
{
    if (!b.stamp || !b.n) return;
    const uint64_t bs = (uint64_t)(b.stamp - 1) * res, be = bs + res;
    const uint64_t start = nowSec > spanSec ? (uint64_t)nowSec - spanSec : 0;
    if (bs > nowSec || be <= start) return;   // a stamp from the future (clock restart) or older than the span
    const float w = be - start >= res ? 1.0f : (float)(be - start) / (float)res;
    s.sum += b.sum * w; s.aux += b.aux * w; s.n += (float)b.n * w;
    if (!s.any || b.mn < s.mn) s.mn = b.mn;
    if (!s.any || b.mx > s.mx) s.mx = b.mx;
    s.any = true;
}
}

VwStat vwSpan(const VwWindow& w, uint32_t nowSec, uint32_t spanSec)
{
    VwStat s;
    if (spanSec > 24u * 3600u) spanSec = 24u * 3600u;
    if (spanSec <= 660) for (int i = 0; i < VWIN_B1; i++) add(s, w.b1[i], 60, nowSec, spanSec);
    else if (spanSec <= 3900) for (int i = 0; i < VWIN_B5; i++) add(s, w.b5[i], 300, nowSec, spanSec);
    else for (int i = 0; i < VWIN_BH; i++) add(s, w.bh[i], 3600, nowSec, spanSec);
    return s;
}

bool vwAgo(const VwWindow& w, uint32_t nowSec, uint32_t ageSec, float& mean)
{
    if (ageSec > nowSec) return false;
    const bool five = ageSec <= 3900;
    const uint32_t res = five ? 300 : 3600;
    const VwBucket* b = five ? w.b5 : w.bh;
    const int n = five ? VWIN_B5 : VWIN_BH;
    const uint32_t num = (nowSec - ageSec) / res + 1;
    const VwBucket& x = b[(num - 1) % (uint32_t)n];
    if (x.stamp != num || !x.n) return false;
    mean = x.sum / (float)x.n;
    return true;
}

bool vwAngleMean(const VwStat& s, float& deg)
{
    if (!s.any || (fabsf(s.sum) < 1e-6f && fabsf(s.aux) < 1e-6f)) return false;
    float d = atan2f(s.sum, s.aux) / DEG;
    if (d < 0) d += 360.0f;
    if (d >= 359.995f) d = 0.0f;
    deg = d;
    return true;
}
