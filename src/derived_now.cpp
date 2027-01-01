#include "derived_now.h"
#include "globals.h"
#include "history.h"
#include "sources.h"
#include "station_derived.h"
#include "station_table.h"
#include "seqlock.h"
#include <math.h>

namespace {
SeqBox<Et0Day> gEt0Day;   // written by the main loop (derivedEt0Cycle), read by any task
RTC_NOINIT_ATTR Et0DayKept gEt0Kept;   // today's sum across a restart (derived.h)
bool gEt0Restored = false;

DfSource dfSource(const StationSnap& stn, float windMs, bool windOn)
{
    DfSource s;
    s.src = &stn;
    s.windMs = windMs;
    s.windOn = windOn;
    s.solarOn = srcLightSolar(s.solarWm2);
    return s;
}
}

void derivedEt0Cycle(int32_t ymd, uint32_t elapsedMs)
{
    const StationSnap stn = stSnap();
    float rate;
    if (!dfEval(DF_ET0, dfSource(stn, stn.base.windSpeedMs, stn.windOk()), rate)) rate = NAN;
    Et0Day d = gEt0Day.peek();   // the only writer
    if (!gEt0Restored) {   // the first cycle after a start: today's sum from before a restart (a new day resets it below)
        gEt0Restored = true;
        const esp_reset_reason_t why = esp_reset_reason();
        if (why != ESP_RST_POWERON && why != ESP_RST_BROWNOUT) et0DayRestore(gEt0Kept, d);
    }
    et0DayAdd(d, ymd, rate, elapsedMs / 1000.0f);
    et0DayKeep(d, gEt0Kept);
    SeqBox<Et0Day>::Write w(gEt0Day);
    *w = d;
}

void derivedNow(DerivedNow& d, float windMs, int dirDeg)
{
    const StationSnap stn = stSnap();
    d = DerivedNow{};
    bool wind = srcActive(SV_WIND);
    // dew point, VPD, cloud base, feels-like: their formulas (station_derived.h) through the formula engine
    const DfSource src = dfSource(stn, windMs, wind);
    auto eval = [&src](int df, bool& valid, float& out) { float v; valid = dfEval(df, src, v); if (valid) out = v; };
    eval(DF_DEW, d.dewValid, d.dewPointC);
    eval(DF_VPD, d.vpdValid, d.vpdKpa);
    eval(DF_CLOUDBASE, d.cloudValid, d.cloudBaseM);
    eval(DF_FEELS, d.feelsValid, d.feelsLikeC);
    eval(DF_ABSHUM, d.absHumValid, d.absHumGm3);
    eval(DF_ET0, d.et0Valid, d.et0MmH);
    {
        Et0Day e;
        d.et0DayValid = gEt0Day.read(e) && e.has;   // the rate had a value today (the cycle starts a new day at midnight)
        d.et0DayMm = e.mm;
    }
    if (stn.tempValid) {
        float t = stn.tempC;
        float it, ih, iw;   // which of the two the predefined feels-like took, from the inputs it really reads (the status page's label); an own value: none
        if (d.feelsValid && !dfHasOwnValue(DF_FEELS) && dfInputNow(DF_FEELS, 0, src, it)) {
            d.windChill = dfInputNow(DF_FEELS, 2, src, iw) && windChillApplies(it, iw);
            d.heatIndex = !d.windChill && dfInputNow(DF_FEELS, 1, src, ih) && heatIndexApplies(it, ih);
        }
        d.warnValid  = true;
        d.warnings   = weatherWarnings(t, stn.humidity, stn.humValid);
        float t1h;
        if (historyAgo("station.temp", 3600, t1h)) { d.tempTrendValid = true; d.tempDelta1hC = t - t1h; }
    }
    if (wind) d.windDirText = windDirText(dirDeg);
    if (stn.qnhValid) {
        float p3h;
        if (historyAgo("station.qnh", 3 * 3600, p3h)) {
            d.pressTrendValid = true;
            d.pressDelta3hHpa = stn.pressSeaHpa - p3h;
            d.tendency        = pressureTendency(d.pressDelta3hHpa);
            d.weatherTrend    = weatherTrendText(d.pressDelta3hHpa, stn.pressSeaHpa);
        }
    }
    if (srcActive(SV_RAIN)) {
        d.rainValid = true;
        d.rain1hMm  = historySum("station.rain", 3600);
        d.rain24hMm = historySum("station.rain", 24 * 3600);
    }
    d.sunValid = srcActive(SV_LIGHT);
    wxDailyStats(d.daily);
    if (srcActive(SV_WIND)) {
        d.wind10Valid  = d.daily.wind10.valid;
        d.beaufort     = d.wind10Valid ? beaufortFromMs(d.daily.wind10.meanMs) : 0;
        d.windRunValid = d.daily.valid;
    }
}
