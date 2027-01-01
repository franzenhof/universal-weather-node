// The station values' references resolved by src/sources.cpp (ivo step 4c-1): every reference form, the generations,
// pool values, the sunshine from a pool light value, the source bits by owner.
#include "globals.h"
#include "ls_host.h"
#include "sources.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "board_io.h"
#include "board_table.h"
#include "sensors.h"
#include "heltec_board.h"
#include "host_air.h"
#include "value_pool.h"
#include "station_table.h"
#include "net_sensor.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static float sunSeconds = 0;
void wxAddSunshine(float s) { sunSeconds += s; }

static std::string iidOf(uint32_t id) { const int i = lsFindBySourceId(lsTestTable(), id); return i >= 0 ? lsTestTable().s[i].internalId : ""; }
static void ref(int sv, const std::string& r) { svSetRef(sv, r.c_str()); }
static void put(int i, uint32_t id, float t)
{
    RfSensorReading r;
    r.used = true; r.id = id; r.proto = RF_PROTO_FINEOFFSET;
    rfTestEntry(i) = r;
    RfValues v;
    v.ok = RF_VAL_TEMP; v.tempC = t;
    unsigned long gap;
    rfStoreValues(rfTestEntry(i), v, hostNow, gap);
}

int main()
{
    hostNow = 100000;
    gCfg.rfEn = 1;
    boardThPresent = boardPressPresent = false;
    const uint32_t A = 0x300000AA, NET = 0xE1000001UL, COMP = 0xE2000001UL;
    lsTestTable() = LogicalSensorTable();
    hostSetMine("300000AA");
    btEnsure(lsTestTable(), lsRandom);
    assert(lsAdd(lsTestTable(), NET, "Net", lsRandom) >= 0 && lsAdd(lsTestTable(), COMP, "Comp", lsRandom) >= 0);
    rfClearAll();
    put(0, A, 12.0f);
    for (int c = 0; c < AIR_CHIP_COUNT; c++) { hostAirOn[c] = false; hostAirFail[c] = false; }
    hostAirOn[AIR_SHT3X] = true; hostAirT[AIR_SHT3X] = 21.0f; hostAirH[AIR_SHT3X] = 50.0f;
    hostAirOn[AIR_BME280] = true; hostAirT[AIR_BME280] = 23.0f; hostAirH[AIR_BME280] = 40.0f; hostAirP[AIR_BME280] = 100000.0f;
    sensorsInit(getPins());
    assert(boardThPresent);
    const int chosen = airThChip(srcBoardChips());
    const int other = chosen == AIR_SHT3X ? AIR_BME280 : AIR_SHT3X;
    assert(chosen >= 0);
    const std::string chosenRef = "@" + iidOf(btTableId(btIndexOfChip((AirChip)chosen)));
    const std::string otherRef = "@" + iidOf(btTableId(btIndexOfChip((AirChip)other)));

    // radio ★ entry: by its sensor form and its natural key
    ref(SV_TEMP, "@" + iidOf(A));
    assert(srcResolve(SV_TEMP) == 0);
    ref(SV_TEMP, "@" + iidOf(A) + ".temp");
    assert(srcResolve(SV_TEMP) == 0);
    // the board chip that is the chosen one: the board's native path; the other chip: nothing (never another's value)
    ref(SV_TEMP, chosenRef);
    assert(srcResolve(SV_TEMP) == SRC_IS_BOARD);
    ref(SV_TEMP, otherRef);
    assert(srcResolve(SV_TEMP) == SRC_NONE);
    // another key of a chip is a pool value of the chip's entry
    VpSample smp;
    ref(SV_TEMP, otherRef + ".temp");   // the not chosen chip's own temperature: nothing (a natural key is the board's native path)
    assert(srcResolve(SV_TEMP) == SRC_NONE);
    ref(SV_TEMP, otherRef + ".sky");   // another key of a chip is a pool value: nothing until it is there
    assert(srcResolve(SV_TEMP) == SRC_NONE);
    const uint32_t otherId = btTableId(btIndexOfChip((AirChip)other));
    assert(vpPut(otherId, "sky", 7.5f, hostNow) >= 0);
    assert(srcResolve(SV_TEMP) == SRC_IS_VALUE);
    srcUpdateCycle();
    assert(stTestSnap().tempValid && std::fabs(stTestSnap().tempC - 7.5f) < 0.01f);
    (void)smp;

    // network entry E1 / computed entry E2: a pool value of that owner (here the temperature key)
    assert(vpPut(NET, "weather_temp", -3.0f, hostNow) >= 0);
    ref(SV_TEMP, "@" + iidOf(NET) + ".weather_temp");
    assert(srcResolve(SV_TEMP) == SRC_IS_VALUE);
    srcUpdateCycle();
    assert(std::fabs(stTestSnap().tempC + 3.0f) < 0.01f);
    ref(SV_TEMP, "@" + iidOf(NET));            // the sensor form of a network sensor in UWN format: its value under the natural key "temp" (none yet)
    gCfg.net[0].format = NET_FMT_UWN;
    assert(srcResolve(SV_TEMP) == SRC_NONE);
    assert(vpPut(NET, "temp", -4.0f, hostNow) >= 0);
    assert(srcResolve(SV_TEMP) == SRC_IS_VALUE);
    gCfg.net[0].format = NET_FMT_JSON;         // JSON: no main value, its values are chosen one by one
    assert(srcResolve(SV_TEMP) == SRC_NONE);
    gCfg.net[0] = NetSlotCfg();
    assert(vpPut(COMP, "temp", 5.0f, hostNow) >= 0);
    ref(SV_TEMP, "@" + iidOf(COMP) + ".temp");
    assert(srcResolve(SV_TEMP) == SRC_IS_VALUE);

    // source bits: a pool value counts by its owner (a board entry: 1, anything else: 2)
    ref(SV_TEMP, otherRef + ".sky");
    assert(((srcBits() >> 0) & 3) == 1);
    ref(SV_TEMP, "@" + iidOf(NET) + ".weather_temp");
    assert(((srcBits() >> 0) & 3) == 2);
    ref(SV_TEMP, chosenRef);
    assert(((srcBits() >> 0) & 3) == 1);
    ref(SV_TEMP, "@" + iidOf(A));
    assert(((srcBits() >> 0) & 3) == 2);

    // a probe
    bus1Count = 2; bus1Temps[0] = 4.5f; bus1Temps[1] = 6.5f;
    ref(SV_TEMP, "@" + iidOf(btTableId(btIndexOfProbe(1))) + ".temp");
    SrcValues live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - 6.5f) < 0.01f);
    bus1Count = 0;

    // PCB entry: the rain gauge counts while the input is on, a pool value is no board rain
    ref(SV_RAIN, "@" + iidOf(btTableId(btIndexOfPcb(BT_PCB_RAINGAUGE))));
    gCfg.rainEn = 0;
    assert(srcResolve(SV_RAIN) == SRC_NONE);
    gCfg.rainEn = 1;
    const int rr = srcResolve(SV_RAIN);
    assert(rr == SRC_IS_BOARD || rr == SRC_NONE);   // (the PCB itself may not be allowed in this host build)
    ref(SV_RAIN, "@" + iidOf(A));
    const float before = rainSinceStartMm();
    srcBoardRain(1.0f);
    assert(rainSinceStartMm() == before);            // another sensor feeds the rain: the board's tips do not count
    gCfg.rainEn = 0;

    // SRC_IS_VALUE is no board: srcBoardLight does not count it as the board's light
    assert(vpPut(NET, "lux", 50000.0f, hostNow) >= 0);
    ref(SV_LIGHT, "@" + iidOf(NET) + ".lux");
    assert(srcResolve(SV_LIGHT) == SRC_IS_VALUE);   // quantity of the key "lux" is not checked here (svRefCheck does that)
    sunSeconds = 0;
    srcBoardLight(60000.0f);
    srcBoardLight(60000.0f);
    assert(sunSeconds == 0);
    // ... the sunshine of a pool light value is counted per cycle
    srcUpdateCycle();
    delay(20000);
    srcUpdateCycle();
    std::printf("sun %f\n", sunSeconds);
    assert(sunSeconds >= 19.0f && sunSeconds <= 21.0f);

    // station.solar of a light source that measures lux only (GitHub #32, WS68): lux / "lx per W/m2", default 126.7, marked
    // as computed; 0 = off; the sensor's own W/m2 always wins, and then the lux is the computed one (a Davis ISS)
    assert(gCfg.sunLuxFactor10 == 1267);
    float wm2 = 0;
    bool fromLux = false;
    assert(srcLightSolar(wm2, &fromLux) && fromLux && std::fabs(wm2 - 50000.0f / 126.7f) < 0.01f);
    assert(!srcLightLuxFromSolar());
    gCfg.sunLuxFactor10 = 1000;
    assert(srcLightSolar(wm2, &fromLux) && fromLux && std::fabs(wm2 - 500.0f) < 0.01f);
    gCfg.sunLuxFactor10 = 0;
    assert(!srcLightSolar(wm2, &fromLux) && !fromLux);
    assert(vpPut(NET, "solar", 300.0f, hostNow) >= 0);
    assert(srcLightSolar(wm2, &fromLux) && !fromLux && wm2 == 300.0f);   // measured, also with the factor off
    gCfg.sunLuxFactor10 = 1267;
    assert(srcLightSolar(wm2, &fromLux) && !fromLux && wm2 == 300.0f);   // measured wins over lux / factor
    assert(srcLightLuxFromSolar());
    assert(rfDavisLuxPerWm2(1267) == 126.7f && rfDavisLuxPerWm2(1000) == 100.0f && rfDavisLuxPerWm2(0) == RF_DAVIS_LUX_PER_WM2);

    // a removed entry names nothing; the cache follows the table generation
    ref(SV_TEMP, "@" + iidOf(NET) + ".weather_temp");
    assert(srcResolve(SV_TEMP) == SRC_IS_VALUE);
    assert(rfSetState(NET, RF_STATE_RECEIVED) || true);
    lsRemove(lsTestTable(), lsFindBySourceId(lsTestTable(), NET));
    assert(srcResolve(SV_TEMP) == SRC_NONE);

    // humidity is independent of the temperature
    ref(SV_TEMP, "@" + iidOf(A));
    ref(SV_HUM, chosenRef);
    live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - 12.0f) < 0.01f && live.humValid);

    printf("Firmware srcrefs regressions passed.\n");
    return 0;
}
