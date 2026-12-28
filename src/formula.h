#pragma once
// Formula language of the computed sensors (TODO 41, docs/design/formula-language.md):
// one expression, numbers only, "no value" propagates. Parsed and evaluated in
// one pass (a formula is at most FORMULA_MAX_LEN characters and is evaluated
// once per measurement cycle), the same code checks a formula when it is saved.
// Pure code, host-tested (test/firmware_formula.cpp).
//
//   if <c> then <v> [elseif <c> then <v>]... else <v> endif
//   + - * /  < > <= >= = == <> !=  and && or || not !  ( )
//   min max avg abs round clamp valid default isday rh_at
//   convert(x, "from", "to"): units C F K, hPa mbar Pa kPa inHg mmHg psi, m/s km/h mph kn ft/s, mm cm m km in ft mi, mm/h in/h
//   (the only place a string literal is allowed; " or typographic quotes)
//   derived values (derived.h, metric: degC, %, m/s): dewpoint(t, rh) feelslike(t, rh, wind) heatindex(t, rh)
//   windchill(t, wind) cloudbase(t, rh) abshum(t, rh) vpd(t, rh [, leaf_t]) wetbulb(t, rh) wbgt(globe_t, t, rh)
//   qnh(p, alt) (hPa reduced to sea level from alt m, the station's QNH)
//   et0(t, rh, wind, solar [, press]) (mm/h, FAO-56 Penman-Monteith hourly: derived.h et0HourlyMm; solar in W/m2, press in hPa,
//   press left out or without a value: from the altitude; the site, the time and the wind sensor height from FormulaEnv::site,
//   none = no value)
// Keywords and functions case-insensitive, value names as written.
#include <stddef.h>
#include <stdint.h>

constexpr size_t FORMULA_MAX_LEN   = 200;   // characters
constexpr int    FORMULA_MAX_DEPTH = 8;     // nested parentheses / functions / if
constexpr int    FORMULA_MAX_ARGS  = 16;    // parameters of one function
constexpr size_t FORMULA_NAME_MAX  = 47;
constexpr size_t FORMULA_UNIT_MAX  = 8;     // a unit of convert() ("inHg", "km/h")    // a value name (custom ID + "." + value [+ "." + view])

enum FormulaErr : uint8_t {
    FE_OK = 0,
    FE_EMPTY,          // nothing (an empty field means "no formula" to the caller)
    FE_TOO_LONG,       // more than FORMULA_MAX_LEN characters
    FE_TOO_DEEP,       // nested deeper than FORMULA_MAX_DEPTH
    FE_SYNTAX,         // unexpected character / token at pos
    FE_EXPECTED,       // `arg` expected at pos ("then", "else", "endif", ")", ",", "a value")
    FE_UNKNOWN_NAME,   // value name `arg` unknown
    FE_UNKNOWN_FUNC,   // function `arg` unknown
    FE_ARGS,           // function `arg`: wrong number of parameters
    FE_UNIT,           // convert(): unit `arg` unknown
    FE_UNIT_MIX,       // convert(): units `arg` ("C, hPa") do not measure the same thing
};

// The node's place and time for et0() (FormulaEnv::site): latitude / longitude (deg, north / east positive), altitude (m), UTC
// seconds, the anemometer's height above ground (m, Config::windHeight10).
struct FormulaSite {
    double  latDeg = 0, lonDeg = 0;
    float   altM = 0;
    int64_t unixUtc = 0;
    float   windHeightM = 10;
};
// The site now on the device (astro_store.cpp: location, altitude, clock, the wind height setting); the weak default (no
// device: host tests) says none. The env callback every formula runner uses.
bool formulaSiteNow(FormulaSite& s);
bool formulaSiteOf(FormulaSite& s, void* ctx);   // = formulaSiteNow(s)

struct FormulaEnv {
    // name -> value: false = no such name (an error when the formula is
    // checked, "no value" when it runs); true with NAN = known, no value now.
    bool (*lookup)(const char* name, float& v, void* ctx) = nullptr;
    // isday(a, b): 1 between sunrise + a minutes and sunset + b minutes, else 0; NAN = no location / clock.
    float (*isday)(float a, float b, void* ctx) = nullptr;
    // et0(): the node's site and time now; false = no location / altitude / clock (et0() has no value then).
    bool (*site)(FormulaSite& s, void* ctx) = nullptr;
    void* ctx = nullptr;
    bool  unknownIsMissing = false;   // running (not checking): an unknown name is "no value", not an error

};

struct FormulaResult {
    uint8_t  err = FE_OK;
    uint16_t pos = 0;                      // 1-based character position of an error
    char     arg[FORMULA_NAME_MAX + 1] = "";
    bool     has = false;                  // a value (no error and not "no value")
    float    value = 0.0f;
};

FormulaResult formulaEval(const char* src, const FormulaEnv& env);

// Relative humidity measured at tMeasured, moved to tTarget through the dew point, 0..100 %.
float formulaRhAt(float rh, float tMeasured, float tTarget);

// Rewrites the value names of a formula (names only: numbers, keywords, function names and operators stay as typed).
// map(name, repl, replLen, ctx) returns true and fills repl to replace a name; a custom ID may contain '-', so of
// "a-b_temp" the longest name map() knows wins. false = the result does not fit len (out is then empty).
// *changed (optional) = at least one name was replaced.
typedef bool (*FormulaRenameFn)(const char* name, char* repl, size_t replLen, void* ctx);
bool formulaRewriteNames(const char* src, FormulaRenameFn map, void* ctx, char* out, size_t len, bool* changed = nullptr);
