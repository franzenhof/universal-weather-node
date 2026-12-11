#include "derived_now.h"
#include "globals.h"
#include "history.h"
#include "sources.h"
#include "station_table.h"

void derivedNow(DerivedNow& d, float windMs, int dirDeg)
{
    const StationSnap stn = stSnap();
    d = DerivedNow{};
    bool wind = srcActive(SV_WIND);
    if (stn.tempValid) {
        float t = stn.tempC;
        if (stn.humValid) {
            d.dewValid   = true;
            d.dewPointC  = dewPointC(t, stn.humidity);
            d.vpdValid   = true;
            d.vpdKpa     = vpdKpa(t, stn.humidity);
            d.cloudValid = true;
            d.cloudBaseM = cloudBaseM(t, d.dewPointC);
        }
        d.feelsValid = true;
        d.windChill  = wind && windChillApplies(t, windMs);
        d.heatIndex  = !d.windChill && stn.humValid && heatIndexApplies(t, stn.humidity);
        d.feelsLikeC = feelsLikeC(t, stn.humidity, stn.humValid, windMs, wind);
        d.warnValid  = true;
        d.warnings   = weatherWarnings(t, stn.humidity, stn.humValid);
        float t1h;
        if (historyAgo("station.temp", 3600, t1h)) { d.tempTrendValid = true; d.tempDelta1hC = t - t1h; }
    }
    if (wind) d.windDirText = windDirText(dirDeg);
    if (stn.pressValid) {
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
