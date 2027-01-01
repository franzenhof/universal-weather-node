// WeeWX API (src/weewx_live.cpp): number formatting, the /records query, the JSON of a record,
// a page, an SSE event and /api/weewx, and the loop packets (current values, counter increases
// since the previous packet, the strike distance only with new strikes).
#include "../src/strike_watch.h"
#include "weewx_live.h"
#include "value_pool.h"
#include "value_meta.h"
#include "weewx_cfg.h"
#include "weewx_out.h"
#include "out_fields.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
struct Str : WxSink {
    std::string s;
    void put(const char* p, size_t n) override { s.append(p, n); }
    using WxSink::put;
};

std::string raw(int16_t v, uint8_t scale) { Str o; o.putRaw(v, scale); return o.s; }

int F(const char* id) { const int i = ofFieldIndex(OFT_WEEWX, id); assert(i >= 0); return i; }

// The default slot table (wxBuildSpec over the fields' default references).
uint8_t defaultSpec(WxSlotSpec* spec, WxMask& enabled)
{
    const OfTable t = ofFields(OFT_WEEWX);
    static char rows[OF_FIELDS_MAX][VR_TEXT_MAX];
    for (int i = 0; i < t.n; i++) { strncpy(rows[i], t.f[i].def, VR_TEXT_MAX - 1); rows[i][VR_TEXT_MAX - 1] = 0; }
    return wxBuildSpec(rows, spec, enabled);
}
}   // namespace

int main()
{
    // ---- numbers: exact decimals from the raw value ----
    assert(raw(123, 1) == "12.3" && raw(-5, 1) == "-0.5" && raw(0, 2) == "0.00" && raw(5, 2) == "0.05");
    assert(raw(1013, 0) == "1013" && raw(-32767, 2) == "-327.67" && raw(32767, 4) == "3.2767" && raw(-120, 1) == "-12.0");

    // ---- /records query ----
    {
        uint32_t since = 9;
        uint16_t limit = 9;
        assert(!wxParsePage(nullptr, nullptr, since, limit) && since == 0 && limit == WX_PAGE_DEFAULT);
        assert(!wxParsePage("", "", since, limit) && since == 0 && limit == WX_PAGE_DEFAULT);
        assert(!wxParsePage("1765530000", "50", since, limit) && since == 1765530000u && limit == 50);
        assert(!wxParsePage("4294967295", "100000", since, limit) && since == 4294967295u && limit == WX_PAGE_MAX);
        assert(wxParsePage("4294967296", "", since, limit));            // past u32
        assert(wxParsePage("12a", "", since, limit) && wxParsePage("-1", "", since, limit));
        assert(wxParsePage("", "0", since, limit) && wxParsePage("", "x", since, limit) && wxParsePage("", "1.5", since, limit));
    }

    // ---- every fixed slot has a column and a unit (a free row's come from its name and value) ----
    const OfTable t = ofFields(OFT_WEEWX);
    for (int i = 0; i < WX_FIXED_FIELDS; i++)   // a battery state (0 / 1) has none
        assert(wxSlotWire((uint8_t)i) && (wxSlotUnit((uint8_t)i)[0] || (t.f[i].flags & OFF_STATUS_BATT)));
    assert(!wxSlotWire((uint8_t)t.n) && !wxSlotUnit((uint8_t)t.n)[0]);
    assert(!strcmp(wxSlotUnit((uint8_t)F("windDir")), "degree_compass") && !strcmp(wxSlotUnit((uint8_t)F("windGust")), "meter_per_second"));
    assert(!strcmp(wxSlotUnit((uint8_t)F("rainRate")), "mm_per_hour") && !strcmp(wxSlotUnit((uint8_t)F("rain")), "mm"));
    assert(!strcmp(wxSlotUnit((uint8_t)F("barometer")), "mbar") && !strcmp(wxSlotUnit((uint8_t)F("strike_km")), "km"));
    assert(!strcmp(wxSlotWire((uint8_t)F("strikes")), "lightning_strike_count"));

    const int fT = F("outTemp"), fRain = F("rain"), fDir = F("windDir"), fStr = F("strikes"), fKm = F("strike_km"), fBaro = F("barometer");

    // ---- one record, a page, an event ----
    WxRecord r;
    r.ts = 1765530300; r.intervalMin = 5;
    r.mask = wxBit((uint8_t)fT) | wxBit((uint8_t)fBaro) | wxBit((uint8_t)fRain) | wxBit((uint8_t)fDir) | wxBit((uint8_t)fStr);
    r.raw[fT] = -23; r.raw[fBaro] = 10132; r.raw[fRain] = 40; r.raw[fDir] = 270; r.raw[fStr] = 3;
    {
        Str o;
        wxRecordJson(r, o, nullptr);
        assert(o.s == "{\"dateTime\":1765530300,\"interval\":5,\"outTemp\":-2.3,\"barometer\":1013.2,\"windDir\":270,"
                      "\"rain\":0.40,\"lightning_strike_count\":3}");
    }
    {
        Str o;
        WxRecord r2 = r;
        r2.ts += 300; r2.mask = wxBit((uint8_t)fT); r2.raw[fT] = 0;
        wxPageHead(o);
        wxPageRecord(r, true, o, nullptr);
        wxPageRecord(r2, false, o, nullptr);
        wxPageTail(true, r2.ts, o);
        assert(o.s.find("{\"usUnits\":17,\"records\":[{\"dateTime\":1765530300,") == 0);
        assert(o.s.find("},{\"dateTime\":1765530600,\"interval\":5,\"outTemp\":0.0}],\"more\":true,\"next\":1765530600}") != std::string::npos);
        Str e;
        wxPageHead(e);
        wxPageTail(false, 42, e);
        assert(e.s == "{\"usUnits\":17,\"records\":[],\"more\":false,\"next\":42}");
    }
    {
        Str o;
        WxRecord l;
        l.ts = 1765530312; l.mask = wxBit((uint8_t)fT); l.raw[fT] = 101;
        wxEventJson("loop", l, o, nullptr);
        assert(o.s == "event: loop\ndata: {\"dateTime\":1765530312,\"outTemp\":10.1}\n\n");   // loop: no interval
    }

    // ---- the free columns (weewx_free.h): the row's name, float values with the quantity's decimals, nothing before `since` ----
    {
        WxCols cols;
        strcpy(cols.t.r[0].name, "co2");          cols.quantity[0] = VQ_CO2;
        strcpy(cols.t.r[1].name, "illuminance");  cols.quantity[1] = VQ_ILLUMINANCE;
        strcpy(cols.t.r[2].name, "extraTemp4");   cols.quantity[2] = VQ_TEMPERATURE; cols.t.r[2].since = 1765530301;   // renamed after r
        cols.quantity[3] = VQ_TEMPERATURE;                                   // a value without a name
        strcpy(cols.t.r[4].name, "windDirAvg");   cols.quantity[4] = VQ_NUMBER; cols.kind[4] = VKIND_DIRECTION;
        WxRecord f = r;
        f.mask = wxBit((uint8_t)fT) | wxBit(WX_FREE_SLOT0) | wxBit(WX_FREE_SLOT0 + 1) | wxBit(WX_FREE_SLOT0 + 2) | wxBit(WX_FREE_SLOT0 + 3);
        f.fx[0] = 612.4f; f.fx[1] = 104250.0f; f.fx[2] = -0.04f; f.fx[3] = 9;
        Str o;
        wxRecordJson(f, o, &cols);
        assert(o.s == "{\"dateTime\":1765530300,\"interval\":5,\"outTemp\":-2.3,\"co2\":612,\"illuminance\":104250}");
        Str none;
        wxRecordJson(f, none, nullptr);                                      // no table: no free column
        assert(none.s == "{\"dateTime\":1765530300,\"interval\":5,\"outTemp\":-2.3}");
        f.ts = 1765530301;                                                   // from `since` on: the renamed column, no "-0.0"
        Str later;
        wxRecordJson(f, later, &cols);
        assert(later.s.find(",\"extraTemp4\":0.0}") != std::string::npos);
        f.fx[2] = -3.25f;
        Str neg;
        wxRecordJson(f, neg, &cols);
        assert(neg.s.find(",\"extraTemp4\":-3.2") != std::string::npos);

        WeewxStatus s;
        s.on = true; s.plan.intervalMin = 5;
        s.fields = wxBit((uint8_t)fT) | wxBit(WX_FREE_SLOT0) | wxBit(WX_FREE_SLOT0 + 3) | wxBit(WX_FREE_SLOT0 + 4);
        s.rule[WX_FREE_SLOT0] = WXR_MEAN; s.rule[WX_FREE_SLOT0 + 4] = WXR_VECTOR;
        Str info;
        wxInfoJson(s, info, &cols);
        assert(info.s.find("\"fields\":[{\"name\":\"outTemp\",\"unit\":\"degree_C\",\"rule\":\"mean\",\"decimals\":1},"
                           "{\"name\":\"co2\",\"unit\":\"ppm\",\"rule\":\"mean\",\"decimals\":0,\"free\":true},"
                           "{\"name\":\"windDirAvg\",\"unit\":\"degree_compass\",\"rule\":\"vector\",\"decimals\":2,\"free\":true}]}") != std::string::npos);

        // loop packets: a free slot's value as it is, a free counter's increase without a remainder
        WxSlotSpec spec[WX_SLOTS] = {};
        spec[WX_FREE_SLOT0] = { WXR_MEAN, 0, 0 };
        spec[WX_FREE_SLOT0 + 1] = { WXR_COUNTER_SUM, 0, 0 };
        WxLoop lp;
        lp.configure(spec, WX_SLOTS, -1, 0);
        float v[WX_SLOTS] = {};
        const WxMask pm = wxBit(WX_FREE_SLOT0) | wxBit(WX_FREE_SLOT0 + 1);
        v[WX_FREE_SLOT0] = 98000.5f; v[WX_FREE_SLOT0 + 1] = 1500.25f;
        lp.feed(2000, pm, v);
        WxRecord p;
        assert(lp.take(p) && p.mask == wxBit(WX_FREE_SLOT0) && p.fx[0] == 98000.5f);   // the counter: no reference yet
        v[WX_FREE_SLOT0 + 1] = 1500.75f; lp.feed(2010, pm, v);
        v[WX_FREE_SLOT0 + 1] = 1501.0f; lp.feed(2020, pm, v);
        assert(lp.take(p) && p.mask.test(WX_FREE_SLOT0 + 1) && p.fx[1] == 0.75f);
        lp.feed(2030, pm, v);
        assert(lp.take(p) && p.fx[1] == 0.0f);
    }

    // ---- /api/weewx ----
    {
        WeewxStatus s;
        Str off;
        wxInfoJson(s, off, nullptr);
        assert(off.s == "{\"enabled\":false}");
        s.on = true; s.clockOk = true; s.persist = true; s.flash = true;
        s.plan.intervalMin = 5; s.plan.ramDays = 7; s.plan.flashDays = 14;
        s.records = 288; s.oldestTs = 1765000000; s.newestTs = 1765530300;
        s.fields = wxBit((uint8_t)fT) | wxBit((uint8_t)fRain);
        s.rule[fT] = WXR_MEAN; s.rule[fRain] = WXR_COUNTER_SUM;
        Str on;
        wxInfoJson(s, on, nullptr);
        assert(on.s == "{\"enabled\":true,\"clockOk\":true,\"interval\":5,\"usUnits\":17,\"unitSystem\":\"METRICWX\",\"persistent\":true,"
                       "\"oldest\":1765000000,\"newest\":1765530300,\"ramRecords\":288,\"ramDays\":7,\"flashDays\":14,\"pageMax\":500,"
                       "\"fields\":[{\"name\":\"outTemp\",\"unit\":\"degree_C\",\"rule\":\"mean\",\"decimals\":1},"
                       "{\"name\":\"rain\",\"unit\":\"mm\",\"rule\":\"sum\",\"decimals\":2}]}");
        s.flash = false; s.flashFailed = true; s.oldestTs = s.newestTs = 0;   // checkbox set, mount failed; nothing recorded yet
        Str failed;
        wxInfoJson(s, failed, nullptr);
        assert(failed.s.find("\"persistent\":false,\"persistentFailed\":true,\"ramRecords\"") != std::string::npos);
        assert(failed.s.find("oldest") == std::string::npos && failed.s.find("flashDays") == std::string::npos);
    }

    // ---- loop packets ----
    {
        WxSlotSpec spec[WX_SLOTS];
        WxMask enabled = 0;
        const uint8_t n = defaultSpec(spec, enabled);
        WxLoop lp;
        lp.configure(spec, n, (int8_t)fStr, wxBit((uint8_t)fKm));
        WxRecord p;
        assert(!lp.take(p));                                  // nothing fed

        float v[WX_SLOTS] = {};
        const WxMask present = wxBit((uint8_t)fT) | wxBit((uint8_t)fRain) | wxBit((uint8_t)fStr) | wxBit((uint8_t)fKm);
        v[fT] = 12.34f; v[fRain] = 100.0f; v[fStr] = 250; v[fKm] = 12;
        lp.feed(1000, present, v);
        assert(lp.take(p) && p.ts == 1000 && p.intervalMin == 0);
        assert(p.mask == wxBit((uint8_t)fT) && p.raw[fT] == 123);       // first reading: no increase yet, no distance
        assert(!lp.take(p));                                  // taken

        v[fRain] = 100.2f; lp.feed(1010, present, v);         // two cycles before the next packet: summed
        v[fRain] = 100.5f; v[fT] = -1.0f; lp.feed(1020, present, v);
        assert(lp.take(p) && p.ts == 1020);
        assert(p.raw[fT] == -10 && p.raw[fRain] == 50);       // newest value; 0.5 mm since the previous packet
        assert(p.mask.test((uint8_t)fStr) && p.raw[fStr] == 0);     // the counter is there: no strikes
        assert(!p.mask.test((uint8_t)fKm));                         // no new strikes: no distance

        v[fStr] = 3; v[fKm] = 7; lp.feed(1030, present, v);   // the 8-bit counter wrapped: 250 -> 3 = +9
        assert(lp.take(p) && p.raw[fStr] == 9 && p.mask.test((uint8_t)fKm) && p.raw[fKm] == 7);
        assert(p.raw[fRain] == 0);

        // a rise below the resolution is kept for the next packet (nothing lost by rounding)
        v[fRain] = 100.504f; lp.feed(1040, present, v);
        assert(lp.take(p) && p.raw[fRain] == 0);
        v[fRain] = 100.508f; lp.feed(1050, present, v);
        assert(lp.take(p) && p.raw[fRain] == 1);

        // a strike between two cycles (weewxOnStrike): merged into the packet, the cycle's other values stay
        v[fT] = 4.0f; lp.feed(1055, present, v);              // a cycle (counter 3, no new strike)
        assert(!lp.counterChanged(fStr, 3) && lp.counterChanged(fStr, 5) && !lp.counterChanged(fT, 5));
        {
            float w[WX_SLOTS] = {};
            w[fStr] = 5; w[fKm] = 9;
            lp.feed(1057, wxBit((uint8_t)fStr) | wxBit((uint8_t)fKm), w, true);   // the strike feed: only the lightning slots
        }
        assert(lp.take(p) && p.ts == 1057 && p.mask.test((uint8_t)fT) && p.raw[fT] == 40);
        assert(p.raw[fStr] == 2 && p.mask.test((uint8_t)fKm) && p.raw[fKm] == 9);
        v[fStr] = 5; v[fKm] = 9;                              // the next cycle sees the same count: no strike counted twice
        lp.feed(1060, present, v);
        assert(lp.take(p) && p.raw[fStr] == 0 && !p.mask.test((uint8_t)fKm));
        assert(!lp.counterChanged(fStr, 5));

        // a bare packet after the clock closed a record (GitHub #13): dateTime only, the counters keep their sums
        v[fRain] = 100.6f; lp.feed(1070, present, v);
        assert(lp.take(p));
        assert(lp.lastTs() == 1070);
        lp.tick(1100);
        assert(lp.take(p) && p.ts == 1100 && p.mask == 0 && !lp.take(p));
        v[fRain] = 100.7f; lp.feed(1110, present, v);
        assert(lp.take(p) && p.raw[fRain] == 10 && p.mask.test((uint8_t)fT));     // the next cycle as before
        lp.feed(1120, present, v); lp.tick(1125);                           // a cycle still waiting: it goes out with the later time
        assert(lp.take(p) && p.ts == 1125 && p.mask.test((uint8_t)fT) && !lp.take(p));
        lp.tick(1130); lp.feed(1131, present, v);                           // a cycle after the tick: a normal packet again
        assert(lp.take(p) && p.ts == 1131 && p.mask.test((uint8_t)fT));

        // the strike watcher (strike_watch.h): the first count of a sensor is learned, a change is a strike
        {
            StrikeRise sr;
            assert(!sr.update(0xA1, 89) && !sr.update(0xA1, 89) && sr.update(0xA1, 90) && !sr.update(0xA1, 90));
            assert(!sr.update(0xB2, 3) && sr.update(0xA1, 0));        // a second sensor; a wrapped / reset count counts as a change
            for (uint32_t k = 0; k < StrikeRise::N; k++) sr.update(0xC0 + k, 1);   // more than N sensors: the oldest go
            assert(!sr.update(0xA1, 5));
        }
        v[fRain] = 100.508f; lp.feed(1061, present, v); lp.take(p);   // back to the state the next block expects

        // counter reset (rain gauge battery): counted from the new value
        v[fRain] = 0.3f; lp.feed(1060, present, v);
        assert(lp.take(p) && p.raw[fRain] == 30);

        // a new client: no references, no sums
        lp.reset();
        v[fRain] = 5.0f; lp.feed(1070, present, v);
        assert(lp.take(p) && !p.mask.test((uint8_t)fRain) && !p.mask.test((uint8_t)fStr) && p.mask.test((uint8_t)fT));

        // absent / non-finite values are left out
        v[fT] = NAN; lp.feed(1080, present, v);
        assert(lp.take(p) && !p.mask.test((uint8_t)fT));
        lp.feed(1090, 0, v);
        assert(lp.take(p) && p.mask == 0 && p.ts == 1090);
    }

    puts("weewxlive ok");
    return 0;
}
