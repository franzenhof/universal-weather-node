#include "host_air.h"
#include "sensors.h"
// Calibration (src/calibration.cpp): main-value offsets / factors after the
// value source, per-sensor offsets applied when a packet is stored, and the
// settings text of the per-sensor list.
#include "Arduino.h"
#include "calibration.h"
#include "globals.h"
#include "ls_host.h"
#include "sources.h"
#include "rf_sensors.h"
#include "rf_fsk17.h"
#include "derived.h"
#include "station_table.h"
#include "value_meta.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <string>

static bool near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) < eps; }

int main()
{
    // ---- pure math ----
    // one correction on top of another, as one (calMoveStationCorr): s(t(v)) = fs * (ft * v + ot) + os; a counter: the factor only
    vmTestTable() = ValueMetaTable();
    { float f = 1.1f, o = 0.5f; calCompose(2.0f, -1.0f, f, o, false); assert(near(f, 2.2f) && near(o, 0.0f)); assert(near(2.0f * (1.1f * 7 + 0.5f) - 1.0f, f * 7 + o)); }
    { float f = 0.9f, o = 0.0f; calCompose(1.1f, 0.3f, f, o, true); assert(near(f, 0.99f) && o == 0.0f); }

    // ---- per-sensor list ----
    char list[640];
    assert(rfCalParseText("1a2b3c4d:-0.4:+3, 00000F12:1.25", list, sizeof(list)));
    assert(std::string(list) == "1A2B3C4D:-4:30,F12:13:0");   // tenths, hum optional, rounded
    int t, h;
    assert(rfCalLookup(list, 0x1A2B3C4D, t, h) && t == -4 && h == 30);
    assert(rfCalLookup(list, 0xF12, t, h) && t == 13 && h == 0);
    assert(!rfCalLookup(list, 0x1234, t, h) && t == 0 && h == 0);
    char text[800];
    rfCalFormatText(list, text, sizeof(text));
    assert(std::string(text) == "1A2B3C4D:-0.4:+3.0, 00000F12:+1.3:+0.0");
    // round trip
    char list2[640];
    assert(rfCalParseText(text, list2, sizeof(list2)) && std::string(list2) == list);
    // zero entries are dropped; empty text clears
    assert(rfCalParseText("ABC:0:0", list2, sizeof(list2)) && list2[0] == '\0');
    assert(rfCalParseText("", list2, sizeof(list2)) && list2[0] == '\0');
    // invalid: syntax, range, ID too long - out unchanged
    strcpy(list2, "keep");
    assert(!rfCalParseText("ABC", list2, sizeof(list2)));
    assert(!rfCalParseText("ABC:x", list2, sizeof(list2)));
    assert(!rfCalParseText("ABC:11", list2, sizeof(list2)));
    assert(!rfCalParseText("ABC:1:21", list2, sizeof(list2)));
    assert(!rfCalParseText("123456789:1", list2, sizeof(list2)));
    assert(!rfCalParseText("ABC:1 junk", list2, sizeof(list2)));
    assert(std::string(list2) == "keep");
    // 32 worst-case entries fit Config::rfCal, a 33rd is refused
    std::string many;
    char e[24];
    for (int i = 0; i < 33; i++) {
        snprintf(e, sizeof(e), "%s%08X:-10:-20", i ? "," : "", 0xF0000000u + i);
        many += e;
    }
    assert(!rfCalParseText(many.c_str(), list2, sizeof(gCfg.rfCal)));
    many = many.substr(0, many.rfind(','));
    assert(rfCalParseText(many.c_str(), list2, sizeof(gCfg.rfCal)));
    assert(strlen(list2) < sizeof(gCfg.rfCal));

    // ---- the board's native path: its entry's correction (sources.cpp srcBoardCorr); the station has none of its own (TODO 87) ----
    gCfg.altitudeM = 500;
    hostAirOn[AIR_BME280] = true; readBoardAir();
    hostSrcNum(SV_TEMP, SRC_BOARD); hostSrcNum(SV_HUM, SRC_BOARD); hostSrcNum(SV_PRESS, SRC_AUTO);   // temperature / humidity by hand (Auto: no board), pressure Auto: the board when no sensor is there
    boardThPresent = boardPressPresent = true;
    boardTempC = 10.0f; boardHumidity = 60.0f; boardPressAbs = 950.0f;
    srcUpdateCycle();
    assert(near(stTestSnap().tempC, 10.0f));   // nothing set: identity
    {
        char iid[LS_INTERNAL_ID_LEN + 1], key[VP_KEY_LEN], iidP[LS_INTERNAL_ID_LEN + 1];
        assert(srcStationValueRef("temp", iid, key) && !strcmp(key, "temp"));   // the BME280 entry of the board
        assert(srcStationValueRef("press", iidP, key) && !strcmp(key, "press") && !strcmp(iid, iidP));
        assert(!srcStationValueRef("dew", iidP, key) && !srcStationValueRef("qnh", iidP, key));   // derived: no sensor value of its own
        // the parameters 59-61 set the correction of the sensor value that feeds the row
        assert(calSetStation("temp", false, 0.5f) && calSetStation("hum", false, -2.0f) && calSetStation("press", false, 1.0f));
        float f, o;
        vmGetCorr(iid, "temp", f, o); assert(f == 1.0f && near(o, 0.5f));
        vmGetCorr(VM_STATION, "temp", f, o); assert(f == 1.0f && o == 0.0f);
        srcUpdateCycle();
        assert(stTestSnap().tempValid && near(stTestSnap().tempC, 10.5f));
        assert(near(stTestSnap().humidity, 58.0f));
        assert(near(stTestSnap().pressAbsHpa, 951.0f));
        assert(near(stTestSnap().pressSeaHpa, seaLevelPressureHpa(951.0f, 500)));   // QNH from the corrected station pressure
        // an old station correction (4.1.15 and older, a backup) moves to that sensor value, composed: the numbers stay the same
        vmEdit([&](ValueMetaTable& t) { vmSetCorr(t, VM_STATION, "temp", 2.0f, -1.0f); vmSetCorr(t, VM_STATION, "hum", 1.0f, 3.0f); });
        assert(calMoveStationCorr() == 2);
        vmGetCorr(VM_STATION, "temp", f, o); assert(f == 1.0f && o == 0.0f);
        vmGetCorr(iid, "temp", f, o); assert(near(f, 2.0f) && near(o, 0.0f));   // 2 * (v + 0.5) - 1
        srcUpdateCycle();
        assert(near(stTestSnap().tempC, 20.0f) && near(stTestSnap().humidity, 61.0f));
        assert(calMoveStationCorr() == 0);   // nothing left
        vmEdit([&](ValueMetaTable& t) { vmSetCorr(t, iid, "temp", 1.0f, 0.5f); vmSetCorr(t, iid, "hum", 1.0f, -2.0f); });
        // humidity kept within 0..100 after the correction
        calSetStation("hum", false, 50.0f); srcUpdateCycle(); assert(near(stTestSnap().humidity, 100.0f));
        calSetStation("hum", false, -2.0f);
    }

    // ---- per sensor: when a packet is stored (rf_sensors_data.cpp) ----
    // the corrections are the ones of the sensor's values (value table); only a ★ sensor has values
    hostSetMine("");
    const int starIdx = lsAdd(lsTestTable(), 0xABCD, nullptr, lsRandom);
    const std::string star = lsTestTable().s[starIdx].internalId;
    vmEdit([&](ValueMetaTable& t) { assert(vmSetCorr(t, star.c_str(), "temp", 1.0f, 0.6f) && vmSetCorr(t, star.c_str(), "hum", 1.0f, -5.0f)); });
    RfSensorReading s;
    s.id = 0xABCD;
    RfValues v;
    v.ok = RF_VAL_TEMP | RF_VAL_HUM; v.tempC = 21.0f; v.humidity = 97;
    unsigned long gap = 0;
    rfStoreValues(s, v, millis(), gap);
    assert(near(s.tempC, 21.6f) && s.humidity == 92);
    v.humidity = 3;   // clamped at 0
    rfStoreValues(s, v, millis(), gap);
    assert(s.humidity == 0);
    RfSensorReading o;
    o.id = 0x1234;    // not listed: unchanged
    rfStoreValues(o, v, millis(), gap);
    assert(near(o.tempC, 21.0f) && o.humidity == 3);
    lsRemove(lsTestTable(), starIdx);
    vmTestTable() = ValueMetaTable();

    // ---- per-sensor gains (rain, wind, UV, light) and the WN20 preset ----
    {
        RfCal c;
        // entries of older firmware ("ID:t:h") read with gains 1.000
        assert(rfCalGet("ABCD:5:-20", 0xABCD, c) && c.t10 == 5 && c.h10 == -20 && c.rain == 1000 && c.wind == 1000 && !c.wn20);
        char l[1024];
        assert(rfCalParseText("20001234:0:0:0.95:1.1:1:0.8, 20005678:0:0:1:1:1:1:wn20, ABCD:+0.5:-2", l, sizeof(l)));
        assert(std::string(l) == "20001234:0:0:950:1100:1000:800:0,20005678:0:0:1000:1000:1000:1000:1,ABCD:5:-20");
        assert(rfCalGet(l, 0x20001234, c) && c.rain == 950 && c.wind == 1100 && c.lux == 800 && !c.wn20);
        assert(rfCalGet(l, 0x20005678, c) && c.wn20);
        // text round trip
        char txt[2400], l2[1024];
        rfCalFormatText(l, txt, sizeof(txt));
        assert(std::string(txt) == "20001234:+0.0:+0.0:0.950:1.100:1.000:0.800, 20005678:+0.0:+0.0:1.000:1.000:1.000:1.000:wn20, 0000ABCD:+0.5:-2.0");
        assert(rfCalParseText(txt, l2, sizeof(l2)) && std::string(l2) == l);
        // gains outside 0.5-2 refused
        assert(!rfCalParseText("1:0:0:0.4", l2, sizeof(l2)) && !rfCalParseText("1:0:0:1:2.1", l2, sizeof(l2)));
        // WN20 preset (Ecowitt wiki): 0.908 up to 5 mm/h, 0.773 above; it replaces the plain rain gain
        assert(rfWn20Gain(0.0f) == 0.908f && rfWn20Gain(5.0f) == 0.908f && rfWn20Gain(5.01f) == 0.773f && rfWn20Gain(30.0f) == 0.773f);
        RfCal w; w.wn20 = true; w.rain = 1500;
        assert(rfRainGain(w, 2.0f) == 0.908f && rfRainGain(w, 8.0f) == 0.773f);
        RfCal g; g.rain = 950;   // (the plain factor is the correction of the value `rain` now)
        assert(near(rfRainGain(g, 50.0f), 1.0f));

        // WH40 preset (0.1016 mm tips reported as 0.1 mm) and the soil moisture two-point calibration
        assert(rfCalParseText("40001234:0:0:1:1:1:1:wh40, 51001234:0:0:1:1:1:1:ad=70-340", l, sizeof(l)));
        assert(std::string(l) == "40001234:0:0:1000:1000:1000:1000:2,51001234:0:0:1000:1000:1000:1000:0:70:340");
        assert(rfCalGet(l, 0x40001234, c) && c.wh40 && !c.wn20 && near(rfRainGain(c, 0.0f), 1.0f));   // WH40 is a factor of the value `rain` (calMigrateRfList)
        assert(rfCalGet(l, 0x51001234, c) && c.ad0 == 70 && c.ad100 == 340);
        uint8_t pct = 0;
        assert(rfCalMoisture(c, 205, pct) && pct == 50);
        assert(rfCalMoisture(c, 30, pct) && pct == 0 && rfCalMoisture(c, 400, pct) && pct == 100);   // clamped
        RfCal none;
        assert(!rfCalMoisture(none, 200, pct));
        rfCalFormatText(l, txt, sizeof(txt));
        assert(std::string(txt) == "40001234:+0.0:+0.0:1.000:1.000:1.000:1.000:wh40, 51001234:+0.0:+0.0:1.000:1.000:1.000:1.000:ad=70-340");
        assert(rfCalParseText(txt, l2, sizeof(l2)) && std::string(l2) == l);
        // the presets exclude each other; an AD range must have two different ends
        assert(!rfCalParseText("1:0:0:1:1:1:1:wn20:wh40", l2, sizeof(l2)) && !rfCalParseText("1:0:0:1:1:1:1:ad=5-5", l2, sizeof(l2)));
        // older entries (without flags / AD) still read
        assert(rfCalGet("ABC:1:2:950:1000:1000:1000:1", 0xABC, c) && c.wn20 && !c.wh40 && c.ad0 == c.ad100);

        // applied when stored: wind / UV / light at once; rain on the increment, the raw counter unchanged
        gCfg.rfCal[0] = '\0';
        hostSetMine("");
        const int xi = lsAdd(lsTestTable(), 0x20001234, nullptr, lsRandom);
        const std::string xs = lsTestTable().s[xi].internalId;
        vmEdit([&](ValueMetaTable& t) {
            assert(vmSetCorr(t, xs.c_str(), "rain", 0.5f, 0.0f) && vmSetCorr(t, xs.c_str(), "wind", 1.1f, 0.0f) && vmSetCorr(t, xs.c_str(), "gust", 1.1f, 0.0f));
            assert(vmSetCorr(t, xs.c_str(), "uv", 1.2f, 0.0f) && vmSetCorr(t, xs.c_str(), "lux", 0.8f, 0.0f));
        });
        RfSensorReading x;
        x.id = 0x20001234;
        RfValues pv;
        pv.ok = RF_VAL_WIND | RF_VAL_UV | RF_VAL_LIGHT | RF_VAL_RAIN;
        pv.windAvgMs = 10.0f; pv.windGustMs = 20.0f; pv.uvIndex = 5.0f; pv.lightLux = 1000.0f; pv.rainTotalMm = 100.0f;
        unsigned long gp;
        assert(rfStoreValues(x, pv, millis(), gp) == 0.0f);                 // first rain value: no increase
        assert(near(x.windAvgMs, 11.0f) && near(x.windGustMs, 22.0f) && near(x.uvIndex, 6.0f) && near(x.lightLux, 800.0f));
        pv.rainTotalMm = 102.0f;
        assert(near(rfStoreValues(x, pv, millis(), gp), 1.0f));            // 2 mm x 0.5
        assert(near(x.rainTotalMm, 102.0f));                                // the counter as the sensor sends it
        // the WN20 preset on top of the factor (rate-dependent, then the value's factor)
        strcpy(gCfg.rfCal, "20001234:0:0:1000:1000:1000:1000:1");
        pv.rainTotalMm = 104.0f;
        { const float d = rfStoreValues(x, pv, millis(), gp); assert(near(d, 2.0f * 0.908f * 0.5f, 0.001f) || near(d, 2.0f * 0.773f * 0.5f, 0.001f)); }   // x 0.5 and the preset's gain for the recent rate
        gCfg.rfCal[0] = '\0';
        // the other fixed keys (moisture, leaf, PM, CO2, distance, EC, battery V, supercap, storm distance): once per packet that carries them
        vmEdit([&](ValueMetaTable& t) {
            assert(vmSetCorr(t, xs.c_str(), "moist", 1.0f, 3.0f) && vmSetCorr(t, xs.c_str(), "pm25", 2.0f, 0.0f) && vmSetCorr(t, xs.c_str(), "co2", 1.0f, -50.0f));
            assert(vmSetCorr(t, xs.c_str(), "battv", 1.0f, 0.1f) && vmSetCorr(t, xs.c_str(), "leaf", 2.0f, 0.0f) && vmSetCorr(t, xs.c_str(), "dist", 0.5f, 0.0f));
        });
        RfSensorReading e;
        e.id = 0x20001234;
        e.hasMoisture = true; e.moisturePct = 40; e.hasPm25 = true; e.pm25 = 10.0f; e.hasCo2 = true; e.co2Ppm = 800; e.batteryMv = 1500;
        e.hasLeafWetness = true; e.leafWetnessPct = 70; e.hasDistance = true; e.distanceMm = 1000; e.hasPm10 = true; e.pm10 = 8.0f;
        RfValues ev;
        ev.extra = rfExtraBit(VK_MOIST) | rfExtraBit(VK_PM25) | rfExtraBit(VK_CO2) | rfExtraBit(VK_BATTV) | rfExtraBit(VK_LEAF) | rfExtraBit(VK_DIST) | rfExtraBit(VK_PM10);
        rfStoreValues(e, ev, millis(), gp);
        assert(e.moisturePct == 43 && near(e.pm25, 20.0f) && e.co2Ppm == 750 && e.batteryMv == 1600 && e.leafWetnessPct == 100 && e.distanceMm == 500);   // leaf clamped at 100
        assert(near(e.pm10, 8.0f));                       // no correction set: unchanged
        ev.extra = 0;                                     // a packet without extras: the held (corrected) values stay as they are
        rfStoreValues(e, ev, millis(), gp);
        assert(e.moisturePct == 43 && near(e.pm25, 20.0f) && e.co2Ppm == 750);
        RfSensorReading nm;                               // not a ★ sensor: unchanged
        nm.id = 0x1234; nm.hasMoisture = true; nm.moisturePct = 40;
        ev.extra = rfExtraBit(VK_MOIST);
        rfStoreValues(nm, ev, millis(), gp);
        assert(nm.moisturePct == 40);
        // R-19 d: the Davis W/m2 and PM4 are corrected the same way (they were not correctable); the derived lux keeps its own correction
        vmEdit([&](ValueMetaTable& t) { assert(vmSetCorr(t, xs.c_str(), "solar", 1.1f, 0.0f) && vmSetCorr(t, xs.c_str(), "pm4", 1.0f, -1.0f)); });
        e.hasSolar = true; e.solarWm2 = 500.0f; e.hasPm4 = true; e.pm4 = 12.0f;
        ev.extra = rfExtraBit(VK_SOLAR) | rfExtraBit(VK_PM4);
        rfStoreValues(e, ev, millis(), gp);
        assert(near(e.solarWm2, 550.0f) && near(e.pm4, 11.0f) && e.moisturePct == 43);
        {   // the decoders flag them: the Fine Offset PM4 (WH46) ...
            FoFrame ff; ff.hasPm4 = true; ff.pm4 = 3.0f;
            assert(rfFineOffsetValues(ff).extra & rfExtraBit(VK_PM4));
        }
        lsRemove(lsTestTable(), xi);
        vmTestTable() = ValueMetaTable();

        // 4.0.x -> corrections (calMigrateRfList): a ★ sensor's offsets / gains become its values' corrections, WH40 a x1.016 factor, a sensor that
        // is not ★ loses them; the WN20 preset and the soil moisture calibration stay in the list
        hostSetMine("");
        const int mi = lsAdd(lsTestTable(), 0x20001234, nullptr, lsRandom);
        const std::string ms = lsTestTable().s[mi].internalId;
        char ml[RF_CAL_LIST_LEN];
        assert(rfCalParseText("20001234:+0.5:-2:0.95:1.1:1:0.8:wh40, 20005678:0.3:0:1:1:1:1:wn20, 51001234:+1:0:1:1:1:1:ad=70-340, 30000001:0.1", ml, sizeof(ml)));
        assert(calMigrateRfList(ml, sizeof(ml)) == 1);
        assert(std::string(ml) == "20005678:0:0:1000:1000:1000:1000:1,51001234:0:0:1000:1000:1000:1000:0:70:340");   // the entries that are only gains are gone
        float f, o2;
        vmGetCorr(ms.c_str(), "temp", f, o2); assert(f == 1.0f && near(o2, 0.5f));
        vmGetCorr(ms.c_str(), "hum", f, o2); assert(near(o2, -2.0f));
        vmGetCorr(ms.c_str(), "rain", f, o2); assert(near(f, 0.95f * 1.016f, 0.0001f) && o2 == 0.0f);
        vmGetCorr(ms.c_str(), "wind", f, o2); assert(near(f, 1.1f)); vmGetCorr(ms.c_str(), "gust", f, o2); assert(near(f, 1.1f));
        vmGetCorr(ms.c_str(), "lux", f, o2); assert(near(f, 0.8f)); vmGetCorr(ms.c_str(), "uv", f, o2); assert(f == 1.0f && o2 == 0.0f);
        assert(calMigrateRfList(ml, sizeof(ml)) == 0);   // again: nothing left to convert
        // the box of 4.0.x -> the station rows (then moved to the sensors, calMoveStationCorr)
        gCfg.calTempDc = -12; gCfg.calHumDpct = 35; gCfg.calPressDhpa = 15; gCfg.calRainPermil = 1100; gCfg.calWindPermil = 900;
        vmTestTable() = ValueMetaTable();
        calMigrateStationBox();
        vmGetCorr(VM_STATION, "temp", f, o2); assert(f == 1.0f && near(o2, -1.2f));
        vmGetCorr(VM_STATION, "rain.delta", f, o2); assert(near(f, 1.1f));
        vmGetCorr(VM_STATION, "gust", f, o2); assert(near(f, 0.9f));
        assert(gCfg.calTempDc == 0 && gCfg.calRainPermil == 1000 && gCfg.calWindPermil == 1000);
        lsRemove(lsTestTable(), mi);
        vmTestTable() = ValueMetaTable();
    }

    {   // the sensor table's "Correction" fields (rfCalSetFields): built on the text parser, same stored form
        char l[RF_CAL_LIST_LEN], o[RF_CAL_LIST_LEN];
        RfCal c;
        const char* none[RFCF_N] = { "", "", "", "", "", "", "", "" };
        const char* f1[RFCF_N] = { "-0.4", "3", "", "", "", "", "", "" };
        assert(rfCalSetFields("", 0x1A2B3C4D, f1, 0, o, sizeof(o)) && std::string(o) == "1A2B3C4D:-4:30");        // = the text "1A2B3C4D:-0.4:+3"
        strcpy(l, o);
        const char* f2[RFCF_N] = { "", "", "0.95", "1.05", "", "", "", "" };
        assert(rfCalSetFields(l, 0x900181A2, f2, 0, o, sizeof(o)));                                                // a second sensor is appended
        assert(std::string(o) == "1A2B3C4D:-4:30,900181A2:0:0:950:1050:1000:1000:0");
        strcpy(l, o);
        const char* f3[RFCF_N] = { "0.5", "", "", "", "", "", "", "" };
        assert(rfCalSetFields(l, 0x1A2B3C4D, f3, 0, o, sizeof(o)) && std::string(o) == "1A2B3C4D:5:0,900181A2:0:0:950:1050:1000:1000:0");   // replaced in place, the rest unchanged
        const char* fw[RFCF_N] = { "", "", "", "", "", "", "", "" };
        assert(rfCalSetFields("", 0x20001234, fw, 1, o, sizeof(o)) && std::string(o) == "20001234:0:0:1000:1000:1000:1000:1");   // WN20 preset
        assert(rfCalGet(o, 0x20001234, c) && c.wn20 && !c.wh40);
        assert(rfCalSetFields("", 0x40001234, fw, 2, o, sizeof(o)) && rfCalGet(o, 0x40001234, c) && c.wh40 && !c.wn20);
        const char* fa[RFCF_N] = { "", "", "", "", "", "", "70", "340" };
        assert(rfCalSetFields("", 0x51001234, fa, 0, o, sizeof(o)) && std::string(o) == "51001234:0:0:1000:1000:1000:1000:0:70:340");
        assert(rfCalGet(o, 0x51001234, c) && c.ad0 == 70 && c.ad100 == 340);
        // all defaults remove the entry; others stay
        strcpy(l, "1A2B3C4D:-4:30,900181A2:0:0:950:1050:1000:1000:0");
        assert(rfCalSetFields(l, 0x1A2B3C4D, none, 0, o, sizeof(o)) && std::string(o) == "900181A2:0:0:950:1050:1000:1000:0");
        assert(rfCalSetFields("1A2B3C4D:-4:30", 0x1A2B3C4D, none, 0, o, sizeof(o)) && std::string(o).empty());
        // invalid: out of range, text, only one AD end, an AD with a decimal point, anything that could add a field or entry
        strcpy(o, "unchanged");
        const char* bad1[RFCF_N] = { "11", "", "", "", "", "", "", "" };
        const char* bad2[RFCF_N] = { "", "", "3", "", "", "", "", "" };
        const char* bad3[RFCF_N] = { "", "", "abc", "", "", "", "", "" };
        const char* bad4[RFCF_N] = { "", "", "", "", "", "", "70", "" };
        const char* bad5[RFCF_N] = { "", "", "", "", "", "", "70.5", "340" };
        const char* bad6[RFCF_N] = { "1:1,2:3", "", "", "", "", "", "", "" };
        const char* bad7[RFCF_N] = { "", "", "", "", "", "", "70", "70" };   // ad0 == ad100
        for (const char* const* b : { bad1, bad2, bad3, bad4, bad5, bad6, bad7 }) assert(!rfCalSetFields("", 1, b, 0, o, sizeof(o)));
        assert(!rfCalSetFields("", 1, none, 3, o, sizeof(o)) && std::string(o) == "unchanged");
        // a full list (32 entries) takes no 33rd, but may change one of its own
        std::string full;
        for (int i = 1; i <= RF_CAL_MAX; i++) { char b[24]; snprintf(b, sizeof(b), "%s%X:5:0", i > 1 ? "," : "", i); full += b; }
        assert(!rfCalSetFields(full.c_str(), 0x99, f1, 0, o, sizeof(o)));
        assert(rfCalSetFields(full.c_str(), 5, f1, 0, o, sizeof(o)));
        // what the page shows (rfCalFormatText) and what the fields produce round-trip
        char t[RF_CAL_LIST_LEN * 2];
        rfCalFormatText("1A2B3C4D:-4:30:950:1000:1000:1000:0:70:340", t, sizeof(t));
        assert(std::string(t) == "1A2B3C4D:-0.4:+3.0:0.950:1.000:1.000:1.000:ad=70-340");
    }

    puts("calibration ok");
    return 0;
}
