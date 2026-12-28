#pragma once

#include "config.h"
#include "unit_math.h"
#include <string.h>
#include "placeholders.h"   // PhKind

// Unit conversion for output only (LoRaWAN uplink, MQTT/REST JSON, OLED
// display, Home Assistant discovery). Internal computation always stays in
// the existing base units (m/s, mm, °C, hPa) regardless of gCfg.unitSystem —
// only these functions convert, at the point a value is about to be
// serialized/displayed.
//
// Wind speed keeps its own existing windUnitMs choice (km/h, m/s or mph) when
// unitSystem is Metric; unitSystem = Imperial overrides wind to mph
// regardless of windUnitMs.

float       windSpeedForOutput(float ms, const Config& c);
const char* windSpeedUnitLabel(const Config& c);

float       temperatureForOutput(float celsius, const Config& c);
const char* temperatureUnitLabel(const Config& c);

float       rainForOutput(float mm, const Config& c);
const char* rainUnitLabel(const Config& c);

float       rainRateForOutput(float mmPerHour, const Config& c);
const char* rainRateUnitLabel(const Config& c);

float       pressureForOutput(float hPa, const Config& c);
const char* pressureUnitLabel(const Config& c);

// Cloud base: ft with Imperial, and with Metric when the cloud base unit is set to ft (Config::cloudBaseFt); m otherwise.
inline bool        cloudBaseInFeet(const Config& c) { return c.unitSystem == 1 || c.cloudBaseFt == 1; }
inline float       cloudBaseForOutput(float m, const Config& c) { return cloudBaseInFeet(c) ? m * 3.28084f : m; }
inline const char* cloudBaseUnitLabel(const Config& c) { return cloudBaseInFeet(c) ? "ft" : "m"; }

// ---- one conversion table for every value (step U): the unit hangs on the kind of a quantity ----
// The kinds are PhKind (placeholders.h): PK_TEMP, PK_SPEED, PK_RAIN (a depth), PK_RATE, PK_PRESS; PK_PLAIN / PK_TEXT
// never convert. The functions above (temperatureForOutput ...) are the same table for the fixed station fields.
enum UnitId : uint8_t { UNIT_METRIC = 0, UNIT_F, UNIT_KMH, UNIT_MPH, UNIT_KN, UNIT_IN, UNIT_INHG };

// The unit the device shows kind k in (unitSystem, windUnitMs). UNIT_METRIC = the base unit (m/s for a speed).
inline UnitId unitDefault(PhKind k, const Config& c)
{
    const bool imp = c.unitSystem == 1;
    switch (k) {
        case PK_TEMP: case PK_TEMP_DELTA: return imp ? UNIT_F : UNIT_METRIC;
        case PK_SPEED: return imp ? UNIT_MPH : c.windUnitMs == 2 ? UNIT_MPH : c.windUnitMs != 0 ? UNIT_METRIC : UNIT_KMH;
        case PK_RAIN: case PK_RATE: return imp ? UNIT_IN : UNIT_METRIC;
        case PK_PRESS: return imp ? UNIT_INHG : UNIT_METRIC;
        default:       return UNIT_METRIC;
    }
}
// Decimals of a value of kind k shown in unit u when its metric unit shows dec: inches one more (0.1 mm = 0.004 in),
// inHg at least two (0.1 hPa = 0.003 inHg; one decimal would be 3.4 hPa steps). Other units keep dec.
inline int unitDecimals(PhKind k, UnitId u, int dec)
{
    if ((k == PK_RAIN || k == PK_RATE) && u == UNIT_IN) return dec + 1;
    if (k == PK_PRESS && u == UNIT_INHG) return dec < 2 ? 2 : dec;
    return dec;
}
// metric -> unit u (a unit that does not belong to kind k leaves the value alone)
inline float unitConvert(PhKind k, float metric, UnitId u)
{
    switch (k) {
        case PK_TEMP:  return u == UNIT_F ? unitCtoF(metric) : metric;
        case PK_TEMP_DELTA: return u == UNIT_F ? metric * 1.8f : metric;
        case PK_SPEED: return u == UNIT_KMH ? metric * 3.6f : u == UNIT_MPH ? metric * 2.23694f : u == UNIT_KN ? metric * 1.943844f : metric;
        case PK_RAIN: case PK_RATE: return u == UNIT_IN ? metric / UM_IN_MM : metric;
        case PK_PRESS: return u == UNIT_INHG ? metric / UM_INHG_HPA : metric;
        default:       return metric;
    }
}
// Is u a unit of kind k (METRIC = the base unit, always)? The input unit of a value must be one of its quantity's kind.
inline bool unitAllowed(PhKind k, UnitId u)
{
    switch (k) {
        case PK_TEMP: case PK_TEMP_DELTA: return u == UNIT_METRIC || u == UNIT_F;
        case PK_SPEED: return u == UNIT_METRIC || u == UNIT_KMH || u == UNIT_MPH || u == UNIT_KN;
        case PK_RAIN: case PK_RATE: return u == UNIT_METRIC || u == UNIT_IN;
        case PK_PRESS: return u == UNIT_METRIC || u == UNIT_INHG;
        default:       return u == UNIT_METRIC;
    }
}
// unit u -> metric (the other way round of unitConvert; a unit that does not belong to kind k leaves the value alone)
inline float unitToMetric(PhKind k, float v, UnitId u)
{
    switch (k) {
        case PK_TEMP:  return u == UNIT_F ? unitFtoC(v) : v;
        case PK_TEMP_DELTA: return u == UNIT_F ? v / 1.8f : v;
        case PK_SPEED: return u == UNIT_KMH ? v / 3.6f : u == UNIT_MPH ? v / 2.23694f : u == UNIT_KN ? v / 1.943844f : v;
        case PK_RAIN: case PK_RATE: return u == UNIT_IN ? v * UM_IN_MM : v;
        case PK_PRESS: return u == UNIT_INHG ? v * UM_INHG_HPA : v;
        default:       return v;
    }
}
// the unit text of a decoder / TTN payload ("F", "inHg", "km/h", "mph", "in"; anything else = metric) -> metric
inline float unitTextToMetric(PhKind k, float v, const char* text)
{
    if (!text) return v;
    const UnitId u = !strcmp(text, "F") ? UNIT_F : !strcmp(text, "inHg") ? UNIT_INHG : !strcmp(text, "km/h") ? UNIT_KMH
                   : !strcmp(text, "mph") ? UNIT_MPH : !strcmp(text, "in") ? UNIT_IN : UNIT_METRIC;
    return unitToMetric(k, v, u);
}
inline float unitOut(PhKind k, float metric, const Config& c) { return unitConvert(k, metric, unitDefault(k, c)); }
// what a user typed in the device units -> metric
inline float unitIn(PhKind k, float shown, const Config& c)
{
    if (k == PK_TEMP) return unitDefault(k, c) == UNIT_F ? unitFtoC(shown) : shown;
    if (k == PK_TEMP_DELTA) return unitDefault(k, c) == UNIT_F ? shown / 1.8f : shown;
    const float one = unitOut(k, 1.0f, c);   // the other conversions are factors
    return one != 0.0f ? shown / one : shown;
}
// The suffix tokens of a placeholder (":f", ":kmh", ":mph", ":kn", ":in", ":inhg"); UNIT_METRIC = not a unit of kind k.
inline UnitId unitByToken(PhKind k, const char* tok)
{
    auto is = [&](const char* t) { for (const char *a = tok, *b = t; ; a++, b++) { if (*a != *b) return false; if (!*a) return true; } };
    switch (k) {
        case PK_TEMP: case PK_TEMP_DELTA: return is("f") ? UNIT_F : UNIT_METRIC;
        case PK_SPEED: return is("kmh") ? UNIT_KMH : is("mph") ? UNIT_MPH : is("kn") ? UNIT_KN : UNIT_METRIC;
        case PK_RAIN: case PK_RATE: return is("in") ? UNIT_IN : UNIT_METRIC;
        case PK_PRESS: return is("inhg") ? UNIT_INHG : UNIT_METRIC;
        default:       return UNIT_METRIC;
    }
}
inline const char* unitToken(UnitId u)
{
    switch (u) { case UNIT_F: return "f"; case UNIT_KMH: return "kmh"; case UNIT_MPH: return "mph"; case UNIT_KN: return "kn";
                 case UNIT_IN: return "in"; case UNIT_INHG: return "inhg"; default: return nullptr; }
}
// The label of kind k in the device units: "C" / "F" (degree = the sign in front), "km/h", "m/s", "mph", "mm", "in",
// "mm/h", "in/h", "hPa", "inHg"; plain: `plain` (the quantity's own unit, "" = none).
inline const char* unitLabelOf(PhKind k, const char* plain, const Config& c, bool degree = false)
{
    const UnitId u = unitDefault(k, c);
    switch (k) {
        case PK_TEMP: case PK_TEMP_DELTA: return degree ? (u == UNIT_F ? "\xC2\xB0" "F" : "\xC2\xB0" "C") : (u == UNIT_F ? "F" : "C");
        case PK_SPEED: return u == UNIT_MPH ? "mph" : u == UNIT_KMH ? "km/h" : "m/s";
        case PK_RAIN:  return u == UNIT_IN ? "in" : "mm";
        case PK_RATE:  return u == UNIT_IN ? "in/h" : "mm/h";
        case PK_PRESS: return u == UNIT_INHG ? "inHg" : "hPa";
        default:       return plain ? plain : "";
    }
}
