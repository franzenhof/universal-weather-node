// The board sensors' values into the value pool (board_table.h): once per measurement cycle, before the outputs
// read them. Only what is present and valid is written, so an absent chip / probe simply goes stale (BT_FRESH_MS).
// Which chip delivers the board's air values (temperature + humidity, pressure, light) follows the preference
// order of air_chips.h, as for the main values: the other chips of that kind publish nothing.
#include "board_publish.h"
#include "board_table.h"
#include "board_io.h"
#include "sources.h"
#include "config.h"
#include "globals.h"
#include "sensors.h"
#include "value_pool.h"
#include "value_meta.h"
#include <math.h>

namespace {
void put(int index, const char* key, float v, uint32_t now)
{
    if (isfinite(v)) vpPut(btTableId(index), key, vmCorrectOwner(btTableId(index), key, v), now);   // the value's correction (Values tab)
}
}

void boardPublish(uint32_t nowMs)
{
    for (int s = 0; s < BS_PROBES; s++) {
        float t;
        if (gCfg.probeRom[s] && boardProbeTempC(s, t)) put(btIndexOfProbe(s), "temp", t, nowMs);
    }
    if (gCfg.lipoEn) put(btIndexOfPcb(BT_PCB_BATTERY), "volt", batteryVolt, nowMs);
    if (srcBoardHas(SV_UV) && ioFull()) {   // the UV input: terminal volts, the index once calibrated
        put(btIndexOfPcb(BT_PCB_UVINPUT), "volt", gIo.uvSensorVolts, nowMs);
        if (gIo.uvIndexCalibrated) put(btIndexOfPcb(BT_PCB_UVINPUT), "uv", gIo.uvIndex, nowMs);
    }
    if (ioFull()) {   // the V4 Full I/O block, each while its function is on (the conditions of the telemetry document)
        if (ioAuxAinActive()) put(btIndexOfPcb(BT_PCB_AUX), "volt", gIo.auxAinV, nowMs);
        if (gCfg.auxPulseEn && !gCfg.wind2Mode) {
            put(btIndexOfPcb(BT_PCB_AUX), "pulses", (float)gIo.auxPulsesCycle, nowMs);
            put(btIndexOfPcb(BT_PCB_AUX), "pulses_total", (float)gIo.auxPulsesTotal, nowMs);
        }
        if (gCfg.wind2Mode && gIo.wind2Valid) {
            put(btIndexOfPcb(BT_PCB_WIND2), "wind", gIo.wind2SpeedMs, nowMs);
            put(btIndexOfPcb(BT_PCB_WIND2), "gust", gIo.wind2GustMs, nowMs);
            if (ioWind2DirActive()) put(btIndexOfPcb(BT_PCB_WIND2), "dir", (float)gIo.wind2DirDeg, nowMs);
        }
        if (gCfg.heaterMode) put(btIndexOfPcb(BT_PCB_HEATER), "duty", (float)gIo.heaterDuty, nowMs);
        if (gCfg.fanMode || gCfg.tachoEn) put(btIndexOfPcb(BT_PCB_FAN), "duty", (float)gIo.fanDuty, nowMs);
        if (gCfg.tachoEn) put(btIndexOfPcb(BT_PCB_FAN), "rpm", gIo.fanRpm, nowMs);
        if (gCfg.veDirectEn && gIo.veValid) {
            const VeDirectValues& ve = gIo.ve;
            const int e = btIndexOfPcb(BT_PCB_VICTRON);
            put(e, "batt_v", ve.battV, nowMs); put(e, "batt_a", ve.battA, nowMs); put(e, "pv_w", ve.pvW, nowMs);
            put(e, "yield_kwh", ve.yieldTodayKwh, nowMs); put(e, "soc", ve.socPct, nowMs); put(e, "load_a", ve.loadA, nowMs);
        }
    }
    AirMask mask = 0;
    uint8_t a;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) if (sensorsAirChip((AirChip)i, a)) mask |= airBit((AirChip)i);
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        if (!(mask & airBit((AirChip)i))) continue;
        const int e = btIndexOfChip(i);
        if (airThChip(mask) == i && boardThPresent) { put(e, "temp", boardTempC, nowMs); put(e, "hum", boardHumidity, nowMs); }
        if (airPressChip(mask) == i && boardPressPresent) put(e, "press", boardPressAbs, nowMs);
        if (airLightChip(mask) == i && boardLightPresent) put(e, "lux", boardLux, nowMs);
        switch ((AirChip)i) {
            case AIR_MLX90614: if (gI2c.skyOk) { put(e, "sky", gI2c.skyC, nowMs); put(e, "cloud", gI2c.cloudPct, nowMs); } break;
            case AIR_SCD41:    if (gI2c.co2Ok) put(e, "co2", gI2c.co2Ppm, nowMs); break;
            case AIR_ADS1115:
                for (int ch = 0; ch < 4; ch++) {
                    if (!gI2c.ainOk[ch]) continue;
                    char key[5] = { 'a', 'i', 'n', (char)('1' + ch), '\0' };
                    put(e, key, gI2c.ain[ch], nowMs);
                }
                break;
            case AIR_INA219:
            case AIR_INA226:
                if (airPowerChip(mask) == i && gI2c.powerOk) { put(e, "volt", gI2c.busV, nowMs); put(e, "amps", gI2c.currentA, nowMs); put(e, "watts", gI2c.powerW, nowMs); }
                break;
            default: break;
        }
    }
}
