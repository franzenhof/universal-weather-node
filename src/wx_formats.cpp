#include "wx_formats.h"
#include "text_escape.h"
#include "derived.h"
#include "unit_math.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace {
struct Buf {
    char* p; size_t len, n; bool ok;
    Buf(char* out, size_t l) : p(out), len(l), n(0), ok(l > 0) { if (l) out[0] = '\0'; }
    void add(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
};
void Buf::add(const char* fmt, ...)
{
    if (!ok) return;
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(p + n, len - n, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= len - n) { ok = false; p[n] = '\0'; return; }
    n += (size_t)k;
}

void urlPart(Buf& b, const char* s)
{
    for (; *s; s++) {
        char e[4];
        urlEncodeChar((unsigned char)*s, e);
        b.add("%s", e);
    }
}

constexpr float MS_TO_MPH = 2.236936f;
float f(float c) { return unitCtoF(c); }
} // namespace

bool wowUrl(const WxObs& o, const char* siteId, const char* pin, const char* dateUtc, const char* software,
            char* out, size_t len)
{
    Buf b(out, len);
    b.add(WX_WOW_URL); b.add("?siteid="); urlPart(b, siteId);
    b.add("&siteAuthenticationKey="); urlPart(b, pin);
    b.add("&dateutc=");               urlPart(b, dateUtc);
    b.add("&softwaretype=");          urlPart(b, software);
    if (o.hasTemp)  b.add("&tempf=%.1f", f(o.tempC));
    if (o.hasHum)   b.add("&humidity=%.0f", o.humidity);
    if (o.hasDew)   b.add("&dewptf=%.1f", f(o.dewC));
    if (o.hasPress) b.add("&baromin=%.2f", o.qnhHpa / UM_INHG_HPA);
    if (o.hasWind)  b.add("&windspeedmph=%.1f", o.windMs * MS_TO_MPH);
    if (o.hasWind && o.hasGust) b.add("&windgustmph=%.1f", o.gustMs * MS_TO_MPH);
    if (o.hasWind && o.hasDir) b.add("&winddir=%d", o.dirDeg);
    if (o.hasRainDay) b.add("&dailyrainin=%.2f", o.rainDayMm / UM_IN_MM);
    return b.ok;
}

bool cwopPacket(const WxObs& o, const char* call, double lat, double lon, int day, int hour, int minute,
                const char* software, char* out, size_t len)
{
    Buf b(out, len);
    const double alat = fabs(lat), alon = fabs(lon);
    int latD = (int)alat, lonD = (int)alon;
    double latM = (alat - latD) * 60.0, lonM = (alon - lonD) * 60.0;
    if (latM >= 59.995) { latD++; latM = 0; }   // 59.999' would print as 60.00
    if (lonM >= 59.995) { lonD++; lonM = 0; }
    b.add("%s>APRS,TCPIP*:@%02d%02d%02dz%02d%05.2f%c/%03d%05.2f%c_", call, day, hour, minute,
          latD, latM, lat < 0 ? 'S' : 'N', lonD, lonM, lon < 0 ? 'W' : 'E');
    auto clamp = [](long v, long lo, long hi) { return v < lo ? lo : v > hi ? hi : v; };
    if (o.hasWind) {
        if (o.hasDir) b.add("%03d", o.dirDeg % 360);
        else          b.add("...");
        b.add("/%03ld", clamp(lroundf(o.windMs * MS_TO_MPH), 0, 999));
        if (o.hasGust) b.add("g%03ld", clamp(lroundf(o.gustMs * MS_TO_MPH), 0, 999));
        else           b.add("g...");
    } else {
        b.add(".../...g...");
    }
    if (o.hasTemp) {
        const long t = clamp(lroundf(f(o.tempC)), -99, 999);
        b.add("t%03ld", t);   // -5 -> "t-05" (3 characters incl. the sign)
    } else {
        b.add("t...");
    }
    // each rain group has its own letter, so a missing one is simply left out
    if (o.hasRain1h)  b.add("r%03ld", clamp(lroundf(o.rain1hMm / 0.254f), 0, 999));
    if (o.hasRain24h) b.add("p%03ld", clamp(lroundf(o.rain24hMm / 0.254f), 0, 999));
    if (o.hasRainDay) b.add("P%03ld", clamp(lroundf(o.rainDayMm / 0.254f), 0, 999));
    if (o.hasHum) b.add("h%02ld", clamp(lroundf(o.humidity), 1, 100) % 100);
    if (o.hasPress) b.add("b%05ld", clamp(lroundf(o.qnhHpa * 10.0f), 0, 99999));
    b.add("%s", software ? software : "");
    return b.ok;
}

bool cwopLogin(const char* call, int passcode, const char* software, const char* version, char* out, size_t len)
{
    const int k = snprintf(out, len, "user %s pass %d vers %s %s", call, passcode, software, version);
    return k > 0 && (size_t)k < len;
}

bool aprsServerParse(const char* s, char* host, size_t hostLen, unsigned& port)
{
    if (!s || !*s) s = CWOP_DEFAULT_HOST;
    const char* colon = strchr(s, ':');
    const size_t hl = colon ? (size_t)(colon - s) : strlen(s);
    if (hl == 0 || hl >= hostLen || s[0] == '.' || s[0] == '-') return false;
    for (size_t i = 0; i < hl; i++)
        if (!isalnum((unsigned char)s[i]) && s[i] != '.' && s[i] != '-') return false;
    unsigned p = CWOP_DEFAULT_PORT;
    if (colon) {
        const char* d = colon + 1;
        if (!*d || strlen(d) > 5) return false;
        p = 0;
        for (; *d; d++) {
            if (!isdigit((unsigned char)*d)) return false;
            p = p * 10 + (unsigned)(*d - '0');
        }
        if (p < 1 || p > 65535) return false;
    }
    memcpy(host, s, hl);
    host[hl] = '\0';
    port = p;
    return true;
}

size_t wuExtraQuery(const ExtraValues& x, char* out, size_t len)
{
    Buf b(out, len);
    if (x.hasIndoorTemp) b.add("&indoortempf=%.1f", (double)unitCtoF(x.indoorTempC));
    if (x.hasIndoorHum)  b.add("&indoorhumidity=%.0f", (double)x.indoorHum);
    for (int i = 0; i < 4; i++)
        if (x.hasSoil[i]) {
            if (i) b.add("&soiltemp%df=%.1f", i + 1, (double)unitCtoF(x.soilTempC[i]));
            else   b.add("&soiltempf=%.1f", (double)unitCtoF(x.soilTempC[0]));
        }
    for (int i = 0; i < 4; i++)
        if (x.hasMoist[i]) {
            if (i) b.add("&soilmoisture%d=%.0f", i + 1, (double)x.moistPct[i]);
            else   b.add("&soilmoisture=%.0f", (double)x.moistPct[0]);
        }
    for (int i = 0; i < 2; i++)
        if (x.hasLeaf[i]) {
            if (i) b.add("&leafwetness%d=%.0f", i + 1, (double)x.leafPct[i]);
            else   b.add("&leafwetness=%.0f", (double)x.leafPct[0]);
        }
    if (x.hasPm25) b.add("&AqPM2.5=%.1f", (double)x.pm25);
    if (x.hasPm10) b.add("&AqPM10=%.1f", (double)x.pm10);
    return b.n;
}

size_t wcloudExtraQuery(const ExtraValues& x, char* out, size_t len)
{
    Buf b(out, len);
    if (x.hasIndoorTemp) b.add("&tempin=%ld", lroundf(x.indoorTempC * 10.0f));
    if (x.hasIndoorHum)  b.add("&humin=%ld", lroundf(x.indoorHum));
    if (x.hasPm25) b.add("&pm25=%ld", lroundf(x.pm25));
    if (x.hasPm10) b.add("&pm10=%ld", lroundf(x.pm10));
    return b.n;
}

bool ecowittBody(const EcowittObs& o, char* out, size_t len)
{
    Buf bb(out, len);
    auto f  = [](float c) { return (double)unitCtoF(c); };
    auto in = [](float mm) { return (double)(mm / UM_IN_MM); };
    auto hg = [](float hpa) { return (double)(hpa * 0.0295299830714f); };
    auto mph = [](float ms) { return (double)(ms * 2.2369362921f); };
    // dateutc: the space form-encoded as "+", like the gateways send it
    char date[24];
    strlcpy(date, o.dateUtc, sizeof(date));
    for (char* p = date; *p; p++) if (*p == ' ') *p = '+';
    bb.add("PASSKEY=%s&stationtype=%s&runtime=%ld&dateutc=%s&freq=%s&model=%s", o.passkey, o.stationType, o.runtimeSec, date, o.freq, o.model);
    const ExtraValues& x = o.x;
    if (x.hasIndoorTemp) bb.add("&tempinf=%.1f", f(x.indoorTempC));
    if (x.hasIndoorHum)  bb.add("&humidityin=%.0f", (double)x.indoorHum);
    if (o.hasRel)  bb.add("&baromrelin=%.3f", hg(o.qnhHpa));
    if (o.hasAbs)  bb.add("&baromabsin=%.3f", hg(o.pressAbsHpa));
    if (o.hasTemp) bb.add("&tempf=%.1f", f(o.tempC));
    if (o.hasHum)  bb.add("&humidity=%.0f", (double)o.humidity);
    if (o.hasWind) {
        if (o.hasDir) bb.add("&winddir=%d", o.dirDeg);
        bb.add("&windspeedmph=%.2f&windgustmph=%.2f", mph(o.windMs), mph(o.gustMs));
    }
    if (o.hasGustMax) bb.add("&maxdailygust=%.2f", mph(o.gustMaxMs));
    if (o.hasSolar) bb.add("&solarradiation=%.2f", (double)o.solarWm2);
    if (o.hasUv)    bb.add("&uv=%.0f", (double)o.uv);
    if (o.hasRain)
        bb.add("&rainratein=%.3f&eventrainin=%.3f&hourlyrainin=%.3f&dailyrainin=%.3f",
            in(o.rainRateMmH), in(o.rainEventMm), in(o.rain1hMm), in(o.rainDayMm));
    if (o.hasPeriods) bb.add("&weeklyrainin=%.3f&monthlyrainin=%.3f&yearlyrainin=%.3f", in(o.rainWeekMm), in(o.rainMonthMm), in(o.rainYearMm));
    for (int i = 0; i < 4; i++) if (x.hasSoil[i]) bb.add("&tf_ch%d=%.1f", i + 1, f(x.soilTempC[i]));
    for (int i = 0; i < 4; i++) if (x.hasHum[i])  bb.add("&humidity%d=%.0f", i + 1, (double)x.hum[i]);
    for (int i = 0; i < 4; i++) if (x.hasMoist[i]) bb.add("&soilmoisture%d=%.0f", i + 1, (double)x.moistPct[i]);
    for (int i = 0; i < 2; i++) if (x.hasLeaf[i]) bb.add("&leafwetness_ch%d=%.0f", i + 1, (double)x.leafPct[i]);
    if (x.hasPm25) bb.add("&pm25_ch1=%.1f", (double)x.pm25);
    return bb.ok;
}
