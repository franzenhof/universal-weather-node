#pragma once
// Upload formats of Met Office WOW and CWOP (APRS-IS), pure and
// host-tested (test/firmware_wxformats.cpp). Metric input (Reading-like).
#include <stddef.h>
#include "extra_values.h"

struct WxObs {
    bool  hasTemp = false, hasHum = false, hasPress = false, hasWind = false;
    float tempC = 0, humidity = 0, qnhHpa = 0;
    bool  hasDew = false;     // the station's dew point (station.dew)
    float dewC = 0;
    float windMs = 0, gustMs = 0;
    bool  hasGust = false;    // with hasWind: the gust is known (WOW: left out; CWOP: "g...")
    bool  hasDir = false;     // with hasWind: the direction is known (else left out / dots)
    int   dirDeg = 0;
    bool  hasRain1h = false, hasRain24h = false, hasRainDay = false;   // WOW takes the day only; CWOP r / p / P, a missing one is left out
    float rain1hMm = 0, rain24hMm = 0, rainDayMm = 0;
};

// Met Office WOW "automaticreading" (wow.metoffice.gov.uk/support/dataformats):
// siteid, siteAuthenticationKey, dateutc "YYYY-mm-DD HH:mm:ss" (UTC), softwaretype,
// WU-style imperial values (tempf, humidity, dewptf, baromin, windspeedmph,
// windgustmph, winddir, dailyrainin). false = no room.
constexpr const char* WX_WOW_URL = "http://wow.metoffice.gov.uk/automaticreading";   // the request is built on it (wx_upload.cpp reads "needs TLS" from it)
bool wowUrl(const WxObs& o, const char* siteId, const char* pin, const char* dateUtc, const char* software,
            char* out, size_t len);

// One APRS weather report for CWOP (APRS 1.01 "complete weather report",
// position with timestamp, symbol "/_"):
//   CALL>APRS,TCPIP*:@DDHHMMzDDMM.mmN/DDDMM.mmE_ddd/sssgGGGtTTTrRRRpPPPPPPPhHHbBBBBB<software>
// wind mph, temperature °F, rain hundredths of an inch (last hour, 24 h,
// since midnight), humidity % (100 = "00"), pressure tenths of hPa (QNH);
// missing values as dots. day/hour/minute UTC.
bool cwopPacket(const WxObs& o, const char* call, double lat, double lon, int day, int hour, int minute,
                const char* software, char* out, size_t len);
// APRS-IS login line ("user CALL pass -1 vers SOFT VER"); CWOP IDs (CW, DW,
// EW + digits) use passcode -1, licensed hams their APRS passcode.
bool cwopLogin(const char* call, int passcode, const char* software, const char* version, char* out, size_t len);
// The APRS-IS server of the CWOP upload, "host" or "host:port" (host: letters, digits, '.', '-'; port 1-65535, without one
// 14580, the user-defined filter port). Empty = the CWOP default cwop.aprs.net:14580. False = not a valid server (host/port
// unchanged); a host longer than hostLen - 1 is invalid.
constexpr const char* CWOP_DEFAULT_HOST = "cwop.aprs.net";
constexpr unsigned CWOP_DEFAULT_PORT = 14580;
bool aprsServerParse(const char* s, char* host, size_t hostLen, unsigned& port);

// Extra values (ExtraValues, metric) as the optional tail of a Weather Underground
// PWS upload URL (also Wetternetzwerk.pro): indoortempf, indoorhumidity,
// soiltempf / soiltemp2f..soiltemp4f (°F), leafwetness / leafwetness2 (%),
// AqPM2.5, AqPM10 (ug/m3). Each "&name=value", only what is present; PM1,
// extra humidity and snow have no such parameter and are not sent. Returns the length.
size_t wuExtraQuery(const ExtraValues& x, char* out, size_t len);

// The same for Weathercloud (api.weathercloud.net/v01/set): tempin (°C x10),
// humin (%), pm25 / pm10 (ug/m3, integers). Soil temperature, leaf wetness
// (index 0-15), PM1, extra humidity and snow have no matching parameter.
size_t wcloudExtraQuery(const ExtraValues& x, char* out, size_t len);

// Ecowitt protocol (an Ecowitt gateway's "Customized upload", protocol
// Ecowitt; field names from Ecowitt's public documentation): one
// application/x-www-form-urlencoded POST body, imperial units like the
// gateways (°F, inHg, mph, in, in/h). Read by WeeWX (interceptor),
// CumulusMX, Meteobridge, Home Assistant's Ecowitt integration and others.
// Metric input; each value only when present.
struct EcowittObs {
    const char* passkey = "";       // the station's key (32 hex digits, MD5 of the MAC like a gateway)
    const char* stationType = "";   // e.g. "UWN_4.0.10"
    const char* model = "";
    const char* freq = "";          // "868M" / "915M"
    const char* dateUtc = "";       // "YYYY-MM-DD HH:MM:SS"
    long  runtimeSec = 0;
    bool  hasTemp = false, hasHum = false, hasRel = false, hasAbs = false;
    float tempC = 0, humidity = 0, qnhHpa = 0, pressAbsHpa = 0;
    bool  hasWind = false, hasDir = false, hasGustMax = false;
    float windMs = 0, gustMs = 0, gustMaxMs = 0;
    int   dirDeg = 0;
    bool  hasRain = false;          // rain rate, last hour, event, today
    float rainRateMmH = 0, rain1hMm = 0, rainEventMm = 0, rainDayMm = 0;
    bool  hasPeriods = false;       // week / month / year
    float rainWeekMm = 0, rainMonthMm = 0, rainYearMm = 0;
    bool  hasUv = false, hasSolar = false;
    float uv = 0, solarWm2 = 0;
    ExtraValues x;                  // indoor (tempinf / humidityin), soil temperature (tf_ch1-4), extra humidity
                                    // (humidity1-4), leaf wetness (leafwetness_ch1-2), PM2.5 (pm25_ch1)
};
// false = no room in out.
bool ecowittBody(const EcowittObs& o, char* out, size_t len);
