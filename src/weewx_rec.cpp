#include "weewx_rec.h"
#include <cmath>
#include <cstring>

static const float POW10[WX_SCALE_MAX + 1] = { 1.0f, 10.0f, 100.0f, 1000.0f, 10000.0f };

static uint8_t clampScale(uint8_t s) { return s > WX_SCALE_MAX ? WX_SCALE_MAX : s; }

static uint8_t popcount64(uint64_t m)
{
    uint8_t n = 0;
    for (; m; m &= m - 1) n++;
    return n;
}

bool wxIntervalValid(uint8_t minutes)
{
    return minutes == 1 || minutes == 5 || minutes == 10 || minutes == 15;
}

int16_t wxQuantize(float v, uint8_t scale)
{
    const float x = v * POW10[clampScale(scale)];
    if (!(x > (float)WX_RAW_MIN)) return WX_RAW_MIN;   // also NaN (callers filter it before)
    if (x >= (float)WX_RAW_MAX) return WX_RAW_MAX;
    return (int16_t)lroundf(x);
}

float wxValue(int16_t raw, uint8_t scale) { return (float)raw / POW10[clampScale(scale)]; }

static bool wide(WxMask mask) { return (mask.lo >> 32) != 0; }

size_t wxRecHdrSize(uint8_t ib) { return WX_REC_HDR + ((ib & WX_REC_WIDE) ? 4 : 0) + ((ib & WX_REC_FREE) ? 4 : 0); }

size_t wxRecSize(WxMask mask)
{
    return WX_REC_HDR + (wide(mask) ? 4 : 0) + (mask.hi ? 4 : 0) + 2u * popcount64(mask.lo) + 4u * popcount64(mask.hi);
}

static void putU32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t getU32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// The mask of an encoded record; empty with ok = false when hdrLen does not hold the whole header.
static WxMask maskAt(const uint8_t* in, size_t hdrLen, bool& ok)
{
    ok = false;
    if (!in || hdrLen < WX_REC_HDR || hdrLen < wxRecHdrSize(in[4])) return WxMask();
    WxMask m(getU32(in + 5));
    size_t p = WX_REC_HDR;
    if (in[4] & WX_REC_WIDE) { m.lo |= (uint64_t)getU32(in + p) << 32; p += 4; }
    if (in[4] & WX_REC_FREE) m.hi = getU32(in + p);
    ok = true;
    return m;
}

size_t wxRecSizeAt(const uint8_t* hdr, size_t hdrLen)
{
    bool ok;
    const WxMask m = maskAt(hdr, hdrLen, ok);
    if (!ok) return 0;
    // a flag with an empty mask is never written; its size counts the mask all the same
    return wxRecHdrSize(hdr[4]) + 2u * popcount64(m.lo) + 4u * popcount64(m.hi);
}

static void putF32(uint8_t* p, float v) { uint32_t u; memcpy(&u, &v, 4); putU32(p, u); }
static float getF32(const uint8_t* p) { const uint32_t u = getU32(p); float v; memcpy(&v, &u, 4); return v; }

size_t wxRecEncode(const WxRecord& r, uint8_t* out, size_t cap)
{
    const size_t n = wxRecSize(r.mask);
    if (!out || cap < n) return 0;
    const bool w = wide(r.mask), f = r.mask.hi != 0;
    putU32(out, r.ts);
    out[4] = (uint8_t)((r.intervalMin & ~(WX_REC_WIDE | WX_REC_FREE)) | (w ? WX_REC_WIDE : 0) | (f ? WX_REC_FREE : 0));
    putU32(out + 5, (uint32_t)r.mask.lo);
    uint8_t* p = out + WX_REC_HDR;
    if (w) { putU32(p, (uint32_t)(r.mask.lo >> 32)); p += 4; }
    if (f) { putU32(p, r.mask.hi); p += 4; }
    for (uint8_t i = 0; i < WX_FIXED_SLOTS; i++) {
        if (!r.mask.test(i)) continue;
        const uint16_t u = (uint16_t)r.raw[i];
        *p++ = (uint8_t)u;
        *p++ = (uint8_t)(u >> 8);
    }
    for (uint8_t i = 0; i < WX_FREE_SLOTS; i++) {
        if (!(r.mask.hi >> i & 1)) continue;
        putF32(p, r.fx[i]);
        p += 4;
    }
    return n;
}

size_t wxRecDecode(const uint8_t* in, size_t len, WxRecord& r)
{
    bool ok;
    const WxMask mask = maskAt(in, len, ok);
    if (!ok) return 0;
    const size_t n = wxRecSizeAt(in, len);
    if (len < n) return 0;
    r = WxRecord();
    r.ts = getU32(in);
    r.intervalMin = in[4] & ~(WX_REC_WIDE | WX_REC_FREE);
    r.mask = mask;
    const uint8_t* p = in + wxRecHdrSize(in[4]);
    for (uint8_t i = 0; i < WX_FIXED_SLOTS; i++) {
        if (!mask.test(i)) continue;
        r.raw[i] = (int16_t)(uint16_t)(p[0] | p[1] << 8);
        p += 2;
    }
    for (uint8_t i = 0; i < WX_FREE_SLOTS; i++) {
        if (!(mask.hi >> i & 1)) continue;
        r.fx[i] = getF32(p);
        p += 4;
    }
    return n;
}

// ---- builder ----

void WxBuilder::configure(const WxSlotSpec* spec, uint8_t nSlots, uint8_t intervalMin, int8_t gate, WxMask gatedMask)
{
    gate_ = gate >= 0 && gate < WX_SLOTS ? gate : -1;
    gated_ = gate_ >= 0 ? gatedMask : WxMask();
    nSlots_ = spec ? (nSlots > WX_SLOTS ? WX_SLOTS : nSlots) : 0;
    for (uint8_t i = 0; i < WX_SLOTS; i++) spec_[i] = i < nSlots_ ? spec[i] : WxSlotSpec();
    intervalMin_ = wxIntervalValid(intervalMin) ? intervalMin : 0;
    reset();
}

void WxBuilder::clearWindow()
{
    for (Acc& a : acc_) a = Acc();
    end_ = 0;
    any_ = false;
}

void WxBuilder::reset()
{
    clearWindow();
    hasRef_ = WxMask();
    lastT_ = lastEmitted_ = 0;
}

bool WxBuilder::finish(WxRecord& out)
{
    const uint32_t end = end_;
    WxRecord r;
    r.ts = end;
    r.intervalMin = intervalMin_;
    for (uint8_t i = 0; i < nSlots_; i++) {
        const Acc& a = acc_[i];
        if (!a.n) continue;
        const uint8_t sc = spec_[i].scale;
        float v;
        switch (spec_[i].rule) {
            case WXR_MEAN: v = a.a / a.n; break;
            case WXR_VECTOR: {
                // the unit vectors cancel (0 and 180): no direction. Relative to n, as
                // sinf(pi) is not exactly 0.
                if (sqrtf(a.a * a.a + a.b * a.b) < 1e-3f * a.n) continue;
                v = atan2f(a.a, a.b) * 57.29577951308232f;
                if (v < 0) v += 360.0f;
                // 359.97 rounds to 360 at scale 0: that is north = 0 (a free slot: written with up to 2 decimals)
                if (wxIsFreeSlot(i) ? v >= 359.995f : wxQuantize(v, sc) >= wxQuantize(360.0f, sc)) v = 0;
                break;
            }
            default: v = a.a; break;   // max, min, counter sum
        }
        if (wxIsFreeSlot(i)) r.fx[i - WX_FIXED_SLOTS] = v;
        else r.raw[i] = wxQuantize(v, sc);
        r.mask.set(i);
    }
    clearWindow();
    if (!r.mask.any() || end <= lastEmitted_) return false;   // no value left (only cancelled directions)
    lastEmitted_ = end;
    out = r;
    return true;
}

bool WxBuilder::feed(uint32_t unixSec, WxMask present, const float* values, WxRecord& out)
{
    if (!intervalMin_ || !values) return false;
    const uint32_t len = (uint32_t)intervalMin_ * 60u;
    // (end - len, end]: a sample on a boundary closes the interval ending there
    const uint32_t end = (uint32_t)(((uint64_t)unixSec + len - 1) / len * len);

    bool done = false;
    // clock went back into an earlier interval: drop the open one. A step back within the
    // same interval (a small NTP correction) keeps what was collected.
    if (any_ && unixSec < lastT_ && end < end_) clearWindow();
    else if (any_ && end > end_) done = finish(out);     // a later interval starts: close this one
    lastT_ = unixSec;
    if (!any_) end_ = end;

    // the gate counter rose in this cycle (before the counter slot takes the sample as its new reference)
    bool gateRose = false;
    if (gate_ >= 0 && gate_ < nSlots_ && present.test((uint8_t)gate_) && std::isfinite(values[gate_]) && hasRef_.test((uint8_t)gate_))
        gateRose = wxCounterIncrease(ref_[gate_], values[gate_], spec_[gate_].wrap) > 0;

    for (uint8_t i = 0; i < nSlots_; i++) {
        if (!present.test(i)) continue;
        const float v = values[i];
        if (!std::isfinite(v)) continue;
        if (gated_.test(i) && !gateRose) continue;
        Acc& a = acc_[i];
        switch (spec_[i].rule) {
            case WXR_MEAN: a.a += v; break;
            case WXR_MAX:  a.a = a.n ? (v > a.a ? v : a.a) : v; break;
            case WXR_MIN:  a.a = a.n ? (v < a.a ? v : a.a) : v; break;
            case WXR_VECTOR: {
                const float rad = v * 0.017453292519943295f;
                a.a += sinf(rad);
                a.b += cosf(rad);
                break;
            }
            case WXR_COUNTER_SUM: {
                if (hasRef_.test(i)) a.a += wxCounterIncrease(ref_[i], v, spec_[i].wrap);
                hasRef_.set(i);
                ref_[i] = v;
                break;
            }
            default: break;
        }
        if (a.n < 0xFFFF) a.n++;
        any_ = true;
    }
    return done;
}

bool WxBuilder::closeDue(uint32_t unixSec, WxRecord& out)
{
    if (!intervalMin_ || !any_ || unixSec < end_ + WX_CLOSE_LATE_S) return false;
    return finish(out);
}

// ---- ring ----

void WxRing::attach(uint8_t* buf, size_t cap)
{
    buf_ = buf;
    cap_ = buf ? cap : 0;
    head_ = used_ = count_ = 0;
    newest_ = dropped_ = 0;
}

void WxRing::readAt(size_t off, void* dst, size_t n) const
{
    off %= cap_;
    const size_t first = n < cap_ - off ? n : cap_ - off;
    memcpy(dst, buf_ + off, first);
    if (n > first) memcpy((uint8_t*)dst + first, buf_, n - first);
}

void WxRing::writeAt(size_t off, const void* src, size_t n)
{
    off %= cap_;
    const size_t first = n < cap_ - off ? n : cap_ - off;
    memcpy(buf_ + off, src, first);
    if (n > first) memcpy(buf_, (const uint8_t*)src + first, n - first);
}

size_t WxRing::sizeAt(size_t off) const
{
    uint8_t hdr[WX_REC_HDR_MAX];
    readAt(off, hdr, WX_REC_HDR);
    const size_t h = wxRecHdrSize(hdr[4]);
    // the further masks only where they are: a short record may end the ring's data
    if (h > WX_REC_HDR) readAt(off + WX_REC_HDR, hdr + WX_REC_HDR, h - WX_REC_HDR);
    return wxRecSizeAt(hdr, h);
}

uint32_t WxRing::oldestTs() const
{
    if (!count_) return 0;
    uint8_t ts[4];
    readAt(head_, ts, 4);
    return getU32(ts);
}

void WxRing::dropOldest()
{
    if (!count_) return;
    const size_t n = sizeAt(head_);
    head_ = (head_ + n) % cap_;
    used_ -= n;
    count_--;
    if (!count_) head_ = used_ = 0;
}

bool WxRing::append(const WxRecord& r)
{
    if (!buf_) return false;
    if (count_ && r.ts <= newest_) return false;
    uint8_t tmp[WX_REC_MAX];
    const size_t n = wxRecEncode(r, tmp, sizeof tmp);
    if (!n || n > cap_) return false;
    while (cap_ - used_ < n) { dropOldest(); dropped_++; }
    writeAt(head_ + used_, tmp, n);
    used_ += n;
    count_++;
    newest_ = r.ts;
    return true;
}

size_t WxRing::readSince(uint32_t sinceTs, size_t maxRecords, Visit fn, void* ctx) const
{
    if (!fn || !count_ || sinceTs >= newest_) return 0;   // the common live case: nothing new
    size_t sent = 0, off = head_;
    uint8_t tmp[WX_REC_MAX];
    for (size_t i = 0; i < count_ && sent < maxRecords; i++) {
        const size_t n = sizeAt(off);
        uint8_t ts[4];
        readAt(off, ts, 4);
        if (getU32(ts) > sinceTs) {
            readAt(off, tmp, n);
            WxRecord r;
            wxRecDecode(tmp, n, r);
            sent++;
            if (!fn(r, ctx)) break;
        }
        off += n;
    }
    return sent;
}
