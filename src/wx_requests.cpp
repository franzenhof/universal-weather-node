#include "wx_requests.h"
#include "text_escape.h"
#include "awekas.h"
#include "derived.h"
#include "psram_json.h"
#include <ArduinoJson.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {

std::string num(float v, int decimals)
{
    char b[48];
    snprintf(b, sizeof b, "%.*f", decimals, (double)v);
    return b;
}

std::string lnum(long v)
{
    char b[24];
    snprintf(b, sizeof b, "%ld", v);
    return b;
}

} // namespace

std::string wxUrlEncode(const char* s)
{
    std::string out;
    out.reserve(strlen(s) * 3);
    urlEncodeAppend(out, s);
    return out;
}

// AWEKAS: one semicolon-separated "val" parameter in a fixed field order; unused positions stay empty. Local date/time, metric
// units, password as MD5 hex. The "more values" the settings assign to sensors follow as further parameters, and output=json asks
// for the JSON reply (awekasReply()).
std::string wxAwekasUrl(const WxReading& r, const WxCreds& c, const ExtraValues& x, const WxClock& t, const char* md5Pass, const char* software)
{
    AwekasData d;
    d.user = c.id;  d.md5Pass = md5Pass;  d.date = t.awekasDate;  d.time = t.awekasTime;
    d.hasTemp = r.hasBme;      d.tempC = r.tempC;
    d.hasHum = r.hasHum;       d.humidity = r.humidity;
    d.hasPress = r.hasPress;   d.pressureHpa = r.pressureHpa;
    d.hasRain = r.hasRainDay;  d.dailyRainMm = r.dailyRainMm;  d.hasRainRate = r.hasRainRate;  d.rainRateMmH = r.rainRateMmH;
    d.hasWind = r.hasWind;     d.windKmh = r.windKmh;  d.hasGust = r.hasWind && r.hasGust;  d.gustKmh = r.gustKmh;  d.dirDeg = r.dirDeg;  d.hasDir = r.hasDir;
    d.hasTendency = r.hasTendency;  d.tendency = awekasTendency(r.pressDelta3hHpa);
    d.hasSolar = r.hasSolar;   d.solarWm2 = r.solarWm2;
    d.hasUv = r.hasUv;         d.uvIndex = r.uvIndex;
    // brightness only from a lux sensor; a Davis "lux" is converted from W/m2 - that one goes to solar instead
    d.hasLux = r.hasLux && !r.luxFromSolar;  d.lux = r.lux;
    d.hasSunshine = r.hasSunshine;  d.sunshineHours = r.sunshineHours;
    d.software = software;
    d.lon = c.lon;  d.lat = c.lat;
    d.hasSnow = x.hasSnow;  d.snowCm = x.snowCm;
    d.hasSoil = x.hasSoil[0];  d.soilTempC = x.soilTempC[0];   // field 21 = soiltemp1
    char v[320], q[384];   // the extra query's worst case: test/firmware_awekas.cpp
    awekasVal(d, v, sizeof(v));
    awekasExtraQuery(x, q, sizeof(q));
    return std::string(WX_AWEKAS_URL) + "?val=" + wxUrlEncode(v) + q;
}

// Weather Underground's PWS Upload Protocol - also spoken by Wetternetzwerk.pro ("CustomServer" option), just with another host.
// Imperial units, UTC timestamp. Expected reply: "success".
std::string wxWuStyleUrl(const char* base, const WxReading& r, const WxCreds& c, const ExtraValues& x, const WxClock& t)
{
    std::string u = base;
    u += "?action=updateraw&ID=";  u += wxUrlEncode(c.id);
    u += "&PASSWORD=";             u += wxUrlEncode(c.key);
    u += "&dateutc=";              u += wxUrlEncode(t.utc);
    if (r.hasRainDay) { u += "&dailyrainin=";  u += num(r.dailyRainMm / WX_IN_TO_MM, 2); }
    if (r.hasRain1h)  { u += "&rainin=";       u += num(r.rain1hMm / WX_IN_TO_MM, 2); }
    if (r.hasBme)   { u += "&tempf=";    u += num(unitCtoF(r.tempC), 1); }
    if (r.hasHum)   { u += "&humidity="; u += num(r.humidity, 0); }
    if (r.hasDew)   { u += "&dewptf=";   u += num(unitCtoF(r.dewC), 1); }
    if (r.hasUv)    { u += "&UV=";       u += num(r.uvIndex, 1); }
    if (r.hasPress) { u += "&baromin=";  u += num(r.pressureHpa / WX_INHG_TO_HPA, 2); }
    if (r.hasWind) {
        u += "&windspeedmph="; u += num(r.windKmh / WX_MPH_TO_KMH, 1);
        if (r.hasGust) { u += "&windgustmph=";  u += num(r.gustKmh / WX_MPH_TO_KMH, 1); }
        if (r.hasDir) { u += "&winddir="; u += lnum(r.dirDeg); }
    }
    char q[384];   // the worst case: test/firmware_wxformats.cpp
    wuExtraQuery(x, q, sizeof(q));
    u += q;
    return u;
}

// HetWeerActueel: https://hwaportal.nl/weatherstation/<ID><PASSWORD>/index.php?ID=..&PASSWORD=..&action=updateraw&... (the WU
// request) and the values the portal takes on top: solarradiation (W/m2), temp5f (grass temperature, degF), weekly / monthly /
// yearly rain (in). software: the softwaretype value ("UWN_<version>").
std::string wxHwaUrl(const WxReading& r, const WxCreds& c, const ExtraValues& x, const WxClock& t, const char* software)
{
    const std::string base = std::string(WX_HWA_URL) + wxUrlEncode(c.id) + wxUrlEncode(c.key) + "/index.php";
    std::string u = wxWuStyleUrl(base.c_str(), r, c, x, t);
    if (r.hasSolar) { u += "&solarradiation="; u += num(r.solarWm2, 0); }
    if (x.hasGrass) { u += "&temp5f=";         u += num(unitCtoF(x.grassTempC), 1); }
    if (r.hasRainWeek)  { u += "&weeklyrainin=";  u += num(r.rainWeekMm / WX_IN_TO_MM, 2); }
    if (r.hasRainMonth) { u += "&monthlyrainin="; u += num(r.rainMonthMm / WX_IN_TO_MM, 2); }
    if (r.hasRainYear)  { u += "&yearlyrainin=";  u += num(r.rainYearMm / WX_IN_TO_MM, 2); }
    if (software && *software) { u += "&softwaretype="; u += wxUrlEncode(software); }
    return u;
}

// Weathercloud: values x10 as integers, wind in m/s, no time= (the server stamps the request). Expected reply: "200".
std::string wxWcloudUrl(const WxReading& r, const WxCreds& c, const ExtraValues& x, const WxClock& /*t: no time= (see below)*/)
{
    auto x10 = [](float v) { return lnum((long)lroundf(v * 10.0f)); };
    std::string u = std::string(WX_WCLOUD_URL) + "?wid=";
    u += wxUrlEncode(c.id);
    u += "&key=";  u += wxUrlEncode(c.key);
    // no time=: the format of that parameter is not documented anywhere we can cite, the server stamps the request itself
    if (r.hasRainDay)  { u += "&rain=";     u += x10(r.dailyRainMm); }
    if (r.hasRainRate) { u += "&rainrate="; u += x10(r.rainRateMmH); }
    if (r.hasBme)   { u += "&temp="; u += x10(r.tempC); }
    if (r.hasHum)   { u += "&hum=";  u += num(r.humidity, 0); }
    if (r.hasDew)   { u += "&dew=";  u += x10(r.dewC); }
    if (r.hasBme && r.hasHum) { u += "&heat="; u += x10(heatIndexC(r.tempC, r.humidity)); }
    if (r.hasBme && r.hasWind) { u += "&chill="; u += x10(windChillC(r.tempC, r.windMs())); }
    if (r.hasUv)    { u += "&uvi=";  u += x10(r.uvIndex); }
    if (r.hasPress) { u += "&bar=";  u += x10(r.pressureHpa); }
    if (r.hasWind) {
        u += "&wspd=";   u += x10(r.windKmh / WX_MS_TO_KMH);
        if (r.hasGust) { u += "&wspdhi="; u += x10(r.gustKmh / WX_MS_TO_KMH); }
        if (r.hasDir) { u += "&wdir="; u += lnum(r.dirDeg); }
    }
    char q[128];
    wcloudExtraQuery(x, q, sizeof(q));
    u += q;
    return u;
}

// Windy (stations.windy.com, PWS API v2): station ID + station password, metric (degC, m/s, Pa), precip = rain of the last 60 min.
// Expected: HTTP 200.
std::string wxWindyUrl(const WxReading& r, const WxCreds& c, const char* version)
{
    std::string u = std::string(WX_WINDY_URL) + "?id=";
    u += wxUrlEncode(c.id);
    u += "&PASSWORD="; u += wxUrlEncode(c.key);
    u += "&time=now";
    if (r.hasBme)   { u += "&temp=";     u += num(r.tempC, 1); }
    if (r.hasHum)   { u += "&humidity="; u += num(r.humidity, 0); }
    if (r.hasDew)   { u += "&dewpoint="; u += num(r.dewC, 1); }
    if (r.hasPress) { u += "&pressure="; u += lnum((long)lroundf(r.pressureHpa * 100.0f)); }
    if (r.hasWind) {
        u += "&wind=";    u += num(r.windMs(), 1);
        if (r.hasGust) { u += "&gust="; u += num(r.gustKmh / WX_MS_TO_KMH, 1); }
        if (r.hasDir) { u += "&winddir="; u += lnum(r.dirDeg); }
    }
    if (r.hasRain1h) { u += "&precip=";   u += num(r.rain1hMm, 1); }
    if (r.hasUv)    { u += "&uv=";       u += num(r.uvIndex, 1); }
    u += "&softwaretype=universal-weather-node-";
    u += version;
    return u;
}

// openSenseMap: one JSON object {sensorId: value} per box. The sensor IDs come from the "key=sensorId" list (WxCreds::map); keys:
// temp (degC), hum (%), press (hPa, QNH), wind/gust (m/s), dir (deg), rain (mm, last hour), rainday (mm today), dew (degC),
// uv (index), lux (lx).
std::string wxOsemBody(const WxReading& r, const WxCreds& c)
{
    JsonDocument doc(psramJsonAllocator());
    const std::string list = c.map;
    size_t pos = 0;
    while (pos < list.length()) {
        size_t comma = list.find(',', pos);
        if (comma == std::string::npos) comma = list.length();
        const std::string item = list.substr(pos, comma - pos);
        pos = comma + 1;
        const size_t eq = item.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string k = item.substr(0, eq), id = item.substr(eq + 1);
        auto trim = [](std::string& s) {
            size_t a = 0, b = s.size();
            while (a < b && isspace((unsigned char)s[a])) a++;
            while (b > a && isspace((unsigned char)s[b - 1])) b--;
            s = s.substr(a, b - a);
        };
        trim(k); trim(id);
        for (size_t i = 0; i < k.size(); i++) k[i] = (char)tolower((unsigned char)k[i]);
        if (id.empty()) continue;
        std::string v;
        if      (k == "temp"    && r.hasBme)   v = num(r.tempC, 1);
        else if (k == "hum"     && r.hasHum)   v = num(r.humidity, 0);
        else if (k == "press"   && r.hasPress) v = num(r.pressureHpa, 1);
        else if (k == "wind"    && r.hasWind)  v = num(r.windMs(), 1);
        else if (k == "gust"    && r.hasWind && r.hasGust)  v = num(r.gustKmh / WX_MS_TO_KMH, 1);
        else if (k == "dir"     && r.hasWind && r.hasDir) v = lnum(r.dirDeg);
        else if (k == "rain"    && r.hasRain1h)  v = num(r.rain1hMm, 1);
        else if (k == "rainday" && r.hasRainDay)  v = num(r.dailyRainMm, 1);
        else if (k == "dew"     && r.hasDew)   v = num(r.dewC, 1);
        else if (k == "uv"      && r.hasUv)    v = num(r.uvIndex, 1);
        else if (k == "lux"     && r.hasLux)   v = lnum((long)lroundf(r.lux));
        if (!v.empty()) doc[id] = v;   // std::string: ArduinoJson copies both
    }
    std::string body;
    serializeJson(doc, body);
    return body;
}

WxObs wxObsFrom(const WxReading& r, float rain24hMm)
{
    WxObs o;
    o.hasTemp = r.hasBme; o.tempC = r.tempC;
    o.hasHum = r.hasHum;  o.humidity = r.humidity;
    o.hasDew = r.hasDew;  o.dewC = r.dewC;
    o.hasPress = r.hasPress; o.qnhHpa = r.pressureHpa;
    o.hasWind = r.hasWind; o.hasGust = r.hasWind && r.hasGust; o.windMs = r.windMs(); o.gustMs = r.gustKmh / WX_MS_TO_KMH; o.dirDeg = r.dirDeg; o.hasDir = r.hasDir;
    o.hasRainDay = r.hasRainDay; o.hasRain1h = r.hasRain1h; o.hasRain24h = r.hasRain24h;
    o.rain1hMm = r.rain1hMm; o.rainDayMm = r.dailyRainMm; o.rain24hMm = rain24hMm;
    return o;
}
