#pragma once
// Bresser sensors that are not weather stations (pool thermometer, soil, leakage,
// particulate matter, lightning, CO2) -> RfSensorReading / RfValues. Pure: no
// radio, no state. A template on the library's sensor_t (rf_sensors.cpp passes
// WeatherSensor::sensor_t; the host test a mirror of the members used), so the
// library header (Arduino, RadioLib) is not needed here.
//
// Traps of the library (WeatherSensorDecoders.cpp):
//  - the soil values `soil.temp_c` / `soil.moisture` share a union with `w`, and the
//    `w.*_ok |=` that follows overwrites them: the temperature is read from `w.temp_c`
//    (TEMP bit of msg_ok) and the moisture from `w.humidity` (index 1-16) here.
//  - msg_ok is 0 for every type but soil / pool / the weather stations.
//  - PM / CO2 / VOC carry `*_init` = value invalid while the sensor warms up.
//  - SENSOR_TYPE_RAIN and SENSOR_TYPE_LIGHTNING are both 9: the decoder tells them apart
//    (the pro rain gauge is remapped to type 0 by the library).
// HCHO / VOC (type 11): no values (table row only).
#include <stdint.h>
#include "rf_sensors.h"

constexpr uint8_t RF_BR_POOL = 3, RF_BR_SOIL = 4, RF_BR_LEAK = 5, RF_BR_PM = 8, RF_BR_LIGHTNING = 9, RF_BR_CO2 = 10,
                  RF_BR_DECODER_LIGHTNING = 0x08;   // = DECODER_LIGHTNING (static_assert in rf_sensors.cpp)

// the library's moisture_map (scale 20/3): soil index 1-16 -> percent
inline bool rfBresserSoilMoisture(uint8_t index, uint8_t& pct)
{
    static const uint8_t MAP[16] = {0, 7, 13, 20, 27, 33, 40, 47, 53, 60, 67, 73, 80, 87, 93, 99};
    if (index < 1 || index > 16) return false;
    pct = MAP[index - 1];
    return true;
}

// true = the type carries values: the packet counts (learned interval, statistics) and r / v hold what is valid
// in it; false = no values (HCHO / VOC, unknown types: table row only)
template <class S>
inline bool rfBresserMap(const S& s, RfSensorReading& r, RfValues& v)
{
    const uint8_t msgTemp = s.msg_ok & RF_VAL_TEMP;
    switch (s.s_type) {
        case RF_BR_POOL:
            if (!msgTemp) return true;   // a packet without a valid temperature
            v.ok = RF_VAL_TEMP;  v.tempC = s.w.temp_c;
            return true;
        case RF_BR_SOIL: {
            if (!msgTemp) return true;   // a packet without a valid temperature
            v.ok = RF_VAL_TEMP;  v.tempC = s.w.temp_c;
            uint8_t pct;
            if (rfBresserSoilMoisture(s.w.humidity, pct)) {
                r.hasMoisture = true;  r.moisturePct = pct;  r.moistureAd = 0xFFFF;   // no raw AD: no two-point calibration
                v.extra |= rfExtraBit(VK_MOIST);
            }
            return true;
        }
        case RF_BR_LEAK:
            r.hasLeak = true;  r.leak = s.leak.alarm;
            return true;
        case RF_BR_PM:
            if (!s.pm.pm_1_0_init)  { r.hasPm1  = true;  r.pm1  = s.pm.pm_1_0;  v.extra |= rfExtraBit(VK_PM1); }
            if (!s.pm.pm_2_5_init)  { r.hasPm25 = true;  r.pm25 = s.pm.pm_2_5;  v.extra |= rfExtraBit(VK_PM25); }
            if (!s.pm.pm_10_init)   { r.hasPm10 = true;  r.pm10 = s.pm.pm_10;   v.extra |= rfExtraBit(VK_PM10); }
            return true;
        case RF_BR_CO2:
            if (s.co2.co2_init) return true;   // warming up
            r.hasCo2 = true;  r.co2Ppm = s.co2.co2_ppm;  v.extra |= rfExtraBit(VK_CO2);
            return true;
        case RF_BR_LIGHTNING:
            if (s.decoder != RF_BR_DECODER_LIGHTNING) return false;
            r.hasLightning   = true;
            r.lightningCount = (uint8_t)s.lgt.strike_count;   // the table counts 8 bit (wrap handled there)
            r.lightningKm    = s.lgt.distance_km;
            rfLightningCountStep(r, r.lightningCount);
            if (s.lgt.distance_km > 0) v.extra |= rfExtraBit(VK_LIGHTNING_KM);   // 0 = no storm front: no distance
            return true;
        default:
            return false;
    }
}
