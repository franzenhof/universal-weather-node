#include "host_air.h"
#include "sensors.h"
// Wireless sensor table (src/rf_sensors_data.cpp) and the rain/freshness
// handling of src/sources.cpp: per-message values, slot reuse, expiry,
// rain after an outage.
#include "rf_sensors.h"
#include "rf_table.h"
#include "value_read.h"
#include "value_pool.h"
#include "ls_host.h"
#include "sources.h"
#include "globals.h"
#include "derived.h"
#include "params.h"
#include "rf_fsk17.h"
#include "station_table.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include "rf_minrssi.h"
#include "rf_stats.h"

static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

// The value k of table entry idx is fresh: its value in the pool (value_read.h vrdRead(), the sensor family's window).
static bool keyFresh(int idx, VrdKey k) { float v; uint32_t age; return vrdRead(rfTestEntry(idx).id, RF_KEYS[k].key, v, age); }
// An entry set up by hand: its fields into the pool (what rfStoreValues() publishes); unpub: a field switched off is gone too.
static void pub(int idx) { rfTestPublish(idx); }
static void unpub(int idx) { vpResetOwner(rfTestEntry(idx).id); rfTestPublish(idx); }

int main()
{
    gCfg.rfEn = 1;
    unsigned long gap;

    // ---- per-message values: a 6-in-1 alternates temp/hum/wind/uv and
    // wind/rain messages; only what a message carries is refreshed ----
    RfSensorReading& s = rfTestEntry(rfSlotFor(0x1234, millis()));
    s.used = true; s.id = 0x1234;
    RfValues a; a.ok = RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_UV; a.tempC = 5.5f; a.humidity = 80;
    RfValues b; b.ok = RF_VAL_WIND | RF_VAL_RAIN; b.rainTotalMm = 100.0f;
    assert(rfStoreValues(s, a, millis(), gap) == 0.0f && gap == 0);
    assert(rfStoreValues(s, b, millis(), gap) == 0.0f && gap == 0);   // first rain value after start: no increase
    assert(s.hasTemp && s.hasRain && !s.hasLight && near(s.rainTotalMm, 100.0f));
    // the rain part fails for 6 min, the other message keeps coming
    for (int i = 0; i < 30; i++) { delay(12000); rfStoreValues(s, a, millis(), gap); rfExpireValues(millis()); }
    assert(keyFresh(0, VK_TEMP) && keyFresh(0, VK_WIND) && !keyFresh(0, VK_RAIN));
    assert((s.staleMask & ~(RF_VAL_LIGHT | RF_VAL_PRESS)) == RF_VAL_RAIN);   // (light, pressure: never received)
    // rain back after the outage: increase + gap reported, staleness cleared
    b.rainTotalMm = 106.0f;
    assert(near(rfStoreValues(s, b, millis(), gap), 6.0f) && gap == 360000UL);
    assert(keyFresh(0, VK_RAIN) && (s.staleMask & ~(RF_VAL_LIGHT | RF_VAL_PRESS)) == 0);
    b.rainTotalMm = 106.5f;
    assert(near(rfStoreValues(s, b, millis(), gap), 0.5f) && gap == 0);
    b.rainTotalMm = 0.3f;   // battery change: the sensor's total restarts - held until the next packet confirms it
    assert(rfStoreValues(s, b, millis(), gap) == 0.0f && near(s.rainTotalMm, 106.5f));
    b.rainTotalMm = 0.5f;   // confirmed: the rain since the restart (0.3) and since the held packet (0.2)
    assert(near(rfStoreValues(s, b, millis(), gap), 0.5f) && near(s.rainTotalMm, 0.5f));

    // ---- phantom rain: a rain total that drops or jumps is held until the
    // next packet confirms it (like DavisRainFilter for the Davis tip counter) ----
    {
        RfSensorReading& g = rfTestEntry(RF_MAX_SENSORS - 1);   // in the table: rfExpireValues() sees it
        g = RfSensorReading();
        g.used = true; g.id = 0x40012345UL; g.proto = RF_PROTO_FINEOFFSET;
        RfValues rain; rain.ok = RF_VAL_RAIN;
        unsigned long t = 10000000UL;
        auto feed = [&](float totalMm, unsigned long afterMs) { t += afterMs; rain.rainTotalMm = totalMm; return rfStoreValues(g, rain, t, gap); };
        assert(feed(1500.0f, 0) == 0.0f);                             // first value: reference only
        assert(near(feed(1500.2f, 49000), 0.2f));
        assert(feed(12.3f, 49000) == 0.0f && near(g.rainTotalMm, 1500.2f));   // one corrupt (lower) total: held
        assert(near(feed(1500.4f, 49000), 0.2f));                     // back on the old track: the held one is dropped
        assert(feed(4000.0f, 49000) == 0.0f && near(g.rainTotalMm, 1500.4f));  // corrupt jump up: held
        assert(near(feed(1500.6f, 49000), 0.2f));                     // dropped
        assert(feed(12.3f, 49000) == 0.0f && feed(3000.0f, 49000) == 0.0f);    // two contradicting corrupt totals
        assert(near(feed(1500.8f, 49000), 0.2f) && near(g.rainTotalMm, 1500.8f));
        // a real cloudburst of 8 mm in one 49-s interval: held, then confirmed and counted
        assert(feed(1508.8f, 49000) == 0.0f);
        assert(near(feed(1509.0f, 49000), 8.2f) && near(g.rainTotalMm, 1509.0f));
        // a confirmed jump far beyond any rain rate (100 mm in 98 s): a new
        // reference, only the rain after the held packet counts
        assert(feed(1609.0f, 49000) == 0.0f);
        assert(near(feed(1609.2f, 49000), 0.2f) && near(g.rainTotalMm, 1609.2f));
        // the 16-bit counter wraps (WH40: 6553.5 mm): a confirmed restart counts what the new counter holds
        g.rainTotalMm = 6553.4f;
        assert(feed(0.1f, 49000) == 0.0f);
        assert(near(feed(0.2f, 49000), 0.2f));   // (the 0.1 mm before the wrap is not in the sensor's counter any more)
        // after a long outage the total may rise more: 40 mm after 30 min is taken at once
        assert(near(feed(40.2f, 30 * 60000UL), 40.0f) && gap == 30 * 60000UL);
        // a held value keeps the rain value stale (no fresh rain from an unconfirmed packet)
        rfExpireValues(t + SRC_RF_FRESH_MS + 1);
        assert(g.staleMask & RF_VAL_RAIN);
        t += SRC_RF_FRESH_MS + 1;
        assert(feed(5.0f, 0) == 0.0f && (g.staleMask & RF_VAL_RAIN));
        // Davis (already filtered by DavisRainFilter) and network sources: taken as they come
        RfSensorReading d;
        d.used = true; d.id = RF_ID_DAVIS | 1; d.proto = RF_PROTO_DAVIS;
        rain.rainTotalMm = 10.0f; rfStoreValues(d, rain, t, gap);
        rain.rainTotalMm = 20.0f;
        assert(near(rfStoreValues(d, rain, t + 10000, gap), 10.0f));
        g = RfSensorReading();
    }

    // ---- expiry survives the millis() wrap: once stale, a value stays
    // stale even if its timestamp looks recent again ----
    delay(SRC_RF_FRESH_MS + 1000);
    rfExpireValues(millis());
    assert(s.staleMask == (RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_UV | RF_VAL_RAIN | RF_VAL_LIGHT | RF_VAL_PRESS | RF_VAL_ANY));
    s.tempMs = millis() - 1000;   // what a 32-bit millis() 49.7 days later would look like
    assert(!keyFresh(0, VK_TEMP));
    rfStoreValues(s, a, millis(), gap);
    assert(keyFresh(0, VK_TEMP) && !keyFresh(0, VK_RAIN));

    // ---- slots: full table, stale sensor taken over, filter change ----
    rfSensorsClear();
    for (uint32_t id = 1; id <= RF_MAX_SENSORS; id++) {
        int i = rfSlotFor(id, millis());
        assert(i == (int)id - 1);
        rfTestEntry(i).used = true; rfTestEntry(i).id = id; rfTestEntry(i).lastMs = millis();
        rfTestEntry(i).proto = id == 2 ? 2 : 1;
        delay(1000);
    }
    assert(rfSlotFor(3, millis()) == 2);            // known sensor
    assert(rfSlotFor(99, millis()) == -1);          // full, all heard recently
    delay(SRC_RF_FRESH_MS);
    rfTestEntry(0).lastMs = millis();                 // sensor 1 still sends; 2, 3, 4 are gone
    assert(rfSlotFor(99, millis(), 60000, 4) == -1);  // only sensors of that protocol
    int i = rfSlotFor(99, millis(), 60000, 2);       // e.g. IT+ new battery: same rate only
    assert(i == 1 && !rfTestEntry(1).used && rfTestEntry(1).packets == 0);
    rfTestEntry(1).used = true; rfTestEntry(1).id = 99; rfTestEntry(1).lastMs = millis();
    i = rfSlotFor(98, millis());                     // the longest silent stale one: sensor 3
    assert(i == 2 && !rfTestEntry(2).used);
    rfSensorsClear();
    for (int k = 0; k < RF_MAX_SENSORS; k++) assert(!rfTestEntry(k).used);
    // IT+ new battery (new random ID): takes the slot of an IT+ sensor silent
    // for a minute, not only after the 5-min freshness window
    {
        const unsigned long now = millis();
        for (int k = 0; k < RF_MAX_SENSORS; k++) {
            RfSensorReading& r = rfTestEntry(k);
            r.used = true; r.id = 0x51000000UL | (uint32_t)k; r.proto = RF_PROTO_ITPLUS17; r.lastMs = now - 1000;   // 64 IT+ entries: plain IDs (64 IT+ IDs would include the newcomer's)
        }
        rfTestEntry(5).lastMs = now - 50000UL;   // silent 50 s: not yet
        assert(rfSlotFor(rfItPlusId(true, 41, true), now, 60000UL, RF_PROTO_ITPLUS17) == -1);
        rfTestEntry(5).lastMs = now - 120000UL;  // silent 2 min: the one whose battery was changed
        assert(rfSlotFor(rfItPlusId(true, 41, true), now, 60000UL, RF_PROTO_ITPLUS17) == 5);
        // a 10-min air quality sensor keeps its place between packets despite a short take-over limit
        rfSensorsClear();
        for (int k = 0; k < RF_MAX_SENSORS; k++) {
            RfSensorReading& r = rfTestEntry(k);
            r.used = true; r.id = 0x46000000UL | (uint32_t)k; r.proto = RF_PROTO_FINEOFFSET; r.lastMs = now - 1000;
        }
        rfTestEntry(3).lastMs = now - 8 * 60000UL;
        assert(rfFreshMs(rfTestEntry(3)) > SRC_RF_FRESH_MS);
        assert(rfSlotFor(0x12345678UL, now, 60000UL) == -1);
        rfSensorsClear();
    }
    // a ★ sensor's entry: never evicted for a newcomer that is not ★, even when silent past the take-over time; a ★ newcomer
    // takes the silent ★ entry. A time stamp from the past as "now" (a TTN uplink's time) never makes a fresh entry look old.
    {
        const unsigned long now = millis();
        hostSetMine("300000AA, 300000BB");
        for (int k = 0; k < RF_MAX_SENSORS; k++) {
            RfSensorReading& r = rfTestEntry(k);
            r.used = true; r.id = k == 4 ? 0x300000AAUL : 0x45000000UL | (uint32_t)k; r.proto = RF_PROTO_FINEOFFSET; r.lastMs = now - 1000;
        }
        rfTestEntry(4).lastMs = now - 10 * 60000UL;                     // ★ AA silent 10 min
        assert(rfSlotFor(0x12345678UL, now) == -1);                      // not ★: no place (the ★ entry stays)
        assert(rfTestEntry(4).used && rfTestEntry(4).id == 0x300000AAUL);
        assert(rfSlotFor(0x300000BBUL, now, SRC_RF_FRESH_MS, 0, true) == 4);   // ★ BB: the silent ★ entry
        rfSensorsClear();
        for (int k = 0; k < RF_MAX_SENSORS; k++) {
            RfSensorReading& r = rfTestEntry(k);
            r.used = true; r.id = 0x45000000UL | (uint32_t)k; r.proto = RF_PROTO_FINEOFFSET; r.lastMs = now - 1000;
        }
        rfTestEntry(7).lastMs = now;                                     // heard just now
        assert(rfSlotFor(0x300000BBUL, now - 130000UL, SRC_RF_FRESH_MS, 0, true) != 7);   // "now" 130 s in the past: 7 is not the oldest
        rfSensorsClear();
        lsTestTable() = LogicalSensorTable();
    }
    // IT+ new battery with a full table (R-12 e): the ★ IT+ entry silent for 2 min is NOT taken (the "replaces?" proposal needs it);
    // the newcomer gets the entry of the sensor that is not ★ heard longest ago - only while such a ★ entry is silent
    {
        const unsigned long now = millis();
        const uint32_t STAR = rfItPlusId(true, 0x08, true), NEW = rfItPlusId(true, 0x29, true);
        hostSetMine("17000108");
        auto fill = [&] {
            rfSensorsClear();
            for (int k = 0; k < RF_MAX_SENSORS; k++) {
                RfSensorReading& r = rfTestEntry(k);
                r.used = true; r.id = k == 5 ? STAR : 0x45000000UL | (uint32_t)k; r.proto = k == 5 ? RF_PROTO_ITPLUS17 : RF_PROTO_FINEOFFSET;
                r.lastMs = now - 1000 - (unsigned long)k * 100;   // 63 heard longest ago (6.3 s)
                r.firstMs = now - 3600000UL;
            }
        };
        fill();
        rfTestEntry(5).lastMs = now - 30000UL;                            // ★ heard 30 s ago: nothing to take
        assert(rfSlotFor(NEW, now, 60000UL, RF_PROTO_ITPLUS17) == -1);
        rfTestEntry(5).lastMs = now - 120000UL;                           // ★ silent 2 min (battery being changed)
        const int i = rfSlotFor(NEW, now, 60000UL, RF_PROTO_ITPLUS17);
        assert(i == 63 && !rfTestEntry(63).used);                         // the oldest entry that is not ★ ...
        assert(rfTestEntry(5).used && rfTestEntry(5).id == STAR);          // ... the ★ entry stays
        {   // and so the proposal can appear once the ★ one is silent past its window and the newcomer was heard
            RfSensorReading& n = rfTestEntry(i);
            n.used = true; n.id = NEW; n.proto = RF_PROTO_ITPLUS17; n.firstMs = now; n.lastMs = now + 400000UL;
            rfTestEntry(5).staleMask |= RF_VAL_ANY;
            RfSensorReading star = rfTestEntry(5), cand;
            assert(rfReplaceCandidateInTable(star, now + 400000UL, cand) == i && cand.id == NEW);
        }
        // a plain IT+ newcomer (no new-battery flag) takes no entry from a full table of sensors heard recently
        fill();
        rfTestEntry(5).lastMs = now - 120000UL;
        assert(rfSlotFor(NEW, now) == -1 && rfTestEntry(5).id == STAR);
        // an IT+ entry that is not ★ and silent past the take-over time goes first, as before
        fill();
        rfTestEntry(5).lastMs = now - 120000UL;
        rfTestEntry(9).proto = RF_PROTO_ITPLUS17; rfTestEntry(9).lastMs = now - 90000UL;
        assert(rfSlotFor(NEW, now, 60000UL, RF_PROTO_ITPLUS17) == 9 && rfTestEntry(5).id == STAR);
        rfSensorsClear();
        lsTestTable() = LogicalSensorTable();
    }

    // ---- rain statistics full of sensors that left the table (R-12 d): a new rain sensor still gets one (pruned outside the lock) ----
    {
        rfSensorsClear();
        rfStatsLock();
        for (uint32_t k = 0; k < (uint32_t)RF_STATS_MAX; k++) assert(rfStatFor(0x40AA0000u + k, true));   // gone sensors (not in the table)
        rfStatsUnlock();
        const int i = rfSlotFor(0x4000CD6FUL, millis());
        RfSensorReading& g = rfTestEntry(i);
        g.used = true; g.id = 0x4000CD6FUL; g.proto = RF_PROTO_FINEOFFSET;
        RfValues rv; rv.ok = RF_VAL_RAIN; rv.rainTotalMm = 10.0f;
        rfStoreValues(g, rv, millis(), gap);
        RfStat st; uint32_t stT;
        assert(rfStatSnapshot(0x4000CD6FUL, st, stT) && !rfStatSnapshot(0x40AA0000u, st, stT));
        rfSensorsClear();
    }

    // ---- rain after an outage is spread, not counted as one burst ----
    RfSensorReading& w = rfTestEntry(0);
    w.used = true; w.id = 0x77; w.hasRain = true; w.rainMs = w.lastMs = millis(); pub(0);
    hostSrcNum(SV_RAIN, SRC_RF1);
    assert(srcResolve(SV_RAIN) == 0);
    float before = rainSinceStartMm();
    srcRfPacket(0, false, 6.0f, false, 2 * 3600000UL);   // 6 mm while the sensor was not heard for 2 h
    assert(near(rainSinceStartMm(), before));
    for (int k = 0; k < 150; k++) {                       // 30 min of packets: half released (6 mm over 1 h max)
        delay(12000); w.rainMs = millis(); pub(0);
        srcRfPacket(0, false, 0.0f, false);
    }
    assert(near(rainSinceStartMm() - before, 3.0f));
    delay(12000); w.rainMs = millis(); pub(0);
    srcRfPacket(0, false, 0.2f, false);                    // new rain counts at once, plus the next share
    assert(near(rainSinceStartMm() - before, 3.0f + 0.2f + 0.02f));
    for (int k = 0; k < 400; k++) { delay(12000); w.rainMs = millis(); pub(0); srcRfPacket(0, false, 0.0f, false); }
    assert(near(rainSinceStartMm() - before, 6.2f));         // nothing lost, nothing extra

    // ---- wireless 10-min wind: the window covers 10 min at any packet rate
    // (Davis ISS ID 1 2.5625 s, WS80 4.75 s, 12 s) ----
    hostSrcNum(SV_WIND, SRC_RF1);
    w.hasWind = true; w.windDirDeg = 90.0f;
    for (unsigned long periodMs : { 2563UL, 4750UL, 12000UL }) {
        srcRfWindReset(0);
        const unsigned long t0 = millis();
        for (unsigned long t = 0; t < 780000UL; t = millis() - t0) {   // 3 min calm, 7 min at 10 m/s (gust 12), 3 min calm
            const bool windy = t >= 180000UL && t < 600000UL;
            w.windAvgMs = windy ? 10.0f : 0.0f; w.windGustMs = windy ? 12.0f : 0.0f;
            w.windMs = w.lastMs = millis(); pub(0);
            srcRfPacket(0, true, 0.0f, false);
            delay(periodMs);
        }
        const WindStats ten = srcRfWind(0, true);
        std::printf("10-min wind, a packet every %lu ms: mean %.2f m/s, gust %.1f m/s\n", periodMs, ten.meanMs, ten.gustMs);
        assert(ten.valid && std::fabs(ten.meanMs - 7.0f) < 0.3f && near(ten.gustMs, 12.0f) && ten.dirDeg == 90);
        const WindStats all = srcRfWind(0, false);     // the path window: everything since its reset (~13 min)
        assert(all.valid && all.meanMs > 4.5f && all.meanMs < 5.6f && near(all.gustMs, 12.0f));
        delay(616000UL);                                        // silent for more than 10 min: nothing left
        assert(!srcRfWind(0, true).valid);
    }
    w.hasWind = false; unpub(0);
    hostSrcNum(SV_WIND, SRC_AUTO);
    // ---- 32 sensors: slot mapping with and without an ID list; only
    // slots 1-4 are value sources (SRC_RF1..(SRC_RF1 + 3) keep their meaning) ----
    static_assert(RF_MAX_SENSORS == 64 && RF_SOURCE_SLOTS == 4, "64 received, 4 source slots");
    static_assert(SRC_AUTO == 0 && SRC_BOARD == 1 && SRC_RF1 == 2 && SRC_OFF == 34,
                  "parameters 45-49 / 54: Wireless n = n + 1, Off = 34");
    assert(srcSelValid(SRC_OFF) && !srcSelValid(SRC_OFF + 1) && !srcSelValid(-1));
    rfSensorsClear();
    lsTestTable() = LogicalSensorTable();
    for (int k = 0; k < SV_WIRE_COUNT; k++) hostSrcNum(k, SRC_AUTO);
    for (uint32_t id = 1; id <= RF_MAX_SENSORS; id++) {
        int i = rfSlotFor(0x30000000UL + id, millis());
        assert(i == (int)id - 1);
        RfSensorReading& r = rfTestEntry(i);
        r.used = true; r.id = 0x30000000UL + id; r.lastMs = millis();
    }
    assert(rfSlotFor(0x30000099UL, millis()) == -1);            // 33rd sensor: table full
    for (int k = 0; k < RF_MAX_SENSORS; k++) {                   // no list: slot = reception order
        assert(rfSensorIndexForSlot(k) == k && rfSlotOfIndex(k) == k);
    }
    assert(rfSensorIndexForSlot(RF_MAX_SENSORS) == -1 && rfSensorIndexForSlot(-1) == -1);
    // light only from sensor 6: Auto never looks beyond wireless 4
    RfSensorReading& six = rfTestEntry(5);
    six.hasLight = true; six.lightLux = 1000.0f; six.lightMs = millis(); pub(5);
    hostSrcNum(SV_LIGHT, SRC_AUTO);   // (drops the ★ entries the explicit picks above added)
    assert(srcResolve(SV_LIGHT) == SRC_NONE);
    rfTestEntry(3).hasLight = true; rfTestEntry(3).lightMs = millis(); pub(3);
    assert(srcResolve(SV_LIGHT) == 3);                           // wireless 4 = table index 3
    hostSrcNum(SV_LIGHT, (SRC_RF1 + 3));
    assert(srcResolve(SV_LIGHT) == 3);
    hostSrcNum(SV_LIGHT, SRC_AUTO);   // (the pick above made sensor 4 a ★ entry: slots would count from it)
    hostSrcNum(SV_LIGHT, SRC_RF1);
    assert(srcResolve(SV_LIGHT) == SRC_NONE);                    // wireless 1 has no light

    // ID list (reversed order): slot n = n-th ID, wherever the sensor sits in the table
    std::string list;
    for (int k = LS_MINE_MAX; k >= 1; k--) {
        char e[16];
        snprintf(e, sizeof(e), "%s%08lX", list.empty() ? "" : ", ", (unsigned long)(0x30000000UL + k));
        list += e;
    }
    // 32 ★ sensors (a full logical sensor table; the radio table holds 64)
    hostSetMine(list.c_str());
    assert(lsTestTable().count() == LS_MINE_MAX && lsAdd(lsTestTable(), 0x3000AAAA, nullptr, lsRandom) < 0);
    for (int k = 0; k < LS_MINE_MAX; k++) {
        assert(rfSensorIndexForSlot(k) == LS_MINE_MAX - 1 - k);
        assert(rfSlotOfIndex(LS_MINE_MAX - 1 - k) == k);
    }
    // value sources follow the list: wireless 1 = the first ID (table index 31)
    rfTestEntry(31).hasLight = true; rfTestEntry(31).lightMs = millis(); pub(31);
    hostSrcNum(SV_LIGHT, SRC_RF1);
    assert(srcResolve(SV_LIGHT) == 31);
    hostSrcNum(SV_LIGHT, SRC_AUTO);
    assert(srcResolve(SV_LIGHT) == 31);
    rfTestEntry(31).hasLight = false; unpub(31);
    assert(srcResolve(SV_LIGHT) == 5);                           // ★ sensors: Auto walks all of them in their order - sensor 6 (★ 27) before sensor 4 (★ 29)
    // an ID list longer than the table: the rest is ignored; a listed sensor not received has no table entry
    {
        std::string full;
        for (int k = 1; k <= RF_MAX_SENSORS + 1; k++) { char e[16]; snprintf(e, sizeof(e), "%s%08lX", full.empty() ? "" : ", ", (unsigned long)(0x31000000UL + k)); full += e; }
        assert(rfParseIds(full.c_str()).size() == RF_MAX_SENSORS);
    }
    hostSetMine("3000BBBB, 30000002");
    assert(rfSensorIndexForSlot(0) == -1 && rfSensorIndexForSlot(1) == 1);
    // the other (not listed) sensors follow the list in table order: idx 0 -> 2, idx 2 -> 3, ...
    assert(rfSlotOfIndex(1) == 1 && rfSlotOfIndex(0) == 2 && rfSlotOfIndex(2) == 3 && rfSensorIndexForSlot(2) == 0);
    assert(rfSlotOfIndex(RF_MAX_SENSORS - 1) == -1);             // number 65: none
    // a list stored by an older firmware (buffer of 48 bytes, max 4 IDs) reads the same
    const char* old = "39582376, 30000301, 9000342B, 00002A5B";
    assert(strlen(old) < 48 && rfParseIds(old).size() == 4 && rfParseIds(old)[3] == 0x2A5B);
    lsTestTable() = LogicalSensorTable();
    rfSensorsClear();

    // ---- indoor sensors (WH45 / WH46 / WN32P-WH25) never feed temperature /
    // humidity through Auto; "Wireless n" may still pick them ----
    boardThPresent = boardPressPresent = false;
    for (int k = 0; k < SV_WIRE_COUNT; k++) hostSrcNum(k, SRC_AUTO);
    auto th = [](int i, uint32_t id, uint8_t proto) -> RfSensorReading& {
        RfSensorReading& r = rfTestEntry(i);
        r.used = true; r.id = id; r.proto = proto;
        r.hasTemp = r.hasHumidity = true; r.tempC = 20.0f + i; r.humidity = 40;
        r.lastMs = r.tempMs = r.humMs = millis();
        pub(i);
        return r;
    };
    th(0, 0x45001234, RF_PROTO_FINEOFFSET);   // WH45 CO2 / PM sensor (indoor), wireless 1
    th(1, 0x250000A7, RF_PROTO_FINEOFFSET);   // WN32P indoor T/H/pressure, wireless 2
    assert(rfIsIndoor(rfTestEntry(0)) && rfIsIndoor(rfTestEntry(1)));
    assert(srcResolve(SV_TEMP) == SRC_NONE);                      // no outdoor sensor: nothing, not the indoor ones
    th(2, 0x46000777, RF_PROTO_FINEOFFSET);   // WH46, wireless 3
    th(3, 0x300001C3, RF_PROTO_FINEOFFSET);   // WH31 outdoor, wireless 4
    assert(rfIsIndoor(rfTestEntry(2)) && !rfIsIndoor(rfTestEntry(3)));
    assert(srcResolve(SV_TEMP) == SRC_NONE);                      // without a ★ sensor there is no Auto temperature (not even the outdoor WH31)
    hostSrcNum(SV_TEMP, SRC_RF1);
    assert(srcResolve(SV_TEMP) == 0);                             // explicit choice: allowed
    hostSrcNum(SV_TEMP, SRC_RF1 + 1);
    assert(srcResolve(SV_TEMP) == 1);
    hostSrcNum(SV_TEMP, SRC_AUTO);
    // the WN32 outdoor variant (pseudo family 0x32) and other protocols are not indoor
    RfSensorReading out = rfTestEntry(3); out.id = 0x32000011;
    assert(!rfIsIndoor(out));
    out.id = 0x45001234; out.proto = RF_PROTO_BRESSER;          // Bresser ID that happens to start with 45
    assert(!rfIsIndoor(out));
    rfSensorsClear();

    // ---- pressure as a value source (sources.pressure) ----
    static_assert(SV_PRESS == 5 && SV_WIRE_COUNT == 6, "pressure is the last group: src0..src4 / params 45-49 / bits 0-9 unchanged");
    assert(srcParamId(SV_TEMP) == 45 && srcParamId(SV_LIGHT) == 49 && srcParamId(SV_PRESS) == 54);
    assert(!strcmp(svWireKey(SV_PRESS), "pressure"));
    // QNH: the BME280 / Adafruit formula
    const double qnh = 946.8 / pow(1.0 - 560.0 / 44330.0, 5.255);
    assert(std::fabs(seaLevelPressureHpa(946.8f, 560) - qnh) < 0.01 && std::fabs(seaLevelPressureHpa(1000.0f, 0) - 1000.0f) < 1e-3);
    // a Fine Offset frame's pressure becomes a timestamped value group
    FoFrame fp; fp.hasPressure = true; fp.pressureHpa = 946.8f; fp.hasTemp = true; fp.tempC = 21.0f;
    RfValues pv = rfFineOffsetValues(fp);
    assert((pv.ok & RF_VAL_PRESS) && std::fabs(pv.pressureHpa - 946.8f) < 1e-3);
    // Auto with a BME280: the BME280 for the pressure; the temperature / humidity by hand (Auto does not take the board)
    gCfg.altitudeM = 560;
    for (int k = 0; k < SV_WIRE_COUNT; k++) hostSrcNum(k, SRC_AUTO);
    hostAirOn[AIR_BME280] = true; readBoardAir();
    hostSrcNum(SV_TEMP, SRC_BOARD); hostSrcNum(SV_HUM, SRC_BOARD);
    boardThPresent = boardPressPresent = true; boardPressAbs = 950.0f;
    RfSensorReading& wn = rfTestEntry(0);
    wn.used = true; wn.id = 0x25000050; wn.proto = RF_PROTO_FINEOFFSET;   // WN32P (indoor: fine for pressure)
    unsigned long g2;
    rfStoreValues(wn, pv, millis(), g2);
    assert(wn.hasPressure && wn.pressMs == millis());
    assert(srcResolve(SV_PRESS) == SRC_IS_BOARD);
    srcUpdateCycle();
    assert(stTestSnap().pressValid && stTestSnap().pressAbsHpa == 950.0f && stTestSnap().pressSeaHpa == seaLevelPressureHpa(950.0f, 560));
    {   // no altitude entered (a new node): the station pressure stays, no sea-level pressure (QNH or QFF); entered again: back
        gCfg.altitudeM = ALTITUDE_UNSET;
        srcUpdateCycle();
        assert(stTestSnap().pressValid && !stTestSnap().qnhValid);
        gCfg.pressReduction = 1;
        srcUpdateCycle();
        assert(stTestSnap().pressValid && !stTestSnap().qnhValid);
        gCfg.pressReduction = 0;
        gCfg.altitudeM = 0;   // 0 m = sea level is an altitude: QNH = the station pressure
        srcUpdateCycle();
        assert(stTestSnap().qnhValid && std::fabs(stTestSnap().pressSeaHpa - 950.0f) < 0.01f);
        gCfg.altitudeM = 560;
        srcUpdateCycle();
        assert(stTestSnap().qnhValid);
    }
    {   // QFF: the measured air of the selected source (no history here: the current temperature)
        const float t0 = boardTempC, h0 = boardHumidity;
        boardTempC = -3.0f; boardHumidity = 80.0f;
        gCfg.pressReduction = 1;
        srcUpdateCycle();
        assert(stTestSnap().pressSeaHpa == qffPressureHpa(950.0f, 560, -3.0f, 80.0f) && stTestSnap().pressSeaHpa > seaLevelPressureHpa(950.0f, 560) + 3.0f);
        assert(!strcmp(srcPressSeaName(), "QFF"));
        gCfg.pressReduction = 0;
        boardTempC = t0; boardHumidity = h0;
        srcUpdateCycle();
    }
    assert(((srcBits() >> 10) & 3) == 1);                      // LoRaWAN bits 10-11: board
    const uint16_t otherBits = srcBits() & 0x03FC;              // wind, rain, UV, light (air follows the BME280)
    // no BME280: the wireless sensor (also an indoor one), reduced with the altitude
    boardThPresent = boardPressPresent = false;
    assert(srcResolve(SV_PRESS) == 0);
    srcUpdateCycle();
    assert(stTestSnap().pressValid && std::fabs(stTestSnap().pressAbsHpa - 946.8f) < 1e-3 && std::fabs(stTestSnap().pressSeaHpa - qnh) < 0.01);
    assert(((srcBits() >> 10) & 3) == 2 && (srcBits() & 0x03FC) == otherBits);   // pressure wireless, other groups unchanged
    char d[24]; srcDescribe(SV_PRESS, d, sizeof(d));
    assert(!strcmp(d, "radio:25000050"));
    // explicit board without a BME280: nothing; Off: nothing even with a BME280
    hostSrcNum(SV_PRESS, SRC_BOARD);
    srcUpdateCycle();
    assert(!stTestSnap().pressValid && ((srcBits() >> 10) & 3) == 0);
    hostSrcNum(SV_PRESS, SRC_RF1);
    assert(srcResolve(SV_PRESS) == 0);
    boardThPresent = boardPressPresent = true;
    hostSrcNum(SV_PRESS, SRC_OFF);
    srcUpdateCycle();
    assert(!stTestSnap().pressValid);
    hostSrcNum(SV_PRESS, SRC_RF1);
    srcUpdateCycle();
    assert(stTestSnap().pressValid && std::fabs(stTestSnap().pressAbsHpa - 946.8f) < 1e-3);   // wireless 1 chosen over the BME280
    // freshness: after 5 min without a pressure packet (other values still coming) the value drops out
    boardThPresent = boardPressPresent = false;
    hostSrcNum(SV_PRESS, SRC_AUTO);
    delay(SRC_RF_FRESH_MS + 1000);
    RfValues tv; tv.ok = RF_VAL_TEMP; tv.tempC = 21.5f;
    rfStoreValues(wn, tv, millis(), g2);
    rfExpireValues(millis());
    assert(!keyFresh(0, VK_PRESS) && keyFresh(0, VK_TEMP));
    srcUpdateCycle();
    assert(!stTestSnap().pressValid && srcResolve(SV_PRESS) == SRC_NONE);
    rfStoreValues(wn, pv, millis(), g2);
    srcUpdateCycle();
    assert(stTestSnap().pressValid);
    // a Bresser message never sets the pressure bit (its msg_ok has no such bit)
    assert((RF_VAL_PRESS & (RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT)) == 0);
    // parameter 54 (downlink / MQTT / web), range 0..6
    // (the numbers are converted to references: "board" needs a pressure chip found, a wireless n a ★ entry)
    hostAirOn[AIR_BME280] = false; readBoardAir();
    assert(!applyParam(PARAM_SRC_PRESSURE, SRC_BOARD) && !strcmp(gCfg.stationRef[SV_PRESS], "auto"));   // no chip any more
    assert(!applyParam(PARAM_SRC_PRESSURE, 35) && !strcmp(gCfg.stationRef[SV_PRESS], "auto"));          // a probe has no pressure
    assert(!applyParam(PARAM_SRC_LIGHT, (SRC_RF1 + 3)) && !strcmp(gCfg.stationRef[SV_LIGHT], "auto"));   // nobody holds wireless 4
    assert(applyParam(PARAM_SRC_PRESSURE, SRC_OFF) && !gCfg.stationRef[SV_PRESS][0]);
    hostSrcNum(SV_LIGHT, SRC_AUTO); hostSrcNum(SV_PRESS, SRC_AUTO);
    // a config without the new key: Auto (Config default)
    Config fresh;
    assert(!strcmp(fresh.stationRef[SV_PRESS], "auto"));
    rfSensorsClear();

    // ---- sensor states: Mine (the logical sensor table lsTestTable()), Received, Hidden (rfIgnore), Only my sensors ----
    assert(fresh.rfOnlyMine == 0 && fresh.rfIgnore[0] == '\0');
    lsTestTable() = LogicalSensorTable(); rfListsEdit([] { gCfg.rfIgnore[0] = '\0'; });
    gCfg.rfOnlyMine = 0;
    const uint32_t A = 0x30000101, B = 0x30000202, C = 0x9000342B, D = 0x39582376, E = 0x25000050, N = 0x0000BEEF;
    assert(rfStateOf(A) == RF_STATE_RECEIVED && rfIdAccepted(A) && !rfOnlyMineActive());
    // marking moves an ID between the table and the hidden list
    assert(rfSetState(D, RF_STATE_MINE) && rfSetState(B, RF_STATE_MINE) && rfSetState(E, RF_STATE_MINE));
    assert(hostMine() == "39582376, 30000202, 25000050");
    assert(rfSetState(N, RF_STATE_HIDDEN) && !strcmp(gCfg.rfIgnore, "0000BEEF"));
    assert(rfSetState(B, RF_STATE_HIDDEN) && hostMine() == "39582376, 25000050" && !strcmp(gCfg.rfIgnore, "0000BEEF, 30000202"));
    assert(rfSetState(B, RF_STATE_MINE) && hostMine() == "39582376, 25000050, 30000202" && !strcmp(gCfg.rfIgnore, "0000BEEF"));
    assert(rfSetState(B, RF_STATE_MINE) && hostMine() == "39582376, 25000050, 30000202");   // no duplicate
    assert(rfMoveMine(B, -1) && hostMine() == "39582376, 30000202, 25000050");
    assert(!rfMoveMine(D, -1) && !rfMoveMine(E, 1) && !rfMoveMine(A, 1));
    // straight to a position (the sensor list's position select): the others shift by one
    assert(rfMoveMineTo(E, 0) && hostMine() == "25000050, 39582376, 30000202");
    assert(rfMoveMineTo(E, 2) && hostMine() == "39582376, 30000202, 25000050");
    assert(rfMoveMineTo(D, 1) && hostMine() == "30000202, 39582376, 25000050");
    assert(!rfMoveMineTo(D, 1) && !rfMoveMineTo(D, 3) && !rfMoveMineTo(D, -1) && !rfMoveMineTo(A, 0));   // unchanged, out of range, not ★
    assert(rfMoveMineTo(B, 1) && hostMine() == "39582376, 30000202, 25000050");                           // back to the order above
    assert(rfStateOf(N) == RF_STATE_HIDDEN && !rfIdAccepted(N) && rfIdAccepted(A) && rfIdAccepted(D));
    // a full list refuses (32 IDs), nothing changes
    {
        Config keep = gCfg;
        std::vector<uint32_t> many;
        for (uint32_t k = 1; k <= RF_MAX_SENSORS; k++) many.push_back(0x40000000u + k);
        rfListsEdit([&] { rfFormatIds(many, gCfg.rfIgnore, sizeof(gCfg.rfIgnore)); });
        assert(rfParseIds(gCfg.rfIgnore).size() == RF_MAX_SENSORS);
        assert(!rfSetState(A, RF_STATE_HIDDEN) && rfStateOf(A) == RF_STATE_RECEIVED);
        assert(rfSetState(0x40000001u, RF_STATE_HIDDEN));          // already in it: fine
        rfListsEdit([&] { gCfg = keep; });
    }
    // slots with mixed Mine / Received: Mine first in list order (also not received),
    // the others after them in table (reception) order
    rfSensorsClear();
    auto put = [](int i, uint32_t id) { rfTestEntry(i).used = true; rfTestEntry(i).id = id; rfTestEntry(i).lastMs = millis();
                                        rfTestEntry(i).proto = RF_PROTO_FINEOFFSET; };
    put(0, A); put(1, B); put(2, C); put(3, D);          // list: D, B, E (E not received)
    assert(rfSlotOfIndex(3) == 0 && rfSlotOfIndex(1) == 1);
    assert(rfSlotOfIndex(0) == 3 && rfSlotOfIndex(2) == 4);      // A: 3 + 0, C: 3 + 2 - 1 Mine before it
    assert(rfSensorIndexForSlot(0) == 3 && rfSensorIndexForSlot(1) == 1 && rfSensorIndexForSlot(2) == -1);
    assert(rfSensorIndexForSlot(3) == 0 && rfSensorIndexForSlot(4) == 2 && rfSensorIndexForSlot(5) == -1);
    {   // the pages' order (TODO 44): D, B (★ 1, 2), then A and C by radio ID - not the reception order A B C D
        int order[RF_MAX_SENSORS];
        assert(rfShownOrder(order, RF_MAX_SENSORS) == 4 && order[0] == 3 && order[1] == 1 && order[2] == 0 && order[3] == 2);
        assert(rfShownOrder(order, 2) == 2 && order[0] == 3 && order[1] == 1);
    }
    // the value sources follow: wireless 1 = D, wireless 4 = A
    rfTestEntry(0).hasLight = true; rfTestEntry(0).lightMs = millis(); pub(0);
    hostSrcNum(SV_LIGHT, (SRC_RF1 + 3));
    assert(srcResolve(SV_LIGHT) == 0);
    hostSrcNum(SV_LIGHT, SRC_AUTO);
    assert(srcResolve(SV_LIGHT) == SRC_NONE);                    // Auto with ★ sensors: only those (A is not ★)
    rfTestEntry(1).hasLight = true; rfTestEntry(1).lightMs = millis(); pub(1);
    assert(srcResolve(SV_LIGHT) == 1);                           // B = ★ 2
    rfTestEntry(3).hasLight = true; rfTestEntry(3).lightMs = millis(); pub(3);
    assert(srcResolve(SV_LIGHT) == 3);                           // D = ★ 1 comes first
    rfTestEntry(1).hasLight = rfTestEntry(3).hasLight = false; unpub(1); unpub(3);
    // without any Mine ID: slot = table index, as before
    {
        const LogicalSensorTable keep = lsTestTable();
        lsTestTable() = LogicalSensorTable();
        for (int i = 0; i < 4; i++) assert(rfSlotOfIndex(i) == i && rfSensorIndexForSlot(i) == i);
        lsTestTable() = keep;
    }
    // "Only my sensors": the others are no longer accepted and leave the table, Mine keep their values
    rfTestEntry(3).hasTemp = true; rfTestEntry(3).tempC = 7.5f;
    gCfg.rfOnlyMine = 1;
    assert(rfOnlyMineActive() && !rfIdAccepted(A) && rfIdAccepted(D) && !rfIdAccepted(N));
    rfRemoveRejected();
    assert(!rfTestEntry(0).used && rfTestEntry(1).used && !rfTestEntry(2).used && rfTestEntry(3).used && rfTestEntry(3).tempC == 7.5f);
    assert(rfSlotOfIndex(3) == 0 && rfSlotOfIndex(1) == 1);
    // with an empty list it has no effect (would accept nothing)
    {
        const LogicalSensorTable keep = lsTestTable();
        lsTestTable() = LogicalSensorTable();
        assert(!rfOnlyMineActive() && rfIdAccepted(A) && !rfIdAccepted(N));
        lsTestTable() = keep;
    }
    gCfg.rfOnlyMine = 0;
    // hiding a received sensor frees exactly its entry; the others keep their place
    put(0, A); put(2, C);
    assert(rfSetState(C, RF_STATE_HIDDEN));
    rfRemoveRejected();
    assert(rfTestEntry(0).used && rfTestEntry(1).used && !rfTestEntry(2).used && rfTestEntry(3).used);
    assert(rfSlotOfIndex(0) == 3);
    // a Mine sensor gets an entry even when the table is full of others heard just now
    rfSensorsClear();
    for (int i = 0; i < RF_MAX_SENSORS; i++) put(i, 0x50000000u + i);
    assert(rfSlotFor(0x50000999u, millis()) == -1);              // an other one: no room
    rfTestEntry(7).lastMs = millis() - 60000;                     // heard longest ago
    int mi = rfSlotFor(E, millis(), SRC_RF_FRESH_MS, 0, true);
    assert(mi == 7 && !rfTestEntry(7).used);
    // hidden sensors in range: only hidden IDs heard within 10 min
    rfSensorsClear();
    rfNoteHidden(N, "WH31", -80.0f, millis());
    rfNoteHidden(N, nullptr, -78.0f, millis());
    rfNoteHidden(A, nullptr, -70.0f, millis());                  // not hidden (any more): not counted
    assert(rfHiddenInRange(millis()) == 1);
    {
        bool found = false;
        for (const RfHiddenSeen& h : gRfHidden)
            if (h.id == N) { found = true; assert(h.packets == 2 && h.rssi == -78.0f && !strcmp(h.model, "WH31")); }
        assert(found);
    }
    delay(RF_HIDDEN_RANGE_MS + 1000);
    assert(rfHiddenInRange(millis()) == 0);
    rfExpireValues(millis());   // out of range latched: 49.7 days later the old time stamp looks recent again
    for (RfHiddenSeen& h : gRfHidden) if (h.id == N) h.lastMs = millis() - 1000;
    assert(rfHiddenInRange(millis()) == 0);
    rfNoteHidden(N, nullptr, -78.0f, millis());   // heard again: in range
    assert(rfHiddenInRange(millis()) == 1);
    for (uint32_t k = 0; k < 20; k++) rfNoteHidden(0x60000000u + k, nullptr, -90.0f, millis());   // more than the list holds
    // parameters 55 / 56
    assert(applyParam(PARAM_RF_ONLY_MINE, 1) && gCfg.rfOnlyMine == 1 && !applyParam(PARAM_RF_ONLY_MINE, 2));
    assert(applyParam(PARAM_RF_ONLY_MINE, 0) && gCfg.rfOnlyMine == 0);
    assert(gCfg.rfIgnore[0] && !applyParam(PARAM_RF_HIDDEN_CLEAR, 1) && gCfg.rfIgnore[0]);
    assert(applyParam(PARAM_RF_HIDDEN_CLEAR, 0) && gCfg.rfIgnore[0] == '\0');
    lsTestTable() = LogicalSensorTable();
    rfSensorsClear();
    // ---- Ecowitt-style short IDs (as the Ecowitt app shows them) ----
    {
        uint32_t e;
        assert(rfEcowittId(0x900181A2, e) && e == 0x181A2);      // WS90: the low 24 bits
        assert(rfEcowittId(0x300002B2, e) && e == 0xB2);         // WH31: the 8-bit ID (channel in bits 8-15)
        assert(rfEcowittId(0x25000050, e) && e == 0x50);         // WN32P
        assert(rfEcowittId(0x5530CF55, e) && e == 0x30CF55);     // WH55: ID incl. its channel bits
        assert(!rfEcowittId(0x39582376, e) && !rfEcowittId(0x1700002C, e) && !rfEcowittId(0xDA000001, e));   // Bresser, IT+, Davis
        assert(!rfEcowittId(0x1700012C, e));                     // IT+ with humidity
        // IT+ twins: the humidity variant gets its own ID; the twin of a non-IT+ ID is 0
        assert(rfItPlusId(true, 0x08, false) == 0x17000008 && rfItPlusId(true, 0x08, true) == 0x17000108);
        assert(rfItPlusId(false, 0x48, false) == 0x09000048);                  // 9.579 kbit/s, second probe
        assert(rfItPlusTwin(0x17000008) == 0x17000108 && rfItPlusTwin(0x17000108) == 0x17000008);
        assert(rfItPlusTwin(0x09000048) == 0x09000148);
        assert(!rfItPlusTwin(0x900181A2) && !rfItPlusTwin(0xDA000001) && !rfItPlusTwin(0x17010008));
        {
            rfClearAll();
            rfTestEntry(3).used = true; rfTestEntry(3).id = 0x17000008;
            assert(rfTwinIndex(0x17000008) < 0);
            rfTestEntry(5).used = true; rfTestEntry(5).id = 0x17000108;
            assert(rfTwinIndex(0x17000008) == 5 && rfTwinIndex(0x17000108) == 3);
            rfClearAll();
        }
        // short Ecowitt IDs in the hidden list (R-12 b): they stay as typed and hide every Fine Offset sensor with that Ecowitt ID
        // that is not ★ - both WH31 with ID B2 on channels 2 and 3, the ★ one excepted; nothing is rewritten from the loop task
        {
            const uint32_t W2 = 0x300002B2, W3 = 0x300003B2, WS = 0x900181A2, BR = 0x39582376;
            assert(rfHiddenEntryMatch(0xB2, W2) == RF_HID_SHORT && rfHiddenEntryMatch(0xB2, W3) == RF_HID_SHORT);
            assert(rfHiddenEntryMatch(W2, W2) == RF_HID_EXACT && rfHiddenEntryMatch(W2, W3) == RF_HID_NONE);
            assert(rfHiddenEntryMatch(0x181A2, WS) == RF_HID_SHORT && rfHiddenEntryMatch(0x2376, BR) == RF_HID_NONE);   // Bresser: no short form
            assert(rfHiddenEntryMatch(0x2C, 0x1700002C) == RF_HID_NONE);                                                  // IT+: none either
            assert(rfHiddenEntryMatch(0x1B2, W2) == RF_HID_NONE && rfHiddenEntryMatch(0, W2) == RF_HID_NONE && rfHiddenEntryMatch(0xB2, 0) == RF_HID_NONE);
            assert(rfHiddenMatchIn(std::vector<uint32_t>{ 0xB2, W2 }, W2) == RF_HID_EXACT);                              // exact before short
            lsTestTable() = LogicalSensorTable();
            rfListsEdit([] { snprintf(gCfg.rfIgnore, sizeof(gCfg.rfIgnore), "39582376, 181A2, B2"); });
            assert(rfStateOf(W2) == RF_STATE_HIDDEN && rfStateOf(W3) == RF_STATE_HIDDEN && rfStateOf(WS) == RF_STATE_HIDDEN && rfStateOf(BR) == RF_STATE_HIDDEN);
            assert(std::string(gCfg.rfIgnore) == "39582376, 181A2, B2");            // not rewritten
            assert(rfSetState(W3, RF_STATE_MINE) && rfStateOf(W3) == RF_STATE_MINE); // ★ by its full ID: the short entry no longer hides it
            assert(rfStateOf(W2) == RF_STATE_HIDDEN && rfParseIds(gCfg.rfIgnore) == (std::vector<uint32_t>{ BR, 0x181A2, 0xB2 }));   // ★ leaves the short entry alone
            assert(rfIdAccepted(W3) && !rfIdAccepted(W2));
            // un-hiding a sensor that a short entry hides removes that entry (else the sensor would stay hidden)
            assert(rfSetState(WS, RF_STATE_RECEIVED) && rfStateOf(WS) == RF_STATE_RECEIVED);
            assert(rfParseIds(gCfg.rfIgnore) == (std::vector<uint32_t>{ BR, 0xB2 }));
            assert(rfSetState(W2, RF_STATE_RECEIVED) && rfParseIds(gCfg.rfIgnore) == std::vector<uint32_t>{ BR });
            // an exact entry still hides a ★ sensor (typed into the text field)
            rfListsEdit([] { snprintf(gCfg.rfIgnore, sizeof(gCfg.rfIgnore), "300003B2"); });
            assert(rfStateOf(W3) == RF_STATE_HIDDEN);
            {   // saveConfig() writes the two texts from a copy taken under the lists' lock (R-12)
                rfListsEdit([] { snprintf(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), "300003B2:-80"); });
                char ign[RF_IGNORE_LEN], mr[256], tiny[4];
                rfListsTexts(ign, sizeof(ign), mr, sizeof(mr));
                assert(std::string(ign) == "300003B2" && std::string(mr) == "300003B2:-80");
                rfListsTexts(tiny, sizeof(tiny), nullptr, 0);                      // cut to the buffer, NUL-terminated
                assert(std::string(tiny) == "300");
                rfListsEdit([] { gCfg.rfMinRssi[0] = '\0'; });
            }
            lsTestTable() = LogicalSensorTable(); rfListsEdit([] { gCfg.rfIgnore[0] = '\0'; });
        }
    }
    // ---- the lists across tasks (R-12 a): changes only through rfListsEdit(), readers see the old or the new list, never a mix ----
    {
        rfListsEdit([] { gCfg.rfIgnore[0] = '\0'; gCfg.rfMinRssi[0] = '\0'; });
        const uint32_t g0 = rfListsGeneration();
        RfIdLists l;
        assert(rfListsCopy(l) == g0 && l.hidden.empty() && l.minRssi.empty());
        rfListsEdit([] { snprintf(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), "17000008:-95|1A2B:-80|17000008:-70|x:-90|5:abc|6:0|7:-10"); });
        assert(rfListsGeneration() == g0 + 1 && rfListsCopy(l) == g0 + 1);
        assert(l.minRssi.size() == 2 && l.minRssiOf(0x17000008) == -95 && l.minRssiOf(0x1A2B) == -80);   // the first entry per ID; junk, 0, out of range dropped
        assert(l.minRssiOf(5) == 0 && l.minRssiOf(6) == 0 && l.minRssiOf(7) == 0 && rfListsMinRssi(0x1A2B) == -80 && rfMinRssiOf(0x1A2B) == -80);
        for (uint32_t id : { 0x17000008u, 0x1A2Bu, 5u, 6u, 7u, 8u }) assert(l.minRssiOf(id) == rfMinRssiLookup(gCfg.rfMinRssi, id));   // as the text lookup
        // parameter 56 "clear hidden" goes through the lock as well
        rfListsEdit([] { snprintf(gCfg.rfIgnore, sizeof(gCfg.rfIgnore), "0000BEEF"); });
        assert(rfListsHiddenMatch(0xBEEF) == RF_HID_EXACT);
        assert(applyParam(PARAM_RF_HIDDEN_CLEAR, 0) && rfListsHiddenMatch(0xBEEF) == RF_HID_NONE);
        // a writer task switching between two lists while a reader copies: every copy is one of the two, whole
        std::atomic<bool> stop{false};
        std::atomic<int> copies{0};
        std::vector<uint32_t> la, lb{ 0x42000001u, 0x42000002u, 0x42000003u };
        for (uint32_t k = 1; k <= 40; k++) la.push_back(0x41000000u + k);
        // the second list before the reader starts: its first copy must not see the state of the steps above (GCC 15 / Linux run)
        rfListsEdit([&] { rfFormatIds(lb, gCfg.rfIgnore, sizeof(gCfg.rfIgnore)); snprintf(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), "42000002:-77"); });
        std::thread reader([&] {
            RfIdLists c;
            while (!stop.load()) {
                rfListsCopy(c);
                const bool a = c.hidden.size() == 40 && c.hidden.front() == 0x41000001u && c.hidden.back() == 0x41000028u && c.minRssiOf(0x41000001u) == -91;
                const bool b = c.hidden.size() == 3 && c.hidden.front() == 0x42000001u && c.minRssiOf(0x41000001u) == 0 && c.minRssiOf(0x42000002u) == -77;
                assert(a || b);
                copies++;
            }
        });
        for (int i = 0; i < 2000; i++) {
            rfListsEdit([&] {
                const bool first = i % 2 == 0;
                rfFormatIds(first ? la : lb, gCfg.rfIgnore, sizeof(gCfg.rfIgnore));
                snprintf(gCfg.rfMinRssi, sizeof(gCfg.rfMinRssi), first ? "41000001:-91" : "42000002:-77");
            });
        }
        stop = true;
        reader.join();
        assert(copies.load() > 0);
        rfListsEdit([] { gCfg.rfIgnore[0] = '\0'; gCfg.rfMinRssi[0] = '\0'; });
    }
    // ---- freshness per family (Ecowitt send intervals): the 10-min WH41 stays fresh, a WS90 not ----
    {
        RfSensorReading aq; aq.used = true; aq.proto = RF_PROTO_FINEOFFSET; aq.id = 0x410000C7;
        RfSensorReading ws; ws.used = true; ws.proto = RF_PROTO_FINEOFFSET; ws.id = 0x900181A2;
        RfSensorReading br; br.used = true; br.proto = RF_PROTO_BRESSER;   br.id = 0x39582376;
        assert(rfNominalIntervalMs(aq) == 600000 && rfFreshMs(aq) == 1500000);   // 2.5 x 10 min
        assert(rfFreshMs(ws) == SRC_RF_FRESH_MS && rfFreshMs(br) == SRC_RF_FRESH_MS);
        RfSensorReading p57; p57.proto = RF_PROTO_FINEOFFSET; p57.id = 0x5700E21A;
        assert(rfNominalIntervalMs(p57) == 79000 && rfFreshMs(p57) == SRC_RF_FRESH_MS);   // 2.5 x 79 s < 5 min
        // stale marks after 12 min: the WS90 yes, the WH41 no
        rfTestEntry(0) = aq; rfTestEntry(1) = ws;
        RfValues v; v.ok = RF_VAL_TEMP | RF_VAL_HUM; v.tempC = 20; v.humidity = 50;
        unsigned long g2;
        rfStoreValues(rfTestEntry(0), v, millis(), g2);
        rfStoreValues(rfTestEntry(1), v, millis(), g2);
        delay(12 * 60000UL);
        rfExpireValues(millis());
        assert(keyFresh(0, VK_TEMP) && !(rfTestEntry(0).staleMask & RF_VAL_TEMP));
        assert(!keyFresh(1, VK_TEMP) && (rfTestEntry(1).staleMask & RF_VAL_TEMP));
        delay(14 * 60000UL);   // 26 min: now the WH41 is stale too
        rfExpireValues(millis());
        assert(!keyFresh(0, VK_TEMP));
        rfTestEntry(0) = RfSensorReading(); rfTestEntry(1) = RfSensorReading();
    }
    // ---- Auto value sources: Ecowitt's sensor order among wireless 1-4 ----
    {
        RfSensorReading s;
        s.proto = RF_PROTO_FINEOFFSET;
        s.id = 0x32000011; assert(srcHierarchyRank(s, SV_TEMP) == 0);   // WN32 outdoor first
        s.id = 0x900181A2; assert(srcHierarchyRank(s, SV_TEMP) == 1 && srcHierarchyRank(s, SV_WIND) == 0 && srcHierarchyRank(s, SV_RAIN) == 3);
        s.id = 0x40001234; assert(srcHierarchyRank(s, SV_RAIN) == 0);   // WH40 before WN20, WH65 and the piezo arrays
        s.id = 0x20001234; assert(srcHierarchyRank(s, SV_RAIN) == 1);
        s.id = 0x24001234; assert(srcHierarchyRank(s, SV_RAIN) == 2 && srcHierarchyRank(s, SV_WIND) == 3);
        s.id = 0x68001234; assert(srcHierarchyRank(s, SV_WIND) == 4 && srcHierarchyRank(s, SV_LIGHT) == 3);
        s.id = 0x30000201; assert(srcHierarchyRank(s, SV_TEMP) == 9);   // WH31: by number
        s.proto = RF_PROTO_BRESSER; s.id = 0x90000000; assert(srcHierarchyRank(s, SV_WIND) == 9);   // only Fine Offset families

        // resolve: WH65, WS90, WH40 (as ★ 1-3, then without ★)
        hostSetMine("24000001, 90000002, 40000003");
        for (int k = 0; k < 3; k++) {
            RfSensorReading& x = rfTestEntry(k);
            x = RfSensorReading(); x.used = true; x.proto = RF_PROTO_FINEOFFSET;
            x.id = k == 0 ? 0x24000001 : k == 1 ? 0x90000002 : 0x40000003;
            RfValues vv;
            vv.ok = k == 2 ? RF_VAL_RAIN : (RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN);
            vv.tempC = 10; vv.humidity = 60; vv.windAvgMs = 2; vv.rainTotalMm = 1;
            unsigned long g3;
            rfStoreValues(x, vv, millis(), g3);
        }
        hostSrcNum(SV_TEMP, SRC_AUTO); hostSrcNum(SV_WIND, SRC_AUTO); hostSrcNum(SV_RAIN, SRC_AUTO);
        const bool bme = boardThPresent;
        const int we = gCfg.windEn, re = gCfg.rainEn;
        boardThPresent = boardPressPresent = false; gCfg.windEn = gCfg.rainEn = 0;   // no board sensors (they would come first)
        // ★ sensors: their number decides (WH65 = ★ 1 for everything it sends)
        assert(srcResolve(SV_WIND) == 0 && srcResolve(SV_TEMP) == 0 && srcResolve(SV_RAIN) == 0);
        hostSrcNum(SV_WIND, SRC_RF1 + 1);   // chosen explicitly: kept
        assert(srcResolve(SV_WIND) == 1);
        hostSrcNum(SV_WIND, SRC_AUTO);
        // no ★ sensors: wireless 1-4 in Ecowitt's order - wind from the WS90, rain from the WH40; the temperature has no Auto without ★
        lsTestTable() = LogicalSensorTable();
        assert(srcResolve(SV_WIND) == 1 && srcResolve(SV_TEMP) == SRC_NONE && srcResolve(SV_RAIN) == 2);
        boardThPresent = boardPressPresent = bme; gCfg.windEn = we; gCfg.rainEn = re;
        for (int k = 0; k < 3; k++) rfTestEntry(k) = RfSensorReading();
        lsTestTable() = LogicalSensorTable();
    }
    {   // reception watchdog (reception_window.h): counted only while ★; a re-bind starts fresh
        hostSetMine("30000101");
        RfSensorReading& star = rfTestEntry(0);
        RfSensorReading& other = rfTestEntry(1);
        star = RfSensorReading();  star.used = true;  star.proto = RF_PROTO_FINEOFFSET;  star.id = 0x30000101;
        other = RfSensorReading(); other.used = true; other.proto = RF_PROTO_FINEOFFSET; other.id = 0x30000102;
        RfValues tv;
        tv.ok = RF_VAL_TEMP; tv.tempC = 12;
        unsigned long g4;
        // 70 min of a 61-s WH31; the ★ one receives every fourth packet, the other all
        for (int n = 0; n < 70; n++) {
            if (n % 4 == 0) rfStoreValues(star, tv, millis(), g4);
            rfStoreValues(other, tv, millis(), g4);
            delay(61000);
            rfExpireValues(millis());
        }
        assert(star.periodMs >= 60000 && star.periodMs <= 62000);   // learned across the misses
        const ReceptionVerdict poor = rfReceptionOf(star);
        assert(poor.known && poor.percent >= 20 && poor.percent <= 30 && poor.poor);
        assert(!rfReceptionOf(other).known && other.reception.bucketsCovered == 0);   // not ★: no window
        // battery change: the ★ moves to the other radio ID - its window starts with its next packet
        assert(lsRebindRadioId(lsTestTable(), 0, 0x30000102));
        rfStoreValues(other, tv, millis(), g4);
        rfStoreValues(star, tv, millis(), g4);
        assert(other.reception.bucketsCovered == 1 && star.reception.bucketsCovered == 0);
        assert(!rfReceptionOf(other).known);
        star = RfSensorReading(); other = RfSensorReading();
        lsTestTable() = LogicalSensorTable();
    }
    {   // two IT+ transmitters on one radio ID (V4 log 2026-11-27): A -3.4 °C every ~4.07 s, B -2.8 °C ~2.4 s later
        hostSetMine("17000008");
        RfSensorReading& itp = rfTestEntry(0);
        itp = RfSensorReading(); itp.used = true; itp.proto = RF_PROTO_ITPLUS17; itp.id = 0x17000008;
        assert(rfNominalIntervalMs(itp) == 4000 && rfFixedIntervalMs(itp) == 4000 && rfFreshMs(itp) == SRC_RF_FRESH_MS);
        // Davis: (40 + ID) / 16 s, a fixed interval (GitHub #31: learned freely, one late packet dropped it below the reception minimum)
        RfSensorReading dv;
        dv.proto = RF_PROTO_DAVIS;
        dv.id = RF_ID_DAVIS | 1;
        assert(rfNominalIntervalMs(dv) == 2562 && rfFixedIntervalMs(dv) == 2562);
        dv.id = RF_ID_DAVIS | 8;
        assert(rfNominalIntervalMs(dv) == 3000);
        dv.id = RF_ID_DAVIS | 0;
        assert(rfNominalIntervalMs(dv) == 0);
        RfValues a, b;
        a.ok = b.ok = RF_VAL_TEMP; a.tempC = -3.4f; b.tempC = -2.8f;
        unsigned long g5;
        for (int n = 0; n < 30; n++) {          // 2 min
            rfStoreValues(itp, a, millis(), g5);
            delay(2350);
            if (n % 4 != 3) rfStoreValues(itp, b, millis(), g5);
            delay(4070 - 2350);
        }
        assert(itp.periodMs >= 3900 && itp.periodMs <= 4200);   // not trapped at ~2 s
        ReceptionVerdict v = rfReceptionOf(itp);
        assert(v.idCollision && !v.known);
        // B gone: an hour and a quarter of A only clears it
        for (int n = 0; n < 75 * 60000 / 4070; n++) { rfStoreValues(itp, a, millis(), g5); delay(4070); rfExpireValues(millis()); }
        v = rfReceptionOf(itp);
        assert(!v.idCollision && v.known && v.percent >= 95);
        // the air quality sensors have no fixed interval (10 min on battery, 60 s on USB)
        RfSensorReading aq; aq.used = true; aq.proto = RF_PROTO_FINEOFFSET; aq.id = 0x45003660;
        assert(rfNominalIntervalMs(aq) == 600000 && rfFixedIntervalMs(aq) == 0);
        itp = RfSensorReading();
        lsTestTable() = LogicalSensorTable();
    }
    {   // WN35 / LDS01 send an extra packet when a value jumps (Dirk27, 2026-12-02): no ID collision
        hostSetMine("3500305E");
        RfSensorReading& wn = rfTestEntry(0);
        wn = RfSensorReading(); wn.used = true; wn.proto = RF_PROTO_FINEOFFSET; wn.id = 0x3500305E;
        assert(rfSendsOnChange(wn) && rfFixedIntervalMs(wn) == 79500);
        RfSensorReading lds; lds.proto = RF_PROTO_FINEOFFSET; lds.id = 0x54802801;
        RfSensorReading wh31; wh31.proto = RF_PROTO_FINEOFFSET; wh31.id = 0x31000001;
        assert(rfSendsOnChange(lds) && !rfSendsOnChange(wh31));
        for (uint32_t fam : {0x51u, 0xA2u, 0x57u, 0x85u, 0x90u}) { RfSensorReading x; x.proto = RF_PROTO_FINEOFFSET; x.id = fam << 24 | 0x1234; assert(rfSendsOnChange(x)); }
        RfValues lo, hi;
        lo.ok = hi.ok = RF_VAL_HUM; lo.humidity = 20; hi.humidity = 95;
        unsigned long g6;
        for (int n = 0; n < 40; n++) {          // a regular packet, then an extra one 15 s later with another value
            rfStoreValues(wn, n % 2 ? lo : hi, millis(), g6);
            delay(15000);
            rfStoreValues(wn, n % 2 ? hi : lo, millis(), g6);
            delay(79500 - 15000);
        }
        assert(wn.periodMs == 79500);   // the extra packets do not shorten the interval
        assert(!rfReceptionOf(wn).idCollision && rfReceptionOf(wn).known);
        wn = RfSensorReading();
        lsTestTable() = LogicalSensorTable();
    }
    return 0;
}
