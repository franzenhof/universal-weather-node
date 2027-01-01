// The requests of the weather networks built from the values of their fields (src/wx_fields.cpp): with the default mapping, and
// the values the old reading held, every request equals the golden fixture of test/fixtures/wx_requests byte for byte.
#include "wx_golden.h"
#include "wx_fields.h"
#include "awekas.h"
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
    if (r.hasDew) m["dew"] = r.dewC;
    if (r.hasPress) m["press"] = r.pressureHpa;
    if (r.hasWind) { m["wind"] = r.windMs(); if (r.hasGust) m["gust"] = r.gustKmh / WX_MS_TO_KMH; if (r.hasDir) m["dir"] = (float)r.dirDeg; }
    if (r.hasRainDay) { m["rain_day"] = r.dailyRainMm; m["rain_1h"] = r.rain1hMm; m["rain_rate"] = r.rainRateMmH; m["rain_24h"] = s.rain24h; }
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
    if (x.hasGrass) m["grass_temp"] = x.grassTempC;
    // the Ecowitt-only fields (firmware_wxrequests.cpp wxEcowittFrom)
    if (r.hasPress) m["press_abs"] = r.pressureHpa - 8.5f;
    if (r.hasWind) m["gust_max"] = r.gustKmh / WX_MS_TO_KMH + 1.0f;
    if (r.hasRainDay) { m["rain_event"] = r.dailyRainMm; m["rain_week"] = 10.5f; m["rain_month"] = 40.25f; m["rain_year"] = 600.0f; }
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
        assert(lines.size() == 10);
        const int order[] = { OFT_AWEKAS, OFT_WU, OFT_WNETPRO, OFT_WCLOUD, OFT_WINDY, OFT_OSEM, OFT_WOW, OFT_CWOP, OFT_ECOWITT1, OFT_HWA };
        for (int k = 0; k < 10; k++) {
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
            r.luxFromSolar = s.r.luxFromSolar;   // set by the upload task from the light source (wx_upload.cpp), as the scenario has it
            EcowittObs e;
            const WxClock clock = wxGoldenClock();   // e keeps a pointer into it
            wxEcowittFixed(e, clock);
            wxFillEcowitt(t, fv, e);
            const std::string got = wxRequestLine(t, r, s.c, x, rain24, e);
            if (got != lines[k]) { fprintf(stderr, "%s target %d differs\n--- expected\n%s\n--- got\n%s\n", s.name, t, lines[k].c_str(), got.c_str()); abort(); }
        }
    }
    {   // a missing gust is left out (no mean-wind substitute); a missing wind leaves wind, gust and direction out
        WxScenario s; wxScenarioA(s);
        WxFieldVals fv;
        const int w = ofFieldIndex(OFT_WU, "wind"), d = ofFieldIndex(OFT_WU, "dir");
        fv.has[w] = true; fv.v[w] = 2.0f; fv.has[d] = true; fv.v[d] = 359.6f;
        WxReading r; ExtraValues x; float r24;
        wxFillReading(OFT_WU, fv, r, x, r24);
        assert(r.hasWind && !r.hasGust && r.hasDir && r.dirDeg == 360 && !r.hasBme && !r.hasRainDay && !r.hasRain1h && !r.hasRainRate);
        const WxClock clk = wxGoldenClock();
        assert(wxWuStyleUrl("u", r, s.c, x, clk).find("windgust") == std::string::npos);
        assert(wxWuStyleUrl("u", r, s.c, x, clk).find("windspeedmph") != std::string::npos);
        assert(wxWcloudUrl(r, s.c, x, clk).find("wspdhi") == std::string::npos);
        assert(wxWindyUrl(r, s.c, "4").find("gust=") == std::string::npos);
        fv.has[w] = false;
        wxFillReading(OFT_WU, fv, r, x, r24);
        assert(!r.hasWind && !r.hasDir);
    }
    {   // one has-flag per rain field: each network leaves a missing rain field out (never 0)
        WxScenario s; wxScenarioA(s);
        const WxClock clk = wxGoldenClock();
        const int tg[] = { OFT_WU, OFT_WCLOUD, OFT_HWA, OFT_AWEKAS, OFT_OSEM, OFT_WOW, OFT_CWOP };
        for (int t : tg) {
            WxFieldVals fv;
            const int d = ofFieldIndex(t, "rain_day");
            assert(d >= 0);
            fv.has[d] = true; fv.v[d] = 4.8f;          // only today's rain: no 1 h, no rate, no 24 h
            WxReading r; ExtraValues x; float r24;
            wxFillReading(t, fv, r, x, r24);
            assert(r.hasRainDay && !r.hasRain1h && !r.hasRainRate && !r.hasRain24h);
            std::string u;
            char b[400];
            switch (t) {
                case OFT_WU: u = wxWuStyleUrl("u", r, s.c, x, clk); assert(u.find("dailyrainin=") != std::string::npos && u.find("&rainin=") == std::string::npos); break;
                case OFT_HWA: u = wxHwaUrl(r, s.c, x, clk, "U"); assert(u.find("dailyrainin=") != std::string::npos && u.find("&rainin=") == std::string::npos); break;
                case OFT_WCLOUD: u = wxWcloudUrl(r, s.c, x, clk); assert(u.find("&rain=") != std::string::npos && u.find("rainrate") == std::string::npos); break;
                case OFT_OSEM: {
                    WxCreds c = s.c; strcpy(c.map, "rain=a1,rainday=b2");
                    u = wxOsemBody(r, c); assert(u.find("b2") != std::string::npos && u.find("a1") == std::string::npos); break;
                }
                case OFT_AWEKAS: {   // positional: fields 8 (day) filled, 22 (rate) empty
                    AwekasData d; d.user = "u"; d.md5Pass = "p"; d.date = "d"; d.time = "t"; d.software = "s"; d.lon = "1"; d.lat = "2";
                    d.hasRain = r.hasRainDay; d.dailyRainMm = r.dailyRainMm; d.hasRainRate = r.hasRainRate;
                    awekasVal(d, b, sizeof b); const std::string v = b;
                    assert(v == "u;p;d;t;;;;4.80;;;;;;en;;;;;;;;;s;1;2");
                    break;
                }
                case OFT_WOW: assert(wowUrl(wxObsFrom(r, r24), "1", "2", "d", "s", b, sizeof b)); assert(std::string(b).find("dailyrainin=0.19") != std::string::npos); break;
                case OFT_CWOP: assert(cwopPacket(wxObsFrom(r, r24), "C", 1.0, 1.0, 1, 1, 1, "", b, sizeof b));
                    assert(std::string(b).find("P019") != std::string::npos && !strstr(b, "r0") && !strstr(b, "p0")); break;
            }
        }
        {   // Windy has only the last hour: its precip is there with the field, absent without it
            WxFieldVals fv; const int h = ofFieldIndex(OFT_WINDY, "rain_1h"); assert(h >= 0);
            WxReading r; ExtraValues x; float r24;
            wxFillReading(OFT_WINDY, fv, r, x, r24);
            assert(wxWindyUrl(r, s.c, "4").find("precip") == std::string::npos);
            fv.has[h] = true; fv.v[h] = 0.0f;           // a measured 0 is a value and is sent
            wxFillReading(OFT_WINDY, fv, r, x, r24);
            assert(wxWindyUrl(r, s.c, "4").find("&precip=0.0") != std::string::npos);
        }
        // only the rate: the day / 1 h fields stay out of the request
        WxFieldVals fv; const int rr = ofFieldIndex(OFT_WCLOUD, "rain_rate"); fv.has[rr] = true; fv.v[rr] = 2.0f;
        WxReading r; ExtraValues x; float r24;
        wxFillReading(OFT_WCLOUD, fv, r, x, r24);
        const std::string u = wxWcloudUrl(r, s.c, x, clk);
        assert(u.find("&rainrate=20") != std::string::npos && u.find("&rain=") == std::string::npos);
    }
    {   // the dew point is the station's (its field, station.dew: inputs / own value), never computed from temp and hum here
        WxScenario s; wxScenarioA(s);
        WxFieldVals fv;
        const int t = ofFieldIndex(OFT_WU, "temp"), h = ofFieldIndex(OFT_WU, "hum"), d = ofFieldIndex(OFT_WU, "dew");
        assert(d >= 0 && !strcmp(ofFields(OFT_WU).f[d].def, "station.dew"));
        fv.has[t] = true; fv.v[t] = 20.0f; fv.has[h] = true; fv.v[h] = 50.0f;
        WxReading r; ExtraValues x; float r24;
        wxFillReading(OFT_WU, fv, r, x, r24);
        const WxClock clk = wxGoldenClock();
        assert(!r.hasDew && wxWuStyleUrl("u", r, s.c, x, clk).find("dewptf") == std::string::npos);
        fv.has[d] = true; fv.v[d] = 1.5f;   // e.g. a sensor that measures it, set as the dew point's own value
        wxFillReading(OFT_WU, fv, r, x, r24);
        assert(wxWuStyleUrl("u", r, s.c, x, clk).find("&dewptf=34.7") != std::string::npos);
        assert(wxWindyUrl(r, s.c, "4").find("&dewpoint=1.5") != std::string::npos);
    }
    {   // the CumulusMX JSON of a slot: fields to document; a wind without gust is left out, the arrays keep the field's number
        const int T = OFT_CMX2;
        WxFieldVals fv;
        auto set = [&](const char* id, float v) { const int i = ofFieldIndex(T, id); assert(i >= 0); fv.has[i] = true; fv.v[i] = v; };
        set("temp", 12.5f); set("wind", 3.0f); set("dir", 359.6f); set("rain_total", 812.5f);
        set("xtemp3", 4.0f); set("soil_temp2", 9.0f);
        CmxObs o;
        wxFillCmx(T, fv, o);
        assert(!o.hasWind && !o.hasDir && o.hasTemp && o.hasRainTotal && !o.hasHum);   // no gust: no wind, no direction
        o.epoch = 1798372800;
        char q[1024];
        assert(cmxJsonBody(o, q, sizeof(q)));
        assert(std::string(q) == "{\"units\":{\"temperature\":\"C\",\"windspeed\":\"ms\",\"rainfall\":\"mm\",\"pressure\":\"hPa\"},\"lastupdated\":1798372800,"
                                 "\"temperature\":{\"outdoor\":12.5},\"rain\":{\"counter\":812.5},"
                                 "\"extratemp\":[{\"index\":3,\"temperature\":4}],\"soiltemp\":[{\"index\":2,\"temperature\":9}]}");
        set("gust", 5.0f);
        wxFillCmx(T, fv, o);
        assert(o.hasWind && o.hasDir && o.dirDeg == 0);                              // 359.6 rounds to 360 = north
        assert(!strcmp(ofFields(T).f[ofFieldIndex(T, "wind")].def, "station.wind.avg10m") && !strcmp(ofFields(T).f[ofFieldIndex(T, "gust")].def, "station.wind.gust10m") &&
               !strcmp(ofFields(T).f[ofFieldIndex(T, "rain_total")].def, "station.rain"));
    }
    puts("wx fields ok");
    return 0;
}
