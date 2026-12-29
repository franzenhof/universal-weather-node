// Formula language (src/formula.h, docs/design/formula-language.md).
#include "../src/formula.h"
#include "../src/derived.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
// garden_temp 20, north_ds 18.5, wh31_hum 60, silent_temp known but no value,
// garden-n_temp (custom ID with '-') 15
bool lookup(const char* n, float& v, void*)
{
    if (!strcmp(n, "garden_temp"))   { v = 20.0f; return true; }
    if (!strcmp(n, "north_ds"))      { v = 18.5f; return true; }
    if (!strcmp(n, "wh31_hum"))      { v = 60.0f; return true; }
    if (!strcmp(n, "silent_temp"))   { v = NAN;   return true; }
    if (!strcmp(n, "garden-n_temp")) { v = 15.0f; return true; }
    if (!strcmp(n, "pflanze1.soil_moisture")) { v = 4.0f; return true; }
    if (!strcmp(n, "davis.rain.1h"))  { v = 0.4f; return true; }
    if (!strcmp(n, "davis.rain"))     { v = 3.0f; return true; }
    if (!strcmp(n, "sunalt"))        { v = 12.0f; return true; }
    if (!strcmp(n, "8003002A.lux"))  { v = 12670.0f; return true; }   // a wireless sensor with its default custom ID (the radio ID)
    if (!strcmp(n, "8003002A_2.lux")) { v = 25340.0f; return true; }
    if (!strcmp(n, "80030020.lux"))  { v = 6335.0f; return true; }   // a radio ID with digits only
    return false;
}
float isday(float a, float b, void*) { return a <= 60.0f && b >= -60.0f ? 1.0f : 0.0f; }
// FAO-56 Example 19's site at 14:30 local time (UTC - 1) on 1 October, wind measured at 2 m
bool site(FormulaSite& s, void*) { s.latDeg = 16.0 + 13.0 / 60.0; s.lonDeg = -(16.0 + 15.0 / 60.0); s.altM = 8; s.unixUtc = 1790812800 + 15 * 3600 + 1800; s.windHeightM = 2; return true; }
FormulaEnv env() { FormulaEnv e; e.lookup = lookup; e.isday = isday; e.site = site; return e; }

float val(const char* f)
{
    const FormulaResult r = formulaEval(f, env());
    if (r.err != FE_OK) { printf("unexpected error %d at %d in '%s'\n", r.err, r.pos, f); assert(false); }
    return r.has ? r.value : NAN;
}
bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }
FormulaResult err(const char* f) { const FormulaResult r = formulaEval(f, env()); assert(r.err != FE_OK); return r; }
}

int main()
{
    // arithmetic, precedence, parentheses
    assert(near(val("1 + 2 * 3"), 7));
    assert(near(val("(1 + 2) * 3"), 9));
    assert(near(val("-garden_temp + 1"), -19));
    assert(near(val("10 / 4"), 2.5));
    assert(near(val(".5 + 0.25"), 0.75));
    assert(std::isnan(val("1 / 0")));              // division by 0: no value
    // power: tighter than a sign in front, from the right, a signed exponent; undefined = no value
    assert(near(val("2 ^ 3"), 8) && near(val("2 * 3 ^ 2"), 18));
    assert(near(val("-2 ^ 2"), -4) && near(val("(-2) ^ 2"), 4));
    assert(near(val("2 ^ 3 ^ 2"), 512));
    assert(near(val("2 ^ -1"), 0.5) && near(val("9 ^ 0.5"), 3));
    assert(std::isnan(val("(-8) ^ 0.5")) && std::isnan(val("0 ^ -1")) && std::isnan(val("silent_temp ^ 2")));
    assert(err("2^2^2^2^2^2^2^2^2^2").err == FE_TOO_DEEP);   // each '^' one nesting level
    // modulo (mod or %): the sign of the divisor, like a spreadsheet; by 0 = no value
    assert(near(val("370 mod 360"), 10) && near(val("370 % 360"), 10));
    assert(near(val("-30 % 360"), 330) && near(val("(garden_temp - 30) MOD 360"), 350));
    assert(near(val("30 % -360"), -330) && near(val("7.5 % 2"), 1.5) && near(val("720 % 360"), 0));
    assert(near(val("1 + 10 % 4 * 2"), 5));         // same level as * and /, left to right
    assert(std::isnan(val("5 % 0")));
    // sqrt, exp
    assert(near(val("sqrt(16)"), 4) && std::isnan(val("sqrt(-1)")) && std::isnan(val("sqrt(silent_temp)")));
    assert(near(val("exp(1)"), 2.71828f) && near(val("EXP(0)"), 1) && std::isnan(val("exp(1000)")));
    // comparisons and logic, = == <> != and C aliases
    assert(val("garden_temp > north_ds") == 1);
    assert(val("garden_temp = 20") == 1 && val("garden_temp == 20") == 1);
    assert(val("garden_temp <> 20") == 0 && val("garden_temp != 20") == 0);
    assert(val("1 < 2 and 2 < 3") == 1 && val("1 < 2 && 3 < 2") == 0);
    assert(val("0 or 1") == 1 && val("0 || 0") == 0);
    assert(val("not 0") == 1 && val("!1") == 0);
    assert(val("NOT 0 AND 1") == 1);               // keywords case-insensitive
    // if / elseif / else / endif as an expression
    assert(near(val("if garden_temp > 25 then 1 elseif garden_temp > 15 then 2 else 3 endif"), 2));
    assert(near(val("if 0 then 1 else 3 endif + 1"), 4));
    assert(near(val("max(if 1 then -5 else 5 endif, 0)"), 0));
    assert(near(val("if 1 then 1 else 2 endif + if 0 then 10 else 20 endif"), 21));
    assert(near(val("IF 1 THEN 7 ELSE 8 ENDIF"), 7));
    assert(std::isnan(val("if silent_temp > 0 then 1 else 2 endif")));   // missing condition: no value
    // missing values propagate; min / max / avg skip them; valid / default
    assert(std::isnan(val("silent_temp + 1")));
    assert(std::isnan(val("silent_temp > 1")));
    assert(near(val("min(garden_temp, silent_temp, north_ds)"), 18.5));
    assert(near(val("Max(garden_temp, north_ds)"), 20));
    assert(near(val("avg(garden_temp, north_ds, silent_temp)"), 19.25));
    assert(std::isnan(val("min(silent_temp)")));
    assert(val("valid(silent_temp)") == 0 && val("valid(garden_temp)") == 1);
    assert(near(val("default(silent_temp, north_ds, 0)"), 18.5));
    // other functions
    assert(near(val("abs(-3)"), 3));
    assert(near(val("round(18.456, 1)"), 18.5) && near(val("round(2.5)"), 3));
    assert(near(val("clamp(120, 0, 100)"), 100) && near(val("clamp(-1, 0, 100)"), 0));
    assert(val("isday(60, -60)") == 1 && val("isday(90, 0)") == 0);
    assert(near(val("dewpoint(20, 50)"), 9.26));
    assert(near(val("rh_at(60, 20, 20)"), 60));
    assert(near(val("rh_at(wh31_hum, garden_temp, north_ds)"), 65.87));   // cooler: higher RH
    assert(near(val("rh_at(90, 10, 0)"), 100));                          // limited to 100 %
    assert(near(val("sunalt"), 12));
    {   // convert(x, "from", "to"): units as string literals, only there (4.1.1)
        assert(near(val("convert(20, \"C\", \"F\")"), 68) && near(val("convert(68, \"F\", \"C\")"), 20));
        assert(near(val("convert(0, \"C\", \"K\")"), 273.15) && near(val("convert(300, \"K\", \"F\")"), 80.33));
        assert(near(val("convert(garden_temp * 1, \"c\", \"f\")"), 68));                       // case-insensitive, any expression
        assert(near(val("convert(1013.25, \"hPa\", \"inHg\")"), 29.92) && near(val("convert(1, \"kPa\", \"hPa\")"), 10));
        assert(near(val("convert(10, \"m/s\", \"km/h\")"), 36) && near(val("convert(10, \"m/s\", \"mph\")"), 22.37));
        assert(near(val("convert(1, \"kn\", \"m/s\")"), 0.514));
        assert(near(val("convert(25.4, \"mm\", \"in\")"), 1) && near(val("convert(2, \"in/h\", \"mm/h\")"), 50.8));
        assert(near(val("convert(20, \u201cC\u201d, \u201eF\u201c)"), 68));                   // typographic quotes (a phone keyboard)
        assert(std::isnan(val("convert(silent_temp, \"C\", \"F\")")));                       // no value stays no value
        FormulaResult r = err("convert(1, \"C\", \"hPa\")");
        assert(r.err == FE_UNIT_MIX && !strcmp(r.arg, "C, hPa") && r.pos == 17);
        r = err("convert(1, \"X\", \"F\")");
        assert(r.err == FE_UNIT && !strcmp(r.arg, "X") && r.pos == 12);
        r = err("convert(1, C, \"F\")");
        assert(r.err == FE_EXPECTED && !strcmp(r.arg, "\"unit\""));
        assert(err("convert(1, \"C\")").err == FE_ARGS && err("convert(1, \"C\", \"F\", \"K\")").err == FE_ARGS);
        assert(err("\"F\" + 1").err == FE_EXPECTED && err("abs(\"F\")").err == FE_EXPECTED);   // a text is no value
        assert(err("convert(1, \"C, \"F\")").err != FE_OK);                                    // unclosed / mismatched
        assert(err("convert(1, \"Celsius12\", \"F\")").err == FE_SYNTAX);                      // longer than a unit
    }
    // derived values: the same numbers as derived.h
    assert(near(val("abshum(20, 50)"), 8.62) && near(val("abshum(0, 100)"), 4.85));
    // et0(t, rh, wind, solar [, press]): FAO-56 Example 19 (0.63 mm/h); the pressure left out or without a value: from the altitude
    assert(std::fabs(val("et0(38, 52, 3.3, 680.6)") - 0.63f) < 0.03f);
    assert(val("et0(38, 52, 3.3, 680.6, silent_temp)") == val("et0(38, 52, 3.3, 680.6)"));
    assert(std::fabs(val("et0(38, 52, 3.3, 680.6, 1012)") - val("et0(38, 52, 3.3, 680.6)")) < 0.005f);
    assert(std::isnan(val("et0(38, 52, 3.3, silent_temp)")) && std::isnan(val("et0(silent_temp, 52, 3.3, 680.6)")));
    {   // no site (location / altitude / clock): no value
        FormulaEnv e = env();
        e.site = nullptr;
        const FormulaResult r = formulaEval("et0(38, 52, 3.3, 680.6)", e);
        assert(r.err == FE_OK && !r.has);
    }
    assert(near(val("vpd(25, 50)"), 1.58) && near(val("vpd(25, 50, 25)"), 1.58));   // leaf at air temperature: the air's VPD
    assert(near(val("vpd(25, 50, 22)"), vpdLeafKpa(25, 50, 22)) && val("vpd(25, 50, 22)") < val("vpd(25, 50)"));
    assert(std::isnan(val("vpd(25, 50, silent_temp)")) && std::isnan(val("vpd(silent_temp, 50)")));
    assert(near(val("heatindex(32.2, 70)"), heatIndexC(32.2f, 70.0f)) && near(val("heatindex(20, 90)"), 20));
    assert(near(val("windchill(-10, 30 / 3.6)"), windChillC(-10.0f, 30.0f / 3.6f)) && near(val("windchill(12, 10)"), 12));
    assert(near(val("cloudbase(20, 50)"), cloudBaseM(20.0f, dewPointC(20.0f, 50.0f))));
    assert(near(val("dewpoint(garden_temp, wh31_hum)"), dewPointC(20.0f, 60.0f)) && near(val("dewpoint(20, 0)"), dewPointC(20.0f, 0.0f)));   // the station's: humidity below 1 % counts as 1 %
    // feelslike: humidity / wind without a value = that part does not apply; no temperature = no value
    assert(near(val("feelslike(-10, 80, 30 / 3.6)"), feelsLikeC(-10.0f, 80.0f, true, 30.0f / 3.6f, true)));
    assert(near(val("feelslike(32.2, 70, 1)"), feelsLikeC(32.2f, 70.0f, true, 1.0f, true)));
    assert(near(val("feelslike(15, silent_temp, silent_temp)"), 15) && near(val("feelslike(15, 60, silent_temp)"), 15));
    assert(near(val("feelslike(32.2, 70, silent_temp)"), heatIndexC(32.2f, 70.0f)));
    assert(near(val("feelslike(-10, silent_temp, 30 / 3.6)"), windChillC(-10.0f, 30.0f / 3.6f)));
    assert(std::isnan(val("feelslike(silent_temp, 50, 3)")));
    // wet bulb (Stull 2011: 20 degC / 50 % -> 13.7 degC) and the outdoor WBGT (ISO 7243: 0.7 Tw + 0.2 Tg + 0.1 Ta)
    assert(near(val("wetbulb(20, 50)"), 13.70) && near(val("wetbulb(30, 60)"), 24.00) && near(val("WETBULB(20, 50)"), wetBulbC(20, 50)));
    assert(near(val("wbgt(45, 30, 60)"), 28.80) && near(val("wbgt(45, 30, 60)"), wbgtC(45, 30, 60)));
    // qnh(p, alt): the station's QNH (seaLevelPressureHpa), the altitude rounded to whole metres
    assert(val("qnh(950, 560)") == seaLevelPressureHpa(950.0f, 560) && val("qnh(1000, 0)") == seaLevelPressureHpa(1000.0f, 0));
    assert(val("qnh(950, 559.6)") == seaLevelPressureHpa(950.0f, 560) && std::isnan(val("qnh(silent_temp, 560)")));
    assert(std::fabs(val("wbgt(20, 20, 100)") - 20) < 0.05f);   // saturated, globe at air temperature: about the air temperature (Stull: within 0.01 K)
    assert(std::isnan(val("wbgt(silent_temp, 30, 60)")) && std::isnan(val("wbgt(45, silent_temp, 60)")) && std::isnan(val("wbgt(45, 30, silent_temp)")));
    assert(std::isnan(val("wetbulb(silent_temp, 50)")) && std::isnan(val("wetbulb(20, silent_temp)")));
    assert(err("wetbulb(1)").err == FE_ARGS && err("wbgt(1, 2)").err == FE_ARGS && err("wbgt(1, 2, 3, 4)").err == FE_ARGS);
    assert(err("et0(1, 2, 3)").err == FE_ARGS && err("et0(1, 2, 3, 4, 5, 6)").err == FE_ARGS);
    assert(err("feelslike(1, 2)").err == FE_ARGS && err("abshum(1)").err == FE_ARGS && err("vpd(1)").err == FE_ARGS &&
           err("vpd(1, 2, 3, 4)").err == FE_ARGS && err("windchill(1)").err == FE_ARGS && err("heatindex(1, 2, 3)").err == FE_ARGS &&
           err("cloudbase(1)").err == FE_ARGS);
    // the design examples
    assert(near(val("if isday(60, -60) then min(garden_temp, north_ds) else garden_temp endif"), 18.5));
    assert(near(val("default(silent_temp, north_ds)"), 18.5));
    // a custom ID with '-': the known name wins, otherwise '-' subtracts
    assert(near(val("garden-n_temp"), 15));
    assert(near(val("garden_temp-north_ds"), 1.5));
    assert(near(val("garden_temp - 1"), 19));

    // names with a dot: <id>.<value>[.<view>]; numbers never clash with them
    assert(near(val("pflanze1.soil_moisture"), 4));
    assert(near(val("pflanze1.soil_moisture*2.5"), 10));
    assert(near(val("davis.rain.1h + davis.rain"), 3.4));
    assert(near(val("davis.rain.1h+1.5"), 1.9));
    // a custom ID that starts with a digit (the default: the radio ID) is a name before a dot; numbers stay numbers
    assert(near(val("(8003002A.lux / 12670) * 0.75"), 0.75));
    assert(near(val("8003002A.lux/12670+2.5"), 3.5) && near(val("8003002A_2.lux / 12670"), 2));
    assert(near(val("80030020.lux / 6335"), 1) && near(val("2 * 80030.5"), 160061));   // digits only: what follows the dot decides
    assert(near(val("3-davis.rain"), 0) && near(val("4-pflanze1.soil_moisture"), 0));   // a number minus a name stays a subtraction
    assert(near(val("2.5*2"), 5) && err("12a").err != FE_OK && err("8003002A").err != FE_OK && err("1.2.3").err != FE_OK);
    assert(near(val("max(davis.rain,1.5)"), 3));
    assert(near(val(".5 + davis.rain"), 3.5));
    assert(err("pflanze1.soil_moistre").err == FE_UNKNOWN_NAME && !strcmp(err("pflanze1.soil_moistre").arg, "pflanze1.soil_moistre"));
    assert(err("garden_temp.").err != FE_OK);   // a dot with nothing after it is no name
    // a name longer than the limit is refused
    assert(err("abcdefghijklmnopqrstuvwxyz.abcdefghijklmnopqrstuvwxyz").err != FE_OK);

    // errors with position and argument
    FormulaResult r = err("gartn_t + 1");
    assert(r.err == FE_UNKNOWN_NAME && r.pos == 1 && !strcmp(r.arg, "gartn_t"));
    r = err("1 + temp2");
    assert(r.err == FE_UNKNOWN_NAME && r.pos == 5);
    r = err("if 1 then 2 endif");
    assert(r.err == FE_EXPECTED && !strcmp(r.arg, "else") && r.pos == 13);
    r = err("if 1 2 else 3 endif");
    assert(r.err == FE_EXPECTED && !strcmp(r.arg, "then"));
    r = err("if 1 then 2 else 3");
    assert(r.err == FE_EXPECTED && !strcmp(r.arg, "endif"));
    r = err("min(1, 2");
    assert(r.err == FE_EXPECTED && !strcmp(r.arg, ")"));
    r = err("foo(1)");
    assert(r.err == FE_UNKNOWN_FUNC && !strcmp(r.arg, "foo"));
    r = err("abs(1, 2)");
    assert(r.err == FE_ARGS && !strcmp(r.arg, "abs"));
    r = err("rh_at(1, 2)");
    assert(r.err == FE_ARGS);
    r = err("1 +");
    assert(r.err == FE_EXPECTED && !strcmp(r.arg, "value"));
    r = err("1 2");
    assert(r.err == FE_SYNTAX && r.pos == 3);
    r = err("1 # 2");
    assert(r.err == FE_SYNTAX && r.pos == 3);
    r = err("12a");
    assert(r.err == FE_SYNTAX);
    r = err("1,5");                                    // decimal comma
    assert(r.err == FE_SYNTAX && r.pos == 2);
    r = err("(((((((((1)))))))))");                    // 8 deep is fine, 9 is not
    assert(r.err == FE_TOO_DEEP);
    assert(near(val("((((((((1))))))))"), 1));
    // chains of signs: evaluated in a loop, not one recursion per sign (199 x '!' once overflowed the stack)
    assert(near(val("--1"), 1) && near(val("-!0"), -1) && val("!-1") == 0 && val("not not 2") == 1);
    {
        char ch[202];
        memset(ch, '-', 8); strcpy(ch + 8, "1");
        assert(near(val(ch), 1));                      // 8 signs: fine (FORMULA_MAX_DEPTH)
        memset(ch, '-', 9); strcpy(ch + 9, "1");
        assert(formulaEval(ch, env()).err == FE_TOO_DEEP);
        memset(ch, '!', 199); strcpy(ch + 199, "1");
        assert(formulaEval(ch, env()).err == FE_TOO_DEEP);
    }
    {   // running a saved formula: an unknown name (sensor gone) is "no value", not an error
        FormulaEnv e = env();
        e.unknownIsMissing = true;
        FormulaResult r2 = formulaEval("gone_temp + 1", e);
        assert(r2.err == FE_OK && !r2.has);
        r2 = formulaEval("default(gone_temp, garden_temp)", e);
        assert(r2.err == FE_OK && r2.has && near(r2.value, 20));
    }
    assert(formulaEval("   ", env()).err == FE_EMPTY);
    char longF[260];
    memset(longF, '1', 201); longF[201] = '\0';
    assert(formulaEval(longF, env()).err == FE_TOO_LONG);
    {   // 16 parameters fine, 17 too many
        char f[128] = "min(1";
        for (int i = 0; i < 15; i++) strcat(f, ",1");
        strcat(f, ")");
        assert(near(val(f), 1));
        f[strlen(f) - 1] = '\0'; strcat(f, ",1)");
        assert(formulaEval(f, env()).err == FE_ARGS);
    }
    // an unknown name in a branch that is not taken is still an error
    assert(err("if 1 then 1 else nope endif").err == FE_UNKNOWN_NAME);

    {   // formulaRewriteNames: names only
        struct M {
            static bool map(const char* n, char* r, size_t len, void*)
            {
                static const struct { const char* from; const char* to; } t[] = {
                    { "gh_temp", "gh.temp" }, { "rf3_temp", "gh.temp" }, { "rf17000008_hum", "gh.hum" }, { "temp", "x.temp" },
                    { "gh-n_temp", "keller.temp" }, { "gh", "garten" }, { "gh.hum", "garten.hum" }, { "min", "garten.min" }, { "mod", "garten.mod" }, { "8003002A.lux", "ws80.lux" } };
                for (const auto& e : t) if (!strcmp(n, e.from)) { snprintf(r, len, "%s", e.to); return true; }
                return false;
            }
        };
        char out[FORMULA_MAX_LEN + 1];
        bool ch;
        assert(formulaRewriteNames("dewpoint(gh_temp, rf17000008_hum)", M::map, nullptr, out, sizeof(out), &ch) && ch &&
               !strcmp(out, "dewpoint(gh.temp, gh.hum)"));
        assert(formulaRewriteNames("gh_temp + rf3_temp * 1.5 - .5", M::map, nullptr, out, sizeof(out), &ch) && !strcmp(out, "gh.temp + gh.temp * 1.5 - .5"));
        // keywords, function names (also one that is a mapped name) and numbers stay
        assert(formulaRewriteNames("IF gh_temp > 5 THEN min(gh_temp, 3) ELSE 12e ENDIF and not 1", M::map, nullptr, out, sizeof(out)) &&
               !strcmp(out, "IF gh.temp > 5 THEN min(gh.temp, 3) ELSE 12e ENDIF and not 1"));
        assert(formulaRewriteNames("min (gh_temp)", M::map, nullptr, out, sizeof(out)) && !strcmp(out, "min (gh.temp)"));
        assert(formulaRewriteNames("gh_temp mod 360 + gh_temp % 2 ^ 2", M::map, nullptr, out, sizeof(out)) && !strcmp(out, "gh.temp mod 360 + gh.temp % 2 ^ 2"));   // the keyword mod stays
        // the units of convert() are text, never names ("gh" maps to "garten" as a name)
        assert(formulaRewriteNames("convert(gh_temp, \"gh\", \"F\")", M::map, nullptr, out, sizeof(out)) &&
               !strcmp(out, "convert(gh.temp, \"gh\", \"F\")"));
        // a '-' custom ID: the longest known name wins, else the minus subtracts
        assert(formulaRewriteNames("gh-n_temp+gh_temp", M::map, nullptr, out, sizeof(out)) && !strcmp(out, "keller.temp+gh.temp"));
        assert(formulaRewriteNames("gh-3", M::map, nullptr, out, sizeof(out)) && !strcmp(out, "garten-3"));
        assert(formulaRewriteNames("gh.hum*2", M::map, nullptr, out, sizeof(out)) && !strcmp(out, "garten.hum*2"));   // dotted: the whole name
        // a digit-led custom ID (the radio ID) before a dot is a name, renamed like any other; a number is not
        assert(formulaRewriteNames("8003002A.lux/12670+2.5", M::map, nullptr, out, sizeof(out)) && !strcmp(out, "ws80.lux/12670+2.5"));
        // nothing mapped: unchanged, changed = false
        assert(formulaRewriteNames("unknown_temp + 1", M::map, nullptr, out, sizeof(out), &ch) && !ch && !strcmp(out, "unknown_temp + 1"));
        assert(formulaRewriteNames("", M::map, nullptr, out, sizeof(out)) && !out[0]);
        // too long: false, nothing half-written
        char small[12];
        assert(!formulaRewriteNames("gh_temp + gh_temp", M::map, nullptr, small, sizeof(small)) && !small[0]);
    }

    puts("formula ok");
    return 0;
}
