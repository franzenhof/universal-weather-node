// Value sources bound to a logical sensor's internal ID (src/sources.cpp, A5c):
// the source stays on the chosen ★ sensor whatever happens to the reception
// table, the ★ order, its radio ID (battery change) or the settings form.
// Placeholder names of wireless sensors (stored / key / old forms) as well.
// Keys always differ from the internal IDs here, so a mix-up of the two fails.
#include "globals.h"
#include "ls_host.h"
#include "names.h"
#include "sources.h"
#include "params.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "board_io.h"
#include "board_table.h"
#include "sensors.h"
#include "heltec_board.h"
#include "host_air.h"
#include "station_table.h"
#include "net_sensor.h"
#include "value_pool.h"
#include "value_read.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static const uint32_t A = 0x300000AA, B = 0x300000BB, C = 0x300000CC;

static void put(int i, uint32_t id)
{
    RfSensorReading r;
    r.used = true; r.id = id; r.proto = RF_PROTO_FINEOFFSET;
    rfTestEntry(i) = r;
    RfValues v;
    v.ok = RF_VAL_TEMP; v.tempC = 20.0f;
    unsigned long gap;
    rfStoreValues(rfTestEntry(i), v, hostNow, gap);
}
static void clear() { rfClearAll(); vpClearAll(); }   // the table and the values the sensors published (value_pool.h)
static uint32_t source() { int i = srcResolve(SV_TEMP); return i >= 0 ? rfTestEntry(i).id : 0; }
static std::string internalIdOf(uint32_t id) { const int i = lsFindBySourceId(lsTestTable(), id); return i >= 0 ? lsTestTable().s[i].internalId : ""; }

static std::string refOf(uint32_t id) { return "@" + internalIdOf(id); }
static void setRef(int sv, const std::string& r) { svSetRef(sv, r.c_str()); }
// ★ A, B (keys "aussen", "garten"), both received; the temperature is the reference to B's entry
static void chooseB()
{
    hostSetMine("300000AA, 300000BB");
    assert(lsSetCustomId(lsTestTable(), 0, "aussen") && lsSetCustomId(lsTestTable(), 1, "garten"));
    clear(); put(0, A); put(1, B);
    setRef(SV_TEMP, refOf(B));
    assert(source() == B);
}

int main()
{
    hostNow = 100000;
    gCfg.rfEn = 1;
    boardThPresent = boardPressPresent = false;

    // the reception table is filled in another order after a restart
    chooseB(); clear(); put(0, B); put(1, A);
    assert(source() == B);

    // the chosen sensor is silent: no value, never another sensor's
    chooseB(); clear(); put(1, A);
    assert(source() == 0);

    // settings saved meanwhile / right after a restart: the reference survives (it is plain text)
    chooseB(); clear(); put(1, A); put(0, B);
    assert(source() == B && !strcmp(gCfg.stationRef[SV_TEMP], refOf(B).c_str()));

    // the ★ order changes: still B
    chooseB();
    lsMove(lsTestTable(), 1, -1);
    assert(source() == B);

    // a battery change: B's radio ID re-bound to C - the source follows (the table generation), A never
    chooseB();
    assert(source() == B);
    assert(lsRebindRadioId(lsTestTable(), 1, C));
    clear(); put(0, A); put(1, C);
    assert(source() == C);
    put(2, B);                                   // the old ID heard again (a neighbour): not ours any more
    assert(source() == C);

    // a key change does not touch the reference
    chooseB();
    assert(lsSetCustomId(lsTestTable(), 1, "beet") && source() == B);

    // a ★ sensor that is not received yet can be referenced: nothing until it arrives
    chooseB(); clear();
    setRef(SV_TEMP, refOf(A));
    assert(source() == 0 && srcResolve(SV_TEMP) == SRC_NONE);
    put(0, A);
    assert(source() == A);

    // the cache is rebuilt on every generation: a reference set again takes effect at once
    setRef(SV_TEMP, refOf(B)); assert(source() == 0);   // B is silent
    clear(); put(0, A); put(1, B);
    setRef(SV_TEMP, refOf(A)); assert(source() == A);
    setRef(SV_TEMP, refOf(B)); assert(source() == B);

    // Auto / Off
    svSetRef(SV_TEMP, "auto");
    assert(srcResolve(SV_TEMP) != SRC_NONE);
    svSetRef(SV_TEMP, "");
    assert(srcResolve(SV_TEMP) == SRC_NONE);

    // the 4.0.x numbers as write-only input: wireless n = the n-th ★ entry
    chooseB();
    assert(applyParam((uint8_t)srcParamId(SV_TEMP), (int16_t)(SRC_RF1 + 0)) && gCfg.stationRef[SV_TEMP] == refOf(A));
    assert(source() == A);
    // a number nobody holds is refused: the reference stays as it was
    assert(!applyParam((uint8_t)srcParamId(SV_TEMP), (int16_t)(SRC_RF1 + 7)) && gCfg.stationRef[SV_TEMP] == refOf(A));

    // the entry given up: the reference names nothing (no fallback)
    chooseB();
    assert(rfSetState(B, RF_STATE_RECEIVED) && lsTestTable().count() == 1);
    assert(source() == 0);

    // a reference to a received-only sensor (no ★ entry) names nothing
    lsTestTable() = LogicalSensorTable();
    clear(); put(0, A); put(1, B);
    setRef(SV_TEMP, "@L000099");
    assert(source() == 0);

    // ---- placeholder names (names.h: a sensor's value name resolves to its table ID, then to the radio table index) ----
    chooseB();
    auto indexOfName = [](const char* name, const char* key) {   // -2 = not a value name of that key, -1 = known sensor, not received
        NameRef r;
        bool ok = false;
        lsWithTable([&](const LogicalSensorTable& t) { ok = nameParse(name, t, r); });
        return ok && r.kind == NK_VALUE && !strcmp(r.key, key) ? rfIndexOf(r.owner) : -2;
    };
    const std::string sb = "@" + internalIdOf(B) + ".temp";
    assert(indexOfName(sb.c_str(), "temp") == 1);                          // stored form
    assert(indexOfName("garten.hum", "hum") == 1);                         // custom ID form
    assert(indexOfName("GARTEN.hum", "hum") == 1);                         // custom IDs: any case
    assert(indexOfName("rf2_temp", "temp") == -2 && indexOfName("rf300000BB_hum", "hum") == -2 && indexOfName("garten_hum", "hum") == -2);   // older spellings: names.h rewrites them once
    // the reception order changes: the names stay on B
    clear(); put(0, B); put(1, A);
    assert(indexOfName(sb.c_str(), "temp") == 0 && indexOfName("garten.temp", "temp") == 0);
    // a battery change: stored and key forms follow
    assert(lsRebindRadioId(lsTestTable(), 1, C));
    clear(); put(0, A); put(3, C);
    assert(indexOfName(sb.c_str(), "temp") == 3 && indexOfName("garten.temp", "temp") == 3);
    // a sensor known but not received: a name, no index (renders empty)
    clear();
    assert(indexOfName("garten.temp", "temp") == -1);
    // not a sensor's value: built-in names, unknown sensors
    for (const char* other : { "temp", "rain_day", "time_local", "nogarden.temp", "@L000001.temp", "garten" }) assert(indexOfName(other, "temp") == -2);

    // ---- station.temp Auto takes only ★ radio sensors: the board's T/H chip is never picked (it stays selectable by hand) ----
    {
        lsTestTable() = LogicalSensorTable(); hostSetMine("300000AA");
        btEnsure(lsTestTable(), lsRandom);                          // the board block goes in front of the ★ entry
        clear(); put(0, A);
        svSetRef(SV_TEMP, "auto");
        for (int c = 0; c < AIR_CHIP_COUNT; c++) { hostAirOn[c] = false; hostAirFail[c] = false; }
        hostAirOn[AIR_SHT3X] = true; hostAirT[AIR_SHT3X] = 21.0f; hostAirH[AIR_SHT3X] = 50.0f;
        sensorsInit(getPins());
        assert(boardThPresent);
        assert(srcResolve(SV_TEMP) == 0 && source() == A);              // the ★ sensor, not the board
        clear();
        assert(srcResolve(SV_TEMP) == SRC_NONE);                        // no ★ value: nothing (never the board)
        lsTestTable() = LogicalSensorTable();
        boardThPresent = boardPressPresent = false;
    }

    // ---- station.hum Auto: the humidity of the sensor that delivers station.temp, else no source ----
    {
        boardThPresent = boardPressPresent = false;
        hostSetMine("300000AA, 300000BB");
        assert(lsSetCustomId(lsTestTable(), 0, "aussen") && lsSetCustomId(lsTestTable(), 1, "garten"));
        auto putTH = [&](int i, uint32_t id, bool withHum) {
            RfSensorReading r; r.used = true; r.id = id; r.proto = RF_PROTO_FINEOFFSET; rfTestEntry(i) = r;
            RfValues v; v.ok = RF_VAL_TEMP | (withHum ? RF_VAL_HUM : 0); v.tempC = 20.0f; v.humidity = 55;
            unsigned long gap; rfStoreValues(rfTestEntry(i), v, hostNow, gap);
        };
        svSetRef(SV_TEMP, "auto"); svSetRef(SV_HUM, "auto");
        clear(); putTH(0, A, true); putTH(1, B, true);
        assert(srcResolve(SV_TEMP) == 0 && srcResolve(SV_HUM) == 0);        // temp auto -> first ★ with temperature; humidity follows
        clear(); putTH(0, A, false); putTH(1, B, true);
        assert(srcResolve(SV_TEMP) == 0 && srcResolve(SV_HUM) == SRC_NONE); // A delivers the temperature but no humidity: none, never B's
        assert(!srcPick(SV_HUM).active && srcPick(SV_TEMP).active);        // the condition of the settings page's hint
        // temperature = a sensor / a value of a sensor: that sensor's humidity
        setRef(SV_TEMP, refOf(B));
        assert(srcResolve(SV_TEMP) == 1 && srcResolve(SV_HUM) == 1);
        setRef(SV_TEMP, refOf(B) + ".temp");
        assert(srcResolve(SV_HUM) == 1 && srcPick(SV_HUM).internalId == internalIdOf(B) && !strcmp(srcPick(SV_HUM).key, "hum"));
        // an own humidity source is taken as it is
        setRef(SV_HUM, refOf(A) + ".hum");
        assert(srcResolve(SV_HUM) == SRC_NONE);                            // A has no humidity (and never falls back)
        svSetRef(SV_HUM, "auto");
        // a probe as the temperature: no humidity from it
        hostSrcNum(SV_TEMP, SRC_DS1);
        bus1Count = 1; bus1Temps[0] = 4.5f;
        assert(srcResolve(SV_TEMP) == SRC_IS_BOARD && srcResolve(SV_HUM) == SRC_NONE);
        // temperature off: no humidity
        svSetRef(SV_TEMP, "");
        assert(srcResolve(SV_HUM) == SRC_NONE);
        // a network sensor's values: temperature (any key) and its "hum" in the pool
        lsTestTable() = LogicalSensorTable();
        hostSetMine("300000AA");
        const uint32_t N = 0xE1000001UL;
        assert(lsAdd(lsTestTable(), N, "Net", lsRandom) >= 0 && lsSetCustomId(lsTestTable(), lsFindBySourceId(lsTestTable(), N), "net"));
        vpPut(N, "weather_temp", 12.0f, (uint32_t)millis());
        vpPut(N, "hum", 70.0f, (uint32_t)millis());
        setRef(SV_TEMP, refOf(N) + ".weather_temp");
        svSetRef(SV_HUM, "auto");
        assert(srcResolve(SV_HUM) == SRC_IS_VALUE && !strcmp(srcPick(SV_HUM).key, "hum") && srcPick(SV_HUM).internalId == internalIdOf(N));
        srcUpdateCycle();
        assert(stTestSnap().humValid && stTestSnap().humidity == 70.0f);
        vpClearAll();
        assert(srcResolve(SV_HUM) == SRC_NONE);
        // the board chip as the temperature (what a 4.0.x Auto becomes): its humidity
        lsTestTable() = LogicalSensorTable(); hostSetMine("300000AA");
        btEnsure(lsTestTable(), lsRandom);
        for (int c = 0; c < AIR_CHIP_COUNT; c++) { hostAirOn[c] = false; hostAirFail[c] = false; }
        hostAirOn[AIR_SHT3X] = true; hostAirT[AIR_SHT3X] = 21.0f; hostAirH[AIR_SHT3X] = 50.0f;
        sensorsInit(getPins());
        assert(boardThPresent);
        setRef(SV_TEMP, "@" + std::string(lsTestTable().s[btFind(lsTestTable(), btIndexOfChip(AIR_SHT3X))].internalId));
        assert(srcResolve(SV_TEMP) == SRC_IS_BOARD && srcResolve(SV_HUM) == SRC_IS_BOARD);
        lsTestTable() = LogicalSensorTable();
        boardThPresent = boardPressPresent = false;
    }

    {   // wind (speed + gust + direction parts), rain (a running counter) and UV as single values of the pool (K6)
        lsTestTable() = LogicalSensorTable(); hostSetMine("300000AA");
        vpClearAll();
        const uint32_t N = 0xE1000001UL;
        assert(lsAdd(lsTestTable(), N, "Net", lsRandom) >= 0 && lsSetCustomId(lsTestTable(), lsFindBySourceId(lsTestTable(), N), "net"));
        auto stamp = [](float ws, float wg, float wd, float rain, float uv) {
            const uint32_t t = (uint32_t)millis();
            vpPut(N, "ws", ws, t); vpPut(N, "wg", wg, t); vpPut(N, "wd", wd, t); vpPut(N, "rn", rain, t); vpPut(N, "uvi", uv, t);
        };
        const std::string n = refOf(N);
        stamp(5.0f, 8.0f, 90.0f, 10.0f, 3.5f);
        setRef(SV_WIND, n + ".ws"); svSetWindPart(0, (n + ".wg").c_str()); svSetWindPart(1, (n + ".wd").c_str());
        setRef(SV_RAIN, n + ".rn"); setRef(SV_UV, n + ".uvi");
        assert(srcResolve(SV_WIND) == SRC_IS_VALUE && srcIsRadio(SV_WIND) && srcResolve(SV_RAIN) == SRC_IS_VALUE && srcResolve(SV_UV) == SRC_IS_VALUE);
        for (int p = 0; p < SRC_PATHS; p++) srcRfWindReset(p);
        const float r0 = rainSinceStartMm();
        srcPoolSample();
        WindStats w = srcRfWind(0, false);
        assert(w.valid && w.meanMs == 5.0f && w.gustMs == 8.0f && w.dirValid && w.dirDeg == 90);
        assert(rainSinceStartMm() == r0);                               // the first value only sets the base
        srcPoolSample();                                                // the same time stamp: no second sample
        assert(srcRfWind(0, false).valid && srcRfWind(0, true).meanMs == 5.0f);
        hostNow += 20000; stamp(7.0f, 6.0f, 270.0f, 10.6f, 4.0f);       // a gust below the speed counts as the speed; rain +0.6
        srcPoolSample();
        w = srcRfWind(0, false);
        assert(w.valid && w.gustMs >= 8.0f && w.meanMs > 5.0f && w.meanMs < 7.0f);
        assert(fabsf(rainSinceStartMm() - r0 - 0.6f) < 0.01f);
        hostNow += 20000; stamp(7.0f, 8.0f, 270.0f, 0.2f, 4.0f);        // a smaller counter = a reset: the new value counts from 0
        srcPoolSample();
        assert(fabsf(rainSinceStartMm() - r0 - 0.8f) < 0.01f);
        // no direction part: a wind without a direction; no gust part: the speed is the gust
        for (int p = 0; p < SRC_PATHS; p++) srcRfWindReset(p);
        svSetWindPart(0, ""); svSetWindPart(1, "");
        hostNow += 20000; stamp(4.0f, 9.0f, 45.0f, 0.2f, 4.0f);
        srcPoolSample();
        w = srcRfWind(0, false);
        assert(w.valid && w.meanMs == 4.0f && w.gustMs == 4.0f && !w.dirValid);
        // UV: the pool value into the station table
        srcUpdateCycle();
        assert(stTestSnap().uvIndexValid && !stTestSnap().uvBoard && stTestSnap().uvIndex == 4.0f);
        // a wind named as a whole network sensor that reads another node takes the sensor's own gust / dir keys (a JSON one has no main
        // value: nothing)
        vpPut(N, "wind", 3.0f, (uint32_t)millis()); vpPut(N, "gust", 5.0f, (uint32_t)millis()); vpPut(N, "dir", 180.0f, (uint32_t)millis());
        setRef(SV_WIND, n);
        assert(srcResolve(SV_WIND) == SRC_NONE);                        // JSON format (the slot's default)
        gCfg.net[0].format = NET_FMT_UWN;
        for (int p = 0; p < SRC_PATHS; p++) srcRfWindReset(p);
        hostNow += 20000; vpPut(N, "wind", 3.0f, (uint32_t)millis());
        srcPoolSample();
        w = srcRfWind(0, false);
        assert(w.valid && w.meanMs == 3.0f && w.gustMs == 5.0f && w.dirValid && w.dirDeg == 180);
        gCfg.net[0] = NetSlotCfg();
        lsTestTable() = LogicalSensorTable(); vpClearAll();
        svSetRef(SV_WIND, "auto"); svSetRef(SV_RAIN, "auto"); svSetRef(SV_UV, "auto");
    }

    {   // the pool rain counter's base across a radio-table takeover: a network sensor in UWN format as the rain (whole sensor) is
        // sampled from the pool while it has no radio entry; once it has one, its packets count the rain and the pool path keeps no
        // base - back on the pool value, the first sample only sets a new base (no double count)
        hostNow += 20000;
        clear(); lsTestTable() = LogicalSensorTable(); hostSetMine("300000AA");
        const uint32_t N = netSensorId(1);                                // slot 2: the blocks around use slot 1's sensor
        assert(lsAdd(lsTestTable(), N, "Net", lsRandom) >= 0 && lsSetCustomId(lsTestTable(), lsFindBySourceId(lsTestTable(), N), "net"));
        gCfg.net[1].type = NET_REST; gCfg.net[1].format = NET_FMT_UWN; gCfg.net[1].freshMin = 10;
        const uint8_t rainEn = gCfg.rainEn;
        gCfg.rainEn = 0;
        auto rain = [N](float mm) { vpPut(N, "rain", mm, (uint32_t)millis()); };
        rain(10.0f);
        setRef(SV_RAIN, refOf(N));
        assert(srcResolve(SV_RAIN) == SRC_IS_VALUE);
        srcPoolSample();                                                  // the base (or the rise since an earlier block: same sensor and key)
        const float r0 = rainSinceStartMm();
        hostNow += 20000; rain(10.5f); srcPoolSample();
        assert(fabsf(rainSinceStartMm() - r0 - 0.5f) < 0.01f);
        // the sensor gets a radio table entry: its packets count the rain from now on (rfStoreValues / srcRfPacket)
        RfSensorReading e; e.used = true; e.id = N; e.proto = RF_PROTO_REST;
        rfTestEntry(3) = e;
        hostNow += 20000; rain(12.0f);
        assert(srcResolve(SV_RAIN) == 3);
        srcPoolSample();
        assert(fabsf(rainSinceStartMm() - r0 - 0.5f) < 0.01f);           // the pool path does not count it
        // the entry goes (evicted): back on the pool value - 10.5 -> 12.0 was counted by the packets, not again here
        rfTestEntry(3) = RfSensorReading();
        hostNow += 20000; rain(12.4f);
        assert(srcResolve(SV_RAIN) == SRC_IS_VALUE);
        srcPoolSample();
        assert(fabsf(rainSinceStartMm() - r0 - 0.5f) < 0.01f);           // a new base only
        hostNow += 20000; rain(12.6f); srcPoolSample();
        assert(fabsf(rainSinceStartMm() - r0 - 0.7f) < 0.01f);
        clear(); lsTestTable() = LogicalSensorTable(); gCfg.net[1] = NetSlotCfg(); gCfg.rainEn = rainEn;
        svSetRef(SV_RAIN, "auto");
    }

    {   // a REST network sensor in UWN format (another node's station values, no radio entry): Auto and the ★ sensor as a whole
        // read its station keys from the pool; the wind is one bundle (speed, gust, direction) of that sensor; rain deltas and
        // counter resets work as for a radio sensor; the settings select calls it received while its values are fresh
        hostNow += 20000;   // a new time stamp (the block above sampled the pool at the last one)
        clear(); lsTestTable() = LogicalSensorTable(); hostSetMine("300000AA");   // ★1 = A: not received, no values
        const uint32_t N = 0xE1000001UL;
        assert(lsAdd(lsTestTable(), N, "Net", lsRandom) >= 0 && lsSetCustomId(lsTestTable(), lsFindBySourceId(lsTestTable(), N), "net"));
        gCfg.net[0].type = NET_REST; gCfg.net[0].format = NET_FMT_UWN; gCfg.net[0].freshMin = 10;
        const uint8_t windEn = gCfg.windEn, rainEn = gCfg.rainEn;
        gCfg.windEn = gCfg.rainEn = 0;                                  // no board anemometer / rain gauge: Auto looks at the ★ sensors
        auto stamp = [](float t, float h, float ws, float wg, float wd, float rain) {
            const uint32_t at = (uint32_t)millis();
            vpPut(N, "temp", t, at); vpPut(N, "hum", h, at); vpPut(N, "wind", ws, at); vpPut(N, "gust", wg, at); vpPut(N, "dir", wd, at);
            vpPut(N, "rain", rain, at); vpPut(N, "uv", 2.0f, at);
        };
        for (int g : {SV_TEMP, SV_HUM, SV_WIND, SV_RAIN, SV_UV}) svSetRef(g, "auto");
        assert(!vrdReceived(N) && srcResolve(SV_TEMP) == SRC_NONE && srcResolve(SV_WIND) != SRC_IS_VALUE);
        stamp(8.5f, 81.0f, 4.0f, 7.0f, 225.0f, 20.0f);
        assert(vrdReceived(N));                                          // "(network, REST)", not "not received"
        assert(srcResolve(SV_TEMP) == SRC_IS_VALUE && !strcmp(srcPick(SV_TEMP).key, "temp") && srcPick(SV_TEMP).internalId == internalIdOf(N));
        assert(srcResolve(SV_HUM) == SRC_IS_VALUE && !strcmp(srcPick(SV_HUM).key, "hum"));
        assert(srcResolve(SV_WIND) == SRC_IS_VALUE && srcIsRadio(SV_WIND) && !strcmp(srcPick(SV_WIND).key, "wind"));
        assert(srcResolve(SV_RAIN) == SRC_IS_VALUE && srcResolve(SV_UV) == SRC_IS_VALUE);
        for (int p = 0; p < SRC_PATHS; p++) srcRfWindReset(p);
        const float r0 = rainSinceStartMm();
        srcPoolSample();
        WindStats w = srcRfWind(0, false);
        assert(w.valid && w.meanMs == 4.0f && w.gustMs == 7.0f && w.dirValid && w.dirDeg == 225);   // all three from N
        assert(rainSinceStartMm() == r0);                                // the first counter value only sets the base
        hostNow += 20000; stamp(8.6f, 80.0f, 4.0f, 7.0f, 225.0f, 20.4f);
        srcPoolSample();
        assert(fabsf(rainSinceStartMm() - r0 - 0.4f) < 0.01f);
        hostNow += 20000; stamp(8.6f, 80.0f, 4.0f, 7.0f, 225.0f, 0.3f);  // a smaller counter = a reset: counts from 0
        srcPoolSample();
        assert(fabsf(rainSinceStartMm() - r0 - 0.7f) < 0.01f);
        srcUpdateCycle();
        assert(stTestSnap().tempValid && stTestSnap().tempC == 8.6f && stTestSnap().humValid && stTestSnap().humidity == 80.0f);
        assert(stTestSnap().uvIndexValid && stTestSnap().uvIndex == 2.0f);
        // the ★ sensor as a whole: its main keys
        setRef(SV_TEMP, refOf(N)); setRef(SV_WIND, refOf(N));
        assert(srcResolve(SV_TEMP) == SRC_IS_VALUE && !strcmp(srcPick(SV_TEMP).key, "temp"));
        assert(srcResolve(SV_WIND) == SRC_IS_VALUE && !strcmp(srcPick(SV_WIND).key, "wind"));
        // a radio sensor ahead in the ★ order still wins Auto
        svSetRef(SV_TEMP, "auto");
        put(0, A);
        assert(source() == A);
        clear(); stamp(8.6f, 80.0f, 4.0f, 7.0f, 225.0f, 0.3f);
        // JSON format: no main value; not as a whole, skipped by Auto
        gCfg.net[0].format = NET_FMT_JSON;
        assert(srcResolve(SV_TEMP) == SRC_NONE && srcResolve(SV_WIND) == SRC_NONE);
        svSetRef(SV_WIND, "auto");
        assert(srcResolve(SV_WIND) == SRC_NONE && vrdReceived(N));
        // out of the slot's window: not received, no value
        gCfg.net[0].format = NET_FMT_UWN;
        assert(srcResolve(SV_TEMP) == SRC_IS_VALUE);
        hostNow += 11UL * 60000UL;
        assert(!vrdReceived(N) && srcResolve(SV_TEMP) == SRC_NONE && srcResolve(SV_WIND) != SRC_IS_VALUE);
        gCfg.net[0] = NetSlotCfg(); gCfg.windEn = windEn; gCfg.rainEn = rainEn;
        lsTestTable() = LogicalSensorTable(); vpClearAll();
        for (int g : {SV_TEMP, SV_HUM, SV_WIND, SV_RAIN, SV_UV}) svSetRef(g, "auto");
    }

    printf("Firmware srcbind regressions passed.\n");
    return 0;
}
