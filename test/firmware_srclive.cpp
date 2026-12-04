// Live source read (src/sources.cpp): srcLive() picks the same source as the
// cycle (srcUpdateCycle -> gSrc) but reflects the newest reading per packet,
// without touching gSrc. This is what the display reads for instantaneous values.
#include "globals.h"
#include "sensors.h"
#include "sources.h"
#include "rf_sensors.h"
#include "board_io.h"
#include "params.h"
#include <cassert>
#include <cmath>
#include <cstdio>

int main()
{
    for (int i = 0; i < 6; i++) gCfg.srcSel[i] = SRC_AUTO;
    gCfg.calTempDc = 0; gCfg.calHumDpct = 0; gCfg.calPressDhpa = 0;
    boardThPresent = boardPressPresent = true;
    boardTempC = 20.0f; boardHumidity = 50.0f;
    boardPressAbs = 1000.0f;   // auto -> the board feeds air + pressure

    srcUpdateCycle();
    assert(gSrc.tempValid  && std::fabs(gSrc.tempC - 20.0f) < 0.01f);
    assert(gSrc.humValid   && std::fabs(gSrc.humidity - 50.0f) < 0.01f);
    assert(gSrc.pressValid && std::fabs(gSrc.pressAbsHpa - 1000.0f) < 0.01f);

    // right after a cycle srcLive() == gSrc (same selection, same values)
    SrcValues live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - gSrc.tempC) < 0.001f);
    assert(std::fabs(live.pressAbsHpa - gSrc.pressAbsHpa) < 0.001f);
    assert(live.humValid == gSrc.humValid);

    // a newer board reading WITHOUT a cycle: srcLive() follows it, gSrc does not
    boardTempC = 25.0f;
    boardPressAbs = 1004.0f;
    live = srcLive();
    assert(std::fabs(live.tempC - 25.0f) < 0.01f);        // live = newest
    assert(std::fabs(live.pressAbsHpa - 1004.0f) < 0.01f);
    assert(std::fabs(gSrc.tempC - 20.0f) < 0.01f);        // the cycle snapshot is untouched
    assert(std::fabs(gSrc.pressAbsHpa - 1000.0f) < 0.01f);

    // the next cycle catches gSrc up to the current reading
    srcUpdateCycle();
    assert(std::fabs(gSrc.tempC - 25.0f) < 0.01f);
    assert(std::fabs(gSrc.pressAbsHpa - 1004.0f) < 0.01f);

    // temperature from a DS18B20 probe: humidity "same as temperature" then
    // gives none (a DS18B20 has no humidity); a silent probe gives no
    // temperature (not the board's)
    bus1Count = 2; bus1Temps[0] = 4.5f; bus1Temps[1] = -127.0f;   // DEVICE_DISCONNECTED_C
    assert(gCfg.humSel == SRC_SAME);   // the default
    gCfg.srcSel[SG_AIR] = SRC_DS1;
    live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - 4.5f) < 0.01f);
    assert(!live.humValid);
    assert(srcResolve(SG_AIR) == SRC_IS_BOARD);
    // ... the humidity from its own source: the board's, as it measures it (no conversion)
    gCfg.humSel = SRC_BOARD;
    live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - 4.5f) < 0.01f);
    assert(live.humValid && std::fabs(live.humidity - boardHumidity) < 0.01f);
    gCfg.srcSel[SG_AIR] = SRC_DS1 + 1;   // silent probe
    live = srcLive();
    assert(!live.tempValid && live.humValid);
    assert(srcResolve(SG_AIR) == SRC_NONE);
    gCfg.srcSel[SG_AIR] = SRC_DS1 + 2;   // beyond the probes found
    assert(!srcLive().tempValid);
    // humidity off, temperature from the board
    gCfg.srcSel[SG_AIR] = SRC_AUTO; gCfg.humSel = SRC_OFF;
    live = srcLive();
    assert(live.tempValid && std::fabs(live.tempC - 25.0f) < 0.01f && !live.humValid);
    gCfg.humSel = SRC_SAME;
    assert(srcLive().humValid);
    bus1Count = 0;

    // value ranges: probes only for the temperature, "same" only for the humidity
    assert(srcSelValidFor(SG_AIR, SRC_DS1 + 2) && !srcSelValidFor(SG_AIR, SRC_SAME) && !srcSelValidFor(SG_WIND, SRC_DS1));
    assert(srcHumSelValid(SRC_SAME) && srcHumSelValid(SRC_OFF) && !srcHumSelValid(SRC_DS1));

    // parameter 45 sets the temperature and the humidity back to "same", 69 the humidity alone
    gCfg.humSel = SRC_OFF;
    assert(applyParam(PARAM_SRC_TEMP_HUM, SRC_DS1) && gCfg.srcSel[SG_AIR] == SRC_DS1 && gCfg.humSel == SRC_SAME);
    assert(applyParam(PARAM_SRC_HUM, SRC_BOARD) && gCfg.humSel == SRC_BOARD && gCfg.srcSel[SG_AIR] == SRC_DS1);
    assert(!applyParam(PARAM_SRC_HUM, SRC_DS1) && !applyParam(PARAM_SRC_WIND, SRC_DS1));
    assert(applyParam(PARAM_SRC_TEMP_HUM, SRC_AUTO) && gCfg.humSel == SRC_SAME);

    printf("Firmware srclive regressions passed.\n");
    return 0;
}
