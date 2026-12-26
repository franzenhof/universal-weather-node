// Bresser non-weather sensors (pool, soil, leakage, PM, lightning, CO2) -> table entry / value groups
// (src/rf_bresser_map.h). The sensor struct below mirrors the members of the library's sensor_t,
// including the union in which the soil values are overwritten by the w.*_ok flags.
#include "rf_table.h"
#include "rf_bresser_map.h"
#include "config.h"
#include "value_meta.h"

// the value table (corrections) is not part of this test's sources: no corrections
void  vmGetCorr(const char*, const char*, float& f, float& o) { f = 1.0f; o = 0.0f; }
float vmCorrect(const char*, const char*, float v) { return v; }
float vmCorrectOwner(uint32_t, const char*, float v) { return v; }
#include <cassert>
#include <cmath>
#include <cstring>
#include <cstdio>

uint32_t lsRandom() { static uint32_t n = 0x100; return n += 0x111; }
void tablesLock() {}
void tablesUnlock() {}
Config gCfg;
unsigned long hostNow = 0;

struct Weather {   // as WeatherSensor::Weather (members up to humidity)
    bool temp_ok, tglobe_ok, humidity_ok, light_ok, uv_ok, wind_ok, rain_ok;
    float temp_c, tglobe_c, light_klx, light_lux, uv, rain_mm, wind_direction_deg, wind_gust_meter_sec, wind_avg_meter_sec;
    uint8_t humidity;
};
struct Soil { float temp_c; uint8_t moisture; };
struct Lightning { uint8_t distance_km; uint16_t strike_count; uint16_t unknown1, unknown2; };
struct Leakage { bool alarm; };
struct AirPM { uint16_t pm_1_0, pm_2_5, pm_10; bool pm_1_0_init, pm_2_5_init, pm_10_init; };
struct AirCO2 { uint16_t co2_ppm; bool co2_init; };
struct AirVOC { uint16_t hcho_ppb; uint8_t voc_level; bool hcho_init, voc_init; };
struct Sensor {
    uint8_t s_type, decoder, msg_ok;
    union { Weather w; Soil soil; Lightning lgt; Leakage leak; AirPM pm; AirCO2 co2; AirVOC voc; };
    Sensor() { memset(static_cast<void*>(this), 0, sizeof *this); }   // void*: GCC -Wclass-memaccess (the union has constructors)
};

static bool near(float a, float b) { return std::fabs(a - b) < 0.001f; }

// what the library does for a soil packet: soil.* first, then the flags over the same bytes
static Sensor soilPacket(float temp, uint8_t index)
{
    Sensor s;
    s.s_type = RF_BR_SOIL; s.decoder = 2;
    s.w.humidity = index;
    s.w.temp_c = temp;                       // (the library keeps the temperature in w.temp_c too)
    s.soil.temp_c = temp; s.soil.moisture = rfBresserSoilMoisture(index, s.soil.moisture) ? s.soil.moisture : 0;
    s.w.temp_ok = true; s.w.humidity_ok = false; s.w.wind_ok = false; s.w.rain_ok = false;   // |= clobbers soil.*
    s.msg_ok = RF_VAL_TEMP;
    return s;
}

int main()
{
    unsigned long rg;
    // soil: temperature from w.temp_c, moisture from the index, never soil.*
    {
        Sensor s = soilPacket(17.5f, 1);
        RfSensorReading r; RfValues v;
        assert(rfBresserMap(s, r, v));
        assert(v.ok == RF_VAL_TEMP && near(v.tempC, 17.5f));
        assert(r.hasMoisture && r.moisturePct == 0 && r.moistureAd == 0xFFFF);
        assert(v.extra & rfExtraBit(VK_MOIST));
        rfStoreValues(r, v, 1000, rg);
        assert(r.hasTemp && near(r.tempC, 17.5f) && !r.hasHumidity);
        Sensor s16 = soilPacket(-2.0f, 16);
        RfSensorReading r2; RfValues v2;
        assert(rfBresserMap(s16, r2, v2));
        assert(near(v2.tempC, -2.0f) && r2.hasMoisture && r2.moisturePct == 99);
        Sensor s8 = soilPacket(10.0f, 8);
        RfSensorReading r3; RfValues v3;
        rfBresserMap(s8, r3, v3);
        assert(r3.moisturePct == 47);
        // index out of range: temperature only, no moisture
        for (uint8_t bad : {0, 17, 200}) {
            Sensor sb = soilPacket(10.0f, bad);
            RfSensorReading rb; RfValues vb;
            assert(rfBresserMap(sb, rb, vb) && vb.ok == RF_VAL_TEMP && !rb.hasMoisture && !(vb.extra & rfExtraBit(VK_MOIST)));
        }
        // a soil packet without a valid temperature: counts, no values
        Sensor sn = soilPacket(10.0f, 5); sn.msg_ok = 0;
        RfSensorReading rn; RfValues vn;
        assert(rfBresserMap(sn, rn, vn) && vn.ok == 0 && !rn.hasMoisture);
    }
    // pool thermometer: temperature only, no humidity even when the flag byte says so
    {
        Sensor s; s.s_type = RF_BR_POOL; s.w.temp_c = 27.4f; s.w.humidity = 55; s.msg_ok = RF_VAL_TEMP | RF_VAL_HUM;
        RfSensorReading r; RfValues v;
        assert(rfBresserMap(s, r, v) && v.ok == RF_VAL_TEMP && near(v.tempC, 27.4f));
        rfStoreValues(r, v, 1000, rg);
        assert(r.hasTemp && !r.hasHumidity);
    }
    // particulate matter: only fields without the init flag
    {
        Sensor s; s.s_type = RF_BR_PM;
        s.pm.pm_1_0 = 3; s.pm.pm_2_5 = 12; s.pm.pm_10 = 20; s.pm.pm_1_0_init = false; s.pm.pm_2_5_init = false; s.pm.pm_10_init = true;
        RfSensorReading r; RfValues v;
        assert(rfBresserMap(s, r, v));
        assert(r.hasPm1 && r.pm1 == 3 && r.hasPm25 && r.pm25 == 12 && !r.hasPm10);
        assert((v.extra & rfExtraBit(VK_PM25)) && !(v.extra & rfExtraBit(VK_PM10)));
        s.pm.pm_1_0_init = s.pm.pm_2_5_init = true;
        RfSensorReading r2; RfValues v2;
        assert(rfBresserMap(s, r2, v2) && !r2.hasPm1 && !r2.hasPm25 && !r2.hasPm10 && v2.extra == 0);
    }
    // CO2
    {
        Sensor s; s.s_type = RF_BR_CO2; s.co2.co2_ppm = 823; s.co2.co2_init = false;
        RfSensorReading r; RfValues v;
        assert(rfBresserMap(s, r, v) && r.hasCo2 && r.co2Ppm == 823 && (v.extra & rfExtraBit(VK_CO2)));
        s.co2.co2_init = true;
        RfSensorReading r2; RfValues v2;
        assert(rfBresserMap(s, r2, v2) && !r2.hasCo2 && v2.extra == 0);
    }
    // leakage
    {
        Sensor s; s.s_type = RF_BR_LEAK; s.leak.alarm = true;
        RfSensorReading r; RfValues v;
        assert(rfBresserMap(s, r, v) && r.hasLeak && r.leak);
        s.leak.alarm = false;
        RfSensorReading r2; RfValues v2;
        assert(rfBresserMap(s, r2, v2) && r2.hasLeak && !r2.leak);
    }
    // lightning: distance 0 = no distance; count cut to 8 bit; type 9 with another decoder (pro rain gauge) is no lightning
    {
        Sensor s; s.s_type = RF_BR_LIGHTNING; s.decoder = RF_BR_DECODER_LIGHTNING;
        s.lgt.strike_count = 300; s.lgt.distance_km = 0;
        RfSensorReading r; RfValues v;
        assert(rfBresserMap(s, r, v) && r.hasLightning && r.lightningCount == 44 && r.lightningKm == 0);
        assert(!(v.extra & rfExtraBit(VK_LIGHTNING_KM)));
        s.lgt.distance_km = 14;
        RfSensorReading r2; RfValues v2;
        assert(rfBresserMap(s, r2, v2) && r2.lightningKm == 14 && (v2.extra & rfExtraBit(VK_LIGHTNING_KM)));
        Sensor rain; rain.s_type = RF_BR_LIGHTNING; rain.decoder = 1;
        RfSensorReading r3; RfValues v3;
        assert(!rfBresserMap(rain, r3, v3) && !r3.hasLightning);
    }
    // the strike counter for Home Assistant counts on past 255 (the value pool keeps the raw 8-bit count in lightningCount)
    {
        Sensor s; s.s_type = RF_BR_LIGHTNING; s.decoder = RF_BR_DECODER_LIGHTNING; s.lgt.distance_km = 5;
        RfSensorReading r; RfValues v;
        auto pkt = [&](uint16_t n) { s.lgt.strike_count = n; assert(rfBresserMap(s, r, v)); };
        pkt(250);  assert(r.lightningTotalKnown && r.lightningTotal == 250 && r.lightningCount == 250);   // the first packet as it is
        pkt(253);  assert(r.lightningTotal == 253);
        pkt(253);  assert(r.lightningTotal == 253);
        pkt(2);    assert(r.lightningTotal == 258 && r.lightningCount == 2);                          // 253 -> 2: +5 past the wrap
        pkt(2);    assert(r.lightningTotal == 258);
        pkt(200);  assert(r.lightningTotal == 258 && r.lightningCount == 200);                         // jump > 50: sensor reset, new baseline
        pkt(201);  assert(r.lightningTotal == 259);
    }
    // HCHO / VOC (11) and unknown types: no values
    for (uint8_t t : {11, 6, 7, 14}) {
        Sensor s; s.s_type = t; s.voc.hcho_ppb = 20; s.voc.voc_level = 3;
        RfSensorReading r; RfValues v;
        assert(!rfBresserMap(s, r, v) && v.ok == 0 && v.extra == 0);
    }
    std::puts("bresser_map ok");
    return 0;
}
