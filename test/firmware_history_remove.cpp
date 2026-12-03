// Removing wrong values from the history (history.cpp historyRemove() /
// historyExtreme(), records.cpp recordsRebuild()): a spike marked in the
// 5-min tier is gone from all tiers, the coarser buckets and the records are
// rebuilt from what remains. history.cpp is compiled in (see
// firmware_history.cpp for the host stubs).
#define historyPressureAgo hostStubPressureAgo
#define historyTempAgo     hostStubTempAgo
#define historyRainSum     hostStubRainSum
#include "host/runtime.cpp"
#undef historyPressureAgo
#undef historyTempAgo
#undef historyRainSum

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

// Empty history, clock synced so that the first cycle (after delay) ends at T0 + 300
static void startAt(bool synced)
{
    setenv("TZ", "UTC0", 1); tzset();
    historyAllocate();
    for (Tier* t : TIERS) { t->head = t->count = 0; *t->open = OpenBucket{}; }
    dailyPrimed = false;
    hourPrimePending = false;
    clockOffset = 0; clockOffsetFromEpoch = false;
    hostSynced = synced;
    hostEpochAtZero = T0 - 1;
    hostNow = 1000;
    gCfg.windEn = 0; gCfg.rfEn = 0; gCfg.rainEn = 1;
    bus1Count = 0;
}

static float tempOf(int k) { return 10.0f + (k % 20) * 0.5f; }

static void cycle(int k, float temp, float hum, const float* ds = nullptr, const float* ser = nullptr)
{
    delay(300000);
    int64_t e;
    assert(epochNow(e) && e == T0 + 300LL * k);
    gSrc.tempValid = gSrc.humValid = true;
    gSrc.tempC = temp;
    gSrc.humidity = hum;
    rainMM = 0.1f;
    if (ds) { bus1Count = 3; for (int i = 0; i < 3; i++) bus1Temps[i] = ds[i]; }
    float v[SERIES_MAX] = {};
    bool ok[SERIES_MAX] = {};
    if (ser) { v[0] = *ser; ok[0] = true; }
    pushHistorySample(v, ok);
}

// the entry of a tier whose window ends at epoch `end`
static int findAt(const Tier& t, int64_t end)
{
    for (size_t i = 0; i < t.count; i++) {
        const size_t at = ((t.count < t.capacity ? 0 : t.head) + i) % t.capacity;
        if (alignedOf(t.ring[at].bucketEndSec) == end) return (int)at;
    }
    return -1;
}
static const HistorySample& entry(const Tier& t, int64_t end)
{
    const int at = findAt(t, end);
    assert(at >= 0);
    return t.ring[at];
}
static bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
static bool hasTemp(const HistorySample& s) { return s.validMask & VALID_BME280; }

struct Stat { long mean, mn, mx; };   // x10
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
    return { lroundf(sum / n * 10), lroundf(mn * 10), lroundf(mx * 10) };
}
static bool nothingRemoved(int) { return false; }
static bool lateRemoved(int k) { return k == 270 || k == 271; }

static bool extremeFn(RecQty q, bool wantMax, int64_t from, int64_t to, RecVal& out, void*)
{
    static const HistoryGroup g[RQ_COUNT] = { HG_TEMP, HG_HUM, HG_PRESS, HG_WIND, HG_COUNT };
    float v; int64_t t;
    if (g[q] == HG_COUNT || !historyExtreme(g[q], wantMax, from, to, v, t)) return false;
    out = RecVal{ v, (uint32_t)t };
    return true;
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
    assert(entry(coarse, h22).tempMaxCx10 == 600 && entry(daily, dayEnd).tempMaxCx10 == 600);
    const uint32_t gf = historyGeneration(HT_FINE), gh = historyGeneration(HT_HOURLY), gd = historyGeneration(HT_DAILY);
    const HistorySample hum270 = entry(fine, T0 + 300 * 270);

    // 1) cycles 270, 271 (the window of 270 starts at T0 + 300 x 269)
    int n = historyRemove(HG_TEMP, 0, T0 + 300 * 269, T0 + 300 * 271);
    assert(n == 4);   // 2 x 5-min, the hour, the day
    assert(!hasTemp(entry(fine, T0 + 300 * 270)) && !hasTemp(entry(fine, T0 + 300 * 271)));
    assert(hasTemp(entry(fine, T0 + 300 * 269)) && hasTemp(entry(fine, T0 + 300 * 272)));
    assert(entry(fine, T0 + 300 * 270).tempMaxCx10 == 0);
    // the other groups of the same entries stay: humidity, rain
    const HistorySample& f270 = entry(fine, T0 + 300 * 270);
    assert((f270.validMask & VALID_HUM) && f270.humidityX2 == hum270.humidityX2 && (f270.validMask & VALID_RAIN) && f270.rainAmountX100 == hum270.rainAmountX100);
    {
        const HistorySample& h = entry(coarse, h22);   // the hour of cycles 265 .. 276, 10 of them remain
        const Stat st = hourStat(22, lateRemoved);
        assert(labs(h.tempCx10 - st.mean) <= 1 && h.tempMinCx10 == st.mn && h.tempMaxCx10 == st.mx);
        assert(h.tempMaxCx10 < 600 && (h.validMask & VALID_HUM) && (h.validMask & VALID_RAIN));
        assert(h.cycles == 12);   // the number of cycles stays
    }
    {   // the day: its hours; hour 0 still has the spike of cycle 5
        const HistorySample& d = entry(daily, dayEnd);
        assert(d.tempMaxCx10 == 600);
    }
    assert(historyGeneration(HT_FINE) == gf + 1 && historyGeneration(HT_HOURLY) == gh + 1 && historyGeneration(HT_DAILY) == gd + 1);

    // 2) cycle 5: its hour (0) lies before the 5-min tier's first entry: cleared, not rebuilt
    n = historyRemove(HG_TEMP, 0, T0 + 1200, T0 + 1500);
    assert(n == 3);   // the 5-min entry, the hour (cleared), the day
    assert(!hasTemp(entry(fine, T0 + 1500)));
    {
        const HistorySample& h = entry(coarse, h0);
        assert(!hasTemp(h) && h.tempMaxCx10 == 0 && (h.validMask & VALID_HUM) && (h.validMask & VALID_RAIN));
        const HistorySample& d = entry(daily, dayEnd);
        float sum = 0; long mn = 99999, mx = -99999; int cnt = 0;
        for (int h2 = 1; h2 < 24; h2++) {
            const Stat st = hourStat(h2, h2 == 22 ? lateRemoved : nothingRemoved);
            sum += st.mean / 10.0f; mn = st.mn < mn ? st.mn : mn; mx = st.mx > mx ? st.mx : mx; cnt++;
        }
        assert(hasTemp(d) && labs(d.tempCx10 - lroundf(sum / cnt * 10)) <= 1 && d.tempMinCx10 == mn && d.tempMaxCx10 == mx && mx == 195);
    }
    // removing again changes nothing
    const uint32_t g2 = historyGeneration(HT_FINE);
    assert(historyRemove(HG_TEMP, 0, T0 + 1200, T0 + 1500) == 0 && historyGeneration(HT_FINE) == g2);
    // a range without entries
    assert(historyRemove(HG_TEMP, 0, T0 + 10 * 86400, T0 + 10 * 86400 + 600) == 0);

    // the history JSON shows gaps, not 0
    {
        JsonDocument doc;
        HistoryQuery q;
        assert(historyParseQuery("24h", nullptr, nullptr, q));
        buildHistoryJson(doc, q);
        size_t gaps = 0;
        for (JsonVariant v : doc["temp"].as<JsonArray>()) gaps += v.isNull();
        assert(gaps == 3 && !doc["humidityPct"][0].isNull());   // cycles 5, 270, 271
    }

    // records: the maxima of yesterday / this month rebuilt (the best remaining 5-min value is 19.5, first at hour 1)
    {
        int64_t now;
        assert(epochNow(now));
        const time_t tt = (time_t)now;
        struct tm lt;
        gmtime_r(&tt, &lt);
        Records r;
        r.ymd = 20260611;
        const uint32_t spike1 = T0 + 81000, spike2 = T0 + 1500;
        r.mx[RQ_TEMP][RP_YESTERDAY] = RecVal{ 60, spike1 };
        r.mx[RQ_TEMP][RP_MONTH]     = RecVal{ 60, spike1 };
        r.mx[RQ_TEMP][RP_ALL]       = RecVal{ 60, spike2 };
        r.mx[RQ_TEMP][RP_TODAY]     = RecVal{ 16, (uint32_t)(T0 + 86700) };
        r.mn[RQ_TEMP][RP_ALL]       = RecVal{ 10.5f, (uint32_t)(T0 + 300) };
        r.mx[RQ_PRESS][RP_MONTH]    = RecVal{ 1020, spike1 };   // no pressure in this history
        r.mn[RQ_PRESS][RP_MONTH]    = RecVal{ 1000, spike1 };
        assert(recordsRebuild(r, RQ_TEMP, T0 + 300 * 269, T0 + 300 * 271, lt, now, extremeFn, nullptr) == 2);
        assert(r.mx[RQ_TEMP][RP_YESTERDAY].v == 19.5f && r.mx[RQ_TEMP][RP_YESTERDAY].t == (uint32_t)(T0 + 7200));   // the bucket end
        assert(r.mx[RQ_TEMP][RP_MONTH].v == 19.5f && r.mx[RQ_TEMP][RP_MONTH].t == (uint32_t)(T0 + 7200));
        assert(r.mx[RQ_TEMP][RP_ALL].v == 60 && r.mx[RQ_TEMP][RP_ALL].t == spike2);   // outside the range: untouched
        assert(r.mx[RQ_TEMP][RP_TODAY].v == 16 && r.mn[RQ_TEMP][RP_ALL].v == 10.5f);
        assert(recordsRebuild(r, RQ_TEMP, T0 + 1200, T0 + 1500, lt, now, extremeFn, nullptr) == 1);
        assert(r.mx[RQ_TEMP][RP_ALL].v == 19.5f && r.mx[RQ_TEMP][RP_ALL].t == (uint32_t)(T0 + 7200));
        // a period without data: none
        assert(recordsRebuild(r, RQ_PRESS, T0 + 300 * 269, T0 + 300 * 271, lt, now, extremeFn, nullptr) == 2);
        assert(r.mx[RQ_PRESS][RP_MONTH].t == 0 && r.mn[RQ_PRESS][RP_MONTH].t == 0);
        // rain rate is not in the history: nothing to rebuild with, records of other quantities untouched
        assert(recordsRebuild(r, RQ_RAINRATE, 0, now, lt, now, extremeFn, nullptr) == 0);
    }
}

// The open buckets and the open day lose the range's values too, rebuilt from what remains
static void checkOpenBuckets()
{
    startAt(true);
    for (int k = 1; k <= 14; k++) cycle(k, (k == 5 || k == 14) ? 60.0f : tempOf(k), 50.0f);
    // hour 0 closed (k = 13 opened hour 1), the day is open and holds hour 0; the 5-min bucket k = 14 and hour 1 are open
    assert(coarse.count == 1 && daily.count == 0 && daily.open->bmeCount == 1 && daily.open->tempMax == 60.0f);
    assert(fine.open->bmeCount == 1 && coarse.open->bmeCount == 2 && coarse.open->tempMax == 60.0f);

    assert(historyRemove(HG_TEMP, 0, T0 + 1200, T0 + 1500) == 2);   // 5-min entry k = 5, hour 0
    {
        const Stat st = hourStat(0, [](int k) { return k == 5; });
        const HistorySample& h = entry(coarse, T0 + 3600);
        assert(h.tempMinCx10 == st.mn && h.tempMaxCx10 == st.mx && st.mx == 160);
        assert(daily.open->bmeCount == 1 && daily.open->tempMax == 16.0f && daily.open->tempMin == st.mn / 10.0f);   // re-merged from the hour
        assert(coarse.open->tempMax == 60.0f);   // the open hour is not in the range
    }
    // cycle 14 is still in the open 5-min bucket (no finished entry): 0 entries, but the open buckets lose it
    assert(historyRemove(HG_TEMP, 0, T0 + 3900, T0 + 4200) == 0);
    assert(fine.open->bmeCount == 0 && fine.open->humCount == 1 && fine.open->cycles == 1);   // humidity and the cycle count stay
    assert(coarse.open->bmeCount == 1 && coarse.open->tempMax == 16.5f && coarse.open->tempMin == 16.5f && coarse.open->humCount == 2);
    assert(daily.open->bmeCount == 1 && daily.open->tempMax == 16.0f);
    // the live point of the 24h chart: the open bucket has no temperature, but humidity
    {
        JsonDocument doc;
        HistoryQuery q;
        assert(historyParseQuery("24h", nullptr, nullptr, q));
        buildHistoryJson(doc, q);
        const size_t last = doc["ageSec"].size() - 1;
        assert(doc["temp"][last].isNull() && !doc["humidityPct"][last].isNull());
    }
}

// DS18B20 probe, custom series slot, partial overlap, wind: each group alone, the others untouched
static void checkProbesAndSeries()
{
    startAt(true);
    SeriesDef defs[SERIES_MAX];
    snprintf(defs[0].name, sizeof(defs[0].name), "Soil");
    strcpy(defs[0].sensorInternalId, "L510F65");
    defs[0].field = SF_MOIST;
    historySeriesConfigure(defs, SERIES_MAX);
    for (int k = 1; k <= 60; k++) {
        const bool spike = k == 14 || k == 15;
        const float ds[3] = { 15.0f, spike ? 99.0f : 16.0f, 17.0f };
        const float ser = spike ? 80.0f : 30.0f;
        cycle(k, 20.0f, 50.0f, ds, &ser);
    }
    const int64_t hour1 = T0 + 7200;
    assert(entry(coarse, hour1).ds18b20X10[1] > 160);
    auto serAt = [](const Tier& t, int64_t end) { return t.ser[0][findAt(t, end)]; };
    assert(serAt(fine, T0 + 300 * 14) != SERIES_GAP);

    // partial overlap: only the window of cycle 14 (T0 + 3900 .. 4200) is touched
    assert(historyRemove(HG_DS18B20, 1, T0 + 4000, T0 + 4100) == 2);   // the 5-min entry and the hour (rebuilt, the spike of 15 remains)
    assert(entry(fine, T0 + 300 * 14).ds18b20X10[1] == DS18B20_INVALID_X10 && entry(fine, T0 + 300 * 15).ds18b20X10[1] == 990);
    assert(entry(coarse, hour1).ds18b20X10[1] > 160);
    assert(historyRemove(HG_DS18B20, 1, T0 + 4200, T0 + 4500) == 2);
    {
        const HistorySample& h = entry(coarse, hour1);   // 13, 16 .. 24: all 16.0
        assert(h.ds18b20X10[1] == 160 && h.ds18b20X10[0] == 150 && h.ds18b20X10[2] == 170);
        const HistorySample& f = entry(fine, T0 + 300 * 15);
        assert(f.ds18b20X10[1] == DS18B20_INVALID_X10 && f.ds18b20X10[0] == 150 && f.ds18b20X10[2] == 170 && hasTemp(f) && (f.validMask & VALID_HUM));
    }
    assert(serAt(fine, T0 + 300 * 14) != SERIES_GAP);   // the series is another group

    // the custom series slot
    assert(historyRemove(HG_SERIES, 0, T0 + 3900, T0 + 4500) == 3);   // 2 x 5-min, the hour
    assert(serAt(fine, T0 + 300 * 14) == SERIES_GAP && serAt(fine, T0 + 300 * 15) == SERIES_GAP && serAt(fine, T0 + 300 * 16) != SERIES_GAP);
    assert(near(seriesDecode(SF_MOIST, serAt(coarse, hour1)), 30.0f));
    {
        JsonDocument doc;
        HistoryQuery q;
        assert(historyParseQuery("24h", nullptr, nullptr, q));
        buildHistoryJson(doc, q);
        assert(doc["series"][0]["values"][13].isNull() && !doc["series"][0]["values"][12].isNull());
        assert(doc["ds18b20_1"][13].isNull() && !doc["ds18b20_0"][13].isNull());
    }
    // an undefined slot / probe
    assert(historyRemove(HG_SERIES, 1, T0, T0 + 3600) == -2 && historyRemove(HG_DS18B20, 3, T0, T0 + 3600) == -2 && historyRemove(HG_COUNT, 0, T0, T0 + 3600) == -2);

    // wind (speed, gust and direction together), poked into a 5-min entry: this build has no wind source
    {
        const int at = findAt(fine, T0 + 300 * 30);
        fine.ring[at].validMask |= VALID_WIND;
        fine.ring[at].windGustX100 = 1234; fine.ring[at].windSpeedX100 = 500; fine.ring[at].windDirDeg = 90;
        float v; int64_t t;
        assert(historyExtreme(HG_WIND, true, T0, T0 + 86400, v, t) && near(v, 12.34f) && t == T0 + 300 * 30);
        assert(!historyExtreme(HG_WIND, false, T0, T0 + 86400, v, t));
        assert(historyRemove(HG_WIND, 0, T0 + 300 * 29, T0 + 300 * 30) == 1);
        assert(!(fine.ring[at].validMask & VALID_WIND) && !fine.ring[at].windGustX100 && !fine.ring[at].windDirDeg);
        assert(!historyExtreme(HG_WIND, true, T0, T0 + 86400, v, t));
        // temperature: lowest / highest bucket value, with the bucket end
        assert(historyExtreme(HG_TEMP, true, T0, T0 + 86400, v, t) && near(v, 20.0f) && t == T0 + 300);
        assert(!historyExtreme(HG_TEMP, true, T0 + 100 * 86400, T0 + 101 * 86400, v, t));
    }
    SeriesDef none[SERIES_MAX];
    historySeriesConfigure(none, SERIES_MAX);
}

static void checkNoClockAndNames()
{
    startAt(false);
    for (int k = 1; k <= 3; k++) { delay(300000); gSrc.tempValid = true; gSrc.tempC = 20; pushHistorySample(); }
    float v; int64_t t;
    assert(historyRemove(HG_TEMP, 0, T0, T0 + 600) == -1);
    assert(!historyExtreme(HG_TEMP, true, 0, T0 + 600, v, t));
    assert(historyRemove(HG_COUNT, 0, T0, T0 + 600) == -2);

    HistoryGroup g;
    int s;
    assert(historyGroupParse("temp", g, s) && g == HG_TEMP);
    assert(historyGroupParse("hum", g, s) && g == HG_HUM && historyGroupParse("press", g, s) && g == HG_PRESS);
    assert(historyGroupParse("wind", g, s) && g == HG_WIND && historyGroupParse("uv", g, s) && g == HG_UV && historyGroupParse("battery", g, s) && g == HG_BATTERY);
    assert(historyGroupParse("ds1", g, s) && g == HG_DS18B20 && s == 0 && historyGroupParse("ds3", g, s) && s == 2);
    assert(historyGroupParse("series1", g, s) && g == HG_SERIES && s == 0 && historyGroupParse("series32", g, s) && s == 31);
    for (const char* bad : { "ds0", "ds4", "series0", "series33", "series", "ds", "tempx", "rain", "", "series1x", "ds-1" }) assert(!historyGroupParse(bad, g, s));
    assert(!historyGroupParse(nullptr, g, s));
}

int main()
{
    checkTemperatureSpike();
    checkOpenBuckets();
    checkProbesAndSeries();
    checkNoClockAndNames();
    return 0;
}
