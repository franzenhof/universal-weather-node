// Extra values (src/extra_values.cpp): Auto picks only ★ sensors of the right kind
// in ★ order, explicit assignments win, off sends nothing - bound by internal ID,
// only fresh values, never another sensor's value.
#include "globals.h"
#include "ls_host.h"
#include "extra_values.h"
#include "sources.h"
#include "rf_sensors.h"
#include "board_io.h"
#include <cassert>
#include <cstring>
#include <string>

// FO families: 0x30 WH31, 0x34 WN34, 0x90 WS90, 0x35 WN35, 0x41 WH41, 0x54 LDS01
static const uint32_t WH31 = 0x300000AA, WN34A = 0x340000A1, WN34B = 0x340000B2, WN34N = 0x340000C3 /* not ★ */,
                      WS90 = 0x900000D4, WN35A = 0x350000E5, WN35B = 0x350000E6, WH41 = 0x410000F7, LDS = 0x540000F8,
                      WH51A = 0x510000A9, WH51B = 0x510000B9;

static void clear() { for (RfSensorReading& r : gRfSensors) r = RfSensorReading(); }
static RfSensorReading& put(int i, uint32_t id)
{
    RfSensorReading r;
    r.used = true; r.id = id; r.proto = RF_PROTO_FINEOFFSET; r.lastMs = hostNow;
    gRfSensors[i] = r;
    return gRfSensors[i];
}
static void tempHum(int i, float t, int h)
{
    RfValues v;
    v.ok = RF_VAL_TEMP | (h >= 0 ? RF_VAL_HUM : 0); v.tempC = t; v.humidity = h < 0 ? 0 : h;
    unsigned long gap;
    rfStoreValues(gRfSensors[i], v, hostNow, gap);
}
static std::string iid(uint32_t id) { const int i = lsFindByRadioId(gLogicalSensors, id); return i >= 0 ? gLogicalSensors.s[i].internalId : ""; }
static void src(int slot, const std::string& v) { snprintf(gCfg.extraSrc[slot], sizeof(gCfg.extraSrc[slot]), "%s", v.c_str()); }
static void defaults() { for (int i = 0; i < EV_COUNT; i++) src(i, extraSrcDefault(i)); gCfg.extraSnowZeroMm = 0; }

int main()
{
    hostNow = 100000;
    gCfg.rfEn = 1;
    boardThPresent = false;
    // ★ order: WH31, WN34A, WS90, WN34B, WN35A, WN35B, WH41, LDS
    hostSetMine("300000AA, 340000A1, 900000D4, 340000B2, 350000E5, 350000E6, 410000F7, 540000F8, 510000A9, 510000B9");
    clear();
    put(0, WH31); tempHum(0, 21.0f, 40);
    put(1, WN34A); tempHum(1, 8.4f, -1);
    put(2, WS90); tempHum(2, 5.0f, 80);
    put(3, WN34B); tempHum(3, 9.1f, -1);
    put(4, WN35A).hasLeafWetness = true; gRfSensors[4].leafWetnessPct = 55;
    put(5, WN35B).hasLeafWetness = true; gRfSensors[5].leafWetnessPct = 70;
    { RfSensorReading& a = put(6, WH41); a.hasPm25 = true; a.pm25 = 7.5f; a.hasPm10 = true; a.pm10 = 12.0f; }
    { RfSensorReading& d = put(7, LDS); d.hasDistance = true; d.distanceMm = 880; }
    put(8, WN34N); tempHum(8, 99.0f, -1);   // a neighbour: not ★
    put(9, WH51A).hasMoisture = true; gRfSensors[9].moisturePct = 41;
    put(10, WH51B).hasMoisture = true; gRfSensors[10].moisturePct = 0;

    defaults();
    // the defaults: Auto for soil / leaf / air / snow, nothing for indoor and humidity
    assert(!strcmp(gCfg.extraSrc[EV_INDOOR], "") && !strcmp(gCfg.extraSrc[EV_HUM1], "") && !strcmp(gCfg.extraSrc[EV_SOIL1], "auto"));
    assert(!extraHasAuto(EV_INDOOR) && !extraHasAuto(EV_HUM3) && extraHasAuto(EV_SNOW));

    // Auto: Nth matching ★ sensor in ★ order; WH31 / WS90 never soil; the neighbour never
    ExtraValues x;
    extraCollect(x);
    assert(x.hasSoil[0] && x.soilTempC[0] > 8.39f && x.soilTempC[0] < 8.41f);   // WN34A
    assert(x.hasSoil[1] && x.soilTempC[1] > 9.09f && x.soilTempC[1] < 9.11f);   // WN34B
    assert(!x.hasSoil[2] && !x.hasSoil[3]);
    assert(x.hasLeaf[0] && x.leafPct[0] == 55 && x.hasLeaf[1] && x.leafPct[1] == 70);
    assert(!x.hasPm1 && x.hasPm25 && x.pm25 == 7.5f && x.hasPm10);
    assert(!x.hasIndoorTemp && !x.hasHum[0] && !x.hasSnow);   // no Auto, snow needs the zero distance
    assert(extraResolve(EV_SOIL1) == 1 && extraResolve(EV_SOIL2) == 3 && extraResolve(EV_SOIL3) == -1);
    assert(extraResolve(EV_LEAF2) == 5 && extraResolve(EV_AIR) == 6 && extraResolve(EV_SNOW) == 7);
    assert(extraResolve(EV_INDOOR) == -1 && extraResolve(EV_HUM1) == -1);
    // soil moisture: Auto takes the WH51 in ★ order, the % as the sensor sends it (0 is a value)
    assert(!strcmp(gCfg.extraSrc[EV_MOIST1], "auto") && extraHasAuto(EV_MOIST4));
    assert(x.hasMoist[0] && x.moistPct[0] == 41 && x.hasMoist[1] && x.moistPct[1] == 0 && !x.hasMoist[2]);
    assert(extraResolve(EV_MOIST1) == 9 && extraResolve(EV_MOIST2) == 10 && extraResolve(EV_MOIST3) == -1);

    // snow needs the snow-free distance
    gCfg.extraSnowZeroMm = 1000;
    extraCollect(x);
    assert(x.hasSnow && x.snowCm > 11.99f && x.snowCm < 12.01f);
    unsigned mm = 0;
    assert(extraSnowDistanceNow(mm) && mm == 880);

    // ★ order decides: swapping the two WN34 swaps soil 1 / soil 2
    hostSetMine("300000AA, 340000B2, 900000D4, 340000A1");
    extraCollect(x);
    assert(x.hasSoil[0] && x.soilTempC[0] > 9.09f && x.hasSoil[1] && x.soilTempC[1] < 8.41f);
    hostSetMine("300000AA, 340000A1, 900000D4, 340000B2, 350000E5, 350000E6, 410000F7, 540000F8, 510000A9, 510000B9");

    // an explicit ID wins over Auto, and is taken as is (a WH31 as indoor, humidity, soil)
    src(EV_INDOOR, iid(WH31)); src(EV_HUM2, iid(WH31)); src(EV_SOIL1, iid(WH31));
    extraCollect(x);
    assert(x.hasIndoorTemp && x.indoorTempC == 21.0f && x.hasIndoorHum && x.indoorHum == 40);
    assert(x.hasHum[1] && x.hum[1] == 40 && !x.hasHum[0]);
    assert(x.hasSoil[0] && x.soilTempC[0] == 21.0f && x.hasSoil[1] && x.soilTempC[1] > 9.09f);   // soil 2 still Auto: 2nd WN34
    // a sensor without the quantity delivers nothing
    src(EV_SOIL1, iid(WN35A));
    extraCollect(x);
    assert(!x.hasSoil[0]);

    // off sends nothing, even though Auto would find a sensor
    src(EV_SOIL1, ""); src(EV_LEAF1, ""); src(EV_AIR, ""); src(EV_SNOW, ""); src(EV_MOIST1, "");
    extraCollect(x);
    assert(!x.hasSoil[0] && !x.hasLeaf[0] && !x.hasPm25 && !x.hasSnow && !x.hasMoist[0]);
    assert(x.hasLeaf[1] && x.hasSoil[1]);

    // the board's own air sensor for the indoor slot
    defaults();
    src(EV_INDOOR, "board");
    extraCollect(x);
    assert(!x.hasIndoorTemp);
    boardThPresent = true; boardTempC = 22.5f; boardHumidity = 41;
    extraCollect(x);
    assert(x.hasIndoorTemp && x.indoorTempC == 22.5f && x.hasIndoorHum && x.indoorHum == 41 && extraResolve(EV_INDOOR) == EXTRA_RES_BOARD);
    boardThPresent = false;

    // a silent sensor: values older than SRC_RF_FRESH_MS are not sent
    defaults(); gCfg.extraSnowZeroMm = 1000;
    hostNow += 3600000;   // beyond every family window (rfFreshMs())
    extraCollect(x);
    assert(!x.hasSoil[0] && !x.hasLeaf[0] && !x.hasPm25 && !x.hasSnow && !extraSnowDistanceNow(mm));
    hostNow = 100000;
    clear();
    put(0, WN34A); tempHum(0, 7.0f, -1);   // table re-ordered: found by ID, not by position
    extraCollect(x);
    assert(x.hasSoil[0] && x.soilTempC[0] == 7.0f && !x.hasSoil[1]);

    // Auto matches only a sensor whose type is known (received); an unreceived ★ sensor gives nothing
    clear();
    extraCollect(x);
    assert(!x.hasSoil[0] && extraResolve(EV_SOIL1) == -1);

    // a sensor removed from the ★ table
    clear(); put(0, WN34A); tempHum(0, 7.0f, -1);
    src(EV_SOIL1, iid(WN34A));
    lsRemove(gLogicalSensors, lsFindByInternalId(gLogicalSensors, iid(WN34A).c_str()));
    extraCollect(x);
    assert(!x.hasSoil[0]);

    // soil sensors by type
    RfSensorReading r;
    r.used = true; r.hasTemp = true; r.proto = RF_PROTO_FINEOFFSET; r.id = WN34A;
    assert(rfIsSoilTempSensor(r));
    r.id = WH31; assert(!rfIsSoilTempSensor(r));
    r.id = WS90; assert(!rfIsSoilTempSensor(r));
    r.id = 0x380000A1; assert(!rfIsSoilTempSensor(r));   // WN38 black globe
    r.proto = RF_PROTO_BRESSER; r.id = 0x1234; r.type = 4; assert(rfIsSoilTempSensor(r));
    r.type = 2; assert(!rfIsSoilTempSensor(r));

    // DS18B20 probes for the temperature slots (indoor: temperature only)
    clear();
    bus1Count = 2; bus1Temps[0] = 19.5f; bus1Temps[1] = 6.25f;
    defaults();
    src(EV_INDOOR, "ds1"); src(EV_SOIL2, "ds2"); src(EV_SOIL3, "ds3");
    extraCollect(x);
    assert(x.hasIndoorTemp && x.indoorTempC == 19.5f && !x.hasIndoorHum);
    assert(x.hasSoil[1] && x.soilTempC[1] == 6.25f);
    assert(!x.hasSoil[2]);                       // probe 3 not on the bus
    assert(extraResolve(EV_INDOOR) == -1 && extraResolve(EV_SOIL2) == -1);
    bus1Temps[1] = -127.0f;                      // a probe without a reading
    extraCollect(x);
    assert(!x.hasSoil[1]);
    bus1Count = 0;
    assert(extraProbe("ds1") == 0 && extraProbe("ds3") == 2 && extraProbe("ds4") == -1 && extraProbe("ds") == -1 && extraProbe("ds10") == -1);
    assert(extraSrcValid(EV_INDOOR, "ds1") && extraSrcValid(EV_SOIL4, "ds3"));
    assert(!extraSrcValid(EV_HUM1, "ds1") && !extraSrcValid(EV_LEAF1, "ds1") && !extraSrcValid(EV_SNOW, "ds2") && !extraSrcValid(EV_SOIL1, "ds0"));

    // the value check
    assert(extraSrcValid(EV_INDOOR, "board") && !extraSrcValid(EV_SOIL1, "board"));
    assert(extraSrcValid(EV_SOIL1, "") && extraSrcValid(EV_SOIL1, "auto") && !extraSrcValid(EV_INDOOR, "auto") && !extraSrcValid(EV_HUM1, "auto"));
    assert(extraSrcValid(EV_SOIL1, "L3F9A2C") && !extraSrcValid(EV_SOIL1, "garten"));
    return 0;
}
