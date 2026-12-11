// The views of table sensors' values (src/view_state.cpp): cheap min / max today, windows, sources, the config, names.
#include "Arduino.h"
#include "globals.h"
#include "ls_host.h"
#include "value_meta.h"
#include "value_pool.h"
#include "value_read.h"
#include "view_state.h"
#include "counter_store.h"
#include "names.h"
#include "rain_stats.h"
#include "station_table.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

static const uint32_t A = 0x300000AA;
static bool near(float a, float b, float e = 0.05f) { return std::fabs(a - b) < e; }

static void tick(const char* key, float v)
{
    vpPut(A, key, v, (uint32_t)hostNow);
}
static int32_t gTestYmd = 20261208;
// the clock the readers of the counter store use: the date of the last cycle (0 = not known)
CtClock ctClockNow() { return ctClockOfYmd(gTestYmd); }
static void cycle(int32_t ymd = 20261208) { gTestYmd = ymd; viewsCycle(VC_SENSORS, (uint32_t)(hostNow / 1000), ymd); }

// the station's side of the engine: the numbers of one snapshot and the rain record's periods, set by the test
static float gSt[SK_COUNT];
static bool  gStHas[SK_COUNT];
bool stReadNumber(const char* key, float& v)
{
    const int r = stKeyIndex(key);
    if (r < 0 || !gStHas[r]) return false;
    v = gSt[r];
    return true;
}
void stNumbersEach(StNumberFn fn, void* ctx) { for (int i = 0; i < SK_COUNT; i++) if (gStHas[i]) fn(i, gSt[i], ctx); }
float gSunToday = 0.0f, gRunToday = 0.0f;
bool wxStationCounter(uint8_t which, uint8_t view, float& v)
{
    if (view == VW_TODAY && which == RCT_SUN) { v = gSunToday; return true; }
    if (view == VW_TODAY && which == RCT_WIND_RUN) { v = gRunToday; return true; }
    if (which == RCT_SUN && view == VW_MONTH) { v = 1234.0f; return true; }
    if (which == RCT_WIND_RUN && view == VW_WEEK) { v = 55.0f; return true; }
    if (which == RCT_RAIN && view == VW_YEAR) { v = 400.0f; return true; }
    return false;
}

// the history behind today's extremes (history.cpp is not part of this build): a restored history holding today's buckets
static bool gHistBack = false;
static int64_t gHistFrom = -1;
bool historyRestored() { return gHistBack; }
// while the priming reads the history, a reader of the same view must not find it being written (the seqlock's reader gives up
// after a few tries: "no value" on the dashboard / outputs) - the state is primed on a copy and written after
static bool gInPrime = false, gReadBlocked = false;
bool historyExtreme(const char* ref, bool wantMax, int64_t from, int64_t to, float& v, int64_t& t)
{
    gHistFrom = from;
    t = to - 300;
    if (!gInPrime && !strcmp(ref, "station.hum")) {
        gInPrime = true;
        float r;
        uint32_t at;
        if (!vwRead(VW_STATION_OWNER, "hum", VW_MAX_TODAY, r, at)) gReadBlocked = true;
        gInPrime = false;
    }
    if (!strcmp(ref, "station.hum")) { v = wantMax ? 91.0f : 40.0f; return true; }
    if (strstr(ref, ".soilp")) { v = wantMax ? 31.0f : -4.0f; return true; }
    return false;
}

int main()
{
    hostNow = 100000;
    vpClearAll();
    vwClearAll();
    hostSetMine("300000AA");
    char iid[LS_INTERNAL_ID_LEN + 1];
    snprintf(iid, sizeof iid, "%s", lsTestTable().s[0].internalId);
    vmEdit([&](ValueMetaTable& t) {
        vmSetKind(t, iid, "pulses", VKIND_COUNTER);
        vmSetKind(t, iid, "wdir", VKIND_DIRECTION);
        vmSetKind(t, iid, "wspd", VKIND_WIND_SPEED);
    });

    // the configuration: stored form, a damaged row dropped, no duplicates
    ViewCfg c;
    snprintf(c.ref[c.n++], VW_REF_LEN, "@%s.soil", iid);
    snprintf(c.ref[c.n++], VW_REF_LEN, "@%s.pulses", iid);
    snprintf(c.ref[c.n++], VW_REF_LEN, "@%s.wdir", iid);
    snprintf(c.ref[c.n++], VW_REF_LEN, "@%s.wspd", iid);
    uint8_t blob[VW_BLOB_MAX];
    const size_t bn = vwCfgPack(c, blob, sizeof blob);
    assert(bn > 2);
    ViewCfg back;
    assert(vwCfgUnpack(back, blob, bn) && back.n == 4 && !strcmp(back.ref[1], c.ref[1]));
    assert(!vwCfgUnpack(back, blob, bn - 1) && back.n == 0);
    // the defaults: rain and strikes of every radio sensor
    ViewCfg d;
    mdViews(d, lsTestTable());
    assert(d.n == 2 && strstr(d.ref[0], ".rain") && strstr(d.ref[1], ".strikes"));

    vwCfgWrite(c);
    // no values yet: nothing, and every view of the kind is listed with a reason
    float v;
    uint32_t at;
    assert(!vwRead(A, "soil", VW_AVG10M, v, at));
    // a measurement every 10 s for 12 minutes: 10 + i * 0.1
    for (int i = 0; i < 72; i++) {
        hostNow += 10000;
        tick("soil", 10.0f + 0.1f * i);
        tick("pulses", (float)(i < 40 ? 100 + i : i - 40));   // 100 .. 139, then a reset to 0 and on: 0 .. 31
        tick("wdir", i % 2 ? 10.0f : 350.0f);
        tick("wspd", 2.0f + (i == 30 ? 6.0f : 0.0f));      // one gust of 8
        cycle();
    }
    assert(vwWindowBytes() == 4 * vwCost());
    assert(vwRead(A, "soil", VW_AVG10M, v, at) && near(v, 14.15f, 0.3f));
    assert(vwRead(A, "soil", VW_AVG1H, v, at) && near(v, 13.55f, 0.3f));
    assert(vwRead(A, "soil", VW_MIN_TODAY, v, at) && near(v, 10.0f) && vwRead(A, "soil", VW_MAX_TODAY, v, at) && near(v, 17.1f));
    assert(vwRead(A, "soil", VW_MIN24H, v, at) && near(v, 10.0f) && vwRead(A, "soil", VW_MAX24H, v, at) && near(v, 17.1f));
    assert(vwRead(A, "soil", VW_TREND1H, v, at) == false);   // younger than an hour: no value an hour ago
    assert(vwRead(A, "soil", VW_AGE, v, at) && near(v, 0.0f));
    hostNow += 1800000;   // half an hour later: the value is stale (no reading), but .age shows exactly that
    assert(vwRead(A, "soil", VW_AGE, v, at) && near(v, 1800.0f));
    hostNow -= 1800000;
    assert(!vwRead(A, "soil", VW_GUST10M, v, at));            // not a wind speed
    assert(!vwRead(A, "soil", VW_TODAY, v, at));              // not a counter
    // the counter's sliding sums: increases 1 per 10 s, one reset (to 0 = increase 0), 71 steps of 1 except the reset
    assert(vwRead(A, "pulses", VW_10M, v, at) && v > 50.0f && v < 62.0f);
    assert(vwRead(A, "pulses", VW_1H, v, at) && v > 60.0f && v < 72.0f);
    // direction: 350 / 10 alternate = north
    assert(vwRead(A, "wdir", VW_AVG10M, v, at) && (v < 1.0f || v > 359.0f));
    // wind speed: the gust of the last 10 minutes and today's maximum
    assert(vwRead(A, "wspd", VW_MAX_TODAY, v, at) && near(v, 8.0f));
    assert(vwRead(A, "wspd", VW_GUST10M, v, at) == (v >= 0) );   // 30 steps = 5 min ago: inside the window
    assert(vwRead(A, "wspd", VW_GUST10M, v, at) && near(v, 8.0f));
    // an hour later: the trend appears (windows of 1 h), today's extremes roll with the date
    for (int i = 0; i < 360; i++) { hostNow += 10000; tick("soil", 20.0f); tick("pulses", 31.0f); cycle(); }
    assert(!vwRead(A, "wspd", VW_MAX_TODAY, v, at));   // wspd was not heard for an hour: its extremes are not published as current
    assert(vwRead(A, "soil", VW_TREND1H, v, at));
    assert(vwRead(A, "soil", VW_TREND1H, v, at) && v > 2.0f && v < 11.0f);
    cycle(20261209);
    assert(vwRead(A, "soil", VW_MIN_TODAY, v, at) && near(v, 20.0f) && vwRead(A, "soil", VW_MAX_TODAY, v, at) && near(v, 20.0f));
    cycle(0);   // the clock is not known: no extremes of "today"
    assert(!vwRead(A, "soil", VW_MIN_TODAY, v, at));

    // a value without a window: only today's extremes and age answer; the description says why
    hostNow += 10000;
    tick("other", 3.0f);
    cycle(20261209);
    assert(vwRead(A, "other", VW_MAX_TODAY, v, at) && near(v, 3.0f));
    assert(!vwRead(A, "other", VW_AVG10M, v, at));
    ViewLine lines[VW_COUNT];
    const int n = vwDescribe(A, "other", lines, VW_COUNT);
    assert(n == 9);   // a measurement: avg10m avg1h min_today max_today min24h max24h trend1h trend3h age
    for (int i = 0; i < n; i++) {
        if (lines[i].view == VW_MAX_TODAY || lines[i].view == VW_MIN_TODAY || lines[i].view == VW_AGE) assert(lines[i].ok);
        else assert(!lines[i].ok && lines[i].why == VWY_NEEDS_WINDOW);
    }
    // a counter's views: the counter store answers total / delta / rate / today ... last, the windows the sliding sums
    const int nc = vwDescribe(A, "pulses", lines, VW_COUNT);
    assert(nc == 13);
    for (int i = 0; i < nc; i++) {
        const ViewLine& l = lines[i];
        switch (l.view) {
            case VW_TOTAL: case VW_DELTA: case VW_TODAY: case VW_WEEK: case VW_MONTH: case VW_YEAR: case VW_LAST: case VW_YESTERDAY:
                assert(l.ok && l.source == VWS_COUNTER); break;
            case VW_10M: case VW_1H: case VW_24H: assert(l.ok && l.source == VWS_WINDOW); break;
            default: break;
        }
    }
    assert(vwRead(A, "pulses", VW_TOTAL, v, at) && v > 60.0f && v < 80.0f);     // the increases since the node counts (one reset to 0: increase 0)
    assert(vwRead(A, "pulses", VW_TODAY, v, at) && vwRead(A, "pulses", VW_YESTERDAY, v, at) && v > 50.0f);
    assert(vwRead(A, "pulses", VW_YEAR, v, at) && v > 60.0f);
    assert(vwRead(A, "pulses", VW_DELTA, v, at) && near(v, 0.0f));   // the value did not change in the last cycles
    assert(!vwRead(A, "soil", VW_TOTAL, v, at));                      // a measurement has none
    cycle(0);                                                         // the clock is not known: the period views say so
    const int n0 = vwDescribe(A, "pulses", lines, VW_COUNT);
    for (int i = 0; i < n0; i++) if (lines[i].view == VW_TODAY) assert(!lines[i].ok && lines[i].why == VWY_CLOCK);
    cycle(20261209);

    // the budget: more windows than it holds are not allocated (the value just has no window)
    {
        vwClearAll();
        ViewCfg many;
        for (int i = 0; i < 12; i++) snprintf(many.ref[many.n++], VW_REF_LEN, "@%s.v%d", iid, i);
        vwCfgWrite(many);
        for (int k = 0; k < 3; k++) {
            hostNow += 10000;
            for (int i = 0; i < 12; i++) { char key[8]; snprintf(key, sizeof key, "v%d", i); tick(key, (float)i); }
            cycle();
        }
        assert(vwWindowBytes() <= vwBudget() && vwWindowBytes() >= 4 * vwCost());
        // a ref taken out of the list frees its window
        ViewCfg one;
        snprintf(one.ref[one.n++], VW_REF_LEN, "@%s.v0", iid);
        vwCfgWrite(one);
        cycle();
        assert(vwWindowBytes() == vwCost());
    }

    // names: the parser takes the views of the value's kind, and refuses the others
    {
        LogicalSensorTable& t = lsTestTable();
        lsSetCustomId(t, 0, "garten");
        NameRef r;
        assert(nameParse("garten.soil.avg10m", t, r) && r.kind == NK_VALUE && !strcmp(r.view, "avg10m"));
        assert(nameParse("garten.soil.age", t, r));
        assert(nameParse("garten.pulses.today", t, r) && nameParse("garten.pulses.1h", t, r));
        assert(!nameParse("garten.soil.today", t, r));      // a counter view of a measurement
        assert(!nameParse("garten.pulses.min_today", t, r));
        assert(!nameParse("garten.soil.bogus", t, r));
        assert(nameParse("garten.wdir.avg10m", t, r) && !nameParse("garten.wdir.max_today", t, r));
        assert(nameParse("garten.wspd.gust10m", t, r) && !nameParse("garten.soil.gust10m", t, r));
    }
    // the station's base rows through the same engine (owner "station", refs "station.<key>")
    {
        vwClearAll();
        char k[24];
        // the owner and the kinds
        char sid[LS_INTERNAL_ID_LEN + 1];
        uint8_t kind = 99;
        assert(vwKindOf(VW_STATION_OWNER, "hum", sid, kind) && kind == VKIND_MEASUREMENT && !strcmp(sid, "station"));
        assert(vwKindOf(VW_STATION_OWNER, "wind", sid, kind) && kind == VKIND_WIND_SPEED);
        assert(vwKindOf(VW_STATION_OWNER, "dir", sid, kind) && kind == VKIND_DIRECTION);
        assert(vwKindOf(VW_STATION_OWNER, "sun", sid, kind) && kind == VKIND_COUNTER && vwKindOf(VW_STATION_OWNER, "rain", sid, kind) && kind == VKIND_COUNTER);
        assert(!vwKindOf(VW_STATION_OWNER, "nope", sid, kind));
        // the list: a base row, one view in the key and an unknown row are damaged rows
        ViewCfg sc;
        for (const char* r : { "station.hum", "station.wind", "station.dir", "station.rain", "station.rain.today", "station.nope", "station.hum" }) {
            snprintf(k, sizeof k, "%s", r);
            if (vwCfgFind(sc, k) < 0) snprintf(sc.ref[sc.n++], VW_REF_LEN, "%s", k);
        }
        uint8_t sb[VW_BLOB_MAX];
        const size_t sn = vwCfgPack(sc, sb, sizeof sb);
        ViewCfg sback;
        assert(sn > 2 && vwCfgUnpack(sback, sb, sn) && sback.n == 4 && !strcmp(sback.ref[0], "station.hum") && !strcmp(sback.ref[3], "station.rain"));
        vwCfgWrite(sback);
        for (int i = 0; i < SK_COUNT; i++) gStHas[i] = false;
        gStHas[SK_HUM] = gStHas[SK_WIND] = gStHas[SK_DIR] = gStHas[SK_RAIN] = gStHas[SK_RAIN_TOTAL] = true;   // SK_RAIN = the cycle's rain
        gStHas[SK_TEMP_MIN_TODAY] = true;   // a named row: no state of its own
        // 72 cycles of 10 s: humidity 50 .. 85.5, wind 2 (one gust of 9), direction alternating around north, 0.2 mm of rain per cycle
        for (int i = 0; i < 72; i++) {
            hostNow += 10000;
            gSt[SK_HUM] = 50.0f + 0.5f * i;
            gSt[SK_WIND] = i == 30 ? 9.0f : 2.0f;
            gSt[SK_DIR] = i % 2 ? 10.0f : 350.0f;
            gSt[SK_RAIN] = 0.2f; gSt[SK_RAIN_TOTAL] = 10.0f + 0.2f * i; gSt[SK_TEMP_MIN_TODAY] = 1.0f;
            viewsCycle(VC_SENSORS, (uint32_t)(hostNow / 1000), 20261208);
            viewsCycle(VC_DERIVED, (uint32_t)(hostNow / 1000), 20261208);
        }
        assert(vwWindowBytes() == 4 * vwCost());   // one window per ticked row, the budget is shared with the sensors'
        // today's extremes without a tick (every base row), the windows with it
        assert(vwRead(VW_STATION_OWNER, "hum", VW_MIN_TODAY, v, at) && near(v, 50.0f) && vwRead(VW_STATION_OWNER, "hum", VW_MAX_TODAY, v, at) && near(v, 85.5f));
        assert(vwRead(VW_STATION_OWNER, "wind", VW_MAX_TODAY, v, at) && near(v, 9.0f) && vwRead(VW_STATION_OWNER, "wind", VW_GUST10M, v, at) && near(v, 9.0f));
        assert(vwRead(VW_STATION_OWNER, "hum", VW_AVG10M, v, at) && near(v, 70.75f, 1.0f));
        assert(vwRead(VW_STATION_OWNER, "hum", VW_MIN24H, v, at) && near(v, 50.0f) && vwRead(VW_STATION_OWNER, "hum", VW_MAX24H, v, at) && near(v, 85.5f));
        assert(vwRead(VW_STATION_OWNER, "dir", VW_AVG10M, v, at) && (v < 1.0f || v > 359.0f));
        assert(vwRead(VW_STATION_OWNER, "rain", VW_10M, v, at) && near(v, 12.0f, 1.0f));   // the window sums the cycle's rain
        assert(vwRead(VW_STATION_OWNER, "hum", VW_AVG1H, v, at));                                     // 12 minutes of data: answers over what it holds
        assert(!vwRead(VW_STATION_OWNER, "hum", VW_TREND1H, v, at));                      // younger than an hour
        assert(!vwRead(VW_STATION_OWNER, "hum", VW_AGE, v, at));                          // the station has no last update
        assert(!vwRead(VW_STATION_OWNER, "hum", VW_TODAY, v, at) && !vwRead(VW_STATION_OWNER, "nope", VW_MAX_TODAY, v, at));
        // a row without a tick has extremes but no window
        assert(!vwRead(VW_STATION_OWNER, "temp", VW_MAX_TODAY, v, at));   // nothing measured
        // the counters: the periods of the rain record, total / delta / rate of the rain from its rows, nothing for sun / wind run
        assert(vwRead(VW_STATION_OWNER, "sun", VW_MONTH, v, at) && near(v, 1234.0f) && vwRead(VW_STATION_OWNER, "wind_run", VW_WEEK, v, at) && near(v, 55.0f));
        assert(vwRead(VW_STATION_OWNER, "rain", VW_YEAR, v, at) && near(v, 400.0f));
        assert(!vwRead(VW_STATION_OWNER, "sun", VW_YEAR, v, at) && !vwRead(VW_STATION_OWNER, "sun", VW_TOTAL, v, at) && !vwRead(VW_STATION_OWNER, "sun", VW_10M, v, at));
        assert(vwRead(VW_STATION_OWNER, "rain", VW_TOTAL, v, at) && near(v, 10.0f + 0.2f * 71));
        assert(vwRead(VW_STATION_OWNER, "rain", VW_DELTA, v, at) && near(v, 0.2f));
        // the description lists every view of the kind with its source
        ViewLine sl[VW_COUNT];
        const int sd = vwDescribe(VW_STATION_OWNER, "hum", sl, VW_COUNT);
        assert(sd >= 8);
        // /api/views names: station rows, station views, sensor values with or without a view
        {
            uint32_t ow = 0; char kk[VP_KEY_LEN];
            assert(vwApiResolve("station.hum.max_today", ow, kk, sizeof kk) && ow == VW_STATION_OWNER && !strcmp(kk, "hum"));
            assert(vwApiResolve("station.temp.min_today", ow, kk, sizeof kk) && ow == VW_STATION_OWNER && !strcmp(kk, "temp"));
            assert(vwApiResolve("station.rain.today", ow, kk, sizeof kk) && ow == VW_STATION_OWNER && !strcmp(kk, "rain"));
            assert(vwApiResolve("station.hum", ow, kk, sizeof kk) && !strcmp(kk, "hum"));
            assert(!vwApiResolve("station.nosuch", ow, kk, sizeof kk) && !vwApiResolve("station.hum.today", ow, kk, sizeof kk));
            assert(vwApiResolve("garten.soil.avg10m", ow, kk, sizeof kk) && ow != VW_STATION_OWNER && !strcmp(kk, "soil"));
            assert(vwApiResolve("garten.soil", ow, kk, sizeof kk) && !strcmp(kk, "soil") && !vwApiResolve("nobody.soil", ow, kk, sizeof kk));
        }
        bool sawWindow = false, sawCheap = false;
        for (int i = 0; i < sd; i++) { sawWindow |= sl[i].view == VW_AVG10M && sl[i].ok && sl[i].source == VWS_WINDOW; sawCheap |= sl[i].view == VW_MAX_TODAY && sl[i].ok && sl[i].source == VWS_CHEAP; }
        assert(sawWindow && sawCheap);
        // the day rolls: today's extremes start again
        gSt[SK_HUM] = 70.0f;
        viewsCycle(VC_DERIVED, (uint32_t)(hostNow / 1000), 20261209);
        assert(vwRead(VW_STATION_OWNER, "hum", VW_MIN_TODAY, v, at) && near(v, 70.0f) && vwRead(VW_STATION_OWNER, "hum", VW_MAX_TODAY, v, at) && near(v, 70.0f));
        // taking a ref out of the list frees its window
        ViewCfg two;
        snprintf(two.ref[two.n++], VW_REF_LEN, "station.hum");
        vwCfgWrite(two);
        viewsCycle(VC_DERIVED, (uint32_t)(hostNow / 1000), 20261209);
        assert(vwWindowBytes() == vwCost());
        // names: a view of a base row, a named row stays a row, an unknown base and a wrong kind are no names
        LogicalSensorTable& t = lsTestTable();
        NameRef r;
        assert(nameParse("station.hum.max24h", t, r) && r.kind == NK_STATION && !strcmp(r.key, "hum") && !strcmp(r.view, "max24h"));
        assert(nameParse("station.sun.month", t, r) && r.kind == NK_STATION && !strcmp(r.key, "sun") && !strcmp(r.view, "month"));
        assert(nameParse("station.rain.today", t, r) && r.kind == NK_STATION && !strcmp(r.key, "rain.today") && !r.view[0]);
        assert(nameParse("station.hum", t, r) && !r.view[0] && nameParse("station.temp.avg1h", t, r) && !strcmp(r.key, "temp"));
        assert(!nameParse("station.hum.month", t, r) && !nameParse("station.nope.avg1h", t, r) && !nameParse("station.sun.avg1h", t, r) && !nameParse("station.hum.bogus", t, r));
        // sunshine and wind run get windows like the rain: the increase of today's total between two cycles (the first reading is the baseline)
        {
            ViewCfg sw;
            snprintf(sw.ref[sw.n++], VW_REF_LEN, "station.sun");
            snprintf(sw.ref[sw.n++], VW_REF_LEN, "station.wind_run");
            vwCfgWrite(sw);
            gSunToday = 100.0f; gRunToday = 1000.0f;
            for (int i = 0; i < 4; i++) {
                hostNow += 10000;
                viewsCycle(VC_DERIVED, (uint32_t)(hostNow / 1000), 20261209);
                gSunToday += 5.0f; gRunToday += 20.0f;
            }
            assert(vwRead(VW_STATION_OWNER, "sun", VW_10M, v, at) && near(v, 15.0f) && vwRead(VW_STATION_OWNER, "wind_run", VW_10M, v, at) && near(v, 60.0f));
            assert(vwRead(VW_STATION_OWNER, "sun", VW_1H, v, at) && near(v, 15.0f));
            gSunToday = 2.0f;   // the day rolled over: the new day's sum is all increase
            hostNow += 10000;
            viewsCycle(VC_DERIVED, (uint32_t)(hostNow / 1000), 20261210);
            assert(vwRead(VW_STATION_OWNER, "sun", VW_10M, v, at) && near(v, 17.0f));
        }
    }
    // after a restart (Q10): today's extremes start from the live values only; once the history is back they take today's recorded buckets
    {
        vpClearAll();
        vwClearAll();
        for (int i = 0; i < SK_COUNT; i++) gStHas[i] = false;
        gStHas[SK_HUM] = true;
        gHistBack = false;
        hostNow += 10000;
        gSt[SK_HUM] = 60.0f;
        tick("soilp", 10.0f);
        tick("nohist", 7.0f);
        viewsCycle(VC_SENSORS, (uint32_t)(hostNow / 1000), 20261208);
        viewsCycle(VC_DERIVED, (uint32_t)(hostNow / 1000), 20261208);
        float v;
        uint32_t at;
        assert(vwRead(A, "soilp", VW_MIN_TODAY, v, at) && near(v, 10.0f) && vwRead(VW_STATION_OWNER, "hum", VW_MAX_TODAY, v, at) && near(v, 60.0f));
        gHistBack = true;
        hostNow += 10000;
        gSt[SK_HUM] = 61.0f;
        tick("soilp", 11.0f);
        tick("nohist", 8.0f);
        viewsCycle(VC_SENSORS, (uint32_t)(hostNow / 1000), 20261208);
        viewsCycle(VC_DERIVED, (uint32_t)(hostNow / 1000), 20261208);
        assert(gHistFrom == ctClockOfYmd(20261208).epoch - 12 * 3600);   // the range starts at local midnight of the day
        assert(vwRead(A, "soilp", VW_MIN_TODAY, v, at) && near(v, -4.0f) && vwRead(A, "soilp", VW_MAX_TODAY, v, at) && near(v, 31.0f));
        assert(vwRead(VW_STATION_OWNER, "hum", VW_MIN_TODAY, v, at) && near(v, 40.0f) && vwRead(VW_STATION_OWNER, "hum", VW_MAX_TODAY, v, at) && near(v, 91.0f));
        assert(vwRead(A, "nohist", VW_MIN_TODAY, v, at) && near(v, 7.0f) && vwRead(A, "nohist", VW_MAX_TODAY, v, at) && near(v, 8.0f));   // not recorded: the live values
        assert(!gReadBlocked);   // readable all through the priming
    }
    printf("viewread ok\n");
    return 0;
}
