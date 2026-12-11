// Removing wrong values from the history (history.cpp historyRemove() /
// historyExtreme(), records.cpp recRebuild()): a spike marked in the
// 5-min tier is gone from all tiers, the coarser buckets and the records are
// rebuilt from what remains. history.cpp is compiled in (see
// firmware_history.cpp for the host stubs). Values are addressed by ref
// ("station.temp", "@L510F65.moist").
#define historyAgo hostStubAgo
#define historySum hostStubSum
#include "host/runtime.cpp"
#undef historyAgo
#undef historySum

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#ifndef portMAX_DELAY
#define portMAX_DELAY 0
#endif
#define xSemaphoreTake(m, t) ((void)(m), (void)(t), true)
#define xSemaphoreGive(m)    ((void)(m), true)
#include "../src/history.cpp"

#include "records.h"
#include "sources.h"
#include <cassert>
#include <memory>
#include <cmath>

static bool hostSynced = false;
static int64_t hostEpochAtZero = 0;
bool epochNow(int64_t& out)
{
    if (!hostSynced) return false;
    out = hostEpochAtZero + (int64_t)(millis() / 1000);
    return true;
}

static const int64_t T0 = 1781049600;   // 2026-06-10 00:00 UTC, a day boundary; cycle k ends at T0 + 300 k

// the recorded values of this test (spec index = position)
enum { S_TEMP, S_HUM, S_RAIN, S_GUST, S_DS0, S_DS1, S_DS2, S_SOIL, S_N };
static const char* const REFS[S_N] = { "station.temp", "station.hum", "station.rain", "station.gust",
                                       "@DS10000.temp", "@DS20000.temp", "@DS30000.temp", "@L510F65.moist" };
static void configure()
{
    HistSpec sp[S_N];
    for (int i = 0; i < S_N; i++) {
        strlcpy(sp[i].ref, REFS[i], sizeof sp[i].ref);
        sp[i].agg = HAGG_MEAN; sp[i].step = 0.1f;
    }
    sp[S_TEMP].band = 1;
    sp[S_RAIN].agg = HAGG_SUM; sp[S_RAIN].step = 0.01f;
    sp[S_GUST].agg = HAGG_MAX; sp[S_GUST].step = 0.01f;
    historyConfigure(sp, S_N);
}

// Empty history, clock synced so that the first cycle (after delay) ends at T0 + 300
static void startAt(bool synced)
{
    setenv("TZ", "UTC0", 1); tzset();
    historyAllocate();
    for (Tier* t : TIERS) { t->head = t->count = 0; resetOpen(*t->open); t->gen++; }
    dailyPrimed = false;
    hourPrimePending = false;
    clockOffset = 0; clockOffsetFromEpoch = false;
    hostSynced = synced;
    hostEpochAtZero = T0 - 1;
    hostNow = 1000;
    configure();
}

static float tempOf(int k) { return 10.0f + (k % 20) * 0.5f; }

static void cycle(int k, float temp, float hum, const float* ds = nullptr, const float* ser = nullptr)
{
    delay(300000);
    int64_t e;
    assert(epochNow(e) && e == T0 + 300LL * k);
    float v[S_N] = {};
    bool ok[S_N] = {};
    v[S_TEMP] = temp; ok[S_TEMP] = true;
    v[S_HUM] = hum;   ok[S_HUM] = true;
    v[S_RAIN] = 0.1f; ok[S_RAIN] = true;
    if (ds) for (int i = 0; i < 3; i++) { v[S_DS0 + i] = ds[i]; ok[S_DS0 + i] = true; }
    if (ser) { v[S_SOIL] = *ser; ok[S_SOIL] = true; }
    pushHistorySample(v, ok);
}

// the entry of a tier whose window ends at epoch `end`
static int findAt(const Tier& t, int64_t end)
{
    for (size_t i = 0; i < t.count; i++) {
        const size_t at = ((t.count < t.capacity ? 0 : t.head) + i) % t.capacity;
        if (alignedOf(t.end[at]) == end) return (int)at;
    }
    return -1;
}
static size_t entryAt(const Tier& t, int64_t end)
{
    const int at = findAt(t, end);
    assert(at >= 0);
    return (size_t)at;
}
static float cell(const Tier& t, const char* ref, int part, int64_t end)
{
    const int c = findCol(ref, part);
    assert(c >= 0);
    return cellGet(cols[c], t.id, entryAt(t, end));
}
static bool has(const Tier& t, const char* ref, int64_t end) { return !std::isnan(cell(t, ref, 0, end)); }
static bool near(float a, float b, float tol = 1e-3f) { return std::fabs(a - b) < tol; }
static const Acc& accOf(const Tier& t, const char* ref, int part)
{
    const int c = findCol(ref, part);
    assert(c >= 0);
    return t.open->acc[c];
}

struct Stat { float mean, mn, mx; };
// Hour h (cycles k = 12 h + 1 .. 12 h + 12) of the model, cycles for which `removed` is true left out
static Stat hourStat(int h, bool (*removed)(int))
{
    float sum = 0, mn = 1e9f, mx = -1e9f;
    int n = 0;
    for (int k = 12 * h + 1; k <= 12 * h + 12; k++) {
        if (removed(k)) continue;
        sum += tempOf(k); mn = fminf(mn, tempOf(k)); mx = fmaxf(mx, tempOf(k)); n++;
    }
    assert(n);
    return { sum / n, mn, mx };
}
static bool nothingRemoved(int) { return false; }
static bool lateRemoved(int k) { return k == 270 || k == 271; }

static bool extremeFn(const char* ref, bool wantMax, int64_t from, int64_t to, RecVal& out, void*)
{
    float v; int64_t t;
    if (!historyExtreme(ref, wantMax, from, to, v, t)) return false;
    out = RecVal{ v, (uint32_t)t };
    return true;
}

// the values of one recorded value over the 24h range (the points, NaN = gap)
static size_t countGaps(const char* ref, size_t& points)
{
    HistoryQuery q;
    assert(historyParseQuery("24h", nullptr, nullptr, q));
    HistSnapshot s;
    const char* refs[1] = { ref };
    assert(historySnapshot(q, refs, 1, s) && s.n == 1);
    size_t gaps = 0;
    points = s.points;
    for (size_t i = 0; i < s.points; i++) gaps += std::isnan(s.val[0].v[i]);
    historySnapshotFree(s);
    return gaps;
}

// A spike (60 degC) at cycles 5, 270 and 271 of a day: the 5-min tier, the
// hours and the closed day lose it; the hour 0 is older than the 5-min tier
// and is cleared, not rebuilt.
static void checkTemperatureSpike()
{
    startAt(true);
    for (int k = 1; k <= 292; k++) {
        const bool spike = k == 5 || k == 270 || k == 271;
        cycle(k, spike ? 60.0f : tempOf(k), 50.0f + (k % 7));
    }
    // 5-min tier: windows k = 4 .. 291; hours 0 .. 23 closed; day 0 closed
    assert(fine.count == 288 && coarse.count >= 24 && daily.count == 1);
    const int64_t dayEnd = T0 + 86400;
    const int64_t h22 = T0 + 23 * 3600, h0 = T0 + 3600;
    assert(near(cell(coarse, "station.temp", 2, h22), 60.0f) && near(cell(daily, "station.temp", 2, dayEnd), 60.0f));
    const uint32_t gf = historyGeneration(HT_FINE), gh = historyGeneration(HT_HOURLY), gd = historyGeneration(HT_DAILY);
    const float hum270 = cell(fine, "station.hum", 0, T0 + 300 * 270), rain270 = cell(fine, "station.rain", 0, T0 + 300 * 270);

    // 1) cycles 270, 271 (the window of 270 starts at T0 + 300 x 269)
    int n = historyRemove("station.temp", T0 + 300 * 269, T0 + 300 * 271);
    assert(n == 4);   // 2 x 5-min, the hour, the day
    assert(!has(fine, "station.temp", T0 + 300 * 270) && !has(fine, "station.temp", T0 + 300 * 271));
    assert(has(fine, "station.temp", T0 + 300 * 269) && has(fine, "station.temp", T0 + 300 * 272));
    assert(std::isnan(cell(fine, "station.temp", 2, T0 + 300 * 270)) && std::isnan(cell(fine, "station.temp", 1, T0 + 300 * 270)));
    // the other values of the same entries stay: humidity, rain
    assert(near(cell(fine, "station.hum", 0, T0 + 300 * 270), hum270) && near(cell(fine, "station.rain", 0, T0 + 300 * 270), rain270));
    {
        const Stat st = hourStat(22, lateRemoved);   // the hour of cycles 265 .. 276, 10 of them remain
        assert(near(cell(coarse, "station.temp", 0, h22), st.mean, 0.11f));
        assert(near(cell(coarse, "station.temp", 1, h22), st.mn, 0.11f) && near(cell(coarse, "station.temp", 2, h22), st.mx, 0.11f));
        assert(cell(coarse, "station.temp", 2, h22) < 60 && has(coarse, "station.hum", h22) && has(coarse, "station.rain", h22));
        assert(coarse.cyc[entryAt(coarse, h22)] == 12);   // the number of cycles stays
    }
    // the day: its hours; hour 0 still has the spike of cycle 5
    assert(near(cell(daily, "station.temp", 2, dayEnd), 60.0f));
    assert(historyGeneration(HT_FINE) == gf + 1 && historyGeneration(HT_HOURLY) == gh + 1 && historyGeneration(HT_DAILY) == gd + 1);

    // 2) cycle 5: its hour (0) lies before the 5-min tier's first entry: cleared, not rebuilt
    n = historyRemove("station.temp", T0 + 1200, T0 + 1500);
    assert(n == 3);   // the 5-min entry, the hour (cleared), the day
    assert(!has(fine, "station.temp", T0 + 1500));
    {
        assert(!has(coarse, "station.temp", h0) && std::isnan(cell(coarse, "station.temp", 2, h0)) && has(coarse, "station.hum", h0) && has(coarse, "station.rain", h0));
        float sum = 0, mn = 1e9f, mx = -1e9f;
        int cnt = 0;
        for (int h2 = 1; h2 < 24; h2++) {
            const Stat st = hourStat(h2, h2 == 22 ? lateRemoved : nothingRemoved);
            sum += st.mean; mn = st.mn < mn ? st.mn : mn; mx = st.mx > mx ? st.mx : mx; cnt++;
        }
        assert(has(daily, "station.temp", dayEnd) && near(cell(daily, "station.temp", 0, dayEnd), sum / cnt, 0.11f));
        assert(near(cell(daily, "station.temp", 1, dayEnd), mn, 0.11f) && near(cell(daily, "station.temp", 2, dayEnd), mx, 0.11f) && near(mx, 19.5f));
    }
    // removing again changes nothing
    const uint32_t g2 = historyGeneration(HT_FINE);
    assert(historyRemove("station.temp", T0 + 1200, T0 + 1500) == 0 && historyGeneration(HT_FINE) == g2);
    // a range without entries
    assert(historyRemove("station.temp", T0 + 10 * 86400, T0 + 10 * 86400 + 600) == 0);

    // the snapshot shows gaps (NaN), not 0
    {
        size_t points;
        assert(countGaps("station.temp", points) == 3 && countGaps("station.hum", points) == 0);   // cycles 5, 270, 271
    }

    // records: the maxima of yesterday / this month rebuilt (the best remaining 5-min value is 19.5, first at hour 1)
    {
        int64_t now;
        assert(epochNow(now));
        const time_t tt = (time_t)now;
        struct tm lt;
        gmtime_r(&tt, &lt);
        std::unique_ptr<RecStore> rs(new RecStore());
        RecStore& r = *rs;
        recDefaults(r);
        r.ymd = 20260611;
        const uint32_t spike1 = T0 + 81000, spike2 = T0 + 1500;
        r.e[RQ_TEMP].s.mx[RP_YESTERDAY] = RecVal{ 60, spike1 };
        r.e[RQ_TEMP].s.mx[RP_MONTH]     = RecVal{ 60, spike1 };
        r.e[RQ_TEMP].s.mx[RP_ALL]       = RecVal{ 60, spike2 };
        r.e[RQ_TEMP].s.mx[RP_TODAY]     = RecVal{ 16, (uint32_t)(T0 + 86700) };
        r.e[RQ_TEMP].s.mn[RP_ALL]       = RecVal{ 10.5f, (uint32_t)(T0 + 300) };
        r.e[RQ_PRESS].s.mx[RP_MONTH]    = RecVal{ 1020, spike1 };   // no pressure in this history
        r.e[RQ_PRESS].s.mn[RP_MONTH]    = RecVal{ 1000, spike1 };
        assert(recRebuild(r, RQ_TEMP, T0 + 300 * 269, T0 + 300 * 271, lt, now, extremeFn, nullptr) == 2);
        assert(r.e[RQ_TEMP].s.mx[RP_YESTERDAY].v == 19.5f && r.e[RQ_TEMP].s.mx[RP_YESTERDAY].t == (uint32_t)(T0 + 7200));   // the bucket end
        assert(r.e[RQ_TEMP].s.mx[RP_MONTH].v == 19.5f && r.e[RQ_TEMP].s.mx[RP_MONTH].t == (uint32_t)(T0 + 7200));
        assert(r.e[RQ_TEMP].s.mx[RP_ALL].v == 60 && r.e[RQ_TEMP].s.mx[RP_ALL].t == spike2);   // outside the range: untouched
        assert(r.e[RQ_TEMP].s.mx[RP_TODAY].v == 16 && r.e[RQ_TEMP].s.mn[RP_ALL].v == 10.5f);
        assert(recRebuild(r, RQ_TEMP, T0 + 1200, T0 + 1500, lt, now, extremeFn, nullptr) == 1);
        assert(r.e[RQ_TEMP].s.mx[RP_ALL].v == 19.5f && r.e[RQ_TEMP].s.mx[RP_ALL].t == (uint32_t)(T0 + 7200));
        // a period without data: none
        assert(recRebuild(r, RQ_PRESS, T0 + 300 * 269, T0 + 300 * 271, lt, now, extremeFn, nullptr) == 2);
        assert(r.e[RQ_PRESS].s.mx[RP_MONTH].t == 0 && r.e[RQ_PRESS].s.mn[RP_MONTH].t == 0);
        // rain rate is not recorded here: nothing to rebuild with, records of other quantities untouched
        assert(recRebuild(r, RQ_RAINRATE, 0, now, lt, now, extremeFn, nullptr) == 0);
    }
}

// The open buckets and the open day lose the range's values too, rebuilt from what remains
static void checkOpenBuckets()
{
    startAt(true);
    for (int k = 1; k <= 14; k++) cycle(k, (k == 5 || k == 14) ? 60.0f : tempOf(k), 50.0f);
    // hour 0 closed (k = 13 opened hour 1), the day is open and holds hour 0; the 5-min bucket k = 14 and hour 1 are open
    assert(coarse.count == 1 && daily.count == 0 && accOf(daily, "station.temp", 0).n == 1 && near(accOf(daily, "station.temp", 2).a, 60.0f));
    assert(accOf(fine, "station.temp", 0).n == 1 && accOf(coarse, "station.temp", 0).n == 2 && near(accOf(coarse, "station.temp", 2).a, 60.0f));

    assert(historyRemove("station.temp", T0 + 1200, T0 + 1500) == 2);   // 5-min entry k = 5, hour 0
    {
        const Stat st = hourStat(0, [](int k) { return k == 5; });
        assert(near(cell(coarse, "station.temp", 1, T0 + 3600), st.mn, 0.11f) && near(cell(coarse, "station.temp", 2, T0 + 3600), st.mx, 0.11f) && near(st.mx, 16.0f));
        assert(accOf(daily, "station.temp", 0).n == 1 && near(accOf(daily, "station.temp", 2).a, 16.0f) && near(accOf(daily, "station.temp", 1).a, st.mn, 0.11f));   // re-merged from the hour
        assert(near(accOf(coarse, "station.temp", 2).a, 60.0f));   // the open hour is not in the range
    }
    // cycle 14 is still in the open 5-min bucket (no finished entry): 0 entries, but the open buckets lose it
    assert(historyRemove("station.temp", T0 + 3900, T0 + 4200) == 0);
    assert(accOf(fine, "station.temp", 0).n == 0 && accOf(fine, "station.hum", 0).n == 1 && fine.open->cycles == 1);   // humidity and the cycle count stay
    assert(accOf(coarse, "station.temp", 0).n == 1 && near(accOf(coarse, "station.temp", 2).a, 16.5f) && near(accOf(coarse, "station.temp", 1).a, 16.5f) && accOf(coarse, "station.hum", 0).n == 2);
    assert(accOf(daily, "station.temp", 0).n == 1 && near(accOf(daily, "station.temp", 2).a, 16.0f));
    // the live point of the 24h chart: the open bucket has no temperature, but humidity
    {
        HistoryQuery q;
        assert(historyParseQuery("24h", nullptr, nullptr, q));
        HistSnapshot s;
        const char* refs[2] = { "station.temp", "station.hum" };
        assert(historySnapshot(q, refs, 2, s) && s.n == 2);
        const size_t last = s.points - 1;
        assert(std::isnan(s.val[0].v[last]) && !std::isnan(s.val[1].v[last]));
        historySnapshotFree(s);
    }
}

// DS18B20 probe, custom value, partial overlap, wind: each value alone, the others untouched
static void checkProbesAndSeries()
{
    startAt(true);
    for (int k = 1; k <= 60; k++) {
        const bool spike = k == 14 || k == 15;
        const float ds[3] = { 15.0f, spike ? 99.0f : 16.0f, 17.0f };
        const float ser = spike ? 80.0f : 30.0f;
        cycle(k, 20.0f, 50.0f, ds, &ser);
    }
    const int64_t hour1 = T0 + 7200;
    assert(cell(coarse, "@DS20000.temp", 0, hour1) > 16.0f);
    assert(has(fine, "@L510F65.moist", T0 + 300 * 14));

    // partial overlap: only the window of cycle 14 (T0 + 3900 .. 4200) is touched
    assert(historyRemove("@DS20000.temp", T0 + 4000, T0 + 4100) == 2);   // the 5-min entry and the hour (rebuilt, the spike of 15 remains)
    assert(!has(fine, "@DS20000.temp", T0 + 300 * 14) && near(cell(fine, "@DS20000.temp", 0, T0 + 300 * 15), 99.0f));
    assert(cell(coarse, "@DS20000.temp", 0, hour1) > 16.0f);
    assert(historyRemove("@DS20000.temp", T0 + 4200, T0 + 4500) == 2);
    {
        assert(near(cell(coarse, "@DS20000.temp", 0, hour1), 16.0f, 0.06f) && near(cell(coarse, "@DS10000.temp", 0, hour1), 15.0f) && near(cell(coarse, "@DS30000.temp", 0, hour1), 17.0f));   // 13, 16 .. 24: all 16.0
        assert(!has(fine, "@DS20000.temp", T0 + 300 * 15) && near(cell(fine, "@DS10000.temp", 0, T0 + 300 * 15), 15.0f) && near(cell(fine, "@DS30000.temp", 0, T0 + 300 * 15), 17.0f));
        assert(has(fine, "station.temp", T0 + 300 * 15) && has(fine, "station.hum", T0 + 300 * 15));
    }
    assert(has(fine, "@L510F65.moist", T0 + 300 * 14));   // another value

    // the custom value
    assert(historyRemove("@L510F65.moist", T0 + 3900, T0 + 4500) == 3);   // 2 x 5-min, the hour
    assert(!has(fine, "@L510F65.moist", T0 + 300 * 14) && !has(fine, "@L510F65.moist", T0 + 300 * 15) && has(fine, "@L510F65.moist", T0 + 300 * 16));
    assert(near(cell(coarse, "@L510F65.moist", 0, hour1), 30.0f, 0.06f));
    {
        HistoryQuery q;
        assert(historyParseQuery("24h", nullptr, nullptr, q));
        HistSnapshot s;
        const char* refs[2] = { "@L510F65.moist", "@DS20000.temp" };
        assert(historySnapshot(q, refs, 2, s) && s.n == 2);
        assert(std::isnan(s.val[0].v[13]) && !std::isnan(s.val[0].v[12]) && std::isnan(s.val[1].v[13]) && !std::isnan(s.val[1].v[12]));
        historySnapshotFree(s);
    }
    // a value that is not recorded
    assert(historyRemove("@L510F65.nothing", T0, T0 + 3600) == -2 && historyRemove("", T0, T0 + 3600) == -2 && historyRemove("station.uv", T0, T0 + 3600) == -2);

    // gust, poked into a 5-min entry: this build has no wind source
    {
        const size_t at = entryAt(fine, T0 + 300 * 30);
        cellSet(cols[findCol("station.gust", 0)], HT_FINE, at, 12.34f);
        float v; int64_t t;
        assert(historyExtreme("station.gust", true, T0, T0 + 86400, v, t) && near(v, 12.34f) && t == T0 + 300 * 30);
        assert(historyRemove("station.gust", T0 + 300 * 29, T0 + 300 * 30) == 1);
        assert(std::isnan(cell(fine, "station.gust", 0, T0 + 300 * 30)));
        assert(!historyExtreme("station.gust", true, T0, T0 + 86400, v, t));
        // temperature: highest bucket value, with the bucket end
        assert(historyExtreme("station.temp", true, T0, T0 + 86400, v, t) && near(v, 20.0f) && t == T0 + 300);
        assert(!historyExtreme("station.temp", true, T0 + 100 * 86400, T0 + 101 * 86400, v, t));
        assert(!historyExtreme("station.uv", true, T0, T0 + 86400, v, t));
    }
}

static void checkNoClockAndNames()
{
    startAt(false);
    for (int k = 1; k <= 3; k++) {
        delay(300000);
        float v[S_N] = {}; bool ok[S_N] = {};
        v[S_TEMP] = 20; ok[S_TEMP] = true;
        pushHistorySample(v, ok);
    }
    float v; int64_t t;
    assert(historyRemove("station.temp", T0, T0 + 600) == -1);
    assert(!historyExtreme("station.temp", true, 0, T0 + 600, v, t));
    assert(historyRemove("nothing", T0, T0 + 600) == -1);   // without the clock the answer is the clock's
}

int main()
{
    checkTemperatureSpike();
    checkOpenBuckets();
    checkProbesAndSeries();
    checkNoClockAndNames();
    return 0;
}
