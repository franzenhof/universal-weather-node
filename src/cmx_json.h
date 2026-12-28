#pragma once
// The CumulusMX JSON upload (custom upload method "CumulusMX JSON"): one POST (application/json) for the "JSON" station type of
// CumulusMX 4.1 or newer (input HTTP, URL http://<host>:8998/station/json). Metric units, declared in "units"; "lastupdated" is the
// Unix time of the measurement. Each value only when present. The arrays keep the index of their field (extratemp 1-4, soiltemp 1-4,
// soilmoisture 1-4, leafwetness 1-2): an index never moves when a sensor drops out. Pure, host-tested (test/firmware_cmxjson.cpp).
#include <stddef.h>
#include <stdint.h>
#include "extra_values.h"

struct CmxObs {
    int64_t epoch = 0;              // the measurement's Unix time (seconds)
    bool  hasTemp = false, hasHum = false, hasDew = false, hasQnh = false, hasAbs = false;
    float tempC = 0, humidity = 0, dewC = 0, qnhHpa = 0, pressAbsHpa = 0;
    bool  hasWind = false, hasDir = false;     // wind needs speed and gust (CumulusMX refuses it without the gust)
    float windMs = 0, gustMs = 0;
    int   dirDeg = 0;                          // 0-359
    bool  hasRainTotal = false, hasRainRate = false;
    float rainTotalMm = 0, rainRateMmH = 0;    // the running total (an ever-increasing counter), the rate
    bool  hasUv = false, hasSolar = false;
    float uv = 0, solarWm2 = 0;
    ExtraValues x;                  // indoor, extra temperature / humidity n, soil temperature, soil moisture, leaf wetness, PM2.5 / PM10
};
// false = no room in out.
bool cmxJsonBody(const CmxObs& o, char* out, size_t len);
