// Formula language (formula.h, docs/design/formula-language.md): recursive
// descent, evaluated while parsed. "No value" is NAN; every branch of an `if`
// is parsed (and its names checked), only the chosen one gives the value.
#include "formula.h"
#include "derived.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// no device (host tests): no site; the device has astro_store.cpp's
__attribute__((weak)) bool formulaSiteNow(FormulaSite&) { return false; }
bool formulaSiteOf(FormulaSite& s, void*) { return formulaSiteNow(s); }

float formulaRhAt(float rh, float tMeasured, float tTarget)
{
    if (isnan(rh) || isnan(tMeasured) || isnan(tTarget)) return NAN;
    const float a = 17.62f, b = 243.12f;
    // e = rh * es(tMeasured) stays; rh' = e / es(tTarget)
    float r = rh * expf(a * tMeasured / (b + tMeasured) - a * tTarget / (b + tTarget));
    return r < 0.0f ? 0.0f : r > 100.0f ? 100.0f : r;
}

// convert(x, "from", "to"): one table, value_in_base = x * a + b per unit; units of different dimensions do not mix.
// The bases are the node's metric units (degC, hPa, m/s, mm, mm/h), the units of every value inside the node.
namespace {
enum UnitDim : uint8_t { UD_TEMP = 1, UD_PRESS, UD_SPEED, UD_LENGTH, UD_RATE };
struct UnitDef { const char* name; uint8_t dim; double a, b; };
const UnitDef UNITS[] = {
    { "C", UD_TEMP, 1.0, 0.0 }, { "\xC2\xB0" "C", UD_TEMP, 1.0, 0.0 }, { "F", UD_TEMP, 1.0 / 1.8, -32.0 / 1.8 }, { "\xC2\xB0" "F", UD_TEMP, 1.0 / 1.8, -32.0 / 1.8 },
    { "K", UD_TEMP, 1.0, -273.15 },
    { "hPa", UD_PRESS, 1.0, 0.0 }, { "mbar", UD_PRESS, 1.0, 0.0 }, { "Pa", UD_PRESS, 0.01, 0.0 }, { "kPa", UD_PRESS, 10.0, 0.0 },
    { "inHg", UD_PRESS, 33.8639, 0.0 }, { "mmHg", UD_PRESS, 1.333224, 0.0 }, { "psi", UD_PRESS, 68.94757, 0.0 },
    { "m/s", UD_SPEED, 1.0, 0.0 }, { "km/h", UD_SPEED, 1.0 / 3.6, 0.0 }, { "mph", UD_SPEED, 0.44704, 0.0 }, { "kn", UD_SPEED, 1852.0 / 3600.0, 0.0 },
    { "ft/s", UD_SPEED, 0.3048, 0.0 },
    { "mm", UD_LENGTH, 1.0, 0.0 }, { "cm", UD_LENGTH, 10.0, 0.0 }, { "m", UD_LENGTH, 1000.0, 0.0 }, { "km", UD_LENGTH, 1e6, 0.0 },
    { "in", UD_LENGTH, 25.4, 0.0 }, { "ft", UD_LENGTH, 304.8, 0.0 }, { "mi", UD_LENGTH, 1609344.0, 0.0 },
    { "mm/h", UD_RATE, 1.0, 0.0 }, { "in/h", UD_RATE, 25.4, 0.0 },
};
const UnitDef* unitFind(const char* n)
{
    for (const UnitDef& u : UNITS) if (!strcasecmp(n, u.name)) return &u;
    return nullptr;
}
// A string literal starts with " or a typographic quote (a phone keyboard): its length in bytes, 0 = none.
size_t openQuote(const char* s)
{
    if (s[0] == '"') return 1;
    const unsigned char* u = (const unsigned char*)s;
    if (u[0] == 0xE2 && u[1] == 0x80 && (u[2] == 0x9C || u[2] == 0x9D || u[2] == 0x9E)) return 3;   // “ ” „
    return 0;
}
// A sensor name that starts with a digit: the default custom ID of a wireless sensor is its radio ID ("8003002A"). It is a
// name only with a value after it: letters, digits, '_' up to a dot that is followed by a letter or '_' ("8003002A.lux").
// A number has a digit after its dot ("2.5"), so the two never meet. true = s[p] starts such a name.
bool digitLedName(const char* s, size_t p)
{
    if (!isdigit((unsigned char)s[p])) return false;
    size_t q = p;
    while (isalnum((unsigned char)s[q]) || s[q] == '_') q++;
    return s[q] == '.' && (isalpha((unsigned char)s[q + 1]) || s[q + 1] == '_');
}
} // namespace

namespace {

enum Tok : uint8_t { T_END, T_NUM, T_NAME, T_LP, T_RP, T_COMMA, T_ADD, T_SUB, T_MUL, T_DIV, T_MOD, T_POW,
                     T_LT, T_GT, T_LE, T_GE, T_EQ, T_NE, T_AND, T_OR, T_NOT,
                     T_IF, T_THEN, T_ELSEIF, T_ELSE, T_ENDIF, T_STR, T_BAD };

struct Parser {
    const char*       s;
    const FormulaEnv& env;
    size_t            p = 0;          // read position
    Tok               tok = T_END;
    size_t            tokPos = 0;     // start of the current token
    float             num = 0.0f;
    char              name[FORMULA_NAME_MAX + 1] = "";
    char              str[FORMULA_UNIT_MAX + 1] = "";   // a string literal (only a unit of convert())
    int               depth = 0;
    FormulaResult     r;

    Parser(const char* src, const FormulaEnv& e) : s(src), env(e) {}

    bool fail(uint8_t e, size_t pos, const char* arg = "")
    {
        if (r.err == FE_OK) {
            r.err = e;
            r.pos = (uint16_t)(pos + 1);
            snprintf(r.arg, sizeof(r.arg), "%s", arg);
        }
        return false;
    }
    bool bad() const { return r.err != FE_OK; }

    bool known(const char* n)
    {
        float v;
        return env.lookup && env.lookup(n, v, env.ctx);
    }

    static bool nameChar(char c) { return isalnum((unsigned char)c) || c == '_'; }
    // a name goes on over a dot that is followed by a name character: "garten.temp",
    // "davis.rain.1h" (numbers start with a digit, so "1.5" is never a name)
    static bool dotInName(const char* s, size_t q) { return s[q] == '.' && nameChar(s[q + 1]); }

    void next()
    {
        while (s[p] && isspace((unsigned char)s[p])) p++;
        tokPos = p;
        const char c = s[p];
        if (!c) { tok = T_END; return; }
        if (const size_t ql = openQuote(s + p)) {   // "F": up to the next quote of either kind
            size_t q = p + ql, n = 0;
            size_t cl = 0;
            while (s[q] && !(cl = openQuote(s + q))) { if (n < FORMULA_UNIT_MAX) str[n] = s[q]; n++; q++; }
            if (!cl || n > FORMULA_UNIT_MAX) { tok = T_BAD; return; }   // not closed / too long
            str[n] = '\0';
            p = q + cl;
            tok = T_STR;
            return;
        }
        if ((isdigit((unsigned char)c) && !digitLedName(s, p)) || (c == '.' && isdigit((unsigned char)s[p + 1]))) {
            size_t q = p;
            while (isdigit((unsigned char)s[q])) q++;
            if (s[q] == '.') { q++; while (isdigit((unsigned char)s[q])) q++; }
            if (nameChar(s[q]) || s[q] == '.') { tok = T_BAD; return; }   // "12a", "1.2.3"
            char b[32];
            const size_t n = q - p < sizeof(b) - 1 ? q - p : sizeof(b) - 1;
            memcpy(b, s + p, n); b[n] = '\0';
            num = strtof(b, nullptr);
            p = q;
            tok = T_NUM;
            return;
        }
        if (isalpha((unsigned char)c) || c == '_' || digitLedName(s, p)) {
            size_t q = p;
            while (nameChar(s[q]) || dotInName(s, q)) q++;
            // a custom ID may contain '-': the longest known name wins
            // ("garden-n_temp"), else the name ends before the '-' (subtraction)
            size_t best = q, e = q;
            while (s[e] == '-' && nameChar(s[e + 1])) {
                e++;
                while (nameChar(s[e]) || dotInName(s, e)) e++;
                char b[FORMULA_NAME_MAX + 1];
                if (e - p <= FORMULA_NAME_MAX) {
                    memcpy(b, s + p, e - p); b[e - p] = '\0';
                    if (known(b)) best = e;
                }
            }
            q = best;
            const size_t n = q - p;
            if (n > FORMULA_NAME_MAX) { tok = T_BAD; return; }
            memcpy(name, s + p, n); name[n] = '\0';
            p = q;
            static const struct { const char* k; Tok t; } kw[] = {
                { "if", T_IF }, { "then", T_THEN }, { "elseif", T_ELSEIF }, { "else", T_ELSE }, { "endif", T_ENDIF },
                { "and", T_AND }, { "or", T_OR }, { "not", T_NOT }, { "mod", T_MOD } };
            for (const auto& k : kw) if (!strcasecmp(name, k.k)) { tok = k.t; return; }
            tok = T_NAME;
            return;
        }
        const char d = s[p + 1];
        p++;
        switch (c) {
            case '(': tok = T_LP; return;
            case ')': tok = T_RP; return;
            case ',': tok = T_COMMA; return;
            case '+': tok = T_ADD; return;
            case '-': tok = T_SUB; return;
            case '*': tok = T_MUL; return;
            case '/': tok = T_DIV; return;
            case '%': tok = T_MOD; return;
            case '^': tok = T_POW; return;
            case '<': if (d == '=') { p++; tok = T_LE; } else if (d == '>') { p++; tok = T_NE; } else tok = T_LT; return;
            case '>': if (d == '=') { p++; tok = T_GE; } else tok = T_GT; return;
            case '=': if (d == '=') p++; tok = T_EQ; return;
            case '!': if (d == '=') { p++; tok = T_NE; } else tok = T_NOT; return;
            case '&': if (d == '&') { p++; tok = T_AND; return; } break;
            case '|': if (d == '|') { p++; tok = T_OR; return; } break;
            default: break;
        }
        tok = T_BAD;
    }

    bool expect(Tok t, const char* what)
    {
        if (tok != t) return fail(tok == T_BAD ? FE_SYNTAX : FE_EXPECTED, tokPos, tok == T_BAD ? "" : what);
        next();
        return true;
    }

    // a missing operand makes the result missing
    static float bin(Tok op, float a, float b)
    {
        if (isnan(a) || isnan(b)) return NAN;
        switch (op) {
            case T_ADD: return a + b;
            case T_SUB: return a - b;
            case T_MUL: return a * b;
            case T_DIV: return b == 0.0f ? NAN : a / b;
            case T_MOD: {   // the sign of the divisor, as in a spreadsheet: (dir - 10) mod 360 stays 0 ... 360
                if (b == 0.0f) return NAN;
                const float m = fmodf(a, b);
                return m != 0.0f && (m < 0.0f) != (b < 0.0f) ? m + b : m;
            }
            case T_POW: { const float v = powf(a, b); return isfinite(v) ? v : NAN; }   // (-8)^0.5, 0^-1: no value
            case T_LT:  return a <  b;
            case T_GT:  return a >  b;
            case T_LE:  return a <= b;
            case T_GE:  return a >= b;
            case T_EQ:  return a == b;
            case T_NE:  return a != b;
            case T_AND: return (a != 0.0f) && (b != 0.0f);
            case T_OR:  return (a != 0.0f) || (b != 0.0f);
            default:    return NAN;
        }
    }

    float expr() { return orExpr(); }

    float orExpr()
    {
        float a = andExpr();
        while (!bad() && tok == T_OR) { next(); const float b = andExpr(); a = bin(T_OR, a, b); }
        return a;
    }
    float andExpr()
    {
        float a = cmpExpr();
        while (!bad() && tok == T_AND) { next(); const float b = cmpExpr(); a = bin(T_AND, a, b); }
        return a;
    }
    float cmpExpr()
    {
        float a = addExpr();
        while (!bad() && tok >= T_LT && tok <= T_NE) { const Tok op = tok; next(); const float b = addExpr(); a = bin(op, a, b); }
        return a;
    }
    float addExpr()
    {
        float a = mulExpr();
        while (!bad() && (tok == T_ADD || tok == T_SUB)) { const Tok op = tok; next(); const float b = mulExpr(); a = bin(op, a, b); }
        return a;
    }
    float mulExpr()
    {
        float a = unary();
        while (!bad() && (tok == T_MUL || tok == T_DIV || tok == T_MOD)) { const Tok op = tok; next(); const float b = unary(); a = bin(op, a, b); }
        return a;
    }
    // iterative: a chain like "!!!!...1" must not recurse once per sign (stack)
    float unary()
    {
        static_assert(FORMULA_MAX_DEPTH <= 32, "one bit per sign");
        uint32_t neg = 0;   // bit i set = the i-th sign is '-', clear = not
        int n = 0;
        while (tok == T_SUB || tok == T_NOT) {
            if (n == FORMULA_MAX_DEPTH) return fail(FE_TOO_DEEP, tokPos), NAN;   // like nesting: the same limit and message
            if (tok == T_SUB) neg |= 1u << n;
            n++;
            next();
        }
        float v = power();
        while (n-- > 0) v = (neg >> n) & 1 ? -v : isnan(v) ? NAN : (float)(v == 0.0f);
        return v;
    }

    // a ^ b: binds tighter than a sign in front (-2^2 = -4, as in mathematics) and from the right (2^3^2 = 2^9); the exponent
    // may carry its own sign (2^-1). Each '^' is one nesting level, so a long chain hits the depth limit, not the stack.
    float power()
    {
        const float a = primary();
        if (bad() || tok != T_POW) return a;
        const size_t at = tokPos;
        if (!enter(at)) return NAN;
        next();
        const float b = unary();
        if (bad()) return NAN;
        depth--;
        return bin(T_POW, a, b);
    }

    bool enter(size_t pos)
    {
        if (++depth > FORMULA_MAX_DEPTH) return fail(FE_TOO_DEEP, pos);
        return true;
    }

    float ifExpr()
    {
        const size_t at = tokPos;
        if (!enter(at)) return NAN;
        next();   // "if"
        float result = NAN;
        bool done = false;
        for (;;) {
            const float c = expr();
            if (bad() || !expect(T_THEN, "then")) return NAN;
            const float v = expr();
            if (bad()) return NAN;
            if (!done) {
                if (isnan(c))       { result = NAN; done = true; }
                else if (c != 0.0f) { result = v;   done = true; }
            }
            if (tok == T_ELSEIF) { next(); continue; }
            break;
        }
        if (!expect(T_ELSE, "else")) return NAN;
        const float v = expr();
        if (bad() || !expect(T_ENDIF, "endif")) return NAN;
        depth--;
        return done ? result : v;
    }

    float call(const char* fn, size_t at)
    {
        if (!enter(at)) return NAN;
        next();   // "("
        float a[FORMULA_MAX_ARGS];
        int n = 0;
        auto is = [fn](const char* k) { return !strcasecmp(fn, k); };
        // the units of convert(x, "from", "to"): string literals, only there
        const bool units = is("convert");
        char u[2][FORMULA_UNIT_MAX + 1] = { "", "" };
        size_t uAt[2] = { at, at };
        if (tok != T_RP) {
            for (;;) {
                const size_t argAt = tokPos;
                if (n == FORMULA_MAX_ARGS) return fail(FE_ARGS, argAt, fn), NAN;
                if (units && n == 3) return fail(FE_ARGS, at, fn), NAN;   // convert() has three parameters
                if (units && (n == 1 || n == 2)) {
                    if (tok != T_STR) return fail(tok == T_BAD ? FE_SYNTAX : FE_EXPECTED, argAt, tok == T_BAD ? "" : "\"unit\""), NAN;
                    memcpy(u[n - 1], str, sizeof(str));
                    uAt[n - 1] = argAt;
                    next();
                    a[n++] = NAN;
                } else {
                    const float v = expr();
                    if (bad()) return NAN;
                    a[n++] = v;
                }
                if (tok == T_COMMA) { next(); continue; }
                break;
            }
        }
        if (!expect(T_RP, ")")) return NAN;
        depth--;
        auto args = [&](int lo, int hi) { return n >= lo && n <= hi ? true : fail(FE_ARGS, at, fn); };
        if (units) {   // convert(x, "from", "to"): temperature, pressure, speed, length (rain), rain rate
            if (!args(3, 3)) return NAN;
            const UnitDef* f = unitFind(u[0]);
            const UnitDef* t = unitFind(u[1]);
            if (!f) return fail(FE_UNIT, uAt[0], u[0]), NAN;
            if (!t) return fail(FE_UNIT, uAt[1], u[1]), NAN;
            if (f->dim != t->dim) {
                char both[FORMULA_NAME_MAX + 1];
                snprintf(both, sizeof(both), "%s, %s", u[0], u[1]);
                return fail(FE_UNIT_MIX, uAt[1], both), NAN;
            }
            if (isnan(a[0])) return NAN;
            const double base = (double)a[0] * f->a + f->b;
            return (float)((base - t->b) / t->a);
        }
        if (is("min") || is("max") || is("avg")) {
            if (!args(1, FORMULA_MAX_ARGS)) return NAN;
            float acc = NAN; int cnt = 0;
            for (int i = 0; i < n; i++) {
                if (isnan(a[i])) continue;   // missing parameters are skipped
                if (!cnt) acc = a[i];
                else if (is("min")) acc = fminf(acc, a[i]);
                else if (is("max")) acc = fmaxf(acc, a[i]);
                else acc += a[i];
                cnt++;
            }
            return cnt && is("avg") ? acc / cnt : acc;
        }
        if (is("abs"))   return args(1, 1) ? fabsf(a[0]) : NAN;
        if (is("sqrt"))  return args(1, 1) ? (a[0] < 0.0f ? NAN : sqrtf(a[0])) : NAN;
        if (is("exp")) { if (!args(1, 1)) return NAN; const float v = expf(a[0]); return isfinite(v) ? v : NAN; }
        if (is("round")) {
            if (!args(1, 2)) return NAN;
            const float d = n == 2 ? a[1] : 0.0f;
            if (isnan(a[0]) || isnan(d)) return NAN;
            const int k = d < 0.0f ? 0 : d > 4.0f ? 4 : (int)lroundf(d);
            const float m = powf(10.0f, (float)k);
            return roundf(a[0] * m) / m;
        }
        if (is("clamp")) {
            if (!args(3, 3)) return NAN;
            if (isnan(a[0]) || isnan(a[1]) || isnan(a[2])) return NAN;
            return a[0] < a[1] ? a[1] : a[0] > a[2] ? a[2] : a[0];
        }
        if (is("valid"))   return args(1, 1) ? (float)!isnan(a[0]) : NAN;
        if (is("default")) {
            if (!args(1, FORMULA_MAX_ARGS)) return NAN;
            for (int i = 0; i < n; i++) if (!isnan(a[i])) return a[i];
            return NAN;
        }
        if (is("isday")) {
            if (!args(2, 2)) return NAN;
            if (isnan(a[0]) || isnan(a[1]) || !env.isday) return NAN;
            return env.isday(a[0], a[1], env.ctx);
        }
        // the derived weather values: derived.h, the same numbers the station shows (metric: degC, %, m/s)
        if (is("dewpoint")) return args(2, 2) ? (isnan(a[0]) || isnan(a[1]) ? NAN : dewPointC(a[0], a[1])) : NAN;
        if (is("rh_at"))    return args(3, 3) ? formulaRhAt(a[0], a[1], a[2]) : NAN;
        if (is("feelslike")) {   // rh / wind without a value: that part does not apply (like the station's feels-like)
            if (!args(3, 3) || isnan(a[0])) return NAN;
            return feelsLikeC(a[0], isnan(a[1]) ? 0.0f : a[1], !isnan(a[1]), isnan(a[2]) ? 0.0f : a[2], !isnan(a[2]));
        }
        if (is("heatindex")) return args(2, 2) ? (isnan(a[0]) || isnan(a[1]) ? NAN : heatIndexC(a[0], a[1])) : NAN;
        if (is("windchill")) return args(2, 2) ? (isnan(a[0]) || isnan(a[1]) ? NAN : windChillC(a[0], a[1])) : NAN;
        if (is("cloudbase")) {
            if (!args(2, 2) || isnan(a[0]) || isnan(a[1])) return NAN;
            return cloudBaseM(a[0], dewPointC(a[0], a[1]));
        }
        if (is("abshum")) return args(2, 2) ? (isnan(a[0]) || isnan(a[1]) ? NAN : absHumidityGm3(a[0], a[1])) : NAN;
        if (is("wetbulb")) return args(2, 2) ? (isnan(a[0]) || isnan(a[1]) ? NAN : wetBulbC(a[0], a[1])) : NAN;
        if (is("wbgt")) return args(3, 3) ? (isnan(a[0]) || isnan(a[1]) || isnan(a[2]) ? NAN : wbgtC(a[0], a[1], a[2])) : NAN;   // wbgt(tg, ta, rh)
        // qnh(p, alt): the station pressure p (hPa) reduced to sea level from alt metres (the station's QNH: seaLevelPressureHpa)
        if (is("qnh")) return args(2, 2) ? (isnan(a[0]) || isnan(a[1]) ? NAN : seaLevelPressureHpa(a[0], (int)lroundf(a[1]))) : NAN;
        // et0(t, rh, wind, solar [, press]): mm/h at the node's site and time (FormulaEnv::site); press missing or without a value:
        // the pressure of the altitude (FAO-56 eq. 7; like feelslike, an optional part, it moves ET0 by well under 1 %)
        if (is("et0")) {
            if (!args(4, 5)) return NAN;
            FormulaSite s;
            if (isnan(a[0]) || isnan(a[1]) || isnan(a[2]) || isnan(a[3]) || !env.site || !env.site(s, env.ctx)) return NAN;
            return et0HourlyMm(a[0], a[1], a[2], a[3], n == 5 ? a[4] : NAN, s.latDeg, s.lonDeg, s.altM, s.unixUtc, s.windHeightM);
        }
        if (is("vpd")) {   // vpd(t, rh) of the air, vpd(t, rh, leaf_t) leaf VPD
            if (!args(2, 3) || isnan(a[0]) || isnan(a[1])) return NAN;
            if (n == 3) return isnan(a[2]) ? NAN : vpdLeafKpa(a[0], a[1], a[2]);
            return vpdKpa(a[0], a[1]);
        }
        return fail(FE_UNKNOWN_FUNC, at, fn), NAN;
    }

    float primary()
    {
        const size_t at = tokPos;
        switch (tok) {
            case T_NUM: { const float v = num; next(); return v; }
            case T_LP: {
                if (!enter(at)) return NAN;
                next();
                const float v = expr();
                if (bad() || !expect(T_RP, ")")) return NAN;
                depth--;
                return v;
            }
            case T_IF: return ifExpr();
            case T_NAME: {
                char n[FORMULA_NAME_MAX + 1];
                memcpy(n, name, sizeof(n));
                next();
                if (tok == T_LP) return call(n, at);
                float v = NAN;
                if (!env.lookup || !env.lookup(n, v, env.ctx)) return env.unknownIsMissing ? NAN : (fail(FE_UNKNOWN_NAME, at, n), NAN);
                return isfinite(v) ? v : NAN;
            }
            case T_END: return fail(FE_EXPECTED, at, "value"), NAN;
            case T_STR: return fail(FE_EXPECTED, at, "value"), NAN;   // a text only as a unit of convert()
            case T_BAD: return fail(FE_SYNTAX, at), NAN;
            default:    return fail(FE_EXPECTED, at, "value"), NAN;
        }
    }
};

} // namespace

FormulaResult formulaEval(const char* src, const FormulaEnv& env)
{
    FormulaResult r;
    const size_t len = src ? strlen(src) : 0;
    size_t i = 0;
    while (i < len && isspace((unsigned char)src[i])) i++;
    if (i == len) { r.err = FE_EMPTY; return r; }
    if (len > FORMULA_MAX_LEN) { r.err = FE_TOO_LONG; r.pos = (uint16_t)(FORMULA_MAX_LEN + 1); return r; }
    Parser ps(src, env);
    ps.next();
    const float v = ps.expr();
    if (!ps.bad() && ps.tok != T_END) ps.fail(FE_SYNTAX, ps.tokPos);
    r = ps.r;
    if (r.err == FE_OK && isfinite(v)) { r.has = true; r.value = v; }
    return r;
}

namespace {
bool nameCh(char c) { return isalnum((unsigned char)c) || c == '_'; }
bool dotIn(const char* s, size_t q) { return s[q] == '.' && nameCh(s[q + 1]); }
}

bool formulaRewriteNames(const char* src, FormulaRenameFn map, void* ctx, char* out, size_t len, bool* changed)
{
    if (changed) *changed = false;
    if (!len) return false;
    out[0] = '\0';
    if (!src) return true;
    size_t o = 0;
    bool ok = true, any = false;
    auto put = [&](const char* b, size_t n) {
        if (o + n >= len) { ok = false; return; }
        memcpy(out + o, b, n);
        o += n;
        out[o] = '\0';
    };
    static const char* const kw[] = { "if", "then", "elseif", "else", "endif", "and", "or", "not", "mod" };
    size_t p = 0;
    while (src[p] && ok) {
        const char c = src[p];
        if (const size_t ql = openQuote(src + p)) {   // a unit of convert(): untouched up to its closing quote
            size_t q = p + ql, cl = 0;
            while (src[q] && !(cl = openQuote(src + q))) q++;
            q += cl;
            put(src + p, q - p);
            p = q;
            continue;
        }
        if ((isdigit((unsigned char)c) && !digitLedName(src, p)) || (c == '.' && isdigit((unsigned char)src[p + 1]))) {   // a number: untouched
            size_t q = p;
            while (isdigit((unsigned char)src[q])) q++;
            if (src[q] == '.') { q++; while (isdigit((unsigned char)src[q])) q++; }
            while (nameCh(src[q]) || src[q] == '.') q++;   // "12a", "1.2.3": as they are
            put(src + p, q - p);
            p = q;
            continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_' || digitLedName(src, p))) { put(&src[p], 1); p++; continue; }
        size_t q = p;
        while (nameCh(src[q]) || dotIn(src, q)) q++;
        size_t after = q;
        while (src[after] && isspace((unsigned char)src[after])) after++;
        bool plain = src[after] == '(';   // a function name
        for (const char* k : kw) if (strlen(k) == q - p && !strncasecmp(src + p, k, q - p)) plain = true;
        size_t best = q;
        char repl[FORMULA_MAX_LEN + 1] = "";
        bool mapped = false;
        if (!plain) {
            char name[FORMULA_NAME_MAX + 1];
            auto tryName = [&](size_t end, char* r) {
                if (end - p > FORMULA_NAME_MAX) return false;
                memcpy(name, src + p, end - p); name[end - p] = '\0';
                return map(name, r, FORMULA_MAX_LEN + 1, ctx);
            };
            mapped = tryName(q, repl);
            size_t e = q;
            while (src[e] == '-' && nameCh(src[e + 1])) {   // a custom ID may contain '-': the longest known name wins
                e++;
                while (nameCh(src[e]) || dotIn(src, e)) e++;
                char r2[FORMULA_MAX_LEN + 1] = "";
                if (tryName(e, r2)) { best = e; mapped = true; memcpy(repl, r2, sizeof(repl)); }
            }
        }
        if (mapped) {
            put(repl, strlen(repl));
            if (strlen(repl) != best - p || strncmp(repl, src + p, best - p)) any = true;
        } else {
            put(src + p, best - p);
        }
        p = best;
    }
    if (!ok) { out[0] = '\0'; return false; }
    if (changed) *changed = any;
    return true;
}
