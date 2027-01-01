#pragma once
// The requests of the weather networks (AWEKAS, Weather Underground, Weathercloud, Wetternetzwerk.pro, Windy, openSenseMap,
// Met Office WOW, CWOP's APRS packet), pure and host-tested (test/firmware_wxrequests.cpp, golden fixtures in
// test/fixtures/wx_requests/): what wx_upload.cpp builds from one aggregated reading. Moved out of wx_upload.cpp in 4c-2/26 so
// that the output of every network is pinned byte for byte before the fields behind it move onto value references.
#include <stddef.h>
#include <string>
#include "extra_values.h"
#include "unit_math.h"
#include "wx_formats.h"

constexpr float WX_MS_TO_KMH   = UM_MS_TO_KMH;
constexpr float WX_MPH_TO_KMH  = 1.609344f;
constexpr float WX_IN_TO_MM    = UM_IN_MM;
constexpr float WX_INHG_TO_HPA = UM_INHG_HPA;

// Aggregated values in the units the networks are built around (metric). A field is only valid if its group's count was non-zero.
struct WxReading {
    bool  hasWind = false, hasBme = false, hasHum = false, hasPress = false;   // hasBme: temperature
    float windKmh = 0, gustKmh = 0;
    bool  hasGust = false;    // with hasWind: the gust is known (a missing gust is left out, never replaced by the mean wind)
    bool  hasDir = false;     // with hasWind: the direction is known (calm / no vane: left out, never 0 = north)
    int   dirDeg = 0;
    bool  hasRainDay = false, hasRain1h = false, hasRainRate = false, hasRain24h = false;   // one flag per rain field: a missing one is left out, never sent as 0
    float rainRateMmH = 0, dailyRainMm = 0;
    float tempC = 0, humidity = 0, pressureHpa = 0;
    bool  hasDew = false;         // the station's dew point (station.dew: its formula / own value), not computed here
    float dewC = 0;
    // filled in the upload task right before sending (outside wxMutex)
    float rain1hMm = 0;
    bool  hasUv = false, hasLux = false;
    float uvIndex = 0, lux = 0;
    bool  luxFromSolar = false;   // the lux is W/m2 x factor (a Davis ISS as the light source): AWEKAS gets the solar field only
    bool  hasRainWeek = false, hasRainMonth = false, hasRainYear = false;   // HetWeerActueel only: the rain of the week / month / year
    float rainWeekMm = 0, rainMonthMm = 0, rainYearMm = 0;
    bool  hasSolar = false;       // solar radiation: measured (Davis) or the light source's lux / factor (station.solar)
    float solarWm2 = 0;
    bool  hasSunshine = false;    // sunshine duration today (needs a light source)
    float sunshineHours = 0;
    bool  hasTendency = false;    // 3-h pressure tendency (QNH now minus 3 h ago)
    float pressDelta3hHpa = 0;
    float windMs() const { return windKmh / WX_MS_TO_KMH; }
};

// A network's credentials and settings, copied out of the Config for one request.
struct WxCreds {
    char id[33];
    char key[81];
    char lat[12];
    char lon[12];
    char map[321];   // openSenseMap sensor IDs
    unsigned    intervalSec;     // the network's configured interval (AWEKAS: its reply's minimum interval note)
};

// The clock in the forms the networks want (the caller formats it: the builders stay free of time zones).
struct WxClock {
    char awekasDate[12] = "";   // dd.mm.yyyy, local
    char awekasTime[8] = "";    // hh:mm, local
    char utc[24] = "";          // YYYY-mm-DD HH:MM:SS, UTC (Weather Underground, Wetternetzwerk.pro, WOW)
    char wcloud[20] = "";       // YYYYmmdd HHMMSS, local
};

// The base URLs of the networks (the requests are built on them; wx_upload.cpp derives "needs TLS" from the same strings)
constexpr const char* WX_AWEKAS_URL = "http://data.awekas.at/eingabe_pruefung.php";
constexpr const char* WX_WCLOUD_URL = "http://api.weathercloud.net/v01/set";
constexpr const char* WX_WINDY_URL  = "https://stations.windy.com/api/v2/observation/update";

std::string wxUrlEncode(const char* s);
// md5Pass: the AWEKAS password as MD5 hex; software: the field-23 flag (awekasSoftwareFlag()).
std::string wxAwekasUrl(const WxReading& r, const WxCreds& c, const ExtraValues& x, const WxClock& t, const char* md5Pass, const char* software);
// base: the network's endpoint (Weather Underground, Wetternetzwerk.pro).
std::string wxWuStyleUrl(const char* base, const WxReading& r, const WxCreds& c, const ExtraValues& x, const WxClock& t);
// HetWeerActueel (hwaportal.nl): the Weather Underground request on the station's own path - the folder is the ID and the password
// joined - plus solar radiation, grass temperature (temp5f) and the rain of the week / month / year; what is missing is left out.
constexpr const char* WX_HWA_URL = "https://hwaportal.nl/weatherstation/";
std::string wxHwaUrl(const WxReading& r, const WxCreds& c, const ExtraValues& x, const WxClock& t, const char* software);
std::string wxWcloudUrl(const WxReading& r, const WxCreds& c, const ExtraValues& x, const WxClock& t);
std::string wxWindyUrl(const WxReading& r, const WxCreds& c, const char* version);
std::string wxOsemBody(const WxReading& r, const WxCreds& c);
// The WOW / CWOP observation of a reading (24 h rain from the history, passed in).
WxObs wxObsFrom(const WxReading& r, float rain24hMm);
