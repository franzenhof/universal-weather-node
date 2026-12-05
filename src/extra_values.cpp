#include "extra_values.h"
#include "globals.h"
#include "rf_sensors.h"
#include "sources.h"
#include "sensors.h"
#include <string.h>

namespace {

bool isBoard(int slot) { return slot == EV_INDOOR && !strcmp(gCfg.extraSrc[slot], EXTRA_BOARD); }

// Does the received sensor deliver the quantity of the slot (Auto matching)?
bool autoFits(int slot, const RfSensorReading& r)
{
    if (slot >= EV_SOIL1 && slot <= EV_SOIL4) return rfIsSoilTempSensor(r);
    if (slot == EV_LEAF1 || slot == EV_LEAF2) return r.hasLeafWetness;
    if (slot == EV_AIR)  return r.hasPm25;
    if (slot == EV_SNOW) return r.hasDistance;
    if (slot >= EV_MOIST1 && slot <= EV_MOIST4) return r.hasMoisture;
    return false;
}

// 0-based number of the slot among the slots of its kind (soil 2 = 1)
int ordinal(int slot)
{
    if (slot >= EV_SOIL1 && slot <= EV_SOIL4) return slot - EV_SOIL1;
    if (slot == EV_LEAF1 || slot == EV_LEAF2) return slot - EV_LEAF1;
    if (slot >= EV_MOIST1 && slot <= EV_MOIST4) return slot - EV_MOIST1;
    return 0;
}

bool tempOf(int i, float& v)
{
    if (i < 0) return false;
    const RfSensorReading& r = gRfSensors[i];
    if (!r.used || !r.hasTemp || !srcRfValueFresh(i, "temp")) return false;
    v = r.tempC;
    return true;
}

bool humOf(int i, float& v)
{
    if (i < 0) return false;
    const RfSensorReading& r = gRfSensors[i];
    if (!r.used || !r.hasHumidity || !srcRfValueFresh(i, "humidity")) return false;
    v = r.humidity;
    return true;
}

} // namespace

int extraResolve(int slot)
{
    if (slot < 0 || slot >= EV_COUNT) return -1;
    const char* v = gCfg.extraSrc[slot];
    if (!v[0]) return -1;
    if (isBoard(slot)) return EXTRA_RES_BOARD;
    if (extraProbe(v) >= 0) return -1;   // a board probe, not a wireless sensor (extraCollect)
    if (strcmp(v, EXTRA_AUTO)) return srcIndexOfInternalId(v);
    if (!extraHasAuto(slot)) return -1;
    // Auto: the N-th ★ sensor (★ order) of the right kind; a neighbour never
    const int n = ordinal(slot);
    int seen = 0;
    const int stars = lsMineCount();
    for (int k = 0; k < stars; k++) {
        const int i = rfSensorIndexForSlot(k);
        if (i < 0 || !autoFits(slot, gRfSensors[i])) continue;
        if (seen++ == n) return i;
    }
    return -1;
}

void extraCollect(ExtraValues& x)
{
    x = ExtraValues();
    {
        const int i = extraResolve(EV_INDOOR);
        if (i == EXTRA_RES_BOARD) {   // the node's own I2C air sensor
            if (boardThPresent) {
                x.hasIndoorTemp = true; x.indoorTempC = boardTempC;
                x.hasIndoorHum = true;  x.indoorHum = boardHumidity;
            }
        } else if (extraProbe(gCfg.extraSrc[EV_INDOOR]) >= 0) {   // DS18B20: temperature only
            x.hasIndoorTemp = boardProbeTempC(extraProbe(gCfg.extraSrc[EV_INDOOR]), x.indoorTempC);
        } else {
            x.hasIndoorTemp = tempOf(i, x.indoorTempC);
            x.hasIndoorHum = humOf(i, x.indoorHum);
        }
    }
    for (int k = 0; k < 4; k++) {
        const int p = extraProbe(gCfg.extraSrc[EV_SOIL1 + k]);
        x.hasSoil[k] = p >= 0 ? boardProbeTempC(p, x.soilTempC[k]) : tempOf(extraResolve(EV_SOIL1 + k), x.soilTempC[k]);
        x.hasHum[k]  = humOf(extraResolve(EV_HUM1 + k), x.hum[k]);
    }
    for (int k = 0; k < 2; k++) {
        const int i = extraResolve(EV_LEAF1 + k);
        if (i >= 0 && gRfSensors[i].used && gRfSensors[i].hasLeafWetness && srcRfValueFresh(i, "any")) {
            x.hasLeaf[k] = true;
            x.leafPct[k] = gRfSensors[i].leafWetnessPct;
        }
    }
    for (int k = 0; k < 4; k++) {
        const int i = extraResolve(EV_MOIST1 + k);
        if (i >= 0 && gRfSensors[i].used && gRfSensors[i].hasMoisture && srcRfValueFresh(i, "any")) {
            x.hasMoist[k] = true;
            x.moistPct[k] = gRfSensors[i].moisturePct;
        }
    }
    {
        const int i = extraResolve(EV_AIR);
        if (i >= 0 && gRfSensors[i].used && srcRfValueFresh(i, "any")) {
            const RfSensorReading& r = gRfSensors[i];
            x.hasPm1 = r.hasPm1;   x.pm1 = r.pm1;
            x.hasPm25 = r.hasPm25; x.pm25 = r.pm25;
            x.hasPm10 = r.hasPm10; x.pm10 = r.pm10;
        }
    }
    unsigned mm;
    if (gCfg.extraSnowZeroMm && extraSnowDistanceNow(mm)) {
        x.hasSnow = extraSnowDepthCm(gCfg.extraSnowZeroMm, mm, x.snowCm);
    }
}

bool extraSnowDistanceNow(unsigned& mm)
{
    const int i = extraResolve(EV_SNOW);
    if (i < 0 || !gRfSensors[i].used || !gRfSensors[i].hasDistance || !srcRfValueFresh(i, "any")) return false;
    mm = gRfSensors[i].distanceMm;
    return true;
}
