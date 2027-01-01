// The one table of the radio keys (src/rf_keys.cpp RF_KEYS): per key - quantity / kind / wrap / placeholder decimals - and what a
// filled table entry publishes to the value pool (value, time), the only place the values are read from (vrdRead / vrdPeek).
#include "Arduino.h"
#include "globals.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "value_pool.h"
#include "value_read.h"
#include "value_meta.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

int main()
{
    hostNow = 100000;
    gCfg.rfEn = 1;
    RfSensorReading& r = rfTestEntry(0);
    r.used = true; r.id = 0x300000AA; r.proto = 1;
    r.hasTemp = true; r.tempC = 21.5f; r.tempMs = 99000;
    r.hasHumidity = true; r.humidity = 63; r.humMs = 98000;
    r.hasPressure = true; r.pressureHpa = 1004.0f; r.pressMs = 97000;
    r.hasWind = true; r.windAvgMs = 3.0f; r.windGustMs = 5.5f; r.windDirDeg = 270; r.windMs = 96000;
    r.hasRain = true; r.rainTotalMm = 12.0f; r.rainMs = 95000;
    r.hasUv = true; r.uvIndex = 4.0f; r.uvMs = 94000;
    r.hasLight = true; r.lightLux = 30000.0f; r.lightMs = 93000; r.hasSolar = true; r.solarWm2 = 236.0f;
    r.hasMoisture = true; r.moisturePct = 41; r.hasLeafWetness = true; r.leafWetnessPct = 7;
    r.hasPm1 = r.hasPm25 = r.hasPm10 = r.hasPm4 = true; r.pm1 = 1.5f; r.pm25 = 7.5f; r.pm10 = 9.5f; r.pm4 = 8.5f;
    r.hasCo2 = true; r.co2Ppm = 640; r.hasDistance = true; r.distanceMm = 812;
    r.hasLightning = true; r.lightningCount = 255; r.lightningKm = 9; r.hasConductivity = true; r.conductivityUsCm = 55.0f;
    r.batteryMv = 2950; r.hasSupercap = true; r.supercapV = 3.8f; r.hasLeak = true; r.leak = true; r.lastMs = 99500;
    rfTestPublish(0);

    struct Exp { const char* key; uint8_t q, kind; int dec; unsigned wrap; float v; unsigned long at; };
    const Exp exp[VK_COUNT] = {
        { "temp", VQ_TEMPERATURE, VKIND_MEASUREMENT, -1, 0, 21.5f, 99000 }, { "hum", VQ_HUMIDITY, VKIND_MEASUREMENT, -1, 0, 63, 98000 },
        { "press", VQ_PRESSURE, VKIND_MEASUREMENT, -1, 0, 1004.0f, 97000 }, { "wind", VQ_WIND_SPEED, VKIND_WIND_SPEED, -1, 0, 3.0f, 96000 },
        { "gust", VQ_WIND_SPEED, VKIND_WIND_SPEED, -1, 0, 5.5f, 96000 }, { "dir", VQ_NUMBER, VKIND_DIRECTION, -1, 0, 270, 96000 },
        { "rain", VQ_PRECIPITATION, VKIND_COUNTER, -1, 0, 12.0f, 95000 }, { "uv", VQ_UV_INDEX, VKIND_MEASUREMENT, 1, 0, 4.0f, 94000 },
        { "lux", VQ_ILLUMINANCE, VKIND_MEASUREMENT, -1, 0, 30000.0f, 93000 }, { "moist", VQ_SOIL_MOISTURE, VKIND_MEASUREMENT, -1, 0, 41, 99500 },
        { "leaf", VQ_NUMBER, VKIND_MEASUREMENT, -1, 0, 7, 99500 }, { "pm1", VQ_PM, VKIND_MEASUREMENT, 1, 0, 1.5f, 99500 },
        { "pm25", VQ_PM, VKIND_MEASUREMENT, 1, 0, 7.5f, 99500 }, { "pm10", VQ_PM, VKIND_MEASUREMENT, 1, 0, 9.5f, 99500 },
        { "co2", VQ_CO2, VKIND_MEASUREMENT, 0, 0, 640, 99500 }, { "dist", VQ_NUMBER, VKIND_MEASUREMENT, 0, 0, 812, 99500 },
        { "strikes", VQ_NUMBER, VKIND_COUNTER, -1, 256, 255, 99500 }, { "lightning_km", VQ_NUMBER, VKIND_MEASUREMENT, -1, 0, 9, 99500 },
        { "ec", VQ_NUMBER, VKIND_MEASUREMENT, -1, 0, 55.0f, 99500 }, { "battv", VQ_VOLTAGE, VKIND_MEASUREMENT, -1, 0, 2.95f, 99500 },
        { "supercap", VQ_VOLTAGE, VKIND_MEASUREMENT, -1, 0, 3.8f, 99500 }, { "solar", VQ_NUMBER, VKIND_MEASUREMENT, 0, 0, 236.0f, 93000 },
        { "pm4", VQ_PM, VKIND_MEASUREMENT, 1, 0, 8.5f, 99500 }, { "leak", VQ_NUMBER, VKIND_MEASUREMENT, 0, 0, 1.0f, 99500 },
    };
    for (int k = 0; k < VK_COUNT; k++) {
        const RfKey& t = RF_KEYS[k];
        assert(!strcmp(t.key, exp[k].key) && t.quantity == exp[k].q && t.kind == exp[k].kind && t.phDecimals == exp[k].dec && t.wrap == exp[k].wrap);
        assert(rfKey(exp[k].key) == &t && vrdIsFixedKey(exp[k].key) && vrdFixedQuantity(exp[k].key) == exp[k].q && vrdFixedKind(exp[k].key) == exp[k].kind && vrdFixedWrap(exp[k].key) == exp[k].wrap);
        float v; uint32_t age;
        assert(vrdRead(r.id, exp[k].key, v, age) && std::fabs(v - exp[k].v) < 1e-3f && age == hostNow - exp[k].at);   // the value and its own time
        assert(!strcmp(phRfField(k < 9 ? k : k + 1), exp[k].key));
    }
    assert(!strcmp(phRfField(9), "batt") && !strcmp(phRfField(0), "temp") && !strcmp(phRfField(PH_RF_FIELD_COUNT - 1), "leak") && !strcmp(phRfField(99), ""));
    assert(rfKey("batt") == nullptr && rfKey(nullptr) == nullptr && !vrdIsFixedKey("batt"));
    float v; uint32_t age;
    bool fresh;
    assert(vrdRead(r.id, "batt", v, age) && v == 1.0f && age == hostNow - 99500);   // the receiver's flag, from the entry
    // the keys in table order, whatever order they arrived in
    char keys[VP_PER_OWNER][VP_KEY_LEN];
    assert(vrdKeys(r.id, keys, VP_PER_OWNER) == VK_COUNT && !strcmp(keys[0], "temp") && !strcmp(keys[VK_COUNT - 1], "leak"));
    // leak: 1 = water detected, 0 = dry (a value like the others, not only a status)
    r.leak = false; rfTestPublish(0);
    assert(vrdRead(r.id, "leak", v, age) && v == 0.0f);
    r.leak = true; rfTestPublish(0);
    // lightning km 0 = none detected: no value (the strikes are there)
    r.lightningKm = 0; rfTestPublish(0);
    assert(!vrdRead(r.id, "lightning_km", v, age) && !vrdPeek(r.id, "lightning_km", v, fresh) && vrdRead(r.id, "strikes", v, age));
    // freshness: per value (its own time), the family's window; an expired value stays readable as stale (vrdPeek), not as a value
    hostNow = 100000 + 5 * 60000UL;   // temp is now older than the window, the extras too (last packet 99.5 s)
    assert(!vrdRead(r.id, "temp", v, age) && !vrdRead(r.id, "moist", v, age));
    assert(vrdPeek(r.id, "temp", v, fresh) && !fresh && v == 21.5f);
    r.lastMs = hostNow - 1000; rfTestPublish(0);   // a packet with the extras only (the main values keep their time)
    assert(vrdRead(r.id, "moist", v, age) && !vrdRead(r.id, "temp", v, age));
    vrdExpire((uint32_t)hostNow);
    assert(!vrdRead(r.id, "temp", v, age) && !vrdAge(r.id, "temp", age) && vrdPeek(r.id, "temp", v, fresh) && !fresh && v == 21.5f);
    assert(vrdPeek(r.id, "moist", v, fresh) && fresh);
    // an expired value is still one of the sensor's keys, and so is lightning_km with "no value" now (listed like any other key
    // whose slot holds no number: the list shows "no value" instead of dropping the row)
    assert(vrdKeys(r.id, keys, VP_PER_OWNER) == VK_COUNT);
    // received: a radio entry, or fresh pool values (a network sensor fed by REST has no entry)
    assert(vrdReceived(r.id) && !vrdReceived(0xE1000002UL));
    vpPut(0xE1000002UL, "wind", 3.0f, (uint32_t)hostNow);
    assert(vrdReceived(0xE1000002UL));
    hostNow += 3600000UL;
    assert(!vrdReceived(0xE1000002UL));
    printf("Firmware valuekeys regressions passed.\n");
    return 0;
}
