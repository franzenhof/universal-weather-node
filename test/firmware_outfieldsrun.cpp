// Reading the fields of the fixed outputs (src/out_fields_run.cpp): Auto = the old extraResolve rules, explicit references, station
// rows, the snow depth - and with the default mapping the extra values the old extraCollect() gave.
#include "out_fields_run.h"
#include "station_table.h"
#include "astro.h"
#include "time_sync.h"
#include "Arduino.h"

bool astroSunNow(double&, int64_t&, int64_t&, int8_t&, int64_t&) { return false; }
void localTimeOf(time_t, struct tm&) {}
bool localTimeNow(struct tm&) { return false; }
bool epochNow(int64_t&) { return false; }

#include "globals.h"
#include "ls_host.h"
#include "sources.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "board_io.h"
#include <cassert>
#include <cstring>
#include <string>

// FO families: 0x30 WH31, 0x34 WN34, 0x90 WS90, 0x35 WN35, 0x41 WH41, 0x54 LDS01
static const uint32_t WH31 = 0x300000AA, WN34A = 0x340000A1, WN34B = 0x340000B2, WN34N = 0x340000C3 /* not ★ */,
                      WS90 = 0x900000D4, WN35A = 0x350000E5, WN35B = 0x350000E6, WH41 = 0x410000F7, LDS = 0x540000F8,
                      WH51A = 0x510000A9, WH51B = 0x510000B9;

static void clear() { rfClearAll(); }
static RfSensorReading& put(int i, uint32_t id)
{
    RfSensorReading r;
    r.used = true; r.id = id; r.proto = RF_PROTO_FINEOFFSET; r.lastMs = hostNow;
    rfTestEntry(i) = r;
    return rfTestEntry(i);
}
static void tempHum(int i, float t, int h)
{
    RfValues v;
    v.ok = RF_VAL_TEMP | (h >= 0 ? RF_VAL_HUM : 0); v.tempC = t; v.humidity = h < 0 ? 0 : h;
    unsigned long gap;
    rfStoreValues(rfTestEntry(i), v, hostNow, gap);
}
static std::string iid(uint32_t id) { const int i = lsFindBySourceId(lsTestTable(), id); return i >= 0 ? lsTestTable().s[i].internalId : ""; }
static void defaults() { gCfg.extraSnowZeroMm = 0; }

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
    put(4, WN35A).hasLeafWetness = true; rfTestEntry(4).leafWetnessPct = 55;
    put(5, WN35B).hasLeafWetness = true; rfTestEntry(5).leafWetnessPct = 70;
    { RfSensorReading& a = put(6, WH41); a.hasPm25 = true; a.pm25 = 7.5f; a.hasPm10 = true; a.pm10 = 12.0f; }
    { RfSensorReading& d = put(7, LDS); d.hasDistance = true; d.distanceMm = 880; }
    put(8, WN34N); tempHum(8, 99.0f, -1);   // a neighbour: not ★
    put(9, WH51A).hasMoisture = true; rfTestEntry(9).moisturePct = 41;
    put(10, WH51B).hasMoisture = true; rfTestEntry(10).moisturePct = 0;
    for (int i : { 4, 5, 6, 7, 9, 10 }) rfTestPublish(i);   // the decoders' extras into the pool (what rfStoreValues() publishes)

    defaults();
    OutRefs* refs = new OutRefs();
    WxFieldVals v;
    auto val = [&](int t, const char* id, float& out) { const int f = ofFieldIndex(t, id); return v.has[f] ? (out = v.v[f], true) : false; };
    float x;
    // with the default mapping: the values the old extraCollect() gave for this fixture (Auto = the n-th matching ★ sensor in ★ order)
    PhLive* live = new PhLive();
    phLiveInit(*live, nullptr, false);
    ofReadTarget(OFT_WU, *refs, live, v);
    assert(val(OFT_WU, "soil_temp1", x) && x > 8.39f && x < 8.41f);        // WN34A
    assert(val(OFT_WU, "soil_temp2", x) && x > 9.09f && x < 9.11f);        // WN34B
    assert(!val(OFT_WU, "soil_temp3", x) && !val(OFT_WU, "soil_temp4", x));
    assert(val(OFT_WU, "leaf1", x) && x == 55 && val(OFT_WU, "leaf2", x) && x == 70);
    assert(val(OFT_WU, "moist1", x) && x == 41 && val(OFT_WU, "moist2", x) && x == 0 && !val(OFT_WU, "moist3", x));
    assert(val(OFT_WU, "pm25", x) && x == 7.5f && val(OFT_WU, "pm10", x) && x == 12.0f);
    ofReadTarget(OFT_AWEKAS, *refs, live, v);
    assert(!val(OFT_AWEKAS, "pm1", x));                                   // WH41 has no PM1
    assert(!val(OFT_AWEKAS, "indoor_temp", x) && !val(OFT_AWEKAS, "hum1", x));   // no Auto, empty
    assert(!val(OFT_AWEKAS, "snow", x));                                  // no snow-free distance
    gCfg.extraSnowZeroMm = 1000;
    ofReadTarget(OFT_AWEKAS, *refs, live, v);
    assert(val(OFT_AWEKAS, "snow", x) && x > 11.99f && x < 12.01f);       // (1000 - 880) / 10
    gCfg.extraSnowZeroMm = 800;
    ofReadTarget(OFT_AWEKAS, *refs, live, v);
    assert(val(OFT_AWEKAS, "snow", x) && x == 0.0f);                      // never below 0
    gCfg.extraSnowZeroMm = 0;
    // explicit references: a sensor's value, a bare sensor (the field's natural key), off
    const std::string wh31 = iid(WH31), wn34b = iid(WN34B);
    char r[VR_TEXT_MAX];
    snprintf(r, sizeof r, "@%s.temp", wh31.c_str());
    assert(ofSet(*refs, OFT_WU, ofFieldIndex(OFT_WU, "indoor_temp"), r));
    snprintf(r, sizeof r, "@%s", wh31.c_str());
    assert(ofSet(*refs, OFT_WU, ofFieldIndex(OFT_WU, "indoor_hum"), r));
    snprintf(r, sizeof r, "@%s", wn34b.c_str());
    assert(ofSet(*refs, OFT_WU, ofFieldIndex(OFT_WU, "soil_temp1"), r));    // the second soil sensor as soil 1
    assert(ofSet(*refs, OFT_WU, ofFieldIndex(OFT_WU, "leaf1"), ""));
    ofReadTarget(OFT_WU, *refs, live, v);
    assert(val(OFT_WU, "indoor_temp", x) && x > 20.99f && x < 21.01f);
    assert(val(OFT_WU, "indoor_hum", x) && x == 40);
    assert(val(OFT_WU, "soil_temp1", x) && x > 9.09f && x < 9.11f);
    assert(!val(OFT_WU, "leaf1", x) && val(OFT_WU, "leaf2", x));
    ofReadTarget(OFT_WCLOUD, *refs, live, v);                              // another target is not changed
    assert(!val(OFT_WCLOUD, "indoor_temp", x));
    // a sensor that is not there, a rain total without a value name
    assert(ofSet(*refs, OFT_WU, ofFieldIndex(OFT_WU, "rain_day"), "@L0000FF"));
    assert(!ofReadRef(OFT_WU, ofFieldIndex(OFT_WU, "rain_day"), "@L0000FF", live, x));
    assert(!ofReadRef(OFT_WU, ofFieldIndex(OFT_WU, "temp"), "station.temp", nullptr, x));   // no snapshot
    // station rows
    stTestSnap().tempValid = true; stTestSnap().tempC = 12.5f;
    phLiveInit(*live, nullptr, false);
    assert(ofReadRef(OFT_WU, ofFieldIndex(OFT_WU, "temp"), "station.temp", live, x) && x == 12.5f);
    assert(!ofReadRef(OFT_WU, ofFieldIndex(OFT_WU, "hum"), "station.hum", live, x));
    assert(!ofReadRef(OFT_WU, ofFieldIndex(OFT_WU, "temp"), "", live, x));
    // ---- sensor status (the WeeWX status fields, the alarms' battery / reception) ----
    {
        const int fB1 = ofFieldIndex(OFT_WEEWX, "batteryStatus1"), fS1 = ofFieldIndex(OFT_WEEWX, "signal1");
        const int fTx = ofFieldIndex(OFT_WEEWX, "txBatteryStatus"), fRx = ofFieldIndex(OFT_WEEWX, "rxCheckPercent");
        const std::string ws90 = iid(WS90);
        char a[VR_TEXT_MAX], b[VR_TEXT_MAX];
        snprintf(a, sizeof a, "@%s", wh31.c_str());
        snprintf(b, sizeof b, "@%s", ws90.c_str());
        rfTestEntry(2).batteryOk = false;                                      // the WS90 reports a low battery
        assert(ofReadRef(OFT_WEEWX, fB1, a, live, x) && x == 0);
        assert(ofReadRef(OFT_WEEWX, fB1, b, live, x) && x == 1);
        assert(ofSensorState(ws90.c_str(), OSS_BATTERY_LOW, x) && x == 1);
        assert(!ofReadRef(OFT_WEEWX, fB1, "@L0000FF", live, x) && !ofReadRef(OFT_WEEWX, fB1, "", live, x));   // not there, off
        // reception: unknown until the interval is learned and enough of the window is covered - no value then, never 0
        assert(!ofReadRef(OFT_WEEWX, fS1, a, live, x));
        RfSensorReading& w = rfTestEntry(0);
        w.periodMs = 16000;
        const unsigned long t0 = hostNow;
        for (int k = 0; k < 230; k++) {                                         // an hour at 16 s, every 4th packet lost
            hostNow = t0 + (unsigned long)k * 16000;
            if (k % 4 != 3) { receptionCountPacket(w.reception, (uint32_t)hostNow); w.lastMs = hostNow; }
        }
        assert(ofReadRef(OFT_WEEWX, fS1, a, live, x) && x >= 70 && x <= 80);
        float al;
        assert(ofSensorState(wh31.c_str(), OSS_RECEPTION_PCT, al) && al == x);  // the same figure as the alarms
        // the WS90 sent nothing in that hour: silent - neither its battery nor a reception
        assert(!ofReadRef(OFT_WEEWX, fB1, b, live, x) && !ofReadRef(OFT_WEEWX, fS1, b, live, x));
        // Auto: the sensor behind the source field's reference (the WH31 sends its temperature again: the hour above made it stale)
        tempHum(0, 21.0f, 40);
        char iidOut[LS_INTERNAL_ID_LEN + 1];
        assert(ofRefSensor(a, iidOut) && wh31 == iidOut);
        snprintf(r, sizeof r, "@%s.temp", ws90.c_str());
        assert(ofRefSensor(r, iidOut) && ws90 == iidOut);
        assert(ofRefSensor("station.temp", iidOut) && wh31 == iidOut);         // Auto temperature = the first ★ with a temperature
        assert(!ofRefSensor("auto", iidOut) && !ofRefSensor("", iidOut) && !ofRefSensor("@L12", iidOut) && !ofRefSensor(nullptr, iidOut));
        assert(ofReadRef(OFT_WEEWX, fTx, "station.temp", live, x) && x == 0);
        assert(ofReadRef(OFT_WEEWX, fRx, "station.temp", live, x) && x >= 70 && x <= 80);
        assert(!ofReadRef(OFT_WEEWX, fTx, "auto", live, x));                   // `auto` is resolved by the caller (ofStatusRef)
        // a REST network sensor reports no battery: no value for WeeWX (the alarm still sees its default "OK")
        const uint32_t NET = 0xE1000001;
        RfSensorReading& n = put(11, NET);
        n.proto = RF_PROTO_REST;
        hostSetMine("300000AA, 340000A1, 900000D4, 340000B2, 350000E5, 350000E6, 410000F7, 540000F8, 510000A9, 510000B9, E1000001");
        const std::string net = iid(NET);
        snprintf(a, sizeof a, "@%s", net.c_str());
        assert(!net.empty() && !ofReadRef(OFT_WEEWX, fB1, a, live, x) && !ofReadRef(OFT_WEEWX, fS1, a, live, x));
        assert(ofSensorState(net.c_str(), OSS_BATTERY_LOW, x) && x == 0);
        n.proto = RF_PROTO_TTN;                                                  // TTN forwards the far sensor's flag
        assert(ofReadRef(OFT_WEEWX, fB1, a, live, x) && x == 0);
    }
    delete refs; delete live;
    puts("outfieldsrun ok");
    return 0;
}
