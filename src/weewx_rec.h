#pragma once
// WeeWX output (plan C9, step 1): archive records and the RAM ring that holds them.
//
// WeeWX fills gaps through its driver (genStartupRecords(since)), so the node keeps
// archive records of its own, independent of the history: one record per interval
// (1 / 5 / 10 / 15 min), aligned to the clock, stateless (no "rain today" style
// totals - WeeWX aggregates). The caller supplies the slot table (which value goes
// into which slot, its rule and its decimal scale; step 2 brings the real table with
// the WeeWX field names) and the values in METRICWX units; this file knows no fields
// and no units.
//
// Record layout (little endian, variable length, see wxRecEncode):
//   u32 timestamp   Unix time of the interval END (WeeWX convention)
//   u8  interval    minutes (1 / 5 / 10 / 15); bit 7 (WX_REC_WIDE) = the high mask follows,
//                   bit 6 (WX_REC_FREE) = the free mask follows
//   u32 slot mask   bit i = slot i has a value (slots 0-31)
//  [u32 high mask]  only with WX_REC_WIDE: slots 32-63
//  [u32 free mask]  only with WX_REC_FREE: the free columns, slots 64-95 (weewx_free.h)
//   i16 x popcount  one per set bit of slots 0-63, ascending slot order: round(value * 10^scale)
//   f32 x popcount  one per set bit of slots 64-95, ascending: the value as it is (no scale: lux,
//                   CO2, kWh totals would not fit an int16)
// 9 + 2n bytes (12 fields: 33 B), 13 + 2n with a value in slots 32-63, 4 more + 4 per free value.
// A record without a value in slots 32-63 / 64-95 is written without that mask, byte for byte as
// before the slots grew: the records already in RAM and on flash stay valid. The same bytes go to
// flash (step 3) and back into WxRecord for the JSON API (step 5).
//
// Pure code, host-tested in test/firmware_weewxrec.cpp. The ring buffer is handed in
// by the caller (device: PSRAM, <= WX_RING_BYTES), like influx_queue.
#include <cstddef>
#include <cstdint>

constexpr uint8_t WX_FIXED_SLOTS = 64;                     // int16 slots: the fixed columns (out_fields.cpp WEEWX_FIELDS)
constexpr uint8_t WX_FREE_SLOTS  = 32;                     // float slots 64-95: the free columns (24 used, weewx_free.h)
constexpr uint8_t WX_SLOTS       = WX_FIXED_SLOTS + WX_FREE_SLOTS;
// One bit per slot: lo = slots 0-63, hi = slots 64-95. Slot-wise (test / set) and as a whole (| & == any).
struct WxMask {
    uint64_t lo = 0;
    uint32_t hi = 0;
    constexpr WxMask() = default;
    constexpr WxMask(uint64_t l, uint32_t h = 0) : lo(l), hi(h) {}
    constexpr bool test(uint8_t s) const { return s < WX_FIXED_SLOTS ? (lo >> s & 1) != 0 : s < WX_SLOTS && (hi >> (s - WX_FIXED_SLOTS) & 1) != 0; }
    void set(uint8_t s) { if (s < WX_FIXED_SLOTS) lo |= (uint64_t)1 << s; else if (s < WX_SLOTS) hi |= (uint32_t)1 << (s - WX_FIXED_SLOTS); }
    constexpr bool any() const { return lo || hi; }
    constexpr explicit operator bool() const { return any(); }
    constexpr WxMask operator|(const WxMask& o) const { return WxMask(lo | o.lo, hi | o.hi); }
    constexpr WxMask operator&(const WxMask& o) const { return WxMask(lo & o.lo, hi & o.hi); }
    WxMask& operator|=(const WxMask& o) { lo |= o.lo; hi |= o.hi; return *this; }
    constexpr bool operator==(const WxMask& o) const { return lo == o.lo && hi == o.hi; }
    constexpr bool operator!=(const WxMask& o) const { return !(*this == o); }
};
constexpr size_t  WX_REC_HDR     = 4 + 1 + 4;              // timestamp + interval + mask (the short form)
constexpr size_t  WX_REC_HDR_WIDE = WX_REC_HDR + 4;        // + the high mask
constexpr size_t  WX_REC_HDR_MAX = WX_REC_HDR_WIDE + 4;    // + the free mask
constexpr uint8_t WX_REC_WIDE    = 0x80;                   // interval byte: the high mask follows
constexpr uint8_t WX_REC_FREE    = 0x40;                   // interval byte: the free mask follows
constexpr size_t  WX_REC_MAX     = WX_REC_HDR_MAX + 2 * WX_FIXED_SLOTS + 4 * WX_FREE_SLOTS;
constexpr WxMask  wxBit(uint8_t slot)
{
    return slot < WX_FIXED_SLOTS ? WxMask((uint64_t)1 << slot) : slot < WX_SLOTS ? WxMask(0, (uint32_t)1 << (slot - WX_FIXED_SLOTS)) : WxMask();
}
constexpr bool    wxIsFreeSlot(uint8_t slot) { return slot >= WX_FIXED_SLOTS && slot < WX_SLOTS; }
constexpr size_t  WX_RING_BYTES  = 512 * 1024;             // PSRAM budget (device)
constexpr uint8_t WX_SCALE_MAX   = 4;                      // decimals
constexpr int16_t WX_RAW_MIN     = -32767;                 // INT16_MIN stays reserved (unused)
constexpr int16_t WX_RAW_MAX     = 32767;

// How a slot's samples become the record value.
enum WxRule : uint8_t {
    WXR_MEAN,          // arithmetic mean (temperature, humidity, pressure, rain rate ...)
    WXR_MAX,           // highest sample (gust)
    WXR_MIN,           // lowest sample (lightning distance = nearest strike)
    WXR_VECTOR,        // circular mean of a direction in degrees; absent when the vectors cancel
    WXR_COUNTER_SUM,   // sum of the increases of a rising counter (rain total, strike count):
                       // a lower value = sensor reset, the increase is the new value - or,
                       // with a wrap modulus, new + wrap - old (counter.h's rule); the
                       // first sample only sets the reference (increase 0); the reference
                       // survives interval boundaries
};

struct WxSlotSpec {
    uint8_t  rule;       // WxRule
    uint8_t  scale;      // decimals, 0..WX_SCALE_MAX
    uint16_t wrap;       // WXR_COUNTER_SUM: the modulus a lower value wraps at (the 8-bit strike
                         // counter: 256, so 255 -> 3 counts +4); 0 = a lower value is a reset (left out of a brace init: 0)
};

// One record, decoded. raw[i] (slots 0-63) / fx[i - 64] (slots 64-95) is valid only when the slot's bit of mask is set.
struct WxRecord {
    uint32_t ts = 0;            // interval end, Unix seconds
    uint8_t  intervalMin = 0;
    WxMask   mask;
    int16_t  raw[WX_FIXED_SLOTS] = {};
    float    fx[WX_FREE_SLOTS] = {};
};

// WXR_COUNTER_SUM's rule for one step of a counter from ref to v (also the loop packets, weewx_live.h).
inline float wxCounterIncrease(float ref, float v, uint16_t wrap)
{
    if (v >= ref) return v - ref;
    if (wrap)     return v + wrap - ref;   // wrapped (255 -> 3: +4)
    return v;                              // reset: counted from the new value
}

bool    wxIntervalValid(uint8_t minutes);                // 1, 5, 10 or 15
int16_t wxQuantize(float v, uint8_t scale);              // round(v * 10^scale), saturated to +-32767
float   wxValue(int16_t raw, uint8_t scale);             // raw / 10^scale
size_t  wxRecSize(WxMask mask);                          // encoded bytes
// The header size of an encoded record from its interval byte (hdr[4]).
size_t  wxRecHdrSize(uint8_t intervalByte);
// The size of an encoded record from its first wxRecHdrSize bytes (or fewer: hdrLen); 0 when
// hdrLen does not reach the end of the header (up to WX_REC_HDR_MAX).
size_t  wxRecSizeAt(const uint8_t* hdr, size_t hdrLen);
// Encode into out (cap bytes); returns the bytes written, 0 when cap is too small.
size_t  wxRecEncode(const WxRecord& r, uint8_t* out, size_t cap);
// Decode from in (len bytes); returns the bytes consumed, 0 when len is too short.
// r.intervalMin is the interval without the WX_REC_WIDE / WX_REC_FREE bits.
size_t  wxRecDecode(const uint8_t* in, size_t len, WxRecord& r);

// Seconds after a period's end at which the record is closed by the clock and a bare loop
// packet goes out (weewx_out.cpp): WeeWX asks for the record on the first loop packet more
// than archive_delay (default 15 s) past the period's end.
constexpr uint32_t WX_CLOSE_LATE_S = 20;

// A record dated far ahead of a set clock (the clock was once far ahead and got corrected) would block the store until real time
// passes it (append refuses ts <= newest) and let the retention delete older days. Refused when more than WX_FUTURE_REFUSE_S ahead;
// at the start, stored records more than WX_FUTURE_DROP_S ahead are dropped once (weewx_store.h dropAhead()). nowSec 0 = clock not set: never.
constexpr uint32_t WX_FUTURE_REFUSE_S = 3600;
constexpr uint32_t WX_FUTURE_DROP_S   = 86400;
inline bool wxAheadOfClock(uint32_t recTs, uint32_t nowSec, uint32_t limitS)
{
    return nowSec && (uint64_t)recTs > (uint64_t)nowSec + limitS;
}

// Builds records from the measurement cycles. Feed only while the clock is synced
// (NTP / GNSS) - this class has no clock logic. Intervals are (end - L, end] with end a
// multiple of L = interval * 60 s since the epoch (UTC), as WeeWX uses them: a sample
// exactly on a boundary belongs to the interval that ends there.
class WxBuilder {
public:
    // Copies the slot table (n <= WX_SLOTS) and resets everything. An invalid
    // interval leaves the builder idle (feed() does nothing). gate = the counter slot (WXR_COUNTER_SUM) that gates gatedMask
    // (-1 = none): a gated slot (lightning distance) takes a sample only in a cycle whose gate counter rose, so an interval without
    // new strikes carries no distance (as the loop packets, weewx_live.h).
    void configure(const WxSlotSpec* spec, uint8_t nSlots, uint8_t intervalMin, int8_t gate = -1, WxMask gatedMask = 0);
    // Drops the open interval, the counter references and the last emitted time.
    void reset();

    // One measurement cycle: Unix time, the slots that have a value, the values
    // (indexed by slot, METRICWX units). Non-finite values count as absent.
    // Returns true when the sample closed an interval that had samples; the
    // record is then in `out` (timestamp = end of that interval). Time going
    // back into an earlier interval drops the open one (a step back within the
    // same interval keeps it); a record is never emitted with a
    // timestamp <= the last one emitted.
    bool feed(uint32_t unixSec, WxMask present, const float* values, WxRecord& out);
    // Clock check between the cycles: closes the open interval once unixSec is at least
    // WX_CLOSE_LATE_S past its end, without waiting for the next cycle (a long measurement
    // cycle made every record come up to one cycle late). Same result as feed().
    bool closeDue(uint32_t unixSec, WxRecord& out);

    uint8_t  intervalMin() const { return intervalMin_; }
    uint32_t openEnd() const { return end_; }            // 0 = no open interval
    uint32_t lastEmitted() const { return lastEmitted_; }

private:
    struct Acc {
        float    a = 0, b = 0;   // mean: sum | max/min: value | vector: sum sin, sum cos | counter: sum of increases
        uint16_t n = 0;          // samples in this interval
    };
    bool finish(WxRecord& out);
    void clearWindow();

    WxSlotSpec spec_[WX_SLOTS];
    Acc        acc_[WX_SLOTS];
    float      ref_[WX_SLOTS] = {};    // counter references
    WxMask     hasRef_ = 0;
    uint8_t    nSlots_ = 0, intervalMin_ = 0;
    int8_t     gate_ = -1;
    WxMask     gated_ = 0;
    uint32_t   end_ = 0, lastT_ = 0, lastEmitted_ = 0;
    bool       any_ = false;           // a sample since the window opened
};

// Ring of encoded records, oldest first, in a buffer owned by the caller. Detached
// (output off) it holds nothing and does nothing.
class WxRing {
public:
    // Use `buf` (cap bytes) as the ring; empties it and clears the drop count.
    void attach(uint8_t* buf, size_t cap);
    void detach() { attach(nullptr, 0); }
    bool attached() const { return buf_ != nullptr; }

    // Append one record. The oldest records are dropped to make room (counted).
    // False (nothing stored) when detached, when the ring is smaller than the
    // record, or when ts <= the newest stored timestamp (keeps the order that
    // readSince relies on).
    bool append(const WxRecord& r);

    // Calls fn(record, ctx) for the records with ts > sinceTs, oldest first, at
    // most maxRecords of them; fn returns false to stop early. Returns how many
    // were passed to fn. Nothing is removed.
    using Visit = bool (*)(const WxRecord& r, void* ctx);
    size_t readSince(uint32_t sinceTs, size_t maxRecords, Visit fn, void* ctx) const;

    size_t   count() const { return count_; }
    size_t   used() const { return used_; }        // bytes
    size_t   capacity() const { return cap_; }
    uint32_t oldestTs() const;                     // 0 when empty
    uint32_t newestTs() const { return count_ ? newest_ : 0; }
    uint32_t dropped() const { return dropped_; }  // records dropped to make room

private:
    void   readAt(size_t off, void* dst, size_t n) const;
    void   writeAt(size_t off, const void* src, size_t n);
    size_t sizeAt(size_t off) const;
    void   dropOldest();

    uint8_t* buf_ = nullptr;
    size_t   cap_ = 0, head_ = 0, used_ = 0, count_ = 0;
    uint32_t newest_ = 0, dropped_ = 0;
};
