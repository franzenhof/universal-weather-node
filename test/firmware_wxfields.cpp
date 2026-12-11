// The requests of the weather networks built from the values of their fields (src/wx_fields.cpp): with the default mapping, and
// the values the old reading held, every request equals the golden fixture of test/fixtures/wx_requests byte for byte.
#include "wx_golden.h"
#include "wx_fields.h"
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

// The value each field id had in the old reading / extra values of a scenario (metric, what the references deliver).
static std::map<std::string, float> valuesOf(const WxScenario& s)
{
    std::map<std::string, float> m;
    const WxReading& r = s.r;
    const ExtraValues& x = s.x;
    if (r.hasBme) m["temp"] = r.tempC;
    if (r.hasHum) m["hum"] = r.humidity;
    if (r.hasPress) m["press"] = r.pressureHpa;
    if (r.hasWind) { m["wind"] = r.windMs(); m["gust"] = r.gustKmh / WX_MS_TO_KMH; if (r.hasDir) m["dir"] = (float)r.dirDeg; }
    if (r.hasRain) { m["rain_day"] = r.dailyRainMm; m["rain_1h"] = r.rain1hMm; m["rain_rate"] = r.rainRateMmH; m["rain_24h"] = s.rain24h; }
    if (r.hasUv) m["uv"] = r.uvIndex;
    if (r.hasLux) m["lux"] = r.lux;
    if (r.hasSolar) m["solar"] = r.solarWm2;
    if (r.hasSunshine) m["sunshine"] = r.sunshineHours * 3600.0f;
    if (r.hasTendency) m["tendency"] = r.pressDelta3hHpa;
    if (x.hasIndoorTemp) m["indoor_temp"] = x.indoorTempC;
    if (x.hasIndoorHum) m["indoor_hum"] = x.indoorHum;
    for (int i = 0; i < 4; i++) {
        const std::string n = std::to_string(i + 1);
        if (x.hasSoil[i]) m["soil_temp" + n] = x.soilTempC[i];
        if (x.hasHum[i]) m["hum" + n] = x.hum[i];
        if (x.hasMoist[i]) m["moist" + n] = x.moistPct[i];
        if (i < 2 && x.hasLeaf[i]) m["leaf" + n] = x.leafPct[i];
    }
    if (x.hasPm1) m["pm1"] = x.pm1;
    if (x.hasPm25) m["pm25"] = x.pm25;
    if (x.hasPm10) m["pm10"] = x.pm10;
    if (x.hasSnow) m["snow"] = x.snowCm;
    // the Ecowitt-only fields (firmware_wxrequests.cpp wxEcowittFrom)
    if (r.hasPress) m["press_abs"] = r.pressureHpa - 8.5f;
    if (r.hasWind) m["gust_max"] = r.gustKmh / WX_MS_TO_KMH + 1.0f;
    if (r.hasRain) { m["rain_event"] = r.dailyRainMm; m["rain_week"] = 10.5f; m["rain_month"] = 40.25f; m["rain_year"] = 600.0f; }
    return m;
}

int main()
{
    for (int sc = 0; sc < 2; sc++) {
        WxScenario s;
        if (sc == 0) wxScenarioA(s); else wxScenarioB(s);
        const std::map<std::string, float> vals = valuesOf(s);
        std::ifstream f(std::string("test/fixtures/wx_requests/") + s.name + ".txt");
        assert(f);
        std::vector<std::string> lines;
        for (std::string l; std::getline(f, l);) lines.push_back(l);
        assert(lines.size() == 9);
        const int order[] = { OFT_AWEKAS, OFT_WU, OFT_WNETPRO, OFT_WCLOUD, OFT_WINDY, OFT_OSEM, OFT_WOW, OFT_CWOP, OFT_ECOWITT1 };
        for (int k = 0; k < 9; k++) {
            const int t = order[k];
            const OfTable tab = ofFields(t);
            WxFieldVals fv;
            for (int i = 0; i < tab.n; i++) {
                const std::map<std::string, float>::const_iterator it = vals.find(tab.f[i].id);
                if (it != vals.end()) { fv.has[i] = true; fv.v[i] = it->second; }
            }
            WxReading r;
            ExtraValues x;
            float rain24;
            wxFillReading(t, fv, r, x, rain24);
            EcowittObs e;
            wxEcowittFixed(e, wxGoldenClock());
            wxFillEcowitt(t, fv, e);
            const std::string got = wxRequestLine(t, r, s.c, x, rain24, e);
            if (got != lines[k]) { fprintf(stderr, "%s target %d differs\n--- expected\n%s\n--- got\n%s\n", s.name, t, lines[k].c_str(), got.c_str()); abort(); }
        }
    }
    {   // a missing gust is sent as the wind speed; a missing wind leaves wind, gust and direction out
        WxScenario s; wxScenarioA(s);
        WxFieldVals fv;
        const int w = ofFieldIndex(OFT_WU, "wind"), d = ofFieldIndex(OFT_WU, "dir");
        fv.has[w] = true; fv.v[w] = 2.0f; fv.has[d] = true; fv.v[d] = 359.6f;
        WxReading r; ExtraValues x; float r24;
        wxFillReading(OFT_WU, fv, r, x, r24);
        assert(r.hasWind && r.windKmh == r.gustKmh && r.hasDir && r.dirDeg == 360 && !r.hasBme && !r.hasRain);
        fv.has[w] = false;
        wxFillReading(OFT_WU, fv, r, x, r24);
        assert(!r.hasWind && !r.hasDir);
    }
    puts("wx fields ok");
    return 0;
}
