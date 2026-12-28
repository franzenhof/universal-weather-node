#include "wx_fields.h"
#include <math.h>
#include <string.h>

namespace {

struct Get {
    int target;
    const WxFieldVals& f;
    bool operator()(const char* id, float& v) const
    {
        const int i = ofFieldIndex(target, id);
        if (i < 0 || i >= OF_FIELDS_MAX || !f.has[i]) return false;
        v = f.v[i];
        return true;
    }
};

// The extra values (the fields the old slots stood for).
void fillExtra(const Get& g, ExtraValues& x)
{
    x.hasIndoorTemp = g("indoor_temp", x.indoorTempC);
    x.hasIndoorHum = g("indoor_hum", x.indoorHum);
    static const char* const xtemp[4] = { "xtemp1", "xtemp2", "xtemp3", "xtemp4" };
    static const char* const soil[4] = { "soil_temp1", "soil_temp2", "soil_temp3", "soil_temp4" };
    static const char* const hum[4] = { "hum1", "hum2", "hum3", "hum4" };
    static const char* const moist[4] = { "moist1", "moist2", "moist3", "moist4" };
    for (int i = 0; i < 4; i++) {
        x.hasXtemp[i] = g(xtemp[i], x.xtempC[i]);
        x.hasSoil[i] = g(soil[i], x.soilTempC[i]);
        x.hasHum[i] = g(hum[i], x.hum[i]);
        x.hasMoist[i] = g(moist[i], x.moistPct[i]);
    }
    x.hasLeaf[0] = g("leaf1", x.leafPct[0]);
    x.hasLeaf[1] = g("leaf2", x.leafPct[1]);
    x.hasPm1 = g("pm1", x.pm1);
    x.hasPm25 = g("pm25", x.pm25);
    x.hasPm10 = g("pm10", x.pm10);
    x.hasSnow = g("snow", x.snowCm);
    x.hasGrass = g("grass_temp", x.grassTempC);
}

} // namespace

void wxFillReading(int target, const WxFieldVals& f, WxReading& r, ExtraValues& x, float& rain24hMm)
{
    r = WxReading();
    x = ExtraValues();
    rain24hMm = 0;
    const Get g = { target, f };
    float v;
    r.hasBme = g("temp", r.tempC);
    r.hasHum = g("hum", r.humidity);
    r.hasDew = g("dew", r.dewC);
    r.hasPress = g("press", r.pressureHpa);
    if (g("wind", v)) {
        r.hasWind = true;
        r.windKmh = v * WX_MS_TO_KMH;
        r.hasGust = g("gust", v);   // no gust stays no gust: the mean wind is never sent in its place
        if (r.hasGust) r.gustKmh = v * WX_MS_TO_KMH;
        if (g("dir", v)) { r.hasDir = true; r.dirDeg = (int)lroundf(v); }
    }
    r.hasRainDay = g("rain_day", r.dailyRainMm);
    r.hasRain1h = g("rain_1h", r.rain1hMm);
    r.hasRainRate = g("rain_rate", r.rainRateMmH);
    r.hasRain24h = g("rain_24h", rain24hMm);
    r.hasRainWeek = g("rain_week", r.rainWeekMm);
    r.hasRainMonth = g("rain_month", r.rainMonthMm);
    r.hasRainYear = g("rain_year", r.rainYearMm);
    r.hasUv = g("uv", r.uvIndex);
    r.hasLux = g("lux", r.lux);
    r.hasSolar = g("solar", r.solarWm2);
    if (g("sunshine", v)) { r.hasSunshine = true; r.sunshineHours = v / 3600.0f; }   // the station row counts seconds
    r.hasTendency = g("tendency", r.pressDelta3hHpa);
    fillExtra(g, x);
}

void wxFillEcowitt(int target, const WxFieldVals& f, EcowittObs& o)
{
    const Get g = { target, f };
    o.hasTemp = g("temp", o.tempC);
    o.hasHum = g("hum", o.humidity);
    o.hasRel = g("press", o.qnhHpa);
    o.hasAbs = g("press_abs", o.pressAbsHpa);
    o.hasWind = g("wind", o.windMs) && g("gust", o.gustMs);
    float dir;
    if (o.hasWind && g("dir", dir)) { o.hasDir = true; o.dirDeg = (int)lroundf(dir) % 360; }
    o.hasRain = g("rain_rate", o.rainRateMmH) && g("rain_1h", o.rain1hMm) && g("rain_event", o.rainEventMm) && g("rain_day", o.rainDayMm);
    o.hasPeriods = o.hasRain && g("rain_week", o.rainWeekMm) && g("rain_month", o.rainMonthMm) && g("rain_year", o.rainYearMm);
    o.hasUv = g("uv", o.uv);
    o.hasSolar = g("solar", o.solarWm2);
    o.hasGustMax = o.hasWind && g("gust_max", o.gustMaxMs);
    fillExtra(g, o.x);
}

void wxFillCmx(int target, const WxFieldVals& f, CmxObs& o)
{
    const Get g = { target, f };
    o.hasTemp = g("temp", o.tempC);
    o.hasHum = g("hum", o.humidity);
    o.hasDew = g("dew", o.dewC);
    o.hasQnh = g("press", o.qnhHpa);
    o.hasAbs = g("press_abs", o.pressAbsHpa);
    o.hasWind = g("wind", o.windMs) && g("gust", o.gustMs);   // CumulusMX refuses a wind without the gust
    float dir;
    if (o.hasWind && g("dir", dir)) { o.hasDir = true; o.dirDeg = (int)lroundf(dir) % 360; }
    o.hasRainTotal = g("rain_total", o.rainTotalMm);
    o.hasRainRate = g("rain_rate", o.rainRateMmH);
    o.hasUv = g("uv", o.uv);
    o.hasSolar = g("solar", o.solarWm2);
    fillExtra(g, o.x);
}
