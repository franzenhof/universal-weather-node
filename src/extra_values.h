#pragma once
// The values of the "extra" fields of the weather networks (indoor temperature / humidity, soil temperature, extra humidity, leaf
// wetness, particulates, snow height, soil moisture) as the request builders take them (wx_requests.h, wx_formats.h, awekas.h).
// Filled from the fields' references (wx_fields.cpp; out_fields.h): which sensor feeds a field is the field's reference since 4.1 -
// the old central assignment (Config::extraSrc, Settings -> Values -> Extra values) is gone and converted at the first start
// (config_migrate.h cmExtraRefs). Pure; host-tested (test/firmware_wxformats.cpp, test/firmware_wxfields.cpp).
#include <stddef.h>
#include <stdint.h>

// All values in metric units, as the sensors deliver them.
struct ExtraValues {
    bool hasIndoorTemp = false;  float indoorTempC = 0;
    bool hasIndoorHum = false;   float indoorHum = 0;
    bool hasXtemp[4] = {};       float xtempC[4] = {};       // extra temperature n (CumulusMX JSON only: "extratemp" index n)
    bool hasSoil[4] = {};        float soilTempC[4] = {};
    bool hasHum[4] = {};         float hum[4] = {};
    bool hasLeaf[2] = {};        float leafPct[2] = {};      // WN35, 0-100 %
    bool hasPm1 = false, hasPm25 = false, hasPm10 = false;
    float pm1 = 0, pm25 = 0, pm10 = 0;                       // ug/m3
    bool hasGrass = false;       float grassTempC = 0;       // HetWeerActueel only (field grass_temp, temp5f)
    bool hasSnow = false;        float snowCm = 0;           // needs Config::extraSnowZeroMm
    bool hasMoist[4] = {};       float moistPct[4] = {};     // WH51 / WH52, % as the sensor sends it - never converted
};

// Snow depth in cm from a laser distance sensor (LDS01) looking down at the ground: (zeroMm - distanceMm) / 10, never below 0.
// false = zeroMm is 0 (the distance without snow is not set): nothing to send.
inline bool extraSnowDepthCm(unsigned zeroMm, unsigned distanceMm, float& cm)
{
    if (!zeroMm) return false;
    cm = distanceMm >= zeroMm ? 0.0f : (float)(zeroMm - distanceMm) / 10.0f;
    return true;
}
