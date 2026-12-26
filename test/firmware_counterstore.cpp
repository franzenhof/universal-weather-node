// The counter store (src/counter_store.cpp, step 4e V7): the ★ sensors' running rain total and LDS01 heater-on count as a console keeps
// them (start value, increases, battery change, node restart), every counter value's reading feed, delta / rate / period views, the
// stored form "ctotals" and the old "lstotal" record written alongside (rollback), the outputs of rfStoreValues().
#include "globals.h"
#include "ls_host.h"
#include "rf_sensors.h"
#include "rf_fsk17.h"
#include "counter_store.h"
#include "rf_stats.h"
#include "storage_layout.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

static bool near(float a, float b, float e = 0.01f) { return std::fabs(a - b) < e; }

// the clock of the host test: a local date and its epoch
static int32_t gYmd = 20261208;
static int64_t gEpoch = 1796700000;   // 2026-12-08 ~03:20 UTC
static bool gClockKnown = true;
CtClock ctClockNow()
{
    CtClock c = ctClockOfYmd(gClockKnown ? gYmd : 0);
    if (c.known) c.epoch = gEpoch;
    return c;
}

static const uint32_t A = 0x40000AAA, B = 0x40000BBB, N = 0x40000CCC;

static void rain(RfSensorReading& r, float totalMm)
{
    RfValues v;
    v.ok = RF_VAL_RAIN; v.rainTotalMm = totalMm;
    unsigned long gap;
    hostNow += 16000;
    rfStoreValues(r, v, hostNow, gap);
}

static uint32_t tickSec = 1000;
static void tick() { tickSec += 60; ctTick(tickSec, ctClockNow()); }

static float view(const char* iid, const char* key, ViewId v, CtResult want = CTR_OK)
{
    float x = -1.0f;
    assert(ctRead(iid, key, v, x) == want);
    return x;
}

int main()
{
    // ---- the radio feed: the old stRain / stHeat rules on the entries ----
    {
        ctClearAll();
        hostSetMine("40000AAA, 40000BBB");
        const char* ia = lsTestTable().s[0].internalId;
        RfSensorReading r;
        r.used = true; r.id = A; r.proto = RF_PROTO_FINEOFFSET;
        r.rainTotalMm = 100.0f; ctRadioRain(r, 0.0f, true);            // the start: the sensor's counter
        assert(r.hasRainNode && near(r.rainNodeMm, 100.0f));
        r.rainTotalMm = 100.3f; ctRadioRain(r, 0.3f, false);           // the filter's increase
        assert(near(r.rainNodeMm, 100.3f));
        assert(ctSetRain(ia, 1234.5f));                                  // a start value typed in
        r.rainTotalMm = 100.6f; ctRadioRain(r, 0.3f, false);
        assert(near(r.rainNodeMm, 1234.8f));
        r.rainTotalMm = 103.6f; ctRadioRain(r, 0.0f, true);            // node restart: 3 mm while it was down
        assert(near(r.rainNodeMm, 1237.8f));
        r.rainTotalMm = 120.0f; ctRadioRain(r, 0.0f, true);            // more than the cap: only the new baseline
        assert(near(r.rainNodeMm, 1237.8f));
        r.id = B; r.rainTotalMm = 121.0f; ctRadioRain(r, 0.0f, true); // the second ★ sensor: its own entry
        assert(ctHas(lsTestTable().s[1].internalId, "rain"));
        r.rainTotalMm = 123.0f; ctRadioRain(r, 0.0f, true, 0.5f);      // restart with a rain factor: 2 mm counted as 1 mm
        assert(near(r.rainNodeMm, 122.0f));
        r.id = A;
        float mm;
        assert(ctGetRain(ia, mm) && near(mm, 1237.8f));
        assert(near(ctRestartCapMm(-1.0f), 5.0f) && near(ctRestartCapMm(60.0f), 120.0f));

        RfSensorReading h;
        h.used = true; h.id = A; h.hasHeatCount = true;
        h.heatRaw = 0x25; ctRadioHeat(h);
        uint32_t n;
        assert(ctGetHeat(ia, n) && n == 0x25 && h.heatCount == 0x25);
        assert(ctSetHeat(ia, 773));                                      // the console's HoC
        h.heatRaw = 0x26; ctRadioHeat(h); assert(h.heatCount == 774);
        h.heatRaw = 0x26; ctRadioHeat(h); assert(h.heatCount == 774);
        h.heatRaw = 0xFF; ctRadioHeat(h); assert(h.heatCount == 774);   // a jump of 217: the sensor restarted, not counted
        h.heatRaw = 0x01; ctRadioHeat(h); assert(h.heatCount == 776);   // 8-bit wrap: 255 -> 1 = 2
        h.heatRaw = 0x90; ctRadioHeat(h); assert(h.heatCount == 776);   // a jump > 50: not counted
    }

    // ---- a ★ rain counter's views: the increases fill today / week / month / year, delta and rate follow the cycles ----
    {
        ctClearAll();
        hostSetMine("40000AAA");
        const char* ia = lsTestTable().s[0].internalId;
        RfSensorReading r;
        r.used = true; r.id = A; r.proto = RF_PROTO_FINEOFFSET;
        r.rainTotalMm = 10.0f; ctRadioRain(r, 0.0f, true);
        tick();
        assert(near(view(ia, "rain", VW_TOTAL), 10.0f) && near(view(ia, "rain", VW_TODAY), 0.0f));
        for (int i = 1; i <= 10; i++) {                  // 0.2 mm each minute for 10 minutes
            r.rainTotalMm = 10.0f + 0.2f * i; ctRadioRain(r, 0.2f, false);
            tick();
            assert(near(view(ia, "rain", VW_DELTA), 0.2f));
        }
        assert(near(view(ia, "rain", VW_TOTAL), 12.0f) && near(view(ia, "rain", VW_TODAY), 2.0f));
        assert(near(view(ia, "rain", VW_WEEK), 2.0f) && near(view(ia, "rain", VW_MONTH), 2.0f) && near(view(ia, "rain", VW_YEAR), 2.0f));
        assert(near(view(ia, "rain", VW_RATE), 12.0f, 0.5f));   // 0.2 mm per minute = 12 mm / h
        view(ia, "rain", VW_YESTERDAY, CTR_NO_VALUE);            // not a day old yet
        int64_t le = 0;
        assert(view(ia, "rain", VW_LAST) > 1.0e9f && ctLastEpoch(ia, "rain", le) && le == gEpoch);
        // the next day: today = 0, yesterday = the old today, the month goes on
        gYmd = 20261209; gEpoch += 86400;
        assert(near(view(ia, "rain", VW_TODAY), 0.0f) && near(view(ia, "rain", VW_YESTERDAY), 2.0f));   // rolled on the reader's copy
        r.rainTotalMm = 12.4f; ctRadioRain(r, 0.4f, false);
        tick();
        assert(near(view(ia, "rain", VW_TODAY), 0.4f) && near(view(ia, "rain", VW_YESTERDAY), 2.0f) && near(view(ia, "rain", VW_MONTH), 2.4f));
        // the clock is not known: the period views say so, the total / delta stay
        gClockKnown = false;
        view(ia, "rain", VW_TODAY, CTR_CLOCK);
        assert(near(view(ia, "rain", VW_TOTAL), 12.4f));
        r.rainTotalMm = 12.5f; ctRadioRain(r, 0.1f, false);      // goes to pending
        gClockKnown = true;
        tick();
        assert(near(view(ia, "rain", VW_TODAY), 0.5f) && near(view(ia, "rain", VW_YEAR), 2.5f));   // pending in at the first known day
        gYmd = 20261208; gEpoch -= 86400;
    }

    // ---- every counter value of a table sensor: the reading feed (reset, wrap, restart) ----
    {
        ctClearAll();
        hostSetMine("40000AAA");
        const char* ia = lsTestTable().s[0].internalId;
        const CtClock c = ctClockNow();
        assert(ctFeedReading(ia, "pulses", 0, 100.0f, c));        // baseline
        tick();
        assert(near(view(ia, "pulses", VW_TOTAL), 0.0f));
        float d;
        assert(ctDelta(ia, "pulses", d) && near(d, 0.0f));
        assert(ctFeedReading(ia, "pulses", 0, 103.0f, c)); tick();
        assert(near(view(ia, "pulses", VW_DELTA), 3.0f) && near(view(ia, "pulses", VW_TOTAL), 3.0f));
        assert(ctFeedReading(ia, "pulses", 0, 2.0f, c)); tick();   // a reset (no wrap modulus): the increase is the new value
        assert(near(view(ia, "pulses", VW_DELTA), 2.0f) && near(view(ia, "pulses", VW_TOTAL), 5.0f));
        assert(ctFeedReading(ia, "pulses", 0, 2.0f, c)); tick();
        assert(near(view(ia, "pulses", VW_DELTA), 0.0f));
        assert(ctFeedReading(ia, "strikes", 256, 255.0f, c)); tick();
        assert(ctFeedReading(ia, "strikes", 256, 3.0f, c)); tick();   // 8-bit wrap: 255 -> 3 = 4
        assert(near(view(ia, "strikes", VW_DELTA), 4.0f) && near(view(ia, "strikes", VW_TODAY), 4.0f));
        // R-19 c: a corrected reading (board / network counter: raw x factor + offset in the pool). The increases are the corrected
        // steps; the wrap counts raw steps (scaled by the factor) and a reset starts from the raw zero, which reads the offset
        {
            const float f = 0.5f, o = 1000.0f;   // e.g. 0.5 mm per pulse, a meter start value of 1000
            auto rd = [&](float raw) { return raw * f + o; };
            assert(ctFeedReading(ia, "w8", 256, rd(250.0f), c, f, o)); tick();          // baseline
            assert(ctFeedReading(ia, "w8", 256, rd(254.0f), c, f, o)); tick();
            assert(near(view(ia, "w8", VW_DELTA), 2.0f));                             // 4 raw steps x 0.5
            assert(ctFeedReading(ia, "w8", 256, rd(2.0f), c, f, o)); tick();            // 8-bit wrap 254 -> 2: 4 raw steps = 2.0 (was 128 + 1 - 127 judged on the corrected number)
            assert(near(view(ia, "w8", VW_DELTA), 2.0f));
            assert(ctFeedReading(ia, "pt", 0, rd(5000.0f), c, f, o)); tick();           // a pulse total without a wrap
            assert(ctFeedReading(ia, "pt", 0, rd(5010.0f), c, f, o)); tick();
            assert(near(view(ia, "pt", VW_DELTA), 5.0f));
            assert(ctFeedReading(ia, "pt", 0, rd(6.0f), c, f, o)); tick();              // a reset (power-on): 6 raw pulses = 3.0, not 1003
            assert(near(view(ia, "pt", VW_DELTA), 3.0f) && near(view(ia, "pt", VW_TOTAL), 8.0f));
            assert(ctFeedReading(ia, "pt", 0, 900.0f, c, f, o)); tick();                // below the offset (nonsense input): nothing, never negative
            assert(near(view(ia, "pt", VW_DELTA), 0.0f) && near(view(ia, "pt", VW_TOTAL), 8.0f));
            float inc = -1.0f;
            CounterStep cs;
            assert(!ctStep(cs, 10.0f, 256, inc) && ctStep(cs, 3.0f, 256, inc) && near(inc, 249.0f));   // without a correction: as before
        }
        // the radio's own entries are not fed with a reading
        RfSensorReading r;
        r.used = true; r.id = A; r.proto = RF_PROTO_FINEOFFSET; r.rainTotalMm = 5.0f;
        ctRadioRain(r, 0.0f, true);
        assert(!ctFeedReading(ia, "rain", 0, 5.5f, c));
        // a restart: the stored entries come back; a meter's rise while the node was off counts, a wrapping counter starts a new baseline
        static uint8_t blob[CT_BLOB_MAX];
        const size_t n = ctPack(blob, sizeof blob, 1796700000u);
        assert(n > 6);
        ctClearAll();
        uint32_t saved = 0;
        assert(ctUnpack(blob + 1, n - 1, &saved) && saved == 1796700000u);
        assert(ctFeedReading(ia, "pulses", 0, 20.0f, c)); tick();
        assert(near(view(ia, "pulses", VW_DELTA), 18.0f) && near(view(ia, "pulses", VW_TOTAL), 23.0f));
        assert(ctFeedReading(ia, "strikes", 256, 10.0f, c)); tick();
        assert(near(view(ia, "strikes", VW_DELTA), 0.0f) && near(view(ia, "strikes", VW_TODAY), 4.0f));   // the baseline, today's count kept
        // a damaged / cut blob is refused and changes nothing
        assert(!ctUnpack(blob + 1, n - 2, nullptr));
        uint8_t bad[CT_BLOB_MAX];
        memcpy(bad, blob, n);
        bad[6] = '!';   // the id of the first entry
        assert(!ctUnpack(bad + 1, n - 1, nullptr));
        assert(near(view(ia, "pulses", VW_TOTAL), 23.0f));
    }

    // ---- prune, full store ----
    {
        ctClearAll();
        hostSetMine("40000AAA, 40000BBB");
        const char* ia = lsTestTable().s[0].internalId;
        const char* ib = lsTestTable().s[1].internalId;
        const CtClock c = ctClockNow();
        assert(ctFeedReading(ia, "pulses", 0, 1.0f, c) && ctFeedReading(ib, "pulses", 0, 1.0f, c));
        char keep[LS_INTERNAL_ID_LEN + 1], gone[LS_INTERNAL_ID_LEN + 1];
        strcpy(keep, ia);
        strcpy(gone, ib);
        lsRemove(lsTestTable(), 1);                              // no longer ★ / in the table: dropped
        assert(ctPrune(lsTestTable()) && ctHas(keep, "pulses") && !ctHas(gone, "pulses"));
        ctClearAll();
        int made = 0;
        for (int i = 0; i < CT_MAX + 5; i++) {
            char key[16];
            snprintf(key, sizeof key, "c%d", i);
            if (ctFeedReading(ia, key, 0, 1.0f, c)) made++;
        }
        assert(made == CT_MAX);                                  // the rest has no counter views
        float none;
        assert(ctRead(ia, "c200", VW_TODAY, none) == CTR_NO_ENTRY);
    }

    // ---- the old "lstotal" record (4.0.x; the backup file's layout): converted once when "ctotals" is missing ----
    {
        ctClearAll();
        hostSetMine("40000AAA, 40000BBB");
        const char* ia = lsTestTable().s[0].internalId;
        const char* ib = lsTestTable().s[1].internalId;
        RfSensorReading r;
        r.used = true; r.id = A; r.proto = RF_PROTO_FINEOFFSET; r.rainTotalMm = 50.0f;
        ctRadioRain(r, 0.0f, true);
        RfSensorReading h;
        h.used = true; h.id = B; h.hasHeatCount = true; h.heatRaw = 9;
        ctRadioHeat(h);
        ctSetHeat(ib, 300);
        SensorTotals leg;
        ctLegacyExport(leg, 1795000000u);
        uint8_t blob[ST_BLOB_MAX];
        const size_t n = stPack(leg, blob, sizeof blob);
        assert(n == 6 + 2 * ST_RECORD_BYTES);
        blob[0] = STORED_SENSOR_TOTALS_VERSION;
        size_t len = 0;
        uint8_t scratch[ST_BLOB_MAX];
        // exactly the way 4.0.x reads it
        const uint8_t* p = storedBlobLoad(SF_SENSOR_TOTALS, blob, n, STORED_SENSOR_TOTALS_VERSION, 0, scratch, sizeof scratch, &len);
        SensorTotals back;
        assert(p && stUnpack(p, len, back) && back.savedEpoch == 1795000000u);
        const SensorTotal* a2 = stFind(back, ia);
        const SensorTotal* b2 = stFind(back, ib);
        assert(a2 && a2->hasRain && a2->rainRawKnown && near(a2->rainMm, 50.0f) && a2->radioId == A && !a2->hasHeat);
        assert(b2 && b2->hasHeat && b2->heat == 300 && b2->heatRaw == 9 && !b2->hasRain);
        assert(!stUnpack(p, len - 1, back));                     // a cut blob is refused
        // the first start of the new firmware: "ctotals" missing, the old record converted
        ctClearAll();
        assert(ctLegacyImport(back));
        float mm;
        uint32_t cnt;
        assert(ctGetRain(ia, mm) && near(mm, 50.0f) && ctGetHeat(ib, cnt) && cnt == 300);
        // a store that has the entries keeps its own (a restore of an older backup into a running store converts nothing)
        ctSetHeat(ib, 310);
        assert(!ctLegacyImport(back) && ctGetHeat(ib, cnt) && cnt == 310);
        assert(ctHas(ib, "heat"));
    }

    // ---- through rfStoreValues(): what the node reports ----
    {
        ctClearAll();
        hostSetMine("40000AAA");
        const char* ia = lsTestTable().s[0].internalId;
        RfSensorReading r;
        r.used = true; r.id = A; r.proto = RF_PROTO_FINEOFFSET;
        rain(r, 10.0f);
        assert(near(rfRainTotalOut(r), 10.0f) && gCounterStoreDirty);
        assert(ctSetRain(ia, 500.0f));
        rain(r, 10.4f);
        assert(near(rfRainTotalOut(r), 500.4f) && near(r.rainTotalMm, 10.4f));   // the sensor's own counter stays
        // node restart: a new reading, the totals as stored
        RfSensorReading r2;
        r2.used = true; r2.id = A; r2.proto = RF_PROTO_FINEOFFSET;
        rain(r2, 11.4f);
        assert(near(rfRainTotalOut(r2), 501.4f));
        // battery change: the ★ entry re-bound to the new radio ID, its counter from 0
        assert(lsRebindRadioId(lsTestTable(), 0, B));
        RfSensorReading r3;
        r3.used = true; r3.id = B; r3.proto = RF_PROTO_FINEOFFSET;
        rain(r3, 0.0f);
        rain(r3, 0.2f);
        assert(near(rfRainTotalOut(r3), 501.6f));
        // not ★: the sensor's own counter
        RfSensorReading o;
        o.used = true; o.id = N; o.proto = RF_PROTO_FINEOFFSET;
        rain(o, 7.0f);
        assert(near(rfRainTotalOut(o), 7.0f) && !ctHas("L000000", "rain"));

        // LDS01 heater count of a ★ sensor: the console's value goes on
        hostSetMine("40000CCC");
        const char* ic = lsTestTable().s[0].internalId;
        RfSensorReading l;
        l.used = true; l.id = N;
        rfHeatCountStep(l, 0x25); ctRadioHeat(l);
        assert(l.heatCount == 0x25);
        assert(ctSetHeat(ic, 773));
        rfHeatCountStep(l, 0x26); ctRadioHeat(l);
        assert(l.heatCount == 774);
        uint32_t cnt;
        assert(ctGetHeat(ic, cnt) && cnt == 774);
    }

    // ---- rfSensors[] statistics: a ★ sensor's are views of its counters (they survive a restart), a received-only sensor's are the RAM statistics ----
    {
        ctClearAll();
        hostSetMine("40000AAA");
        const char* ia = lsTestTable().s[0].internalId;
        RfSensorReading s;
        s.used = true; s.id = A; s.proto = RF_PROTO_FINEOFFSET; s.hasRain = s.hasLightning = true; s.rainTotalMm = 40.0f;
        ctRadioRain(s, 0.0f, true);
        s.rainTotalMm = 40.6f; ctRadioRain(s, 0.6f, false);
        const CtClock c = ctClockNow();
        assert(ctFeedReading(ia, "strikes", 256, 10.0f, c) && ctFeedReading(ia, "strikes", 256, 14.0f, c));
        tick();
        RfSensorStats st;
        assert(rfSensorStats(s, st) && st.hasRainToday && near(st.rainTodayMm, 0.6f) && st.hasStrikesToday && st.strikesToday == 4);
        assert(st.hasLastStrike && st.lastStrike == gEpoch);
        assert(st.hasRain1h && st.rain1hMm == 0.0f && st.hasStrikes1h && st.strikes1h == 0);   // the sliding sums are windows (view_state.cpp, not linked here): nothing counted = 0
        // a restart: the stored counters give today again
        static uint8_t blob[CT_BLOB_MAX];
        const size_t n = ctPack(blob, sizeof blob, 1796700000u);
        ctClearAll();
        rfSensorStats(s, st);
        assert(!st.hasRainToday && !st.hasStrikesToday && !st.hasLastStrike);   // nothing stored yet
        assert(ctUnpack(blob + 1, n - 1, nullptr) && rfSensorStats(s, st) && near(st.rainTodayMm, 0.6f) && st.strikesToday == 4);
        // received-only: the RAM statistics
        RfSensorReading o;
        o.used = true; o.id = N; o.proto = RF_PROTO_FINEOFFSET; o.hasRain = true;
        RfStat* rs = rfStatFor(N, true);
        assert(rs);
        rfStatRain(*rs, 0.4f, 1000, 20261208);
        assert(rfSensorStats(o, st) && st.hasRain1h && near(st.rain1hMm, 0.4f) && st.hasRainToday);
        float d;
        assert(!ctDelta(ia, "nothing", d));
        rfStatsClear();
    }

    std::puts("counterstore ok");
    return 0;
}
