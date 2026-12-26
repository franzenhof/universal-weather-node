// History (src/history.cpp, step 4f: columns of recorded values): buckets on fixed windows (one ring entry per
// window, gaps for windows without a cycle), rain windows never longer than
// nominal, trend samples not younger than nominal.
// history.cpp is compiled into this file: the host build has no FreeRTOS
// mutex functions, and runtime.cpp's "no history" stubs are renamed away.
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

#include "sources.h"
#include "station_table.h"
#include <cassert>
#include <cmath>

// Wall clock for the bucket alignment: off until a test "syncs" it.
static bool hostSynced = false;
static int64_t hostEpochAtZero = 0;
bool epochNow(int64_t& out)
{
    if (!hostSynced) return false;
    out = hostEpochAtZero + (int64_t)(millis() / 1000);
    return true;
}

// ---- the station as recorded values: what the node's defaults record (hist_cfg.h mdHistory()) ----
enum { V_T, V_H, V_P, V_W, V_G, V_D, V_R, V_RR, V_BAT, V_UVV, V_UV, V_DS0, V_DS1, V_DS2, V_STN };   // spec index
struct StnDef { const char* ref; uint8_t agg, band, vec, f32; float step; const char* json[3]; };
static const StnDef STN[V_STN] = {
    { "station.temp",      HAGG_MEAN, 1, 0, 0, 0.1f,  { "temp", "tempMin", "tempMax" } },
    { "station.hum",       HAGG_MEAN, 1, 0, 0, 0.1f,  { "humidityPct", "humMin", "humMax" } },
    { "station.qnh",       HAGG_MEAN, 1, 0, 0, 0.1f,  { "pressureQnh", "pressMin", "pressMax" } },
    { "station.wind",      HAGG_MEAN, 0, 0, 0, 0.01f, { "windSpeed", nullptr, nullptr } },
    { "station.gust",      HAGG_MAX,  0, 0, 0, 0.01f, { "windGust", nullptr, nullptr } },
    { "station.dir",       HAGG_MEAN, 0, 1, 0, HC_DIR_STEP, { "windDirDeg", nullptr, nullptr } },
    { "station.rain",      HAGG_SUM,  0, 0, 0, 0.01f, { "rainMm", nullptr, nullptr } },
    { "station.rain.rate", HAGG_MEAN, 0, 0, 1, 0.0f,  { "rainRate", nullptr, nullptr } },
    { "@BAT0000.volt",     HAGG_MEAN, 0, 0, 0, 0.01f, { "batteryVolt", nullptr, nullptr } },
    { "@UVI0000.volt",     HAGG_MEAN, 0, 0, 0, 0.01f, { "uvSensorVolts", nullptr, nullptr } },
    { "station.uv",        HAGG_MEAN, 0, 0, 1, 0.0f,  { "uvIndex", nullptr, nullptr } },
    { "@DS10000.temp",     HAGG_MEAN, 0, 0, 0, 0.1f,  { "ds18b20_0", nullptr, nullptr } },
    { "@DS20000.temp",     HAGG_MEAN, 0, 0, 0, 0.1f,  { "ds18b20_1", nullptr, nullptr } },
    { "@DS30000.temp",     HAGG_MEAN, 0, 0, 0, 0.1f,  { "ds18b20_2", nullptr, nullptr } },
};
// extra recorded values after the station's (a test's own): ref, aggregation, step
struct ExtraDef { char ref[HIST_REF_LEN]; uint8_t agg; uint8_t f32; float step; };
static ExtraDef extras[8];
static int nExtras = 0;
static float xv[8];
static bool  xok[8];

static void configureStation()
{
    HistSpec sp[V_STN + 8];
    int n = 0;
    for (int i = 0; i < V_STN; i++) {
        sp[n] = HistSpec();
        strlcpy(sp[n].ref, STN[i].ref, sizeof sp[n].ref);
        sp[n].agg = STN[i].agg; sp[n].band = STN[i].band; sp[n].vec = STN[i].vec; sp[n].f32 = STN[i].f32; sp[n].step = STN[i].step;
        n++;
    }
    for (int i = 0; i < nExtras; i++) {
        sp[n] = HistSpec();
        strlcpy(sp[n].ref, extras[i].ref, sizeof sp[n].ref);
        sp[n].agg = extras[i].agg; sp[n].f32 = extras[i].f32; sp[n].step = extras[i].step;
        n++;
    }
    historyConfigure(sp, n);
}
static void setExtras(int n)
{
    nExtras = n;
    configureStation();
}

// What the node's sampler did with the station's globals (the conditions of the old merge): one cycle
static void pushHistorySample()
{
    float v[V_STN + 8] = {};
    bool ok[V_STN + 8] = {};
    if (srcActive(SV_WIND)) { v[V_W] = stTestSnap().base.windSpeedMs; v[V_G] = stTestSnap().base.windGustMs; v[V_D] = (float)stTestSnap().base.windDirDeg; ok[V_W] = ok[V_G] = ok[V_D] = true; }
    if (srcActive(SV_RAIN)) { v[V_RR] = stTestSnap().base.rainRateMmH; v[V_R] = stTestSnap().base.rainMm; ok[V_RR] = ok[V_R] = true; }
    if (stTestSnap().tempValid) { v[V_T] = stTestSnap().tempC; ok[V_T] = true; }
    if (stTestSnap().tempValid && stTestSnap().humValid) { v[V_H] = stTestSnap().humidity; ok[V_H] = true; }
    if (stTestSnap().qnhValid) { v[V_P] = stTestSnap().pressSeaHpa; ok[V_P] = true; }
    if (gCfg.lipoEn) { v[V_BAT] = batteryVolt; ok[V_BAT] = true; }
    for (int i = 0; i < 3 && i < bus1Count; i++) if (bus1Temps[i] != -127.0f) { v[V_DS0 + i] = bus1Temps[i]; ok[V_DS0 + i] = true; }
    for (int i = 0; i < nExtras; i++) { v[V_STN + i] = xv[i]; ok[V_STN + i] = xok[i]; }
    ::pushHistorySample(v, ok);
}

// The points of a window as the old JSON (names of the station's values; the test's extras under "extra"), null = gap
static void buildHistoryJson(JsonDocument& doc, const HistoryQuery& q)
{
    doc.clear();
    HistSnapshot snap;
    assert(historySnapshot(q, nullptr, 0, snap));
    doc["range"] = q.range;
    doc["res"] = HISTORY_TIER_NAMES[snap.tier];
    doc["bucketSec"] = snap.bucketSec;
    JsonArray age = doc["ageSec"].to<JsonArray>();
    for (size_t i = 0; i < snap.points; i++) age.add(snap.age[i]);
    for (const StnDef& d : STN) for (const char* j : d.json) if (j) doc[j].to<JsonArray>();
    for (int k = 0; k < snap.n; k++) {
        const HistSnapshotValue& sv = snap.val[k];
        const StnDef* def = nullptr;
        for (const StnDef& d : STN) if (!strcmp(d.ref, sv.ref)) def = &d;
        float* arrs[3] = { sv.v, sv.mn, sv.mx };
        for (int part = 0; part < 3; part++) {
            if (!arrs[part]) continue;
            JsonArray a = def ? doc[def->json[part]].as<JsonArray>() : doc["extra"][std::string(sv.ref)][part == 0 ? "values" : part == 1 ? "min" : "max"].to<JsonArray>();
            for (size_t i = 0; i < snap.points; i++) { if (std::isnan(arrs[part][i])) a.add(nullptr); else a.add(arrs[part][i]); }
        }
    }
    historySnapshotFree(snap);
}

// The ranges of before (24h / 7d) by name
static void buildHistoryJson(JsonDocument& doc, bool coarseRange)
{
    HistoryQuery q;
    assert(historyParseQuery(coarseRange ? "7d" : "24h", nullptr, nullptr, q));
    buildHistoryJson(doc, q);
}

// Empty history, clock not synced, uptime phaseMs past a 5-min boundary.
static void resetHistory(unsigned long phaseMs)
{
    historyAllocate();
    for (Tier* t : TIERS) { t->head = t->count = 0; resetOpen(*t->open); t->gen++; }
    dailyPrimed = false;
    hourPrimePending = false;
    clockOffset = 0; clockOffsetFromEpoch = false;
    hostSynced = false;
    hostNow = phaseMs;
}

static bool near(float a, float b, float tol = 1e-3f) { return std::fabs(a - b) < tol; }

// Checks one range's JSON: `buckets` finished entries plus the open one,
// evenly spaced by bucketSec, the oldest ending about buckets x bucketSec ago
// (+- one bucket); finished entry i has rain rainOf(i) (< 0: a gap, null).
template <typename F>
static void checkRange(bool coarseRange, size_t buckets, unsigned long bucketSec, F rainOf)
{
    JsonDocument doc;
    buildHistoryJson(doc, coarseRange);
    JsonArray age = doc["ageSec"], rain = doc["rainMm"], temp = doc["temp"];
    assert(age.size() == buckets + 1 && rain.size() == age.size() && temp.size() == age.size());
    long span = age[0].as<long>();
    long nominal = (long)(buckets * bucketSec);
    assert(span >= nominal - (long)bucketSec && span <= nominal + (long)bucketSec);
    assert(age[buckets].as<long>() == 0);   // the open bucket, newest
    for (size_t i = 0; i < buckets; i++) {
        if (i + 1 < buckets) assert(age[i].as<long>() - age[i + 1].as<long>() == (long)bucketSec);
        float r = rainOf(i);
        if (r < 0) { assert(rain[i].isNull() && temp[i].isNull()); }
        else       { assert(!rain[i].isNull() && near(rain[i].as<float>(), r) && !temp[i].isNull()); }
    }
}

static void runFor(unsigned long sec, unsigned long stepSec, float rainPerStep)
{
    for (unsigned long t = 0; t < sec; t += stepSec) {
        delay(stepSec * 1000);
        stTestSnap().base.rainMm = rainPerStep;
        pushHistorySample();
    }
}

// ---- Long history (hourly 35 days, local days 2 years) ----

static void useTz(const char* tz) { setenv("TZ", tz, 1); tzset(); }

// 5-min cycles until the uptime reaches untilSec: 0.1 mm rain each, the
// temperature 10 x (day of month % 10) + 0.03 x (5-min slot of the local
// day the cycle ends in), so each day runs from 10 x d (its first slot) up.
static void runCycles(unsigned long untilSec)
{
    while (millis() / 1000 + 300 <= untilSec) {
        delay(300000);
        int64_t e;
        assert(epochNow(e));
        time_t t = (time_t)(e - 1);
        struct tm lt;
        localtime_r(&t, &lt);
        const int slot = (lt.tm_hour * 60 + lt.tm_min) / 5;
        stTestSnap().tempC = (lt.tm_mday % 10) * 10.0f + slot * 0.03f;
        stTestSnap().humidity = 40.0f + slot * 0.1f;          // 40 .. 68.7 % over the day
        stTestSnap().pressSeaHpa = 1000.0f + slot * 0.1f;     // 1000 .. 1028.7 hPa
        stTestSnap().base.rainMm = 0.1f;
        pushHistorySample();
    }
}

static void query(JsonDocument& doc, const char* range, const char* end = nullptr, const char* res = nullptr)
{
    HistoryQuery q;
    assert(historyParseQuery(range, end, res, q));
    buildHistoryJson(doc, q);
    size_t n = doc["ageSec"].size();
    for (const char* k : { "rainMm", "temp", "tempMin", "tempMax", "humMin", "humMax", "pressMin", "pressMax", "windGust" }) assert(doc[k].size() == n);
}

// the size of a v5 blob with `count` entries: header, spine, per column its descriptor and cells
static size_t expectedBlobSize(size_t count)
{
    size_t n = HISTORY_BLOB_HEADER + count * 6;
    for (int i = 0; i < nCols; i++) n += 8 + strlen(cols[i].ref) + count * (cols[i].f32 ? 4 : 2);
    return n;
}

static void checkLongHistory()
{
    gCfg.windEn = 0;
    stTestSnap().tempValid = true;
    stTestSnap().humValid = true;
    stTestSnap().pressValid = stTestSnap().qnhValid = true;

    // API parameters and the plan
    {
        HistoryQuery q;
        assert(historyParseQuery("bogus", nullptr, nullptr, q) && q.rangeSec == 86400 && !strcmp(q.range, "24h"));
        assert(historyParseQuery("30d", "", "", q) && q.rangeSec == 30 * 86400 && q.endEpoch == 0 && q.res == -1);
        assert(historyParseQuery("1y", "1781000000", "1d", q) && q.endEpoch == 1781000000 && q.res == HT_DAILY);
        assert(!historyParseQuery("7d", "17810x", nullptr, q));
        assert(!historyParseQuery("7d", "-5", nullptr, q));
        assert(!historyParseQuery("7d", nullptr, "2h", q));
        int tier;
        uint32_t group;
        historyPlan(86400, 86400, -1, tier, group);            assert(tier == HT_FINE && group == 1);
        historyPlan(86400, 2 * 86400, -1, tier, group);        assert(tier == HT_HOURLY && group == 1);   // yesterday
        historyPlan(7 * 86400, 14 * 86400, -1, tier, group);   assert(tier == HT_HOURLY && group == 1);   // last week
        historyPlan(30 * 86400, 30 * 86400, -1, tier, group);  assert(tier == HT_HOURLY && group == 2);
        historyPlan(30 * 86400, 60 * 86400, -1, tier, group);  assert(tier == HT_DAILY && group == 1);    // last month
        historyPlan(365 * 86400, 730 * 86400, -1, tier, group); assert(tier == HT_DAILY && group == 1);   // last year
        historyPlan(7 * 86400, 7 * 86400, HT_FINE, tier, group); assert(tier == HT_FINE && group == 6);
        assert(historyRangeMaxPoints(86400) == 288 && historyRangeMaxPoints(7 * 86400) == 168);
        assert(historyRangeMaxPoints(30 * 86400) == 360 && historyRangeMaxPoints(365 * 86400) == 365);
    }

    // UTC days: rollover as soon as a day's last hour is in, daily rain sum,
    // min / max of the cycle values, mean of the hourly means.
    useTz("UTC0");
    resetHistory(0);
    hostSynced = true;
    hostEpochAtZero = 1781049600;   // 2026-06-10 00:00 UTC at uptime 0
    runCycles(3 * 86400 + 300);     // 3 days + the first cycle of the 4th
    assert(daily.count == 3 && !daily.open->started);
    JsonDocument doc;
    query(doc, "1y");
    assert(!strcmp(doc["res"], "1d") && doc["bucketSec"] == 86400 && !strcmp(doc["range"], "1y"));
    {
        JsonArray age = doc["ageSec"], rain = doc["rainMm"], t = doc["temp"], lo = doc["tempMin"], hi = doc["tempMax"];
        assert(age.size() == 4 && age[3] == 0);
        for (int d = 0; d < 3; d++) {
            const float base = ((10 + d) % 10) * 10.0f;   // June 10, 11, 12
            assert(age[d].as<long>() == (2 - d) * 86400L + 300);   // ends at midnight
            assert(near(rain[d].as<float>(), 28.8f));
            assert(near(lo[d].as<float>(), base) && std::fabs(hi[d].as<float>() - (base + 8.61f)) < 0.051f);
            assert(std::fabs(t[d].as<float>() - (base + 4.305f)) < 0.06f);
            // humidity / pressure: the day's extremes from the hourly ones (humidity in 0.5 % steps)
            assert(near(doc["humMin"][d].as<float>(), 40.0f) && std::fabs(doc["humMax"][d].as<float>() - 68.7f) <= 0.25f);
            assert(near(doc["pressMin"][d].as<float>(), 1000.0f) && std::fabs(doc["pressMax"][d].as<float>() - 1028.7f) < 0.051f);
            assert(doc["humMin"][d].as<float>() <= doc["humidityPct"][d].as<float>() && doc["humidityPct"][d].as<float>() <= doc["humMax"][d].as<float>());
            assert(doc["pressMin"][d].as<float>() <= doc["pressureQnh"][d].as<float>() && doc["pressureQnh"][d].as<float>() <= doc["pressMax"][d].as<float>());
        }
        assert(near(rain[3].as<float>(), 0.1f));    // the open day: its open hour
    }

    // Node off for two days: the missing day is a gap (null), not 0 and not skipped.
    delay(2UL * 86400 * 1000 - 300000);       // no cycles until day 5 (June 15)
    runCycles(6 * 86400 + 300);
    query(doc, "1y");
    {
        JsonArray age = doc["ageSec"], rain = doc["rainMm"];
        assert(age.size() == 7);                  // June 10 - 15 + the open June 16
        assert(near(rain[3].as<float>(), 0.1f));  // June 13: one cycle
        assert(rain[4].isNull() && doc["temp"][4].isNull());   // June 14: off
        assert(near(rain[5].as<float>(), 28.8f)); // June 15
        for (int i = 0; i + 2 < 7; i++) assert(age[i].as<long>() - age[i + 1].as<long>() == 86400);
    }

    // Ranges and end on the same data (6 days of 5-min cycles)
    query(doc, "30d");                        // hourly tier, 2-h points
    assert(!strcmp(doc["res"], "1h") && doc["bucketSec"] == 7200);
    {
        JsonArray age = doc["ageSec"], rain = doc["rainMm"];
        size_t n = age.size();
        assert(n >= 72 && n <= 74);           // 6 days + 5 min in 2-h points (+ the open hour)
        assert(age[n - 1] == 0);
        size_t full = 0;
        for (size_t i = 0; i + 1 < n; i++) {
            if (i > 0) assert(age[i - 1].as<long>() - age[i].as<long>() >= 3600);
            if (!rain[i].isNull() && near(rain[i].as<float>(), 2.4f)) full++;
        }
        assert(full >= 45);                   // two hours of 1.2 mm each, merged
    }
    int64_t now;
    assert(epochNow(now));
    char end[24];
    snprintf(end, sizeof(end), "%lld", (long long)(now - 12 * 3600));
    query(doc, "24h", end);                   // ending 12 h ago: from the hourly tier
    assert(!strcmp(doc["res"], "1h") && doc["bucketSec"] == 3600);
    {
        JsonArray age = doc["ageSec"];
        assert(age.size() == 24);
        for (JsonVariant a : age) assert(a.as<long>() >= 12 * 3600 && a.as<long>() < 36 * 3600);   // no open point
        for (size_t i = 0; i < 24; i++) {   // June 14 (off) null, June 15 1.2 mm an hour
            const bool off = now - age[i].as<long>() <= 1781049600 + 5 * 86400;
            assert(off ? doc["rainMm"][i].isNull() : near(doc["rainMm"][i].as<float>(), 1.2f));
        }
    }
    query(doc, "24h", end, "5m");             // forced: the 5-min tier only reaches back 24 h, i.e. 12 h of it
    assert(!strcmp(doc["res"], "5m") && doc["bucketSec"] == 300 && doc["ageSec"].size() == 145);   // ages 12 h .. 24 h
    snprintf(end, sizeof(end), "%lld", (long long)(now - 3 * 86400));
    query(doc, "7d", end);                    // "last week" ending 3 days ago
    assert(!strcmp(doc["res"], "1h") && doc["ageSec"].size() >= 70 && doc["ageSec"].size() <= 73);
    for (JsonVariant a : doc["ageSec"].as<JsonArray>()) assert(a.as<long>() >= 3 * 86400);
    snprintf(end, sizeof(end), "%lld", (long long)(now + 999));
    query(doc, "24h", end);                   // an end in the future = now
    assert(doc["ageSec"].size() == HISTORY_FINE_CAPACITY && doc["ageSec"][HISTORY_FINE_CAPACITY - 1] == 0);   // 287 + open: the 288th ended exactly 24 h ago
    snprintf(end, sizeof(end), "%lld", (long long)(now - 365 * 86400));
    query(doc, "1y", end);                    // last year: nothing yet
    assert(!strcmp(doc["res"], "1d") && doc["ageSec"].size() == 0);

    // Save / restore: restored days, and the open day rebuilt from the
    // restored hours (a restart at noon does not lose the morning).
    useTz("UTC0");
    resetHistory(0);
    hostSynced = true;
    hostEpochAtZero = 1781049600;
    runCycles(2 * 86400 + 12 * 3600 + 300);   // June 12, 12:05
    static uint8_t dayBlob[300000];
    static uint8_t hourBlob[300000];
    const uint32_t genDay = historyGeneration(HT_DAILY), genHour = historyGeneration(HT_HOURLY);
    size_t nd = historyExport(HT_DAILY, dayBlob, sizeof(dayBlob));
    size_t nh = historyExport(HT_HOURLY, hourBlob, sizeof(hourBlob));
    assert(nd == expectedBlobSize(2) && dayBlob[3] == 5 && dayBlob[6] == (1440 & 0xFF) && dayBlob[7] == (1440 >> 8) && dayBlob[12] == nCols);
    assert(nh == expectedBlobSize(60));
    // the history backup's check (history_backup_esp.cpp) takes exactly what historyImport() takes
    assert(historyBlobCheck(HT_DAILY, dayBlob, nd) && historyBlobCheck(HT_HOURLY, hourBlob, nh));
    assert(!historyBlobCheck(HT_HOURLY, dayBlob, nd));        // other bucket size
    assert(!historyBlobCheck(HT_DAILY, dayBlob, nd - 1));     // truncated
    assert(!historyBlobCheck(HT_DAILY, dayBlob, HISTORY_BLOB_HEADER - 1));
    {
        static uint8_t c[sizeof(dayBlob)];
        memcpy(c, dayBlob, nd); c[3]++;                         // other version
        assert(!historyBlobCheck(HT_DAILY, c, nd));
        memcpy(c, dayBlob, nd); c[12]++;                        // one more column announced, none there
        assert(!historyBlobCheck(HT_DAILY, c, nd));
    }
    runCycles(2 * 86400 + 12 * 3600 + 600);
    assert(historyGeneration(HT_DAILY) == genDay && historyGeneration(HT_HOURLY) == genHour);   // nothing new: not saved again
    int64_t savedEpoch;
    assert(epochNow(savedEpoch));
    resetHistory(1000);                       // restart, 10 min later
    hostSynced = true;
    hostEpochAtZero = savedEpoch + 600 - 1;
    assert(historyImport(HT_DAILY, dayBlob, nd) == 2);
    assert(historyImport(HT_HOURLY, hourBlob, nh) == 60);
    assert(historyImport(HT_DAILY, hourBlob, nh) == -1);   // wrong tier
    // the header's version: this one, a newer firmware's (kept by the store), an older one (the hook)
    assert(historyBlobVersionAction(dayBlob, nd) == STORED_TAKE);
    {
        static uint8_t other[sizeof(dayBlob)];
        memcpy(other, dayBlob, nd);
        other[3] = STORED_HISTORY_TIER_VERSION + 1;
        assert(historyBlobVersionAction(other, nd) == STORED_NEWER && historyImport(HT_DAILY, other, nd) == -1);
        other[3] = STORED_HISTORY_TIER_VERSION - 1;
        assert(historyBlobVersionAction(other, nd) == STORED_MIGRATE);
        other[0] = 'X';   // no history header: not a version question, historyImport() refuses it
        assert(historyBlobVersionAction(other, nd) == STORED_TAKE && historyImport(HT_DAILY, other, nd) == -1);
        assert(historyBlobVersionAction(other, 3) == STORED_TAKE && historyBlobVersionAction(nullptr, 0) == STORED_TAKE);
    }
    runCycles(12 * 3600);                     // past the end of June 12
    query(doc, "1y");
    {
        JsonArray rain = doc["rainMm"];
        assert(daily.count == 3);
        assert(near(rain[0].as<float>(), 28.8f) && near(rain[1].as<float>(), 28.8f));
        // June 12: everything but the cycles of the lost open hour and the 10 min off
        assert(rain[2].as<float>() >= 28.3f && rain[2].as<float>() <= 28.65f);
        assert(near(doc["tempMin"][2].as<float>(), 20.0f));   // the restored morning's minimum
    }

    // DST (Europe/Berlin): local days of 23 h at the change in March; a day
    // still is one entry, its rain the sum of its 23 hours.
    useTz("CET-1CEST,M3.5.0,M10.5.0/3");
    resetHistory(0);
    hostSynced = true;
    hostEpochAtZero = 1774566000;   // 2026-03-27 00:00 CET at uptime 0
    runCycles(4 * 86400 - 3600 + 300);   // Mar 27, 28, 29 (23 h), 30 + one cycle
    query(doc, "1y");
    {
        JsonArray age = doc["ageSec"], rain = doc["rainMm"];
        assert(age.size() == 5);
        assert(near(rain[0].as<float>(), 28.8f) && near(rain[1].as<float>(), 28.8f));
        assert(near(rain[2].as<float>(), 27.6f));   // March 29: 23 h
        assert(near(rain[3].as<float>(), 28.8f));
        assert(age[0].as<long>() - age[1].as<long>() == 86400);
        assert(age[1].as<long>() - age[2].as<long>() == 82800);
        assert(age[2].as<long>() - age[3].as<long>() == 86400);
    }
    useTz("UTC0");
}

// ---- The open hour after a restart (rebuilt from the restored 5-min values) ----

// The values of the cycle ending at epoch e: a function of the time only, so
// a run with and one without a restart see the same cycles.
static void setCycleValues(int64_t e)
{
    const long n = (long)(e / 60);
    stTestSnap().tempValid = stTestSnap().humValid = stTestSnap().pressValid = stTestSnap().qnhValid = true;
    stTestSnap().tempC = 5.0f + (n % 17) * 0.7f;
    stTestSnap().humidity = 40.0f + (n % 23) * 1.5f;
    stTestSnap().pressSeaHpa = 1000.0f + (n % 13) * 0.9f;
    stTestSnap().base.rainMm = (n % 3) * 0.1f;
}
static void pushCycle()
{
    int64_t e;
    assert(epochNow(e));
    setCycleValues(e);
    pushHistorySample();
}
// 1-min cycles while the next one ends at or before untilEpoch
static void cyclesUntil(int64_t untilEpoch)
{
    int64_t e;
    while (epochNow(e) && e + 60 <= untilEpoch) { delay(60000); pushCycle(); }
}
// the newest hourly entry's values
struct Hr { uint32_t end; uint16_t cycles; float temp, tmin, tmax, hum, hmin, hmax, press, pmin, pmax, rain, rate; };
static float hrCell(const char* ref, int part, size_t at) { const int c = findCol(ref, part); assert(c >= 0); return cellGet(cols[c], HT_HOURLY, at); }
static Hr newestHour()
{
    const size_t at = (coarse.head + coarse.capacity - 1) % coarse.capacity;
    Hr h;
    h.end = coarse.end[at]; h.cycles = coarse.cyc[at];
    h.temp = hrCell("station.temp", 0, at); h.tmin = hrCell("station.temp", 1, at); h.tmax = hrCell("station.temp", 2, at);
    h.hum = hrCell("station.hum", 0, at); h.hmin = hrCell("station.hum", 1, at); h.hmax = hrCell("station.hum", 2, at);
    h.press = hrCell("station.qnh", 0, at); h.pmin = hrCell("station.qnh", 1, at); h.pmax = hrCell("station.qnh", 2, at);
    h.rain = hrCell("station.rain", 0, at); h.rate = hrCell("station.rain.rate", 0, at);
    return h;
}

// Aggregation of a recorded value (hist_cfg.h): mean / sum / min / max act the same in every tier and in the downsampled
// points. One cycle per 5-min bucket, values 0..11 in each hour: an hour is mean 5.5, sum 66, min 0, max 11; a day (24 such
// hours): mean 5.5, sum 1584, min 0, max 11; two hours merged (30d range): 5.5, 132, 0, 11.
static void checkAggregation()
{
    useTz("UTC0");
    const uint8_t aggs[4] = { HAGG_MEAN, HAGG_SUM, HAGG_MIN, HAGG_MAX };
    for (int i = 0; i < 4; i++) { snprintf(extras[i].ref, sizeof extras[i].ref, "@L510F65.agg%d", i); extras[i].agg = aggs[i]; extras[i].f32 = 0; extras[i].step = 0.1f; }
    resetHistory(0);
    setExtras(4);
    hostSynced = true;
    hostEpochAtZero = 1781049600;   // 2026-06-10 00:00 UTC, a day boundary
    for (int n = 0; n < 26 * 12; n++) {
        delay(300000);
        for (int i = 0; i < 4; i++) { xv[i] = (float)(n % 12); xok[i] = true; }
        pushHistorySample();
    }
    auto at = [](JsonDocument& doc, int slot, size_t k) -> JsonVariant { char r[24]; snprintf(r, sizeof r, "@L510F65.agg%d", slot); return doc["extra"][r]["values"][k]; };
    auto expect = [&](JsonDocument& doc, size_t skipEnd, float mean, float sum, float mn, float mx) {
        const size_t np = doc["ageSec"].size();
        size_t checked = 0;
        for (size_t k = 0; k + skipEnd < np; k++) {
            if (at(doc, 0, k).isNull()) continue;
            assert(near(at(doc, 0, k).as<float>(), mean) && near(at(doc, 1, k).as<float>(), sum) &&
                   near(at(doc, 2, k).as<float>(), mn) && near(at(doc, 3, k).as<float>(), mx));
            checked++;
        }
        return checked;
    };
    JsonDocument doc;
    query(doc, "24h");   // 5-min tier: the cycle values themselves
    {
        const size_t last = doc["ageSec"].size() - 1;   // the open bucket: the last cycle (value 11), before it 10
            for (int i = 0; i < 4; i++) assert(near(at(doc, i, last).as<float>(), 11.0f) && near(at(doc, i, last - 1).as<float>(), 10.0f));
    }
    query(doc, "24h", nullptr, "1h");            assert(expect(doc, 1, 5.5f, 66, 0, 11) >= 20);    // hourly tier
    query(doc, "30d");                           assert(expect(doc, 2, 5.5f, 132, 0, 11) >= 10);   // hourly, 2 merged per point
    assert(doc["ageSec"].size() < 400);
    query(doc, "1y");                            assert(expect(doc, 1, 5.5f, 1584, 0, 11) == 1);   // daily tier: the one finished day

    // an aggregation change restarts the value: its columns start empty, the others keep their data
    extras[3].agg = HAGG_MIN;
    configureStation();
    query(doc, "24h");
    JsonArray arr1 = doc["extra"]["@L510F65.agg3"]["values"];
    for (JsonVariant x : arr1) assert(x.isNull());
    {
        size_t have = 0;
        JsonArray arr2 = doc["extra"]["@L510F65.agg1"]["values"];
        for (JsonVariant x : arr2) have += !x.isNull();
        assert(have > 200);
    }
    setExtras(0);
}

static void checkHourRebuild()
{
    useTz("UTC0");
    gCfg.windEn = 0;
    const int64_t T0 = 1781049600;              // 2026-06-10 00:00 UTC; cycles at T0 + 1 + k x 60
    const int64_t R = T0 + 2 * 3600 + 1800;     // restart at 02:30
    const int64_t END = T0 + 3 * 3600 + 1;      // the first cycle after 03:00 closes 02:00 - 03:00

    // without a restart
    resetHistory(1000);
    hostSynced = true;
    hostEpochAtZero = T0;
    cyclesUntil(END);
    const Hr ref = newestHour();
    assert(alignedOf(ref.end) == T0 + 3 * 3600 && ref.cycles == 60);

    // the same cycles, saved after the one at R + 1 (it closed the 5-min bucket ending at R)
    resetHistory(1000);
    hostSynced = true;
    hostEpochAtZero = T0;
    cyclesUntil(R + 1);
    static uint8_t fb[300000];
    static uint8_t hb[300000];
    const size_t nf = historyExport(HT_FINE, fb, sizeof(fb)), nh = historyExport(HT_HOURLY, hb, sizeof(hb));
    assert(nf && nh);
    // restart: back at R + 1 (the cycle of the 5-min bucket open at the save comes again)
    resetHistory(1000);
    hostSynced = true;
    hostEpochAtZero = R;
    assert(historyImport(HT_HOURLY, hb, nh) == 2);    // 00:00 - 01:00, 01:00 - 02:00
    assert(historyImport(HT_FINE, fb, nf) == 30);     // 00:00 - 02:30
    pushCycle();
    assert(coarse.open->cycles == 1 + 6 * 5);           // this cycle + 02:00 - 02:30 (6 buckets of 5)
    {
        JsonDocument doc;
        query(doc, "7d");                               // the open hour (live point) already holds the restored half hour
        JsonArray age = doc["ageSec"];
        assert(age[age.size() - 1] == 0 && !doc["humMin"][age.size() - 1].isNull());
    }
    cyclesUntil(END);
    const Hr got = newestHour();
    assert(alignedOf(got.end) == T0 + 3 * 3600 && got.cycles == 60);
    auto within = [](float a, float b, float tol) { return std::fabs(a - b) <= tol; };   // one step of the stored scale
    assert(within(got.temp, ref.temp, 0.11f) && within(got.tmin, ref.tmin, 0.11f) && within(got.tmax, ref.tmax, 0.11f));
    assert(within(got.hum, ref.hum, 0.11f) && within(got.hmin, ref.hmin, 0.11f) && within(got.hmax, ref.hmax, 0.11f));
    assert(within(got.press, ref.press, 0.11f) && within(got.pmin, ref.pmin, 0.11f) && within(got.pmax, ref.pmax, 0.11f));
    assert(within(got.rain, ref.rain, 0.011f) && within(got.rate, ref.rate, 0.001f));
    assert(ref.tmin < ref.temp && ref.temp < ref.tmax && ref.hmin < ref.hmax && ref.pmin < ref.pmax);

    // without the 5-min values (only the hourly blob) the hour has only this run's cycles, as before
    resetHistory(1000);
    hostSynced = true;
    hostEpochAtZero = R;
    assert(historyImport(HT_HOURLY, hb, nh) == 2);
    pushCycle();
    cyclesUntil(END);
    assert(newestHour().cycles == 30);
}

// ---- The clock stepped back (time_sync.h: a better time source corrected it) ----

// Every tier: bucket ends strictly increasing (uptime); after a step back
// at most one entry per local day (by the current clock; a step forward
// moves the last day's entry into the next day, as before).
static void checkTiersAfterStep(const char* what, bool distinctDays)
{
    for (Tier* t : TIERS) {
        const size_t start = t->count < t->capacity ? 0 : t->head;
        for (size_t i = 1; i < t->count; i++) {
            const uint32_t ae = t->end[(start + i - 1) % t->capacity];
            const uint32_t be = t->end[(start + i) % t->capacity];
            if (!((int32_t)(be - ae) > 0) ||
                !(windowIndex(*t, alignedOf(be)) > windowIndex(*t, alignedOf(ae)) || t != &daily || !distinctDays)) {
                fprintf(stderr, "%s: tier %u entry %zu: end %u after %u\n", what, (unsigned)t->bucketSec, i, be, ae);
                assert(false);
            }
        }
    }
}

static void checkBackwardStep(int64_t stepBackSec, int64_t atSec)
{
    useTz("UTC0");
    gCfg.windEn = 0;
    const int64_t T0 = 1781049600;   // 2026-06-10 00:00 UTC
    resetHistory(1000);
    hostSynced = true;
    hostEpochAtZero = T0;
    cyclesUntil(T0 + 2 * 86400 + atSec);
    hostEpochAtZero -= stepBackSec;   // the clock goes back
    cyclesUntil(T0 + 4 * 86400 + 600);
    char what[48];
    snprintf(what, sizeof(what), "step %llds at %llds", (long long)stepBackSec, (long long)atSec);
    checkTiersAfterStep(what, stepBackSec > 0);
    // 10 .. 13 June closed once each (by the clock now; a step of more than
    // a day relabels the days before it, their entries stay)
    if (stepBackSec < 86400) assert(daily.count == 4);
    else assert(daily.count == 5);   // + the day before, closed at the step
    // the newest entries sit on window ends again
    assert(alignedOf(coarse.end[(coarse.head + coarse.capacity - 1) % coarse.capacity]) % 3600 == 0);
    assert(alignedOf(fine.end[(fine.head + fine.capacity - 1) % fine.capacity]) % 300 == 0);
    assert(alignedOf(daily.end[(daily.head + daily.capacity - 1) % daily.capacity]) % 86400 == 0);
}

// Column kinds: vector mean of a direction, float32 columns, rescaling and clearing on a configuration change, export / import
// with another configuration (hist_cfg.h; the sampler's counter handling is in firmware_histsample.cpp).
static void checkColumns()
{
    useTz("UTC0");
    snprintf(extras[0].ref, sizeof extras[0].ref, "@L510F65.dir");  extras[0].agg = HAGG_MEAN; extras[0].f32 = 0; extras[0].step = HC_DIR_STEP;
    snprintf(extras[1].ref, sizeof extras[1].ref, "@L510F65.big");  extras[1].agg = HAGG_MEAN; extras[1].f32 = 1; extras[1].step = 0;
    snprintf(extras[2].ref, sizeof extras[2].ref, "@L510F65.fine"); extras[2].agg = HAGG_MEAN; extras[2].f32 = 0; extras[2].step = 0.1f;
    resetHistory(0);
    setExtras(3);
    // the vector mean is a property of the spec: tell the engine via HistSpec.vec for the first extra
    {
        HistSpec sp[V_STN + 3];
        int n = 0;
        for (int i = 0; i < V_STN; i++) { sp[n] = HistSpec(); strlcpy(sp[n].ref, STN[i].ref, sizeof sp[n].ref); sp[n].agg = STN[i].agg; sp[n].band = STN[i].band; sp[n].vec = STN[i].vec; sp[n].f32 = STN[i].f32; sp[n].step = STN[i].step; n++; }
        for (int i = 0; i < 3; i++) { sp[n] = HistSpec(); strlcpy(sp[n].ref, extras[i].ref, sizeof sp[n].ref); sp[n].agg = extras[i].agg; sp[n].f32 = extras[i].f32; sp[n].step = extras[i].step; sp[n].vec = (i == 0); n++; }
        historyConfigure(sp, n);
    }
    hostSynced = true;
    hostEpochAtZero = 1781049600;
    for (int n = 0; n < 24; n++) {   // two hours of cycles every 5 min: 350 / 10 degrees alternating, a big value, a fine value
        delay(300000);
        xv[0] = (n % 2) ? 10.0f : 350.0f;
        xv[1] = 1234.567f;
        xv[2] = 20.04f;
        xok[0] = xok[1] = xok[2] = true;
        pushHistorySample();
    }
    JsonDocument doc;
    query(doc, "24h", nullptr, "1h");
    {
        size_t seen = 0;
        for (size_t k = 0; k < doc["ageSec"].size(); k++) {
            if (doc["extra"]["@L510F65.dir"]["values"][k].isNull()) continue;
            const float d = doc["extra"]["@L510F65.dir"]["values"][k].as<float>();
            assert(d < 1.0f || d > 359.0f);   // 350 and 10 average to north, not 180
            assert(near(doc["extra"]["@L510F65.big"]["values"][k].as<float>(), 1234.567f, 0.001f));
            assert(near(doc["extra"]["@L510F65.fine"]["values"][k].as<float>(), 20.0f, 0.06f));
            seen++;
        }
        assert(seen >= 1);
    }
    // a coarser step rescales the stored values in place (rounded to the new step), the data stays
    extras[2].step = 1.0f;
    configureStation();
    buildHistoryJson(doc, false);
    {
        const size_t last = doc["ageSec"].size() - 1;
        assert(near(doc["extra"]["@L510F65.fine"]["values"][last - 2].as<float>(), 20.0f, 0.001f));
        assert(!doc["extra"]["@L510F65.big"]["values"][last - 2].isNull());
    }
    // export, then import into a configuration without one value and with another encoding: what matches is taken
    static uint8_t blob[300000];
    const size_t nb = historyExport(HT_FINE, blob, sizeof blob);
    assert(nb > HISTORY_BLOB_HEADER && blob[3] == 5 && historyBlobCheck(HT_FINE, blob, nb));
    const float keep = doc["extra"]["@L510F65.big"]["values"][doc["ageSec"].size() - 3].as<float>();
    nExtras = 2;                       // no ".fine" any more
    extras[0].f32 = 0; extras[0].step = HC_DIR_STEP;
    extras[1].f32 = 0; extras[1].step = 0.1f;   // float32 -> int16 x 0.1: rescaled
    resetHistory(1000);
    configureStation();
    hostSynced = true;
    hostEpochAtZero = 1781049600;
    delay(7500000);
    assert(historyImport(HT_FINE, blob, nb) > 0);
    buildHistoryJson(doc, false);
    {
        bool found = false;
        JsonArray arr3 = doc["extra"]["@L510F65.big"]["values"];
        for (JsonVariant x : arr3)
            if (!x.isNull()) { found = true; assert(near(x.as<float>(), keep, 0.06f)); }
        assert(found);
        assert(doc["extra"]["@L510F65.fine"].isNull());
    }
    setExtras(0);
}

// A recorded view's ref is longer than the 32 characters a ref had (step 4e V15): the blob column is length-prefixed, so it
// exports, passes the check and imports like any other column.
static void checkLongRef()
{
    useTz("UTC0");
    snprintf(extras[0].ref, sizeof extras[0].ref, "@L510F65.abcdefghijklmnopqrstuvw.trend3h");
    assert(strlen(extras[0].ref) == 40);
    extras[0].agg = HAGG_MEAN; extras[0].f32 = 0; extras[0].step = 0.1f;
    resetHistory(0);
    setExtras(1);
    hostSynced = true;
    hostEpochAtZero = 1781049600;
    for (int n = 0; n < 24; n++) { delay(300000); xv[0] = 1.5f; xok[0] = true; pushHistorySample(); }
    static uint8_t blob[300000];
    const size_t nb = historyExport(HT_FINE, blob, sizeof blob);
    assert(nb > HISTORY_BLOB_HEADER && historyBlobCheck(HT_FINE, blob, nb));
    assert(memmem(blob, nb, extras[0].ref, 40) != nullptr);   // the whole ref is in the column table
    resetHistory(1000);
    configureStation();
    hostSynced = true;
    hostEpochAtZero = 1781049600;
    delay(7500000);
    assert(historyImport(HT_FINE, blob, nb) > 0);
    JsonDocument doc;
    buildHistoryJson(doc, false);
    bool found = false;
    JsonArray arr4 = doc["extra"][extras[0].ref]["values"];
    for (JsonVariant x : arr4) if (!x.isNull()) { found = true; assert(near(x.as<float>(), 1.5f, 0.06f)); }
    assert(found);
    setExtras(0);
}

int main()
{
    configureStation();
    // the clock steps back: within a window, over an hour, over midnight, by a day
    checkBackwardStep(90, 10 * 3600 + 150);
    checkBackwardStep(200, 10 * 3600 + 3540);
    checkBackwardStep(3600, 1800);       // 00:30 -> 23:30 the day before
    checkBackwardStep(2 * 3600, 1800);   // 00:30 -> 22:30
    checkBackwardStep(600, 60);          // 00:01 -> 23:51
    checkBackwardStep(26 * 3600, 1800);
    checkBackwardStep(-3 * 3600, 1800);  // forward (as at the first sync): unchanged behaviour

    resetHistory(0);
    gCfg.rainEn = 1; gCfg.windEn = 0; gCfg.rfEn = 0;   // rain from the board gauge
    stTestSnap().tempValid = true; stTestSnap().tempC = 10.0f;
    boardThPresent = boardPressPresent = true; boardPressAbs = 1013.0f;
    stTestSnap().pressValid = stTestSnap().qnhValid = true; stTestSnap().pressSeaHpa = 1013.0f;   // the selected pressure source (srcUpdateCycle())
    assert(srcActive(SV_RAIN));

    // 1-min cycles, 0.1 mm each: 1 h = 60 cycles = 6.0 mm at most
    runFor(58 * 60, 60, 0.1f);
    float t, p;
    assert(!historyAgo("station.temp", 3600, t));             // only 58 min of data: no "1 h" trend yet
    runFor(9 * 60, 60, 0.1f);                     // 67 min
    assert(historyAgo("station.temp", 3600, t) && t == 10.0f);
    assert(!historyAgo("station.qnh", 3 * 3600, p));
    runFor(170 * 60, 60, 0.1f);                   // ~3 h 57 min
    assert(historyAgo("station.qnh", 3 * 3600, p));
    float h1 = historySum("station.rain", 3600), h24 = historySum("station.rain", 24 * 3600);
    assert(h1 <= 6.0f + 1e-3f && h1 >= 5.4f - 1e-3f);   // at most 1 h, at most one 5-min bucket less
    float total = 0.1f * (58 + 9 + 170);
    assert(std::fabs(h24 - total) < 0.01f);       // shorter than 24 h running: everything since start

    // 10-min cycles: a bucket then spans two cycles (20 min), still not more than 1 h
    runFor(5 * 3600, 600, 1.0f);
    h1 = historySum("station.rain", 3600);
    assert(h1 <= 6.0f + 1e-3f && h1 >= 3.0f);

    // Default 300-s cycle: one cycle per 5-min bucket, 288 buckets = 24 h
    // (before the fix a bucket held two cycles and the ring ~48 h).
    resetHistory(7000);
    runFor(30 * 3600, 300, 0.1f);
    checkRange(false, HISTORY_FINE_CAPACITY, 300, [](size_t) { return 0.1f; });
    // 1-min cycles: 5 per bucket
    resetHistory(7000);
    runFor(25 * 3600, 60, 0.1f);
    checkRange(false, HISTORY_FINE_CAPACITY, 300, [](size_t) { return 0.5f; });
    // 10-min cycles: every other 5-min bucket is a gap, still 24 h
    resetHistory(7000);
    runFor(30 * 3600, 600, 1.0f);
    {
        JsonDocument doc;
        buildHistoryJson(doc, false);
        bool firstIsGap = doc["rainMm"][0].isNull();
        checkRange(false, HISTORY_FINE_CAPACITY, 300, [&](size_t i) { return ((i % 2 == 0) == firstIsGap) ? -1.0f : 1.0f; });
    }
    h1 = historySum("station.rain", 3600);
    assert(h1 >= 5.0f - 1e-3f && h1 <= 6.0f + 1e-3f);   // 1 h = 6 cycles, at most one bucket less
    h24 = historySum("station.rain", 24 * 3600);
    assert(h24 >= 143.0f - 1e-3f && h24 <= 144.0f + 1e-3f);   // 24 h = 144 cycles, not 30 h

    // Hourly ring: 168 buckets = 7 days; 5-min cycles -> 12 per bucket,
    // 2-h cycles -> every other hour a gap.
    resetHistory(7000);
    runFor(9 * 86400, 300, 0.1f);
    checkRange(true, 168, 3600, [](size_t) { return 1.2f; });
    resetHistory(7000);
    runFor(9 * 86400, 7200, 1.0f);
    {
        JsonDocument doc;
        buildHistoryJson(doc, true);
        bool firstIsGap = doc["rainMm"][0].isNull();
        checkRange(true, 168, 3600, [&](size_t i) { return ((i % 2 == 0) == firstIsGap) ? -1.0f : 1.0f; });
    }

    // Time sync: buckets switch from uptime to wall-clock windows without a
    // run of fake gaps; later buckets end on epoch 5-min boundaries.
    resetHistory(7000);
    runFor(2 * 3600, 300, 0.1f);
    hostSynced = true;
    hostEpochAtZero = 1781000123;   // epoch - uptime: not a multiple of 300
    runFor(3 * 3600, 300, 0.1f);
    {
        JsonDocument doc;
        buildHistoryJson(doc, false);
        JsonArray age = doc["ageSec"], rain = doc["rainMm"];
        int64_t epochResp;
        assert(epochNow(epochResp));
        size_t n = age.size(), nulls = 0;
        assert(n >= 59 && n <= 61);   // 5 h of 5-min buckets + the open one
        for (size_t i = 0; i + 1 < n; i++) {
            long d = i + 1 < n - 1 ? age[i].as<long>() - age[i + 1].as<long>() : 1;
            assert(d > 0 && d <= 300);
            if (rain[i].isNull()) nulls++;
            if (age[i].as<long>() < 3 * 3600 - 300) assert((epochResp - age[i].as<long>()) % 300 == 0);
        }
        assert(nulls <= 1);
    }
    // Persistence: export with wall-clock ends, "restart" (uptime from 0,
    // 10 min off), import after the clock sync -> saved windows, gaps for
    // the downtime, then this run's entries; evenly spaced, rain kept.
    resetHistory(7000);
    hostSynced = true;
    hostEpochAtZero = 1781000000;
    runFor(30 * 3600, 300, 0.1f);
    {
        assert(historyExport(HT_FINE, nullptr, 0) == 0);   // too small
        static uint8_t fineBlob[300000];
        static uint8_t coarseBlob[300000];
        assert(historyBlobMaxSize(HT_FINE) == expectedBlobSize(HISTORY_FINE_CAPACITY));
        size_t nf = historyExport(HT_FINE, fineBlob, sizeof(fineBlob));
        size_t nc = historyExport(HT_HOURLY, coarseBlob, sizeof(coarseBlob));
        assert(nf == expectedBlobSize(HISTORY_FINE_CAPACITY) && nc > HISTORY_BLOB_HEADER && fineBlob[3] == 5);
        assert(historyExport(HT_FINE, fineBlob, nf - 1) == 0);
        int64_t savedEpoch;
        assert(epochNow(savedEpoch));

        resetHistory(1000);                                   // restart
        assert(historyImport(HT_FINE, fineBlob, nf) == -1);   // no clock yet
        hostSynced = true;
        hostEpochAtZero = savedEpoch + 600 - 1;               // 10 min later
        fineBlob[3] = 99; assert(historyImport(HT_FINE, fineBlob, nf) == -1); fineBlob[3] = 5;   // version
        fineBlob[3] = 4; assert(historyImport(HT_FINE, fineBlob, nf) == -1); fineBlob[3] = 5;    // 44-byte samples: the hook converts them
        assert(historyImport(HT_FINE, fineBlob, nf - 1) == -1);                                  // size
        assert(historyImport(HT_HOURLY, fineBlob, nf) == -1);                                    // other tier
        int rf = historyImport(HT_FINE, fineBlob, nf);
        int rc = historyImport(HT_HOURLY, coarseBlob, nc);
        assert(rf > 250 && rc > 20);
        runFor(3600, 300, 0.1f);
        JsonDocument doc;
        buildHistoryJson(doc, false);
        JsonArray age = doc["ageSec"], rain = doc["rainMm"];
        size_t n = age.size(), nulls = 0;
        assert(n == HISTORY_FINE_CAPACITY + 1);
        for (size_t i = 0; i + 2 < n; i++) {
            assert(age[i].as<long>() - age[i + 1].as<long>() == 300);
            if (rain[i].isNull()) nulls++;
            else assert(near(rain[i].as<float>(), 0.1f));
        }
        assert(nulls >= 1 && nulls <= 3);                     // the 10 min off
        assert(age[0].as<long>() >= 24 * 3600 - 300 && age[0].as<long>() <= 24 * 3600 + 300);
        // a blob older than the ring restores nothing
        resetHistory(1000);
        hostSynced = true;
        hostEpochAtZero = savedEpoch + 3 * 86400;
        assert(historyImport(HT_FINE, fineBlob, nf) == 0);
    }

    checkLongHistory();
    checkHourRebuild();
    checkAggregation();
    checkColumns();
    checkLongRef();
    return 0;
}
