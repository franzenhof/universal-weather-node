#pragma once
// Snapshot of the derived values (derived.h) from the current measurements,
// the in-RAM history (trends, rolling rain sums) and the daily bookkeeping
// (wx_upload.cpp) - shared by JSON/MQTT, Home Assistant, the status page,
// the dashboard and the weather-network uploads. Base units throughout.
#include "derived.h"
#include "wx_upload.h"

struct DerivedNow {
    bool  dewValid = false;       float dewPointC = 0;
    bool  vpdValid = false;       float vpdKpa = 0;      // vapour pressure deficit (temperature + humidity)
    bool  feelsValid = false;     float feelsLikeC = 0;
    bool  windChill = false;      // feelsLike is the wind chill
    bool  heatIndex = false;      // feelsLike is the heat index
    bool  cloudValid = false;     float cloudBaseM = 0;
    bool  absHumValid = false;    float absHumGm3 = 0;   // absolute humidity, g/m3
    bool  et0Valid = false;       float et0MmH = 0;      // reference evapotranspiration now, mm/h (FAO-56 hourly)
    bool  et0DayValid = false;    float et0DayMm = 0;    // today's sum of it (derivedEt0Cycle; the clock known)
    const char* windDirText = nullptr;
    bool  pressTrendValid = false; float pressDelta3hHpa = 0;
    PressureTendency tendency = PT_STEADY;
    const char* weatherTrend = nullptr;
    bool  tempTrendValid = false; float tempDelta1hC = 0;
    bool  rainValid = false;      float rain1hMm = 0, rain24hMm = 0;
    bool  sunValid = false;       // a light source is selected (sunshine duration)
    bool  warnValid = false;      uint8_t warnings = 0;
    bool  wind10Valid = false;    // daily.wind10 belongs to an active wind source (gust, direction: their own flags there)
    int   beaufort = 0;           // of the 10-min mean (while wind10Valid)
    bool  windRunValid = false;   // daily.windRunTodayM (wind source active, day known)
    WxDailyStats daily;
};

// windMs/dirDeg: the wind values of the caller's path (or the base cycle).
void derivedNow(DerivedNow& d, float windMs, int dirDeg);

// The end of a measurement cycle (main loop, after the station values): station.et0_rate with the base cycle's wind into
// today's sum (derived.h et0DayAdd). ymd = the local date (yyyymmdd, 0 = clock unknown), elapsedMs = the cycle's length.
// The sum lives in RAM: a restart starts the day at 0.
void derivedEt0Cycle(int32_t ymd, uint32_t elapsedMs);
