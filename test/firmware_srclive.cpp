// Live source read (src/sources.cpp): srcLive() picks the same source as the
// cycle (srcUpdateCycle -> the station table) but reflects the newest reading per packet,
// without touching stTestSnap(). This is what the display reads for instantaneous values.
#include "globals.h"
#include "ls_host.h"
#include "sensors.h"
#include "sources.h"
#include "rf_sensors.h"
#include "board_io.h"
#include "params.h"
#include "host_air.h"
#include "station_table.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

int main()
{
    for (int i = 0; i < SV_COUNT; i++) hostSrcNum(i, SRC_AUTO);
    hostAirOn[AIR_BME280] = true; readBoardAir();                       // a found chip (the values below overwrite its readings)
    hostSrcNum(SV_TEMP, SRC_BOARD); hostSrcNum(SV_HUM, SRC_AUTO);       // Auto never takes the board's temperature: pick it; the humidity follows
    gCfg.calTempDc = 0; gCfg.calHumDpct = 0; gCfg.calPressDhpa = 0;
    boardThPresent = boardPressPresent = true;
    boardTempC = 20.0f; boardHumidity = 50.0f;
    boardPressAbs = 1000.0f;   // the board feeds air (by hand) + pressure (auto)

    srcUpdateCycle();
    assert(stTestSnap().tempValid  && std::fabs(stTestSnap().tempC - 20.0f) < 0.01f);
    assert(stTestSnap().humValid   && std::fabs(stTestSnap().humidity - 50.0f) < 0.01f);
    assert(stTestSnap().pressValid && std::fabs(stTestSnap().pressAbsHpa - 1000.0f) < 0.01f);

    // right after a cycle srcLive() == the table (same selection, same values)
    SrcValues live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - stTestSnap().tempC) < 0.001f);
    assert(std::fabs(live.pressAbsHpa - stTestSnap().pressAbsHpa) < 0.001f);
    assert(live.humValid == stTestSnap().humValid);

    // a newer board reading WITHOUT a cycle: srcLive() follows it, the table does not
    boardTempC = 25.0f;
    boardPressAbs = 1004.0f;
    live = srcLive();
    assert(std::fabs(live.tempC - 25.0f) < 0.01f);        // live = newest
    assert(std::fabs(live.pressAbsHpa - 1004.0f) < 0.01f);
    assert(std::fabs(stTestSnap().tempC - 20.0f) < 0.01f);        // the cycle snapshot is untouched
    assert(std::fabs(stTestSnap().pressAbsHpa - 1000.0f) < 0.01f);

    // the next cycle catches the table up to the current reading
    srcUpdateCycle();
    assert(std::fabs(stTestSnap().tempC - 25.0f) < 0.01f);
    assert(std::fabs(stTestSnap().pressAbsHpa - 1004.0f) < 0.01f);

    // temperature from a DS18B20 probe: the humidity is its own station value (default Auto: the board's);
    // a silent probe gives no temperature (not the board's)
    bus1Count = 2; bus1Temps[0] = 4.5f; bus1Temps[1] = -127.0f;   // DEVICE_DISCONNECTED_C
    assert(!strcmp(gCfg.stationRef[SV_HUM], "auto"));   // the default
    hostSrcNum(SV_TEMP, SRC_DS1);
    live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - 4.5f) < 0.01f);
    assert(!live.humValid);                              // Auto follows the temperature's sensor: a probe has no humidity
    hostSrcNum(SV_HUM, SRC_BOARD);
    live = srcLive();
    assert(live.humValid && std::fabs(live.humidity - boardHumidity) < 0.01f);   // a source of its own: independent of the temperature
    assert(srcResolve(SV_TEMP) == SRC_IS_BOARD);
    hostSrcNum(SV_HUM, SRC_OFF);
    assert(!srcLive().humValid && srcLive().tempValid);
    hostSrcNum(SV_HUM, SRC_BOARD);
    hostSrcNum(SV_TEMP, SRC_DS1 + 1);   // silent probe
    live = srcLive();
    assert(!live.tempValid && live.humValid);
    assert(srcResolve(SV_TEMP) == SRC_NONE);
    hostSrcNum(SV_TEMP, SRC_DS1 + 2);   // beyond the probes found
    assert(!srcLive().tempValid);
    // humidity off, temperature from the board
    hostSrcNum(SV_TEMP, SRC_BOARD); hostSrcNum(SV_HUM, SRC_OFF);
    live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - 25.0f) < 0.01f && !live.humValid);
    hostSrcNum(SV_HUM, SRC_AUTO);
    assert(srcLive().humValid);
    bus1Count = 0;

    // value ranges of the numbers: probes only for the temperature, "same" only for the humidity
    assert(srcSelValidFor(SV_TEMP, SRC_DS1 + 2) && !srcSelValidFor(SV_TEMP, SRC_SAME) && !srcSelValidFor(SV_WIND, SRC_DS1));
    assert(srcSelValidFor(SV_HUM, SRC_SAME) && srcSelValidFor(SV_HUM, SRC_OFF) && !srcSelValidFor(SV_HUM, SRC_DS1));

    // parameter 45 sets the temperature and the humidity ("same": the temperature's reference), 69 the humidity alone
    hostSrcNum(SV_HUM, SRC_OFF);
    assert(applyParam(PARAM_SRC_TEMP_HUM, SRC_DS1) && gCfg.stationRef[SV_TEMP][0] == '@');
    assert(!strcmp(gCfg.stationRef[SV_HUM], ""));   // a probe's reference is a value form: no humidity
    assert(applyParam(PARAM_SRC_HUM, SRC_BOARD) && gCfg.stationRef[SV_HUM][0] == '@');   // the chip's entry
    assert(applyParam(PARAM_SRC_HUM, SRC_AUTO) && !strcmp(gCfg.stationRef[SV_HUM], "auto") && gCfg.stationRef[SV_TEMP][0] == '@');
    assert(!applyParam(PARAM_SRC_HUM, SRC_DS1) && !applyParam(PARAM_SRC_WIND, SRC_DS1));
    assert(applyParam(PARAM_SRC_TEMP_HUM, SRC_AUTO) && !strcmp(gCfg.stationRef[SV_HUM], "auto") && !strcmp(gCfg.stationRef[SV_TEMP], "auto"));

    printf("Firmware srclive regressions passed.\n");
    return 0;
}
