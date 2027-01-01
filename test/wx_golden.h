#pragma once
// The two scenarios of the golden requests (firmware_wxrequests.cpp, firmware_wxfields.cpp) and one request line per target.
#include "wx_requests.h"
#include "wx_formats.h"
#include "derived.h"
#include "out_fields.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <string>

struct WxScenario {
    const char* name;
    WxReading r;
    WxCreds c;
    ExtraValues x;
    float rain24h;
    EcowittObs e;   // the parts that are no field (passkey, date ...) and the fields the Ecowitt upload has beyond the reading
};

inline WxClock wxGoldenClock()
{
    WxClock t;
    strcpy(t.awekasDate, "07.12.2026"); strcpy(t.awekasTime, "14:05");
    strcpy(t.utc, "2026-12-07 13:05:00"); strcpy(t.wcloud, "20261207 140500");
    return t;
}

inline void wxScenarioA(WxScenario& s)
{
    s.name = "a_full";
    WxReading& r = s.r;
    r.hasWind = true; r.windKmh = 14.4f; r.gustKmh = 27.0f; r.hasGust = true; r.hasDir = true; r.dirDeg = 237;
    r.hasRainDay = r.hasRain1h = r.hasRainRate = r.hasRain24h = true; r.rainRateMmH = 1.2f; r.dailyRainMm = 4.8f; r.rain1hMm = 0.8f;
    r.hasBme = true; r.tempC = 7.46f; r.hasHum = true; r.humidity = 83.4f; r.hasPress = true; r.pressureHpa = 1013.7f;
    r.hasDew = true; r.dewC = dewPointC(7.46f, 83.4f);   // station.dew with its predefined formula (the requests before 4.1.6 computed it)
    r.hasUv = true; r.uvIndex = 2.34f; r.hasLux = true; r.lux = 18234.6f; r.hasSolar = true; r.solarWm2 = 142.5f;
    r.luxFromSolar = true;   // a Davis ISS as the light source: its lux is W/m2 x factor, AWEKAS gets the solar field only
    r.hasSunshine = true; r.sunshineHours = 1.75f; r.hasTendency = true; r.pressDelta3hHpa = -2.4f;
    ExtraValues& x = s.x;
    x.hasIndoorTemp = true; x.indoorTempC = 21.5f; x.hasIndoorHum = true; x.indoorHum = 44.4f;
    for (int i = 0; i < 4; i++) { x.hasSoil[i] = true; x.soilTempC[i] = 8.4f - i; x.hasHum[i] = true; x.hum[i] = 60 + i; x.hasMoist[i] = true; x.moistPct[i] = 30 + i; }
    for (int i = 0; i < 2; i++) { x.hasLeaf[i] = true; x.leafPct[i] = 70.4f - 10 * i; }
    x.hasPm1 = true; x.pm1 = 3; x.hasPm25 = true; x.pm25 = 12.34f; x.hasPm10 = true; x.pm10 = 20.06f;
    x.hasSnow = true; x.snowCm = 12.5f;
    r.hasRainWeek = r.hasRainMonth = r.hasRainYear = true; r.rainWeekMm = 10.5f; r.rainMonthMm = 40.25f; r.rainYearMm = 600.0f;   // HetWeerActueel only
    x.hasGrass = true; x.grassTempC = 6.3f;
    WxCreds& c = s.c;
    memset(&c, 0, sizeof c);
    strcpy(c.id, "IKISSI123"); strcpy(c.key, "s3cret key&1"); strcpy(c.lat, "50.2000"); strcpy(c.lon, "10.1000");
    strcpy(c.map, "temp=aaa111, hum = bbb222,press=ccc333,wind=ddd444,gust=eee555,dir=fff666,rain=ggg777,rainday=hhh888,dew=iii999,uv=jjj000,lux=kkk111,bogus=zzz,novalue=");
    c.intervalSec = 300;
    s.rain24h = 3.2f;
}

inline void wxScenarioB(WxScenario& s)
{
    s.name = "b_sparse";
    WxReading& r = s.r;
    r.hasWind = true; r.windKmh = 0.0f; r.gustKmh = 3.6f; r.hasGust = true;
    r.hasBme = true; r.tempC = -12.04f;
    s.x.hasSoil[0] = true; s.x.soilTempC[0] = -1.2f;
    WxCreds& c = s.c;
    memset(&c, 0, sizeof c);
    strcpy(c.id, "CW1234"); strcpy(c.key, "pw"); strcpy(c.lat, "-33.8688"); strcpy(c.lon, "151.2093");
    strcpy(c.map, "temp=aaa111,wind=ddd444");
    c.intervalSec = 600;
    s.rain24h = 0.0f;
}

// What the Ecowitt upload carries that the reading has not (the fill of wx_upload.cpp customEcowittBody() from the same values):
// the station's identity and the fields only Ecowitt has. The weather values of the reading itself are set by wxEcowittFrom().
// e.dateUtc points into t: t must outlive e (a temporary clock is refused at compile time)
inline void wxEcowittFixed(EcowittObs& e, const WxClock& t)
{
    e.passkey = "0123456789ABCDEF0123456789ABCDEF"; e.stationType = "UWN_4.1.0"; e.model = "UWN"; e.freq = "868M";
    e.dateUtc = t.utc; e.runtimeSec = 86400;
}
void wxEcowittFixed(EcowittObs& e, const WxClock&& t) = delete;
inline void wxEcowittFrom(EcowittObs& e, const WxReading& r, const ExtraValues& x)
{
    e.hasTemp = r.hasBme; e.tempC = r.tempC;
    e.hasHum = r.hasHum; e.humidity = r.humidity;
    e.hasRel = r.hasPress; e.qnhHpa = r.pressureHpa;
    e.hasAbs = r.hasPress; e.pressAbsHpa = r.pressureHpa - 8.5f;
    e.hasWind = r.hasWind; e.windMs = r.windMs(); e.gustMs = r.gustKmh / WX_MS_TO_KMH;
    e.hasDir = r.hasWind && r.hasDir; e.dirDeg = r.dirDeg;
    e.hasGustMax = r.hasWind; e.gustMaxMs = e.gustMs + 1.0f;
    e.hasRain = r.hasRainDay; e.rainRateMmH = r.rainRateMmH; e.rain1hMm = r.rain1hMm; e.rainEventMm = r.dailyRainMm; e.rainDayMm = r.dailyRainMm;
    e.hasPeriods = r.hasRainDay; e.rainWeekMm = 10.5f; e.rainMonthMm = 40.25f; e.rainYearMm = 600.0f;
    e.hasUv = r.hasUv; e.uv = r.uvIndex;
    e.hasSolar = r.hasSolar; e.solarWm2 = r.solarWm2;
    e.x = x;
}

// The request of one target as one line of the fixture ("awekas   <url>").
inline std::string wxRequestLine(int target, const WxReading& r, const WxCreds& c, const ExtraValues& x, float rain24h, const EcowittObs& e)
{
    const WxClock t = wxGoldenClock();
    char b[1400];
    switch (target) {
        case OFT_AWEKAS: return "awekas   " + wxAwekasUrl(r, c, x, t, "5f4dcc3b5aa765d61d8327deb882cf99", "UWN_4.1.0");
        case OFT_WU: return "wu       " + wxWuStyleUrl("https://weatherstation.wunderground.com/weatherstation/updateweatherstation.php", r, c, x, t);
        case OFT_WNETPRO: return "wnetpro  " + wxWuStyleUrl("http://api.wetternetzwerk.pro/weatherstation/updateweatherstation.php", r, c, x, t);
        case OFT_WCLOUD: return "wcloud   " + wxWcloudUrl(r, c, x, t);
        case OFT_WINDY: return "windy    " + wxWindyUrl(r, c, "4.1.0");
        case OFT_OSEM: return "osem     " + wxOsemBody(r, c);
        case OFT_WOW:
            assert(wowUrl(wxObsFrom(r, rain24h), c.id, c.key, t.utc, "universal-weather-node-4.1.0", b, sizeof b));
            return std::string("wow      ") + b;
        case OFT_HWA: return "hwa      " + wxHwaUrl(r, c, x, t, "UWN_4.1.0");
        case OFT_CWOP:
            assert(cwopPacket(wxObsFrom(r, rain24h), c.id, atof(c.lat), atof(c.lon), 7, 13, 5, "UWN", b, sizeof b));
            return std::string("cwop     ") + b;
        default:
            assert(ecowittBody(e, b, sizeof b));
            return std::string("ecowitt  ") + b;
    }
}
