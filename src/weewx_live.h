#pragma once
// WeeWX output (plan C9, step 5): the pure part of the API - the JSON of /api/weewx, of a
// /api/weewx/records page and of the /api/weewx/live events, the query of /records, and
// the loop packet (current values + counter increases since the previous packet).
// Host-tested in test/firmware_weewxlive.cpp; the handlers are in web_api.cpp, the device
// glue in weewx_out.cpp. The contract is in docs/api.md (WeeWX section).
//
// Values go out as WeeWX columns (weewx_cfg.h wxSlotWire) in METRICWX units (usUnits 17),
// written from the int16 raw value with the slot's decimals (exact, no float printing);
// a slot without a value is left out.
#include "weewx_rec.h"
#include "weewx_free.h"
#include <cstddef>
#include <cstdint>

struct WeewxStatus;

constexpr uint8_t  WX_US_UNITS     = 17;    // weewx.METRICWX
constexpr uint16_t WX_PAGE_DEFAULT = 100;   // records per /records page without limit=
constexpr uint16_t WX_PAGE_MAX     = 500;   // the most per page (limit= above is cut)

// Where the JSON goes (a chunked response, a String, a test buffer).
class WxSink {
public:
    virtual void put(const char* s, size_t n) = 0;
    void put(const char* s);
    void putU32(uint32_t v);
    void putRaw(int16_t raw, uint8_t scale);   // raw / 10^scale with exactly `scale` decimals
    void putFloat(float v, uint8_t decimals);  // a free column's value, rounded to `decimals` (no "-0")
protected:
    ~WxSink() = default;
};

// The query of /records: since = Unix seconds, exclusive (absent / empty = 0: from the oldest);
// limit = 1..WX_PAGE_MAX (absent / empty = WX_PAGE_DEFAULT, larger = WX_PAGE_MAX). nullptr = fine,
// else a plain error message for a 400.
const char* wxParsePage(const char* since, const char* limit, uint32_t& sinceOut, uint16_t& limitOut);

// {"dateTime":<end>,"interval":<min>,"outTemp":12.3,...}; "interval" left out when 0 (a loop packet). cols = the free rows
// (nullptr: no free column): a free slot goes out under its row's name, with its quantity's decimals, and only when the record is
// not older than the row's `since` (weewx_free.h); a slot of an unused row is left out.
void wxRecordJson(const WxRecord& r, WxSink& o, const WxCols* cols);
// A /records page: head, the records (comma-separated by the caller via first), tail.
void wxPageHead(WxSink& o);
void wxPageRecord(const WxRecord& r, bool first, WxSink& o, const WxCols* cols);
void wxPageTail(bool more, uint32_t next, WxSink& o);
// One SSE event: "event: <name>\ndata: <record JSON>\n\n".
void wxEventJson(const char* name, const WxRecord& r, WxSink& o, const WxCols* cols);
// GET /api/weewx from the output's status snapshot; the free columns with the unit of their value (weewx_free.h wxFreeUnit).
void wxInfoJson(const WeewxStatus& s, WxSink& o, const WxCols* cols);

// The loop packets of /api/weewx/live. feed() once per measurement cycle while a client
// listens; take() gives what goes out with the next loop event:
//   - every slot but the counters: its value of the newest cycle (a free slot as it is, the others at their scale);
//   - counter slots (WXR_COUNTER_SUM: rain, lightning_strike_count): the increase since the
//     previous packet (cycles in between summed; the part below the slot's resolution is kept
//     for the next packet). Left out until a second reading exists (a fresh client: no
//     reference yet), so nothing is counted twice with the archive record, which sums the
//     interval on its own;
//   - gated slots (lightning_distance): only in a packet whose gate counter rose (a distance
//     belongs to new strikes, not to every packet).
class WxLoop {
public:
    // Copies the slot table; gate = the counter slot that gates gatedMask (-1 = none). Resets.
    void configure(const WxSlotSpec* spec, uint8_t nSlots, int8_t gate, WxMask gatedMask);
    // Drops the values, the counter references and the sums (a new client).
    void reset();
    // merge = true: an extra feed between two cycles (a new lightning strike, weewx_out.cpp weewxOnStrike()): the values
    // of the slots not in present stay for the next take() instead of being dropped.
    void feed(uint32_t unixSec, WxMask present, const float* values, bool merge = false);
    // A counter slot whose reference (the last value fed) differs from v; false without a reference yet.
    bool counterChanged(uint8_t slot, float v) const;
    // A bare packet (dateTime only, no values) at unixSec when no packet is waiting: it makes
    // WeeWX ask for the record that was just closed by the clock (WX_CLOSE_LATE_S). The next
    // take() gives it; a cycle fed before that turns it back into a normal packet.
    void tick(uint32_t unixSec);
    uint32_t lastTs() const { return ts_; }
    // false = nothing fed since the last take(). out.intervalMin = 0.
    bool take(WxRecord& out);

private:
    WxSlotSpec spec_[WX_SLOTS];
    float      cur_[WX_SLOTS] = {}, ref_[WX_SLOTS] = {}, sum_[WX_SLOTS] = {};
    WxMask     curMask_ = 0, hasRef_ = 0, sumMask_ = 0, gated_ = 0;
    uint32_t   ts_ = 0;
    uint8_t    nSlots_ = 0;
    int8_t     gate_ = -1;
    bool       fresh_ = false, bare_ = false;
};
