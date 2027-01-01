// WeeWX archive records (src/weewx_rec.cpp): clock-aligned intervals (end = timestamp,
// (end - L, end] like WeeWX), the rules (mean, max, min, vector, counter sum with reset),
// absent slots, empty intervals, clock going back, int16 saturation, the encoding, and
// the RAM ring (wrap with drop count, readSince at the edges, detach).
#include "weewx_rec.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static const uint32_t T0 = 1765540800;   // 2025-12-12 12:00:00 UTC, a multiple of 15 min

enum { S_TEMP, S_GUST, S_DIST, S_DIR, S_RAIN };
static const WxSlotSpec SPEC[] = {
    { WXR_MEAN, 1, 0 },          // temperature, 0.1
    { WXR_MAX, 1, 0 },           // gust
    { WXR_MIN, 0, 0 },           // lightning distance
    { WXR_VECTOR, 0, 0 },        // wind direction
    { WXR_COUNTER_SUM, 2, 0 },   // rain total, 0.01 mm
};

// Feed one slot only.
static bool feed1(WxBuilder& b, uint32_t t, uint8_t slot, float v, WxRecord& out)
{
    float vals[WX_SLOTS] = {};
    vals[slot] = v;
    return b.feed(t, wxBit(slot), vals, out);
}

static bool has(const WxRecord& r, uint8_t slot) { return r.mask.test(slot); }

static std::vector<uint32_t> collect(const WxRing& ring, uint32_t since, size_t max)
{
    std::vector<uint32_t> ts;
    ring.readSince(since, max, [](const WxRecord& r, void* c) {
        static_cast<std::vector<uint32_t>*>(c)->push_back(r.ts);
        return true;
    }, &ts);
    return ts;
}

static WxRecord rec(uint32_t ts, WxMask mask)
{
    WxRecord r;
    r.ts = ts;
    r.intervalMin = 5;
    r.mask = mask;
    for (uint8_t i = 0; i < WX_FIXED_SLOTS; i++) if (mask.test(i)) r.raw[i] = (int16_t)(i * 100 + (ts & 0xFF));
    for (uint8_t i = 0; i < WX_FREE_SLOTS; i++) if (mask.test((uint8_t)(WX_FIXED_SLOTS + i))) r.fx[i] = (float)ts + 0.25f * i;
    return r;
}

int main()
{
    WxRecord out;

    // ---- intervals ----
    assert(wxIntervalValid(1) && wxIntervalValid(5) && wxIntervalValid(10) && wxIntervalValid(15));
    assert(!wxIntervalValid(0) && !wxIntervalValid(2) && !wxIntervalValid(30));
    {
        WxBuilder b;
        b.configure(SPEC, 5, 7);                                   // invalid: idle
        assert(b.intervalMin() == 0 && !feed1(b, T0 + 1, S_TEMP, 1, out) && b.openEnd() == 0);
    }

    // ---- alignment for 1 / 5 / 10 / 15 min, incl. a sample exactly on a boundary ----
    const uint8_t lens[] = { 1, 5, 10, 15 };
    for (uint8_t m : lens) {
        const uint32_t L = m * 60u;
        WxBuilder b;
        b.configure(SPEC, 5, m);
        assert(!feed1(b, T0 + 1, S_TEMP, 10, out) && b.openEnd() == T0 + L);   // just after 12:00
        assert(!feed1(b, T0 + L, S_TEMP, 20, out));                            // on the boundary: still this interval
        assert(feed1(b, T0 + L + 1, S_TEMP, 99, out));                         // next interval closes it
        assert(out.ts == T0 + L && out.intervalMin == m && out.mask == 1u << S_TEMP && out.raw[S_TEMP] == 150);
        assert(b.openEnd() == T0 + 2 * L);
        // a sample in the middle: end at the next multiple of L
        assert(feed1(b, T0 + 2 * L + L / 2, S_TEMP, 1, out) && out.ts == T0 + 2 * L && out.raw[S_TEMP] == 990);
        assert(b.openEnd() == T0 + 3 * L);
    }

    // ---- closed by the clock between the cycles (GitHub #13: a 300 s cycle made every record late) ----
    {
        const uint32_t L = 300;
        WxBuilder b;
        b.configure(SPEC, 5, 5);
        assert(!b.closeDue(T0 + L + WX_CLOSE_LATE_S, out));                      // nothing open
        assert(!feed1(b, T0 + 178, S_TEMP, 10, out));                            // a cycle at x2:58
        assert(!b.closeDue(T0 + L + WX_CLOSE_LATE_S - 1, out));                  // not yet
        assert(b.closeDue(T0 + L + WX_CLOSE_LATE_S, out) && out.ts == T0 + L && out.raw[S_TEMP] == 100);
        assert(b.openEnd() == 0 && !b.closeDue(T0 + L + 60, out));               // closed once
        assert(!feed1(b, T0 + L + 178, S_TEMP, 20, out));                        // the next cycle opens the next interval, emits nothing
        assert(b.openEnd() == T0 + 2 * L);
        assert(feed1(b, T0 + 2 * L + 5, S_TEMP, 30, out) && out.ts == T0 + 2 * L);   // a cycle still closes it as before
        // a late sample of the interval already closed by the clock: never a second record for it
        WxBuilder c;
        c.configure(SPEC, 5, 5);
        assert(!feed1(c, T0 + 100, S_TEMP, 10, out) && c.closeDue(T0 + L + 30, out));
        assert(!feed1(c, T0 + 200, S_TEMP, 11, out) && !c.closeDue(T0 + L + 40, out));
    }

    // ---- the rules ----
    {
        WxBuilder b;
        b.configure(SPEC, 5, 5);
        const uint32_t base = T0;
        float v[WX_SLOTS] = {};
        const uint32_t all = 0x1F;
        // three cycles in (12:00, 12:05]
        v[S_TEMP] = 10.0f; v[S_GUST] = 3.0f; v[S_DIST] = 12; v[S_DIR] = 350; v[S_RAIN] = 100.00f;   // rain: reference only
        assert(!b.feed(base + 60, all, v, out));
        v[S_TEMP] = 11.0f; v[S_GUST] = 7.5f; v[S_DIST] = 5;  v[S_DIR] = 10;  v[S_RAIN] = 100.30f;
        assert(!b.feed(base + 120, all, v, out));
        v[S_TEMP] = 12.5f; v[S_GUST] = 4.0f; v[S_DIST] = 9;  v[S_DIR] = 0;   v[S_RAIN] = 100.50f;
        assert(!b.feed(base + 300, all, v, out));
        // next interval: rain counter reset to 0.2 (counts 0.2), temperature only for the rest
        v[S_TEMP] = 20; v[S_RAIN] = 0.20f;
        assert(b.feed(base + 360, (1u << S_TEMP) | (1u << S_RAIN), v, out));
        assert(out.ts == base + 300 && out.mask == all);
        assert(out.raw[S_TEMP] == 112);                            // (10 + 11 + 12.5) / 3 = 11.17
        assert(out.raw[S_GUST] == 75);                             // max
        assert(out.raw[S_DIST] == 5);                              // nearest
        assert(out.raw[S_DIR] == 0);                               // 350 / 10 / 0 around north, not 120
        assert(out.raw[S_RAIN] == 50);                             // 0.30 + 0.20, the first only set the reference
        // close the second interval: rain after reset = new value (0.2), reference kept across the boundary
        v[S_RAIN] = 0.25f;
        assert(!b.feed(base + 400, 1u << S_RAIN, v, out));
        assert(b.feed(base + 601, 1u << S_TEMP, v, out));
        assert(out.ts == base + 600 && out.mask == ((1u << S_TEMP) | (1u << S_RAIN)));   // gust, dist, dir absent
        assert(out.raw[S_TEMP] == 200 && out.raw[S_RAIN] == 25);  // 0.20 (reset) + 0.05
        // third interval: no rain sample = rain absent (not 0)
        assert(feed1(b, base + 901, S_TEMP, 1, out) && out.ts == base + 900 && !has(out, S_RAIN));
        // rain sample without an increase: present with 0
        assert(!feed1(b, base + 1000, S_RAIN, 0.25f, out));
        assert(feed1(b, base + 1201, S_TEMP, 1, out) && has(out, S_RAIN) && out.raw[S_RAIN] == 0);
    }
    {
        // vector mean that cancels (0 and 180): direction absent
        WxBuilder b;
        b.configure(SPEC, 5, 1);
        feed1(b, T0 + 10, S_DIR, 0, out);
        feed1(b, T0 + 20, S_DIR, 180, out);
        assert(!feed1(b, T0 + 70, S_TEMP, 1, out));               // nothing left in the interval: no record
        // 359.9 at scale 0 is north = 0, never 360
        feed1(b, T0 + 80, S_DIR, 359.9f, out);
        assert(feed1(b, T0 + 130, S_TEMP, 1, out) && out.raw[S_DIR] == 0);
        // east-ish mean
        feed1(b, T0 + 140, S_DIR, 80, out);
        feed1(b, T0 + 150, S_DIR, 100, out);
        assert(feed1(b, T0 + 190, S_TEMP, 1, out) && out.raw[S_DIR] == 90);
    }

    // ---- empty interval = no record; absent / non-finite values ----
    {
        WxBuilder b;
        b.configure(SPEC, 5, 5);
        float v[WX_SLOTS] = {};
        assert(!feed1(b, T0 + 10, S_TEMP, 5, out));
        // skip 12:05-12:15 entirely: one record for 12:05, none for 12:10 and 12:15
        assert(feed1(b, T0 + 1000, S_TEMP, 6, out) && out.ts == T0 + 300);
        assert(feed1(b, T0 + 1300, S_TEMP, 7, out) && out.ts == T0 + 1200);
        assert(!b.feed(T0 + 1400, 0, v, out));                     // a cycle without values: same interval
        assert(b.feed(T0 + 1600, 0, v, out) && out.ts == T0 + 1500 && out.raw[S_TEMP] == 70);   // still closes it
        v[S_TEMP] = NAN;
        assert(!b.feed(T0 + 1700, 1u << S_TEMP, v, out));          // NaN = absent
        assert(!feed1(b, T0 + 1900, S_TEMP, 2, out));              // (1500, 1800] had no values: no record
        assert(feed1(b, T0 + 2200, S_TEMP, 3, out) && out.ts == T0 + 2100 && out.raw[S_TEMP] == 20);
        // slots beyond nSlots are ignored
        b.configure(SPEC, 2, 5);
        float w[WX_SLOTS] = {}; w[0] = 1; w[S_DIR] = 90;
        b.feed(T0 + 10, 0xFFFFFFFFu, w, out);
        assert(b.feed(T0 + 310, 1, w, out) && out.mask == ((1u << S_TEMP) | (1u << S_GUST)));
    }

    // ---- time going backwards ----
    {
        WxBuilder b;
        b.configure(SPEC, 5, 5);
        assert(!feed1(b, T0 + 100, S_TEMP, 10, out));
        assert(feed1(b, T0 + 400, S_TEMP, 20, out) && out.ts == T0 + 300);   // 12:05 emitted
        assert(!feed1(b, T0 + 200, S_TEMP, 30, out));              // back into 12:05: the open 12:10 is dropped
        assert(b.openEnd() == T0 + 300);
        assert(!feed1(b, T0 + 500, S_TEMP, 40, out));              // closes 12:05 again: not emitted twice
        assert(feed1(b, T0 + 610, S_TEMP, 50, out) && out.ts == T0 + 600 && out.raw[S_TEMP] == 400);   // only the 40
        assert(b.lastEmitted() == T0 + 600);
        // back within the same interval (small NTP correction) keeps what was collected
        assert(!feed1(b, T0 + 700, S_TEMP, 60, out));
        assert(!feed1(b, T0 + 650, S_TEMP, 70, out));
        assert(feed1(b, T0 + 901, S_TEMP, 0, out) && out.ts == T0 + 900 && out.raw[S_TEMP] == 600);   // 50 (T0+610), 60, 70
        // changing the interval resets the builder (counter reference too)
        b.configure(SPEC, 5, 10);
        assert(b.lastEmitted() == 0 && b.openEnd() == 0 && b.intervalMin() == 10);
    }

    // ---- counter with a wrap modulus (the 8-bit strike counter) ----
    {
        const WxSlotSpec spec[] = { { WXR_COUNTER_SUM, 0, 256 }, { WXR_COUNTER_SUM, 2, 0 } };   // strikes, rain (no wrap)
        WxBuilder b;
        b.configure(spec, 2, 1);
        float v[WX_SLOTS] = {};
        v[0] = 250; v[1] = 5.0f;
        assert(!b.feed(T0 + 1, 0x3, v, out));                     // references only
        v[0] = 255; v[1] = 5.5f;
        assert(!b.feed(T0 + 20, 0x3, v, out));                    // +5, +0.5
        v[0] = 3; v[1] = 0.2f;
        assert(!b.feed(T0 + 40, 0x3, v, out));                    // strikes wrap 255 -> 3: +4; rain lower = reset: +0.2
        assert(feed1(b, T0 + 61, 2, 0, out) && out.ts == T0 + 60);
        assert(out.raw[0] == 9 && out.raw[1] == 70);              // 5 + 4 strikes; 0.5 + 0.2 mm
        v[0] = 3; v[1] = 0.2f;
        assert(!b.feed(T0 + 70, 0x3, v, out));                    // unchanged: +0
        assert(feed1(b, T0 + 121, 2, 0, out) && out.raw[0] == 0 && out.raw[1] == 0);
    }

    // ---- quantize / saturation ----
    assert(wxQuantize(12.34f, 1) == 123 && wxQuantize(-12.36f, 1) == -124 && wxQuantize(0.004f, 2) == 0);
    assert(wxQuantize(5000.0f, 1) == 32767 && wxQuantize(-5000.0f, 1) == -32767);   // never INT16_MIN
    assert(wxQuantize(1e30f, 4) == 32767 && wxQuantize(-1e30f, 0) == -32767);
    assert(wxQuantize(3.0f, 9) == 30000);                          // scale clamped to 4
    assert(std::fabs(wxValue(1013, 1) - 101.3f) < 1e-4f && wxValue(-5, 0) == -5.0f);
    {
        const WxSlotSpec big[] = { { WXR_MEAN, 2, 0 } };
        WxBuilder b;
        b.configure(big, 1, 1);
        feed1(b, T0 + 1, 0, 1013.25f, out);
        assert(feed1(b, T0 + 61, 0, 0, out) && out.raw[0] == 32767);
    }

    // ---- encode / decode ----
    {
        // the short form (slots 0-31 only) is the format before the slots grew to 64: byte for byte
        assert(wxRecSize(0) == 9 && wxRecSize(0xFFFFFFFFu) == 73 && wxRecSize(WxMask(~0ull, ~0u)) == WX_REC_MAX && WX_REC_MAX == 273);
        WxRecord r;
        r.ts = 0xA1B2C3D4u; r.intervalMin = 15; r.mask = 0x80000005u;
        r.raw[0] = -1; r.raw[2] = 32767; r.raw[31] = -32767; r.raw[1] = 99;   // raw[1] not in the mask
        uint8_t b[WX_REC_MAX];
        assert(wxRecEncode(r, b, 14) == 0);                        // too small
        assert(wxRecEncode(r, b, sizeof b) == 15);
        assert(b[0] == 0xD4 && b[3] == 0xA1 && b[4] == 15 && b[5] == 0x05 && b[8] == 0x80);   // little endian
        assert(b[9] == 0xFF && b[10] == 0xFF && b[11] == 0xFF && b[12] == 0x7F);
        WxRecord d;
        assert(wxRecDecode(b, 14, d) == 0 && wxRecDecode(b, 8, d) == 0);
        assert(wxRecDecode(b, sizeof b, d) == 15);
        assert(d.ts == r.ts && d.intervalMin == 15 && d.mask == r.mask);
        assert(d.raw[0] == -1 && d.raw[2] == 32767 && d.raw[31] == -32767 && d.raw[1] == 0);
        assert(wxRecSizeAt(b, WX_REC_HDR) == 15 && wxRecSizeAt(b, WX_REC_HDR - 1) == 0);
        // a record stored by a firmware before the wide form (these exact bytes) still decodes
        const uint8_t old[] = { 0x00, 0x30, 0x3C, 0x69, 5, 0x03, 0, 0, 0, 0xD7, 0x00, 0x2A, 0x00 };   // 2026-01-01 00:00, 5 min, slots 0+1
        assert(wxRecSizeAt(old, sizeof old) == 13 && wxRecDecode(old, sizeof old, d) == 13);
        assert(d.ts == 0x693C3000u && d.intervalMin == 5 && d.mask == 0x3 && d.raw[0] == 215 && d.raw[1] == 42);
    }

    // ---- the wide form: a value in slots 32-63 ----
    {
        WxRecord r;
        r.ts = T0; r.intervalMin = 10;
        r.mask = wxBit(0) | wxBit(32) | wxBit(40) | wxBit(63);
        r.raw[0] = 215; r.raw[32] = 87; r.raw[40] = 1; r.raw[63] = -3;
        assert(wxRecSize(r.mask) == 13 + 8);
        uint8_t b[WX_REC_MAX];
        assert(wxRecEncode(r, b, 20) == 0 && wxRecEncode(r, b, sizeof b) == 21);
        assert(b[4] == (10 | WX_REC_WIDE));                                        // the flag, the interval stays readable
        assert(b[5] == 0x01 && b[6] == 0 && b[7] == 0 && b[8] == 0);              // low mask: slot 0
        assert(b[9] == 0x01 && b[10] == 0x01 && b[11] == 0 && b[12] == 0x80);      // high mask: slots 32, 40, 63
        assert(b[13] == 215 && b[15] == 87 && b[17] == 1 && b[19] == 0xFD && b[20] == 0xFF);   // ascending slot order
        assert(wxRecSizeAt(b, WX_REC_HDR_WIDE) == 21 && wxRecSizeAt(b, WX_REC_HDR) == 0);    // the header is cut: no size
        WxRecord d;
        assert(wxRecDecode(b, 12, d) == 0 && wxRecDecode(b, 20, d) == 0);
        assert(wxRecDecode(b, sizeof b, d) == 21);
        assert(d.ts == T0 && d.intervalMin == 10 && d.mask == r.mask);
        assert(d.raw[0] == 215 && d.raw[32] == 87 && d.raw[40] == 1 && d.raw[63] == -3 && d.raw[33] == 0);
        // only high slots
        r.mask = wxBit(50);
        assert(wxRecEncode(r, b, sizeof b) == 15 && b[5] == 0 && b[11] == 0x04);
        assert(wxRecDecode(b, sizeof b, d) == 15 && d.mask == wxBit(50) && d.raw[50] == r.raw[50]);
        // every slot
        r.mask = WxMask(~0ull);
        for (uint8_t i = 0; i < WX_FIXED_SLOTS; i++) r.raw[i] = (int16_t)(i * 7 - 200);
        assert(wxRecEncode(r, b, sizeof b) == 141 && wxRecDecode(b, sizeof b, d) == 141 && !(b[4] & WX_REC_FREE));
        for (uint8_t i = 0; i < WX_FIXED_SLOTS; i++) assert(d.raw[i] == (int16_t)(i * 7 - 200));
        // a record without a high slot never gets the flag
        r.mask = 0xFFFFFFFFu;
        assert(wxRecEncode(r, b, sizeof b) == 73 && !(b[4] & WX_REC_WIDE));
    }

    // ---- the builder with high slots ----
    {
        WxSlotSpec spec[WX_SLOTS] = {};
        spec[0]  = { WXR_MEAN, 1, 0 };
        spec[45] = { WXR_MEAN, 0, 0 };   // a reception rate
        spec[63] = { WXR_MAX, 0, 0 };    // a battery state: one "low" makes the interval low
        WxBuilder b;
        b.configure(spec, WX_SLOTS, 5);
        float v[WX_SLOTS] = {};
        const WxMask m = wxBit(0) | wxBit(45) | wxBit(63);
        v[0] = 20; v[45] = 90; v[63] = 0; assert(!b.feed(T0 + 10, m, v, out));
        v[0] = 22; v[45] = 80; v[63] = 1; assert(!b.feed(T0 + 100, m, v, out));
        v[0] = 24; v[45] = 70; v[63] = 0; assert(!b.feed(T0 + 200, m, v, out));
        assert(b.feed(T0 + 310, wxBit(0), v, out));
        assert(out.ts == T0 + 300 && out.mask == m && out.raw[0] == 220 && out.raw[45] == 80 && out.raw[63] == 1);
        // slot 63 alone, absent in the next interval
        v[63] = 0; b.feed(T0 + 400, wxBit(63), v, out);
        assert(b.feed(T0 + 610, wxBit(0), v, out) && out.mask == (wxBit(0) | wxBit(63)) && out.raw[63] == 0);
        assert(b.feed(T0 + 910, wxBit(0), v, out) && out.mask == wxBit(0));
    }

    // ---- the free slots (64-95, weewx_free.h): float32 values, a mask of their own ----
    {
        WxRecord r;
        r.ts = T0; r.intervalMin = 5;
        r.mask = wxBit(0) | wxBit(64) | wxBit(95);
        r.raw[0] = 215; r.fx[0] = 98765.5f; r.fx[31] = -0.125f; r.fx[1] = 7;   // fx[1] not in the mask
        assert(wxBit(64) == WxMask(0, 1) && wxBit(95) == WxMask(0, 0x80000000u) && !wxBit(96).any());
        assert(wxIsFreeSlot(64) && wxIsFreeSlot(95) && !wxIsFreeSlot(63) && !wxIsFreeSlot(96));
        assert(wxRecSize(r.mask) == 9 + 4 + 2 + 8);
        uint8_t b[WX_REC_MAX];
        assert(wxRecEncode(r, b, 22) == 0 && wxRecEncode(r, b, sizeof b) == 23);
        assert(b[4] == (5 | WX_REC_FREE));                                          // no high mask: the free mask follows the low one
        assert(b[9] == 0x01 && b[10] == 0 && b[11] == 0 && b[12] == 0x80);         // free mask: slots 64, 95
        assert(b[13] == 215 && b[14] == 0);                                         // the int16 values first
        assert(wxRecHdrSize(b[4]) == 13 && wxRecSizeAt(b, 13) == 23 && wxRecSizeAt(b, 12) == 0);
        WxRecord d;
        assert(wxRecDecode(b, 22, d) == 0 && wxRecDecode(b, sizeof b, d) == 23);
        assert(d.intervalMin == 5 && d.mask == r.mask && d.raw[0] == 215 && d.fx[0] == 98765.5f && d.fx[31] == -0.125f && d.fx[1] == 0);
        // wide and free together: low, high, free mask
        r.mask = wxBit(1) | wxBit(40) | wxBit(70);
        r.raw[1] = 1; r.raw[40] = 2; r.fx[6] = 1234567.0f;
        assert(wxRecEncode(r, b, sizeof b) == 17 + 4 + 4);
        assert(b[4] == (5 | WX_REC_WIDE | WX_REC_FREE) && b[10] == 0x01 && b[13] == 0x40 && b[17] == 1 && wxRecHdrSize(b[4]) == WX_REC_HDR_MAX);
        assert(wxRecDecode(b, sizeof b, d) == 25 && d.mask == r.mask && d.raw[1] == 1 && d.raw[40] == 2 && d.fx[6] == 1234567.0f);
        // every slot of all 96
        r.mask = WxMask(~0ull, ~0u);
        for (uint8_t i = 0; i < WX_FREE_SLOTS; i++) r.fx[i] = 1000.5f * i;
        assert(wxRecEncode(r, b, sizeof b) == WX_REC_MAX && wxRecDecode(b, sizeof b, d) == WX_REC_MAX);
        for (uint8_t i = 0; i < WX_FREE_SLOTS; i++) assert(d.fx[i] == 1000.5f * i);

        // the builder: a free slot keeps the float (no scale, no int16 limit); the rules as for the fixed slots
        WxSlotSpec spec[WX_SLOTS] = {};
        spec[0]  = { WXR_MEAN, 1, 0 };
        spec[64] = { WXR_MEAN, 0, 0 };          // lux: far beyond an int16
        spec[65] = { WXR_COUNTER_SUM, 0, 0 };   // a kWh counter
        spec[66] = { WXR_VECTOR, 0, 0 };        // a direction
        spec[67] = { WXR_MAX, 0, 0 };
        WxBuilder bl;
        bl.configure(spec, WX_SLOTS, 5);
        float v[WX_SLOTS] = {};
        const WxMask m = wxBit(0) | wxBit(64) | wxBit(65) | wxBit(66) | wxBit(67);
        v[0] = 20; v[64] = 80000; v[65] = 1500.25f; v[66] = 350; v[67] = 3; assert(!bl.feed(T0 + 10, m, v, out));
        v[0] = 22; v[64] = 100000; v[65] = 1500.75f; v[66] = 10; v[67] = 9; assert(!bl.feed(T0 + 100, m, v, out));
        v[0] = 24; v[64] = 120000; v[65] = 1501.5f; v[66] = 0; v[67] = 4; assert(!bl.feed(T0 + 200, m, v, out));
        assert(bl.feed(T0 + 310, wxBit(0), v, out));
        assert(out.mask == m && out.raw[0] == 220 && out.fx[0] == 100000.0f && out.fx[1] == 1.25f && out.fx[3] == 9.0f);
        assert(out.fx[2] < 0.01f || out.fx[2] > 359.99f);   // 350, 10, 0: north
        // a direction just below north is 0, not 360 (written with 2 decimals)
        v[66] = 359.999f; bl.feed(T0 + 400, wxBit(66), v, out);
        assert(bl.feed(T0 + 610, wxBit(0), v, out) && out.mask.test(66) && out.fx[2] == 0.0f);

        // the ring: short, free and wide+free records mixed, wrapped mid-header
        const WxMask fm = wxBit(0) | wxBit(80), wfm = wxBit(33) | wxBit(64) | wxBit(95);
        const size_t s1 = wxRecSize(0x1), s2 = wxRecSize(fm), s3 = wxRecSize(wfm);
        assert(s1 == 11 && s2 == 13 + 2 + 4 && s3 == 17 + 2 + 8);
        std::vector<uint8_t> mem(2 * s1 + 2 * s2 + s3 + 5);
        WxRing ring;
        ring.attach(mem.data(), mem.size());
        auto maskOf = [&](uint32_t i) { return i % 3 == 0 ? wfm : i % 3 == 1 ? fm : WxMask(0x1); };
        for (uint32_t i = 1; i <= 50; i++) assert(ring.append(rec(T0 + i * 300, maskOf(i))));
        struct Chk { uint32_t next; size_t n; WxMask (*m)(uint32_t); } chk = { 0, 0, nullptr };
        static WxMask (*sm)(uint32_t) = nullptr;
        sm = [](uint32_t i) { return i % 3 == 0 ? (wxBit(33) | wxBit(64) | wxBit(95)) : i % 3 == 1 ? (wxBit(0) | wxBit(80)) : WxMask(0x1); };
        chk.m = sm;
        ring.readSince(0, 100, [](const WxRecord& r, void* c) {
            Chk& k = *static_cast<Chk*>(c);
            const uint32_t i = (r.ts - T0) / 300;
            assert(!k.next || r.ts == k.next);
            assert(r.mask == k.m(i));
            for (uint8_t s = 0; s < WX_FIXED_SLOTS; s++) if (r.mask.test(s)) assert(r.raw[s] == (int16_t)(s * 100 + (r.ts & 0xFF)));
            for (uint8_t s = 0; s < WX_FREE_SLOTS; s++) if (r.mask.test((uint8_t)(64 + s))) assert(r.fx[s] == (float)r.ts + 0.25f * s);
            k.next = r.ts + 300; k.n++;
            return true;
        }, &chk);
        assert(chk.n == ring.count() && chk.n >= 3 && ring.used() <= ring.capacity());
    }

    // ---- the ring with short and wide records, wrapped mid-record ----
    {
        const WxMask wideM = wxBit(1) | wxBit(33);
        const size_t s1 = wxRecSize(0x1), s2 = wxRecSize(wideM);           // 11 and 17 bytes
        assert(s1 == 11 && s2 == 17);
        std::vector<uint8_t> mem(3 * s1 + 2 * s2 + 3);                      // odd: the wrap cuts headers and values
        WxRing ring;
        ring.attach(mem.data(), mem.size());
        for (uint32_t i = 1; i <= 40; i++) assert(ring.append(rec(T0 + i * 300, (i % 3) ? 0x1 : wideM)));
        struct Chk { uint32_t next; size_t n; } chk = { 0, 0 };
        ring.readSince(0, 100, [](const WxRecord& r, void* c) {
            Chk& k = *static_cast<Chk*>(c);
            const uint32_t i = (r.ts - T0) / 300;
            assert(!k.next || r.ts == k.next);
            assert(r.mask == ((i % 3) ? 0x1 : (wxBit(1) | wxBit(33))) && r.intervalMin == 5);
            for (uint8_t s = 0; s < WX_FIXED_SLOTS; s++) if (r.mask.test(s)) assert(r.raw[s] == (int16_t)(s * 100 + (r.ts & 0xFF)));
            k.next = r.ts + 300; k.n++;
            return true;
        }, &chk);
        assert(chk.n == ring.count() && chk.n >= 3 && ring.newestTs() == T0 + 40 * 300);
        assert(ring.used() <= ring.capacity());
        // a ring with room for one short record only: a wide one is refused, the short one fits (no read past its 9 header bytes)
        uint8_t small[11];
        ring.attach(small, sizeof small);
        assert(!ring.append(rec(T0, wideM)) && ring.append(rec(T0 + 300, 0x1)) && ring.count() == 1);
        assert(ring.append(rec(T0 + 600, 0x1)) && ring.count() == 1 && ring.oldestTs() == T0 + 600);
    }

    // ---- ring ----
    {
        WxRing ring;
        assert(!ring.attached() && !ring.append(rec(T0, 1)) && ring.count() == 0);
        assert(collect(ring, 0, 100).empty());

        const size_t one = wxRecSize(0x3);                         // 13 bytes
        std::vector<uint8_t> mem(one * 10 + 5);                    // 10 records fit, odd size: wraps mid-record
        ring.attach(mem.data(), mem.size());
        assert(ring.attached() && ring.count() == 0 && ring.oldestTs() == 0 && ring.newestTs() == 0);

        for (uint32_t i = 1; i <= 25; i++) assert(ring.append(rec(T0 + i * 300, 0x3)));
        assert(ring.count() == 10 && ring.dropped() == 15 && ring.used() == 10 * one);
        assert(ring.oldestTs() == T0 + 16 * 300 && ring.newestTs() == T0 + 25 * 300);
        // order and contents across the wrap
        struct Chk { uint32_t next; size_t n; } chk = { T0 + 16 * 300, 0 };
        ring.readSince(0, 100, [](const WxRecord& r, void* c) {
            Chk& k = *static_cast<Chk*>(c);
            assert(r.ts == k.next && r.mask == 0x3 && r.intervalMin == 5);
            assert(r.raw[0] == (int16_t)(r.ts & 0xFF) && r.raw[1] == (int16_t)(100 + (r.ts & 0xFF)));
            k.next += 300; k.n++;
            return true;
        }, &chk);
        assert(chk.n == 10);

        // not newer than the newest: refused, not counted
        assert(!ring.append(rec(T0 + 25 * 300, 0x3)) && !ring.append(rec(T0, 0x3)) && ring.count() == 10 && ring.dropped() == 15);
        // a larger record drops as many as needed
        assert(ring.append(rec(T0 + 26 * 300, 0xFF)));             // 25 bytes: two records go
        assert(ring.count() == 9 && ring.dropped() == 17 && ring.oldestTs() == T0 + 18 * 300);

        // readSince at the edges
        std::vector<uint32_t> ts = collect(ring, 0, 100);          // before the oldest: all
        assert(ts.size() == 9 && ts.front() == T0 + 18 * 300 && ts.back() == T0 + 26 * 300);
        ts = collect(ring, T0 + 18 * 300, 100);                    // equal to the oldest: excluded
        assert(ts.size() == 8 && ts.front() == T0 + 19 * 300);
        ts = collect(ring, T0 + 20 * 300 + 1, 100);                // between two
        assert(ts.size() == 6 && ts.front() == T0 + 21 * 300);
        assert(collect(ring, T0 + 26 * 300, 100).empty());         // equal to the newest
        assert(collect(ring, T0 + 99 * 300, 100).empty());         // after the newest
        ts = collect(ring, 0, 3);                                  // limit
        assert(ts.size() == 3 && ts.back() == T0 + 20 * 300);
        assert(collect(ring, 0, 0).empty());
        size_t seen = 0;                                           // the callback stops early
        assert(ring.readSince(0, 100, [](const WxRecord&, void* c) { return ++*static_cast<size_t*>(c) < 2; }, &seen) == 2);

        // builder -> ring
        WxBuilder b;
        b.configure(SPEC, 5, 5);
        feed1(b, T0 + 30 * 300 + 1, S_TEMP, 21.5f, out);
        assert(feed1(b, T0 + 31 * 300 + 1, S_TEMP, 0, out) && ring.append(out));
        ts = collect(ring, T0 + 26 * 300, 10);
        assert(ts.size() == 1 && ts[0] == T0 + 31 * 300);

        // detach: nothing held, nothing done
        ring.detach();
        assert(!ring.attached() && ring.count() == 0 && ring.used() == 0 && ring.capacity() == 0 && ring.dropped() == 0);
        assert(!ring.append(rec(T0 + 40 * 300, 1)) && collect(ring, 0, 10).empty());

        // a ring smaller than one record stores nothing
        uint8_t tiny[10];
        ring.attach(tiny, sizeof tiny);
        assert(!ring.append(rec(T0, 0x3)) && ring.count() == 0 && ring.dropped() == 0);
    }

    // lightning distance gated by the strike counter (configure with a gate): a distance only in intervals with new strikes
    {
        enum { G_STRIKES = 5, G_KM = 6 };
        static const WxSlotSpec GS[] = { { WXR_MEAN, 1, 0 }, { WXR_MAX, 1, 0 }, { WXR_MIN, 0, 0 }, { WXR_VECTOR, 0, 0 },
                                         { WXR_COUNTER_SUM, 2, 0 }, { WXR_COUNTER_SUM, 0, 256 }, { WXR_MIN, 0, 0 } };
        WxBuilder b;
        b.configure(GS, 7, 5, G_STRIKES, 1u << G_KM);
        WxRecord out;
        auto cyc = [&](uint32_t t, float strikes, float km) {
            float v[WX_SLOTS] = {};
            v[G_STRIKES] = strikes; v[G_KM] = km;
            return b.feed(t, (1u << G_STRIKES) | (1u << G_KM), v, out);
        };
        // interval 1: counter 10 -> 10, a stale distance of 7 km: no new strikes, no distance
        cyc(T0 + 1, 10, 7);
        cyc(T0 + 60, 10, 7);
        assert(cyc(T0 + 300 + 1, 10, 7));
        assert(has(out, G_STRIKES) && out.raw[G_STRIKES] == 0 && !has(out, G_KM));
        // interval 2: strikes 10 -> 12 with 5 km, then 12 -> 12 with 9 km (stale): the distance is the one with the strikes
        cyc(T0 + 300 + 60, 12, 5);
        cyc(T0 + 300 + 120, 12, 9);
        assert(cyc(T0 + 600 + 1, 12, 9));
        assert(out.raw[G_STRIKES] == 2 && has(out, G_KM) && out.raw[G_KM] == 5);
        // the counter wraps 255 -> 3 (+4): counts as a rise
        cyc(T0 + 600 + 60, 255, 11);
        assert(cyc(T0 + 900 + 1, 255, 11) && out.raw[G_STRIKES] == 243 && out.raw[G_KM] == 11);
        cyc(T0 + 900 + 60, 3, 8);
        assert(cyc(T0 + 1200 + 1, 3, 8) && out.raw[G_STRIKES] == 4 && out.raw[G_KM] == 8);
        // without a gate every sample counts (the old behaviour)
        WxBuilder n;
        n.configure(GS, 7, 5);
        float v[WX_SLOTS] = {};
        v[G_STRIKES] = 1; v[G_KM] = 7;
        n.feed(T0 + 1, (1u << G_STRIKES) | (1u << G_KM), v, out);
        assert(n.feed(T0 + 301, (1u << G_STRIKES) | (1u << G_KM), v, out) && has(out, G_KM));
    }

    printf("Firmware WeeWX record regressions passed.\n");
    return 0;
}
