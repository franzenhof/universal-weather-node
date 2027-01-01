#pragma once
// Derived weather values - pure functions (no Arduino/global state), so the
// host tests can check them directly. All inputs/outputs in base units
// (°C, %, m/s, hPa, m); unit conversion happens at the output (units.h).
#include <stdint.h>

// Dew point (Magnus formula, a = 17.62, b = 243.12 °C; WMO, valid -45..60 °C).
float dewPointC(float tempC, float humidityPct);

// Vapour pressure deficit (kPa): saturation vapour pressure (Magnus, the
// same a/b as dewPointC, es = 0.6112 kPa * exp(a*T / (b+T))) times
// (1 - RH/100). Humidity is clamped to 0..100 %: 100 % -> 0, 0 % -> es.
float vpdKpa(float tempC, float humidityPct);

// Leaf VPD (kPa): the saturation pressure at the leaf's temperature minus the
// air's actual vapour pressure (es(air) * RH): es(leaf) - es(air) * RH / 100.
// With the leaf at air temperature it is vpdKpa(). Humidity clamped to 0..100 %.
float vpdLeafKpa(float airC, float humidityPct, float leafC);

// Absolute humidity (g/m3): 216.7 * e / (273.15 + T), e = 6.112 hPa *
// exp(17.62 T / (243.12 + T)) * RH / 100 (Magnus, the same a/b as above).
// Humidity clamped to 0..100 %.
float absHumidityGm3(float tempC, float humidityPct);

// Wind chill (JAG/TI, used by DWD, MeteoSwiss, NWS): only defined for
// tempC <= 10 °C and wind > 4.8 km/h - otherwise returns tempC.
bool  windChillApplies(float tempC, float windMs);
float windChillC(float tempC, float windMs);

// Heat index (NWS: Steadman simple formula, Rothfusz regression with its
// adjustments from 80 °F / 26.7 °C) - below that it returns tempC.
bool  heatIndexApplies(float tempC, float humidityPct);
float heatIndexC(float tempC, float humidityPct);

// Feels-like temperature: wind chill when it applies, else heat index when
// it applies, else the air temperature.
float feelsLikeC(float tempC, float humidityPct, bool humValid, float windMs, bool windValid);

// Cumulus cloud base above the station (Espy: 125 m per K of temperature -
// dew point spread). Negative spreads (rounding) give 0.
float cloudBaseM(float tempC, float dewPointC);

// Wet-bulb temperature (psychrometric, Stull 2011, J. Appl. Meteor. Climatol. 50, 2267): Ta atan(0.151977 (RH + 8.313659)^0.5)
// + atan(Ta + RH) - atan(RH - 1.676331) + 0.00391838 RH^1.5 atan(0.023101 RH) - 4.686035; valid about RH 5..99 %,
// Ta -20..50 degC (typically within about 0.3 K). Humidity clamped to 0..100 %.
float wetBulbC(float tempC, float humidityPct);

// Wet-bulb globe temperature outdoors (ISO 7243): 0.7 Tnwb + 0.2 Tg + 0.1 Ta, Tg = black globe temperature (e.g. Ecowitt WN38).
// The natural wet bulb is approximated by the psychrometric one (wetBulbC: no sun / wind term).
float wbgtC(float globeC, float tempC, float humidityPct);

// Station pressure reduced to sea level (QNH) for the configured altitude -
// the BMP180/BME280 formula the board's BME280 path uses (Adafruit
// seaLevelForAltitude()): p / (1 - h / 44330)^5.255.
float seaLevelPressureHpa(float stationHpa, int altitudeM);

// Station pressure reduced to sea level with the measured air (QFF, the
// DWD's reduction formula): p * exp(g h / (R (T + Ch E + a h / 2))), T in K,
// E = vapour pressure (hPa) from humPct, Ch = 0.12 K/hPa, a = 0.0065 K/m.
// humPct < 0 = no humidity: the term is left out. tempC = the station's air
// temperature (the caller may pass a mean, e.g. of now and 12 h ago).
// With the standard atmosphere's temperature and no humidity it equals
// seaLevelPressureHpa().
float qffPressureHpa(float stationHpa, int altitudeM, float tempC, float humPct);

// Reference evapotranspiration ET0 (mm/h) by FAO-56 Penman-Monteith for an hourly time step (Allen et al. 1998, FAO Irrigation
// and Drainage Paper 56, eq. 53), centred on unixUtc (the hour from unixUtc - 30 min to + 30 min). Inputs: air temperature (degC),
// relative humidity (%), mean wind speed (m/s) measured at windHeightM above ground (converted to 2 m, eq. 47), global solar
// radiation (W/m2, measured), absolute (station) pressure (hPa; NAN = from the altitude, eq. 7), the site (latitude / longitude
// in degrees, north / east positive; altitude in m) and the time (UTC seconds). Net radiation from the measured radiation and the
// extraterrestrial radiation of the hour (eq. 28-39). Night (the sun below the horizon at the middle of the hour): Rs/Rso = 0.8,
// the value of FAO-56 Example 19 (FAO's preferred ratio "2-3 hours before sunset" needs a history the formula has not). Small
// negative results (night) are 0. NAN for a missing input or a wind height below 1 m.
float et0HourlyMm(float tC, float rh, float windMs, float solarWm2, float pressHpa, double latDeg, double lonDeg, float altM,
                  int64_t unixUtc, float windHeightM);

// Today's ET0 sum (station.et0_day): each measurement cycle adds rate x cycle length; a new local day (ymd, yyyymmdd) starts again
// at 0. ymd 0 (clock unknown) or a rate without a value adds nothing; a cycle longer than ET0_DAY_MAX_GAP_S counts nothing (a gap
// is not extrapolated, like the wind run). has = the rate had a value today (a station without ET0 has no sum, not 0 mm).
struct Et0Day {
    int32_t ymd = 0;
    float   mm = 0.0f;
    bool    has = false;
};
constexpr float ET0_DAY_MAX_GAP_S = 1800.0f;
void et0DayAdd(Et0Day& d, int32_t ymd, float rateMmH, float elapsedS);
// Today's ET0 sum kept across a restart (RTC memory that survives ESP.restart() / a watchdog, not a power cut: as the rain since start,
// sensors.cpp): a copy with a magic and a check word, so random RTC contents after power-on are never taken for a sum.
struct Et0DayKept {
    uint32_t magic;
    int32_t  ymd;
    float    mm;
    uint32_t has;
    uint32_t check;
};
void et0DayKeep(const Et0Day& d, Et0DayKept& k);
bool et0DayRestore(const Et0DayKept& k, Et0Day& d);   // false = nothing valid kept (d unchanged)

// 16-point compass text ("N", "NNE", ... "NNW").
const char* windDirText(int deg);

// Barometric tendency over 3 h (Met Office classes, hPa/3 h):
// |d| < 0.1 steady, < 1.6 slowly, < 3.6 (normal), < 6.0 quickly, else very rapidly.
enum PressureTendency : int8_t {
    PT_FALLING_VERY_RAPIDLY = -4, PT_FALLING_QUICKLY, PT_FALLING, PT_FALLING_SLOWLY,
    PT_STEADY = 0,
    PT_RISING_SLOWLY, PT_RISING, PT_RISING_QUICKLY, PT_RISING_VERY_RAPIDLY
};
PressureTendency pressureTendency(float delta3hHpa);   // non-finite: PT_STEADY
const char* pressureTendencyText(PressureTendency t);   // "falling slowly", "steady", ...

// Simple local trend from the 3-h tendency and the current QNH (no forecast
// model - a barometer's rule of thumb): "storm warning" (falling >= 6 hPa/3 h),
// "worsening" (falling >= 1.6), "improving" (rising >= 1.6), else "settled"
// (QNH >= 1020), "unsettled" (QNH < 1000) or "no change".
const char* weatherTrendText(float delta3hHpa, float qnhHpa);

// Beaufort force 0-12 of a wind speed (m/s; WMO: of the 10-min mean),
// limits of the WMO table on the speed rounded to 0.1 m/s.
int beaufortFromMs(float ms);

// Warnings (bit mask): frost (T <= 0 °C), fog/dew (spread <= 1 K and
// RH >= 95 %), sultry (dew point >= 16 °C).
constexpr uint8_t WARN_FROST  = 1 << 0;
constexpr uint8_t WARN_FOG    = 1 << 1;
constexpr uint8_t WARN_SULTRY = 1 << 2;
uint8_t weatherWarnings(float tempC, float humidityPct, bool humValid);

// Sunshine (WMO: direct irradiance >= 120 W/m2) estimated from an
// illuminance sensor: >= SUNSHINE_LUX_THRESHOLD counts as sunshine.
// An approximation - a lux sensor sees global, not direct radiation.
constexpr float SUNSHINE_LUX_THRESHOLD = 15000.0f;

// Version strings like "2.0.0", "2.0.0-beta.3", optionally with a leading
// "v" or a "-N-gHASH[-dirty]" / bare "-dirty" git-describe suffix (ignored).
// Returns <0, 0, >0 like strcmp; a pre-release sorts before its release
// (2.0.0-beta.3 < 2.0.0); pre-release tags compare case-insensitively.
// Unparsable strings compare as equal (0).
int compareVersions(const char* a, const char* b);
// A version with a pre-release suffix ("4.2.4-beta.1"; not a git-describe suffix). False for no version at all.
bool versionIsPreRelease(const char* s);
