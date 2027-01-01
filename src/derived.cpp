#include "derived.h"
#include <math.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>

float dewPointC(float tempC, float humidityPct)
{
    float rh = humidityPct < 1.0f ? 1.0f : (humidityPct > 100.0f ? 100.0f : humidityPct);
    const float a = 17.62f, b = 243.12f;
    float g = logf(rh / 100.0f) + a * tempC / (b + tempC);
    return b * g / (a - g);
}

float vpdKpa(float tempC, float humidityPct)
{
    float rh = humidityPct < 0.0f ? 0.0f : (humidityPct > 100.0f ? 100.0f : humidityPct);
    const float a = 17.62f, b = 243.12f;
    float es = 0.6112f * expf(a * tempC / (b + tempC));
    return es * (1.0f - rh / 100.0f);
}

float vpdLeafKpa(float airC, float humidityPct, float leafC)
{
    float rh = humidityPct < 0.0f ? 0.0f : (humidityPct > 100.0f ? 100.0f : humidityPct);
    const float a = 17.62f, b = 243.12f;
    const float esAir = 0.6112f * expf(a * airC / (b + airC));
    const float esLeaf = 0.6112f * expf(a * leafC / (b + leafC));
    return esLeaf - esAir * rh / 100.0f;
}

float absHumidityGm3(float tempC, float humidityPct)
{
    float rh = humidityPct < 0.0f ? 0.0f : (humidityPct > 100.0f ? 100.0f : humidityPct);
    const float a = 17.62f, b = 243.12f;
    const float e = 6.112f * expf(a * tempC / (b + tempC)) * rh / 100.0f;   // hPa
    return 216.7f * e / (273.15f + tempC);
}

bool windChillApplies(float tempC, float windMs)
{
    return tempC <= 10.0f && windMs * 3.6f > 4.8f;
}

float windChillC(float tempC, float windMs)
{
    if (!windChillApplies(tempC, windMs)) return tempC;
    float v016 = powf(windMs * 3.6f, 0.16f);
    float wc = 13.12f + 0.6215f * tempC - 11.37f * v016 + 0.3965f * tempC * v016;
    return wc < tempC ? wc : tempC;
}

bool heatIndexApplies(float tempC, float humidityPct)
{
    return tempC >= 26.7f && humidityPct >= 0.0f;
}

float heatIndexC(float tempC, float humidityPct)
{
    if (!heatIndexApplies(tempC, humidityPct)) return tempC;
    float t = tempC * 1.8f + 32.0f, rh = humidityPct;
    float hi = 0.5f * (t + 61.0f + (t - 68.0f) * 1.2f + rh * 0.094f);
    if ((hi + t) / 2.0f >= 80.0f) {
        hi = -42.379f + 2.04901523f * t + 10.14333127f * rh - 0.22475541f * t * rh
             - 0.00683783f * t * t - 0.05481717f * rh * rh + 0.00122874f * t * t * rh
             + 0.00085282f * t * rh * rh - 0.00000199f * t * t * rh * rh;
        if (rh < 13.0f && t >= 80.0f && t <= 112.0f)
            hi -= (13.0f - rh) / 4.0f * sqrtf((17.0f - fabsf(t - 95.0f)) / 17.0f);
        else if (rh > 85.0f && t >= 80.0f && t <= 87.0f)
            hi += (rh - 85.0f) / 10.0f * (87.0f - t) / 5.0f;
    }
    return (hi - 32.0f) / 1.8f;
}

float feelsLikeC(float tempC, float humidityPct, bool humValid, float windMs, bool windValid)
{
    if (windValid && windChillApplies(tempC, windMs)) return windChillC(tempC, windMs);
    if (humValid && heatIndexApplies(tempC, humidityPct)) return heatIndexC(tempC, humidityPct);
    return tempC;
}

float cloudBaseM(float tempC, float dewPoint)
{
    float spread = tempC - dewPoint;
    return spread > 0.0f ? 125.0f * spread : 0.0f;
}

float wetBulbC(float tempC, float humidityPct)
{
    const float rh = humidityPct < 0.0f ? 0.0f : humidityPct > 100.0f ? 100.0f : humidityPct;
    return tempC * atanf(0.151977f * sqrtf(rh + 8.313659f)) + atanf(tempC + rh) - atanf(rh - 1.676331f)
         + 0.00391838f * powf(rh, 1.5f) * atanf(0.023101f * rh) - 4.686035f;
}

float wbgtC(float globeC, float tempC, float humidityPct)
{
    return 0.7f * wetBulbC(tempC, humidityPct) + 0.2f * globeC + 0.1f * tempC;
}

const char* windDirText(int deg)
{
    static const char* const names[16] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                           "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
    int d = ((deg % 360) + 360) % 360;
    return names[(int)((d + 11.25f) / 22.5f) % 16];
}

PressureTendency pressureTendency(float d)
{
    if (!isfinite(d)) return PT_STEADY;   // no tendency (every comparison on NaN is false)
    float a = fabsf(d);
    int k = a < 0.1f ? 0 : a < 1.6f ? 1 : a < 3.6f ? 2 : a < 6.0f ? 3 : 4;
    return (PressureTendency)(d < 0 ? -k : k);
}

const char* pressureTendencyText(PressureTendency t)
{
    switch (t) {
        case PT_FALLING_VERY_RAPIDLY: return "falling very rapidly";
        case PT_FALLING_QUICKLY:      return "falling quickly";
        case PT_FALLING:              return "falling";
        case PT_FALLING_SLOWLY:       return "falling slowly";
        case PT_RISING_SLOWLY:        return "rising slowly";
        case PT_RISING:               return "rising";
        case PT_RISING_QUICKLY:       return "rising quickly";
        case PT_RISING_VERY_RAPIDLY:  return "rising very rapidly";
        default:                      return "steady";
    }
}

const char* weatherTrendText(float d, float qnh)
{
    if (d <= -6.0f) return "storm warning";
    if (d <= -1.6f) return "worsening";
    if (d >= 1.6f)  return "improving";
    if (qnh >= 1020.0f) return "settled";
    if (qnh < 1000.0f)  return "unsettled";
    return "no change";
}

uint8_t weatherWarnings(float tempC, float humidityPct, bool humValid)
{
    uint8_t w = 0;
    if (tempC <= 0.0f) w |= WARN_FROST;
    if (humValid) {
        float td = dewPointC(tempC, humidityPct);
        if (tempC - td <= 1.0f && humidityPct >= 95.0f) w |= WARN_FOG;
        if (td >= 16.0f) w |= WARN_SULTRY;
    }
    return w;
}

namespace {
struct Ver { long n[3]; bool pre; char preTag[24]; long preNum; };

bool parseVersion(const char* s, Ver& v)
{
    memset(&v, 0, sizeof(v));
    if (*s == 'v' || *s == 'V') s++;
    for (int i = 0; i < 3; i++) {
        if (!isdigit((unsigned char)*s)) return false;
        char* end;
        v.n[i] = strtol(s, &end, 10);
        s = end;
        if (i < 2) { if (*s != '.') return false; s++; }
    }
    // "-beta.3" (a "-12-gabc" describe suffix starts with a digit; a bare
    // "-dirty" from git describe is not a pre-release either)
    if (*s == '-' && !isdigit((unsigned char)s[1]) && strcasecmp(s + 1, "dirty") != 0) {
        s++;
        v.pre = true;
        size_t k = 0;
        while (*s && *s != '.' && *s != '-' && k < sizeof(v.preTag) - 1) v.preTag[k++] = *s++;
        if (*s == '.') v.preNum = strtol(s + 1, nullptr, 10);
    }
    return true;
}
} // namespace

int compareVersions(const char* a, const char* b)
{
    Ver x, y;
    if (!parseVersion(a, x) || !parseVersion(b, y)) return 0;
    for (int i = 0; i < 3; i++) if (x.n[i] != y.n[i]) return x.n[i] < y.n[i] ? -1 : 1;
    if (x.pre != y.pre) return x.pre ? -1 : 1;
    if (!x.pre) return 0;
    int c = strcasecmp(x.preTag, y.preTag);   // "RC.1" > "beta.3" like "rc.1"
    if (c) return c < 0 ? -1 : 1;
    return x.preNum == y.preNum ? 0 : (x.preNum < y.preNum ? -1 : 1);
}

bool versionIsPreRelease(const char* s)
{
    Ver v;
    return parseVersion(s, v) && v.pre;
}

float seaLevelPressureHpa(float stationHpa, int altitudeM)
{
    return stationHpa / powf(1.0f - (float)altitudeM / 44330.0f, 5.255f);
}

float qffPressureHpa(float stationHpa, int altitudeM, float tempC, float humPct)
{
    const float h = (float)altitudeM;
    float e = 0.0f;
    if (humPct >= 0.0f) e = humPct / 100.0f * 6.112f * expf(17.62f * tempC / (243.12f + tempC));
    const float tm = tempC + 273.15f + 0.12f * e + 0.0065f * h / 2.0f;
    return stationHpa * expf(9.80665f * h / (287.05f * tm));
}

float et0HourlyMm(float tC, float rh, float windMs, float solarWm2, float pressHpa, double latDeg, double lonDeg, float altM,
                  int64_t unixUtc, float windHeightM)
{
    if (!isfinite(tC) || !isfinite(rh) || !isfinite(windMs) || !isfinite(solarWm2) || !isfinite(altM) || !isfinite(latDeg) ||
        !isfinite(lonDeg) || !(windHeightM >= 1.0f)) return NAN;
    const double PI = 3.14159265358979323846;
    const double T = tC;
    const double z = altM;
    const double hum = rh < 0.0f ? 0.0 : rh > 100.0f ? 100.0 : rh;
    const double P = isfinite(pressHpa) ? pressHpa / 10.0 : 101.3 * pow((293.0 - 0.0065 * z) / 293.0, 5.26);   // kPa (eq. 7)
    const double gamma = 0.665e-3 * P;                                     // psychrometric constant, kPa/K (eq. 8)
    const double es = 0.6108 * exp(17.27 * T / (T + 237.3));               // saturation vapour pressure, kPa (eq. 11)
    const double delta = 4098.0 * es / ((T + 237.3) * (T + 237.3));        // slope of the curve, kPa/K (eq. 13)
    const double ea = es * hum / 100.0;                                    // actual vapour pressure (eq. 54, hourly RH)
    const double u2 = (windMs < 0.0f ? 0.0 : windMs) * 4.87 / log(67.8 * windHeightM - 5.42);   // wind at 2 m (eq. 47)
    const double rs = (solarWm2 < 0.0f ? 0.0 : solarWm2) * 0.0036;         // W/m2 -> MJ m-2 h-1

    // extraterrestrial radiation of the hour (eq. 28-33): day of year and solar time from UTC (Lz = 0 deg, Lm = the longitude west)
    const time_t tt = (time_t)unixUtc;
    struct tm g;
    if (!gmtime_r(&tt, &g)) return NAN;
    const int J = g.tm_yday + 1;
    const double t = g.tm_hour + g.tm_min / 60.0 + g.tm_sec / 3600.0;      // the middle of the hour, h UTC
    const double phi = latDeg * PI / 180.0;
    const double dr = 1.0 + 0.033 * cos(2.0 * PI * J / 365.0);             // inverse relative distance Earth-Sun (eq. 23)
    const double decl = 0.409 * sin(2.0 * PI * J / 365.0 - 1.39);          // solar declination (eq. 24)
    const double b = 2.0 * PI * (J - 81) / 364.0;                          // (eq. 33)
    const double sc = 0.1645 * sin(2.0 * b) - 0.1255 * cos(b) - 0.025 * sin(b);   // equation of time, h (eq. 32)
    const double omega = PI / 12.0 * ((t + lonDeg / 15.0 + sc) - 12.0);   // solar time angle at the middle (eq. 31; 0.06667 = 1/15)
    double cs = -tan(phi) * tan(decl);
    cs = cs < -1.0 ? -1.0 : cs > 1.0 ? 1.0 : cs;
    const double omegaS = acos(cs);                                        // sunset hour angle (eq. 25)
    // omega in -pi .. pi (the formula's t + correction may leave the day)
    double w = fmod(omega + PI, 2.0 * PI);
    if (w < 0.0) w += 2.0 * PI;
    w -= PI;
    const bool day = w > -omegaS && w < omegaS;
    double w1 = w - PI / 24.0, w2 = w + PI / 24.0;                         // (eq. 29, 30; t1 = 1 h)
    w1 = w1 < -omegaS ? -omegaS : w1 > omegaS ? omegaS : w1;
    w2 = w2 < -omegaS ? -omegaS : w2 > omegaS ? omegaS : w2;
    const double gsc = 0.0820;                                             // solar constant, MJ m-2 min-1
    double ra = 12.0 * 60.0 / PI * gsc * dr * ((w2 - w1) * sin(phi) * sin(decl) + cos(phi) * cos(decl) * (sin(w2) - sin(w1)));   // eq. 28
    if (ra < 0.0) ra = 0.0;
    const double rso = (0.75 + 2e-5 * z) * ra;                             // clear-sky radiation (eq. 37)

    // net radiation (eq. 38-40), soil heat flux (eq. 45, 46)
    double ratio = 0.8;                                                    // night: FAO-56 Example 19
    if (day && rso > 0.0) {
        ratio = rs / rso;
        ratio = ratio > 1.0 ? 1.0 : ratio < 0.3 ? 0.3 : ratio;             // Rs/Rso <= 1.0 (eq. 39); >= 0.3 (ASCE-EWRI 2005: twilight noise)
    }
    const double sigma = 4.903e-9 / 24.0;                                  // Stefan-Boltzmann constant per hour, MJ K-4 m-2 h-1
    const double tk = T + 273.16;
    const double rns = (1.0 - 0.23) * rs;                                  // net shortwave, albedo 0.23 (eq. 38)
    const double rnl = sigma * tk * tk * tk * tk * (0.34 - 0.14 * sqrt(ea)) * (1.35 * ratio - 0.35);   // net longwave (eq. 39)
    const double rn = rns - rnl;                                           // (eq. 40)
    const double G = (day ? 0.1 : 0.5) * rn;                               // (eq. 45 day, 46 night)

    const double et0 = (0.408 * delta * (rn - G) + gamma * 37.0 / (T + 273.0) * u2 * (es - ea)) / (delta + gamma * (1.0 + 0.34 * u2));   // eq. 53
    return et0 > 0.0 ? (float)et0 : 0.0f;
}

void et0DayAdd(Et0Day& d, int32_t ymd, float rateMmH, float elapsedS)
{
    if (ymd <= 0) return;
    if (ymd != d.ymd) { d.ymd = ymd; d.mm = 0.0f; d.has = false; }
    if (!isfinite(rateMmH)) return;
    d.has = true;
    if (rateMmH > 0.0f && elapsedS > 0.0f && elapsedS <= ET0_DAY_MAX_GAP_S) d.mm += rateMmH * elapsedS / 3600.0f;
}

namespace {
constexpr uint32_t ET0_KEPT_MAGIC = 0x45543044;   // "ET0D"
uint32_t et0KeptCheck(const Et0DayKept& k)
{
    uint32_t mm;
    memcpy(&mm, &k.mm, sizeof mm);
    return (k.magic ^ (uint32_t)k.ymd * 2654435761u ^ mm * 40503u ^ k.has) + 0x9E3779B9u;
}
}

void et0DayKeep(const Et0Day& d, Et0DayKept& k)
{
    k.magic = ET0_KEPT_MAGIC;
    k.ymd = d.ymd;
    k.mm = d.mm;
    k.has = d.has ? 1u : 0u;
    k.check = et0KeptCheck(k);
}

bool et0DayRestore(const Et0DayKept& k, Et0Day& d)
{
    if (k.magic != ET0_KEPT_MAGIC || k.check != et0KeptCheck(k) || k.has > 1u || k.ymd <= 0 || !isfinite(k.mm) || k.mm < 0.0f || k.mm > 100.0f) return false;
    d.ymd = k.ymd;
    d.mm = k.mm;
    d.has = k.has != 0;
    return true;
}

int beaufortFromMs(float ms)
{
    static const float upper[12] = { 0.2f, 1.5f, 3.3f, 5.4f, 7.9f, 10.7f, 13.8f, 17.1f, 20.7f, 24.4f, 28.4f, 32.6f };
    const float v = roundf(ms * 10.0f) / 10.0f;
    for (int b = 0; b < 12; b++) if (v <= upper[b] + 0.001f) return b;
    return 12;
}
