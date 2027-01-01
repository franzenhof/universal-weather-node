#include "weewx_live.h"
#include "weewx_cfg.h"
#include "weewx_out.h"
#include <cmath>
#include <cstdio>
#include <cstring>

// ---- sink ----

void WxSink::put(const char* s) { put(s, strlen(s)); }

void WxSink::putU32(uint32_t v)
{
    char b[12];
    const int n = snprintf(b, sizeof b, "%lu", (unsigned long)v);
    put(b, (size_t)n);
}

void WxSink::putRaw(int16_t raw, uint8_t scale)
{
    if (scale > WX_SCALE_MAX) scale = WX_SCALE_MAX;
    char b[12];
    int n;
    const int32_t v = raw;
    const uint32_t a = (uint32_t)(v < 0 ? -v : v);
    if (!scale) {
        n = snprintf(b, sizeof b, "%ld", (long)v);
    } else {
        uint32_t div = 1;
        for (uint8_t i = 0; i < scale; i++) div *= 10;
        n = snprintf(b, sizeof b, "%s%lu.%0*lu", v < 0 ? "-" : "", (unsigned long)(a / div), (int)scale, (unsigned long)(a % div));
    }
    put(b, (size_t)n);
}

void WxSink::putFloat(float v, uint8_t decimals)
{
    if (decimals > 6) decimals = 6;
    char b[48];
    int n = snprintf(b, sizeof b, "%.*f", (int)decimals, (double)v);
    if (n <= 0 || n >= (int)sizeof b) { put("null"); return; }
    if (b[0] == '-') {   // "-0.0" -> "0.0"
        bool zero = true;
        for (const char* p = b + 1; *p; p++) if (*p != '0' && *p != '.') zero = false;
        if (zero) { memmove(b, b + 1, (size_t)n); n--; }
    }
    put(b, (size_t)n);
}

// ---- query ----

namespace {
// Decimal digits only, at most 4294967295. Empty / null = absent (false, not an error: *bad stays false).
bool parseU32(const char* s, uint32_t& out, bool& bad)
{
    bad = false;
    if (!s || !*s) return false;
    uint64_t v = 0;
    for (const char* p = s; *p; p++) {
        if (*p < '0' || *p > '9' || p - s >= 10) { bad = true; return false; }
        v = v * 10 + (uint64_t)(*p - '0');
    }
    if (v > 0xFFFFFFFFull) { bad = true; return false; }
    out = (uint32_t)v;
    return true;
}
}   // namespace

const char* wxParsePage(const char* since, const char* limit, uint32_t& sinceOut, uint16_t& limitOut)
{
    sinceOut = 0;
    limitOut = WX_PAGE_DEFAULT;
    bool bad;
    uint32_t v;
    if (parseU32(since, v, bad)) sinceOut = v;
    else if (bad) return "since must be a Unix time in seconds (digits only), e.g. since=1765530000";
    if (parseU32(limit, v, bad)) {
        if (!v) return "limit must be at least 1";
        limitOut = (uint16_t)(v > WX_PAGE_MAX ? WX_PAGE_MAX : v);
    } else if (bad) {
        return "limit must be a whole number from 1 to 500";
    }
    return nullptr;
}

// ---- records and events ----

void wxRecordJson(const WxRecord& r, WxSink& o, const WxCols* cols)
{
    o.put("{\"dateTime\":");
    o.putU32(r.ts);
    if (r.intervalMin) { o.put(",\"interval\":"); o.putU32(r.intervalMin); }
    for (uint8_t i = 0; i < WX_FIXED_SLOTS; i++) {
        if (!r.mask.test(i)) continue;
        const char* w = wxSlotWire(i);
        if (!w) continue;   // a slot past the field table (a record from a later firmware): left out
        o.put(",\"");
        o.put(w);
        o.put("\":");
        o.putRaw(r.raw[i], wxSlotScale(i));
    }
    for (int k = 0; cols && k < WX_FREE_ROWS && k < WX_FREE_SLOTS; k++) {
        const WxFreeRow& fr = cols->t.r[k];
        if (!r.mask.test((uint8_t)(WX_FREE_SLOT0 + k)) || !fr.name[0] || r.ts < fr.since) continue;
        o.put(",\"");
        o.put(fr.name);
        o.put("\":");
        o.putFloat(r.fx[k], wxFreeDecimals(cols->quantity[k]));
    }
    o.put("}");
}

void wxPageHead(WxSink& o)
{
    o.put("{\"usUnits\":");
    o.putU32(WX_US_UNITS);
    o.put(",\"records\":[");
}

void wxPageRecord(const WxRecord& r, bool first, WxSink& o, const WxCols* cols)
{
    if (!first) o.put(",");
    wxRecordJson(r, o, cols);
}

void wxPageTail(bool more, uint32_t next, WxSink& o)
{
    o.put("],\"more\":");
    o.put(more ? "true" : "false");
    o.put(",\"next\":");
    o.putU32(next);
    o.put("}");
}

void wxEventJson(const char* name, const WxRecord& r, WxSink& o, const WxCols* cols)
{
    o.put("event: ");
    o.put(name);
    o.put("\ndata: ");
    wxRecordJson(r, o, cols);
    o.put("\n\n");
}

void wxInfoJson(const WeewxStatus& s, WxSink& o, const WxCols* cols)
{
    o.put("{\"enabled\":");
    o.put(s.on ? "true" : "false");
    if (!s.on) { o.put("}"); return; }
    o.put(",\"clockOk\":");      o.put(s.clockOk ? "true" : "false");
    o.put(",\"interval\":");     o.putU32(s.plan.intervalMin);
    o.put(",\"usUnits\":");      o.putU32(WX_US_UNITS);
    o.put(",\"unitSystem\":\"METRICWX\"");
    o.put(",\"persistent\":");   o.put(s.flash ? "true" : "false");
    if (s.flashFailed) o.put(",\"persistentFailed\":true");
    if (s.oldestTs) { o.put(",\"oldest\":"); o.putU32(s.oldestTs); }
    if (s.newestTs) { o.put(",\"newest\":"); o.putU32(s.newestTs); }
    o.put(",\"ramRecords\":");   o.putU32(s.records);
    o.put(",\"ramDays\":");      o.putU32(s.plan.ramDays);
    if (s.flash) { o.put(",\"flashDays\":"); o.putU32(s.plan.flashDays); }
    o.put(",\"pageMax\":");      o.putU32(WX_PAGE_MAX);
    o.put(",\"fields\":[");
    bool first = true;
    auto field = [&](const char* name, const char* unit, uint8_t rule, uint8_t decimals, bool isFree) {
        o.put(first ? "{\"name\":\"" : ",{\"name\":\"");
        first = false;
        o.put(name);
        o.put("\",\"unit\":\"");
        o.put(unit);
        o.put("\",\"rule\":\"");
        o.put(wxRuleName(rule));
        o.put("\",\"decimals\":");
        o.putU32(decimals);
        if (isFree) o.put(",\"free\":true");
        o.put("}");
    };
    for (uint8_t i = 0; i < WX_FIXED_SLOTS; i++)
        if (s.fields.test(i) && wxSlotWire(i)) field(wxSlotWire(i), wxSlotUnit(i), s.rule[i], wxSlotScale(i), false);
    for (int k = 0; cols && k < WX_FREE_ROWS && k < WX_FREE_SLOTS; k++) {
        const uint8_t slot = (uint8_t)(WX_FREE_SLOT0 + k);
        if (s.fields.test(slot) && cols->t.r[k].name[0])
            field(cols->t.r[k].name, wxFreeUnit(cols->quantity[k], cols->kind[k]), s.rule[slot], wxFreeDecimals(cols->quantity[k]), true);
    }
    o.put("]}");
}

// ---- loop packets ----

void WxLoop::configure(const WxSlotSpec* spec, uint8_t nSlots, int8_t gate, WxMask gatedMask)
{
    nSlots_ = nSlots < WX_SLOTS ? nSlots : WX_SLOTS;
    for (uint8_t i = 0; i < WX_SLOTS; i++) spec_[i] = i < nSlots_ && spec ? spec[i] : WxSlotSpec();
    gate_ = gate >= 0 && gate < nSlots_ ? gate : -1;
    gated_ = gatedMask;
    reset();
}

void WxLoop::reset()
{
    curMask_ = hasRef_ = sumMask_ = WxMask();
    for (uint8_t i = 0; i < WX_SLOTS; i++) sum_[i] = 0;
    ts_ = 0;
    fresh_ = bare_ = false;
}

void WxLoop::feed(uint32_t unixSec, WxMask present, const float* values, bool merge)
{
    if (!values) return;
    if (!merge) curMask_ = WxMask();
    for (uint8_t i = 0; i < nSlots_; i++) {
        if (!present.test(i) || !std::isfinite(values[i])) continue;
        const float v = values[i];
        if (spec_[i].rule == WXR_COUNTER_SUM) {
            if (hasRef_.test(i)) { sum_[i] += wxCounterIncrease(ref_[i], v, spec_[i].wrap); sumMask_.set(i); }
            hasRef_.set(i);
            ref_[i] = v;
        } else {
            cur_[i] = v;
            curMask_.set(i);
        }
    }
    ts_ = unixSec;
    fresh_ = true;
    bare_ = false;
}

void WxLoop::tick(uint32_t unixSec)
{
    if (fresh_) { if (unixSec > ts_) ts_ = unixSec; return; }   // a packet is waiting: it goes out with the later time
    ts_ = unixSec;
    fresh_ = bare_ = true;
}

bool WxLoop::counterChanged(uint8_t slot, float v) const
{
    return slot < nSlots_ && spec_[slot].rule == WXR_COUNTER_SUM && hasRef_.test(slot) && ref_[slot] != v;
}

bool WxLoop::take(WxRecord& out)
{
    if (!fresh_) return false;
    out = WxRecord();
    out.ts = ts_;
    out.intervalMin = 0;
    if (bare_) { fresh_ = bare_ = false; return true; }   // dateTime only (counters keep their sums for the next packet)
    const bool gateOpen = gate_ >= 0 && sumMask_.test((uint8_t)gate_) && wxQuantize(sum_[gate_], spec_[gate_].scale) > 0;
    for (uint8_t i = 0; i < nSlots_; i++) {
        if (gated_.test(i) && !gateOpen) continue;
        const bool fr = wxIsFreeSlot(i);
        if (spec_[i].rule == WXR_COUNTER_SUM) {
            if (!sumMask_.test(i)) continue;
            if (fr) { out.fx[i - WX_FIXED_SLOTS] = sum_[i]; sum_[i] = 0; }   // a float: nothing below a resolution to keep
            else {
                const int16_t raw = wxQuantize(sum_[i], spec_[i].scale);
                sum_[i] -= wxValue(raw, spec_[i].scale);   // the rest below the resolution waits for the next packet
                out.raw[i] = raw;
            }
        } else {
            if (!curMask_.test(i)) continue;
            if (fr) out.fx[i - WX_FIXED_SLOTS] = cur_[i];
            else out.raw[i] = wxQuantize(cur_[i], spec_[i].scale);
        }
        out.mask.set(i);
    }
    sumMask_ = WxMask();
    fresh_ = false;
    return true;
}
