#include "ph_live.h"
#include "config.h"
#include "air_chips.h"
#include "board_sensors.h"
#include "globals.h"
#include "sources.h"
#include "sensors.h"
#include "rf_sensors.h"
#include "board_io.h"
#include "time_sync.h"
#include "series.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void phLiveInit(PhLive& l, const WindStats* w10, bool liveScalars)
{
    l = PhLive();
    l.live = liveScalars ? srcLive() : gSrc;   // display: newest per packet; else the cycle snapshot
    if (w10) {
        l.windValid = w10->valid && srcActive(SG_WIND);
        l.windMs = w10->meanMs; l.gustMs = w10->gustMs; l.dirDeg = w10->dirValid ? w10->dirDeg : windDirection;
    } else {
        l.windValid = srcActive(SG_WIND) && windCycleValid;
        l.windMs = windSpeedMs; l.gustMs = windGustMs; l.dirDeg = windDirection;
    }
    derivedNow(l.d, l.windMs, l.dirDeg);
    int64_t e;
    if (epochNow(e)) {
        time_t t = (time_t)e;
        struct tm u, lt;
        gmtime_r(&t, &u);
        localTimeOf(t, lt);
        strftime(l.timeUtc, sizeof(l.timeUtc), "%Y-%m-%d %H:%M:%S", &u);
        strftime(l.timeLocal, sizeof(l.timeLocal), "%Y-%m-%d %H:%M:%S", &lt);
        snprintf(l.epoch, sizeof(l.epoch), "%lld", (long long)e);
    }
}

namespace {
bool num(PhValue& o, PhKind k, float v, int dec = -1) { o.kind = k; o.v = v; o.decimals = (int8_t)dec; return true; }
bool text(PhValue& o, const char* s) { if (!s || !*s) return false; o.kind = PK_TEXT; o.text = s; return true; }

bool rfLookup(int i, const char* f, PhValue& o)
{
    if (i < 0 || !gRfSensors[i].used) return false;
    const RfSensorReading& r = gRfSensors[i];
    if (!strcmp(f, "batt")) return num(o, PK_PLAIN, r.batteryOk ? 1 : 0);
    if (!strcmp(f, "temp")) return r.hasTemp && srcRfValueFresh(i, "temp") && num(o, PK_TEMP, r.tempC);
    if (!strcmp(f, "hum"))  return r.hasHumidity && srcRfValueFresh(i, "humidity") && num(o, PK_PLAIN, r.humidity);
    const bool w = r.hasWind && srcRfValueFresh(i, "wind");
    if (!strcmp(f, "wind")) return w && num(o, PK_SPEED, r.windAvgMs);
    if (!strcmp(f, "gust")) return w && num(o, PK_SPEED, r.windGustMs);
    if (!strcmp(f, "dir"))  return w && num(o, PK_PLAIN, r.windDirDeg);
    if (!strcmp(f, "rain")) return r.hasRain && srcRfValueFresh(i, "rain") && num(o, PK_RAIN, rfRainTotalOut(r));
    if (!strcmp(f, "uv"))   return r.hasUv && srcRfValueFresh(i, "uv") && num(o, PK_PLAIN, r.uvIndex, 1);
    if (!strcmp(f, "lux"))  return r.hasLight && srcRfValueFresh(i, "light") && num(o, PK_PLAIN, r.lightLux);
    if (!strcmp(f, "press")) return r.hasPressure && srcRfValueFresh(i, "pressure") && num(o, PK_PRESS, r.pressureHpa);
    // values the sensor sends on its own (no per-value timestamp): fresh = its last packet of any kind
    const bool any = srcRfValueFresh(i, "any");
    if (!strcmp(f, "moist")) return r.hasMoisture && any && num(o, PK_PLAIN, r.moisturePct);
    if (!strcmp(f, "leaf"))  return r.hasLeafWetness && any && num(o, PK_PLAIN, r.leafWetnessPct);
    if (!strcmp(f, "pm1"))   return r.hasPm1 && any && num(o, PK_PLAIN, r.pm1, 1);
    if (!strcmp(f, "pm25"))  return r.hasPm25 && any && num(o, PK_PLAIN, r.pm25, 1);
    if (!strcmp(f, "pm10"))  return r.hasPm10 && any && num(o, PK_PLAIN, r.pm10, 1);
    if (!strcmp(f, "co2"))   return r.hasCo2 && any && num(o, PK_PLAIN, r.co2Ppm, 0);
    if (!strcmp(f, "dist"))  return r.hasDistance && any && num(o, PK_PLAIN, r.distanceMm, 0);
    return false;
}
// A board sensor's (board_sensors.h): "<probe id>_temp", "<chip id>_temp / _hum / _press / _lux"
// (the values the chip delivers as the board's air sensor). false = no such name.
bool boardLookup(const char* n, PhValue& o, bool& known)
{
    known = false;
    char id[BS_ID_MAX + 1];
    const char* f = nullptr;
    for (int s = 0; s < BS_PROBES; s++) {
        if (!gCfg.probeRom[s]) continue;
        bsProbeId(gCfg.probeId[s], s, id, sizeof(id));
        if (!bsNameMatch(n, id, &f)) continue;
        known = true;
        float t;
        return !strcmp(f, "temp") && boardProbeTempC(s, t) && num(o, PK_TEMP, t);
    }
    AirMask mask = 0; uint8_t a;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) if (sensorsAirChip((AirChip)i, a)) mask |= airBit((AirChip)i);
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        if (!(mask & airBit((AirChip)i))) continue;
        bsChipId(gCfg.chipId[i], airChipName((AirChip)i), id, sizeof(id));
        if (!bsNameMatch(n, id, &f)) continue;
        known = true;
        if (airThChip(mask) == i && boardThPresent) {
            if (!strcmp(f, "temp")) return num(o, PK_TEMP, boardTempC);
            if (!strcmp(f, "hum"))  return num(o, PK_PLAIN, boardHumidity);
        }
        if (airPressChip(mask) == i && boardPressPresent && !strcmp(f, "press")) return num(o, PK_PRESS, boardPressAbs);
        if (airLightChip(mask) == i && boardLightPresent && !strcmp(f, "lux"))   return num(o, PK_PLAIN, boardLux);
        return false;
    }
    return false;
}
} // namespace

int phBoardNames(char names[][BS_ID_MAX + 8], int max)
{
    int n = 0;
    char id[BS_ID_MAX + 1];
    for (int s = 0; s < BS_PROBES && n < max; s++) {
        if (!gCfg.probeRom[s]) continue;
        bsProbeId(gCfg.probeId[s], s, id, sizeof(id));
        snprintf(names[n++], BS_ID_MAX + 8, "%s_temp", id);
    }
    AirMask mask = 0; uint8_t a;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) if (sensorsAirChip((AirChip)i, a)) mask |= airBit((AirChip)i);
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        if (!(mask & airBit((AirChip)i))) continue;
        bsChipId(gCfg.chipId[i], airChipName((AirChip)i), id, sizeof(id));
        const bool th = airThChip(mask) == i, p = airPressChip(mask) == i, l = airLightChip(mask) == i;
        if (th && n < max) snprintf(names[n++], BS_ID_MAX + 8, "%s_temp", id);
        if (th && n < max) snprintf(names[n++], BS_ID_MAX + 8, "%s_hum", id);
        if (p && n < max)  snprintf(names[n++], BS_ID_MAX + 8, "%s_press", id);
        if (l && n < max)  snprintf(names[n++], BS_ID_MAX + 8, "%s_lux", id);
    }
    return n;
}

bool phLiveLookup(const char* n, PhValue& o, void* ctx)
{
    const PhLive& l = *static_cast<const PhLive*>(ctx);
    const DerivedNow& d = l.d;
    {   // a custom series (series.h): "series_3" = slot 3; checked first, "series" is no custom ID
        const int slot = seriesPlaceholderSlot(n);
        if (slot >= 0) return seriesPlaceholder(slot, o);
    }
    {   // a board sensor's (custom IDs never collide with a ★ sensor's or a built-in name)
        bool known;
        const bool ok = boardLookup(n, o, known);
        if (known) return ok;
    }
    {   // a wireless sensor's: "@L3F9A2C_temp", "<key>_temp", "rf17000008_temp", "rf3_temp"
        // (keys never equal a built-in name or its start, lsCustomIdProblem())
        const char* field = nullptr;
        const int i = rfIndexOfPlaceholder(n, &field);
        if (field) return i >= 0 && rfLookup(i, field, o);
    }
    if (!strcmp(n, "temp"))      return l.live.tempValid && num(o, PK_TEMP, l.live.tempC);
    if (!strcmp(n, "hum"))       return l.live.tempValid && l.live.humValid && num(o, PK_PLAIN, l.live.humidity);
    if (!strcmp(n, "dew"))       return d.dewValid && num(o, PK_TEMP, d.dewPointC);
    if (!strcmp(n, "feels"))     return d.feelsValid && num(o, PK_TEMP, d.feelsLikeC);
    if (!strcmp(n, "qnh"))       return l.live.pressValid && num(o, PK_PRESS, l.live.pressSeaHpa);
    if (!strcmp(n, "press"))     return l.live.pressValid && num(o, PK_PRESS, l.live.pressAbsHpa);
    if (!strcmp(n, "ptend3h"))   return d.pressTrendValid && num(o, PK_PRESS, d.pressDelta3hHpa);
    if (!strcmp(n, "wind"))      return l.windValid && num(o, PK_SPEED, l.windMs);
    if (!strcmp(n, "gust"))      return l.windValid && num(o, PK_SPEED, l.gustMs);
    if (!strcmp(n, "dir"))       return l.windValid && num(o, PK_PLAIN, l.dirDeg);
    if (!strcmp(n, "wind_10m"))  return d.wind10Valid && num(o, PK_SPEED, d.daily.wind10.meanMs);
    if (!strcmp(n, "gust_10m"))  return d.wind10Valid && num(o, PK_SPEED, d.daily.wind10.gustMs);
    if (!strcmp(n, "dir_10m"))   return d.wind10Valid && d.daily.wind10.dirValid && num(o, PK_PLAIN, d.daily.wind10.dirDeg, 0);
    if (!strcmp(n, "bft"))       return d.wind10Valid && num(o, PK_PLAIN, d.beaufort, 0);
    if (!strcmp(n, "windrun_day")) return d.windRunValid && num(o, PK_PLAIN, d.daily.windRunTodayM / 1000.0f, 1);   // km
    const bool rain = srcActive(SG_RAIN);
    if (!strcmp(n, "rain_day"))  return rain && d.daily.valid && num(o, PK_RAIN, d.daily.rainTodayMm);
    if (!strcmp(n, "rain_1h"))   return rain && d.rainValid && num(o, PK_RAIN, d.rain1hMm);
    if (!strcmp(n, "rain_24h"))  return rain && d.rainValid && num(o, PK_RAIN, d.rain24hMm);
    if (!strcmp(n, "rain_event")) return rain && d.rainValid && num(o, PK_RAIN, d.daily.rainEventValid ? d.daily.rainEventMm : 0.0f);
    if (!strcmp(n, "rain_rate")) return rain && num(o, PK_RATE, rainRateMmH);
    if (!strcmp(n, "uv")) {
        if (l.live.uvRadio) return num(o, PK_PLAIN, l.live.uvIndexRadio, 1);
        return l.live.uvBoard && gIo.uvIndexCalibrated && isfinite(gIo.uvIndex) && num(o, PK_PLAIN, gIo.uvIndex, 1);
    }
    if (!strcmp(n, "lux"))       return l.live.lightValid && num(o, PK_PLAIN, l.live.lightLux);
    if (!strcmp(n, "solar")) {
        const int li = srcResolve(SG_LIGHT);
        return li >= 0 && gRfSensors[li].hasSolar && num(o, PK_PLAIN, gRfSensors[li].solarWm2);
    }
    // board I2C values (sensors.h I2cExtra)
    if (!strcmp(n, "sky"))   return gI2c.skyOk && num(o, PK_TEMP, gI2c.skyC);
    if (!strcmp(n, "cloud")) return gI2c.skyOk && num(o, PK_PLAIN, gI2c.cloudPct, 0);
    if (!strcmp(n, "co2"))   return gI2c.co2Ok && num(o, PK_PLAIN, gI2c.co2Ppm, 0);
    if (!strcmp(n, "volt"))  return gI2c.powerOk && num(o, PK_PLAIN, gI2c.busV, 2);
    if (!strcmp(n, "amps"))  return gI2c.powerOk && num(o, PK_PLAIN, gI2c.currentA, 3);
    if (!strcmp(n, "watts")) return gI2c.powerOk && num(o, PK_PLAIN, gI2c.powerW, 1);
    if (n[0] == 'a' && n[1] == 'i' && n[2] == 'n' && n[3] >= '1' && n[3] <= '4' && !n[4]) {
        const int ch = n[3] - '1';
        return gI2c.ainOk[ch] && num(o, PK_PLAIN, gI2c.ain[ch], 2);
    }
    if (!strcmp(n, "time_utc"))   return text(o, l.timeUtc);
    if (!strcmp(n, "time_local")) return text(o, l.timeLocal);
    if (!strcmp(n, "epoch"))      return text(o, l.epoch);
    if (!strcmp(n, "station"))    return text(o, gCfg.deviceName);
    if (!strcmp(n, "lat"))        return text(o, gCfg.latitude);
    if (!strcmp(n, "lon"))        return text(o, gCfg.longitude);
    return false;
}

const char* const PH_LIVE_NAMES[] = {
    "temp", "hum", "dew", "feels", "qnh", "press", "ptend3h", "wind", "gust", "dir",
    "wind_10m", "gust_10m", "dir_10m", "bft", "windrun_day",
    "rain_day", "rain_1h", "rain_24h", "rain_event", "rain_rate", "uv", "lux", "solar",
    "sky", "cloud", "co2", "volt", "amps", "watts", "ain1", "ain2", "ain3", "ain4",
    "time_local", "time_utc", "epoch", "station", "lat", "lon",
};
const int PH_LIVE_NAME_COUNT = sizeof(PH_LIVE_NAMES) / sizeof(PH_LIVE_NAMES[0]);
const char* const PH_RF_FIELDS[] = { "temp", "hum", "press", "wind", "gust", "dir", "rain", "uv", "lux", "batt",
                                            "moist", "leaf", "pm1", "pm25", "pm10", "co2", "dist" };
const int PH_RF_FIELD_COUNT = sizeof(PH_RF_FIELDS) / sizeof(PH_RF_FIELDS[0]);

bool phSensorValue(const char* n, float& v)
{
    PhValue o;
    bool known;
    const bool ok = boardLookup(n, o, known);
    if (known) { v = ok ? o.v : NAN; return true; }
    const char* field = nullptr;
    const int i = rfIndexOfPlaceholder(n, &field);
    if (!field) return false;
    bool fieldKnown = false;
    for (int k = 0; k < PH_RF_FIELD_COUNT; k++) fieldKnown |= !strcmp(field, PH_RF_FIELDS[k]);
    if (!fieldKnown) return false;
    v = i >= 0 && rfLookup(i, field, o) ? o.v : NAN;
    return true;
}
