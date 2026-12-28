#include "station_derived.h"
#include "formula.h"
#include "globals.h"
#include "lsensors.h"
#include "names.h"
#include "sources.h"
#include "station_table.h"
#include "tables_lock.h"
#include "value_meta.h"
#include "value_read.h"
#include "value_ref.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// computed_run.cpp (the graph with the candidate); weak default for the host tests without it: fine
__attribute__((weak)) bool compDerivedCycleOk(const DfRefs&, char* path, size_t pathLen)
{
    if (path && pathLen) path[0] = '\0';
    return true;
}

constexpr DfInfo DF_INFO[DF_COUNT] = {
    { "dew",       "dewpoint({t}, {rh})",       VQ_TEMPERATURE, 2, { "t", "rh", nullptr }, { "temp", "hum", nullptr },
      { VQ_TEMPERATURE, VQ_HUMIDITY, VQ_NUMBER }, 0 },
    { "feels",     "feelslike({t}, {rh}, {w})", VQ_TEMPERATURE, 3, { "t", "rh", "w" }, { "temp", "hum", "wind" },
      { VQ_TEMPERATURE, VQ_HUMIDITY, VQ_WIND_SPEED }, 2 },
    { "vpd",       "vpd({t}, {rh})",            VQ_VPD,         2, { "t", "rh", nullptr }, { "temp", "hum", nullptr },
      { VQ_TEMPERATURE, VQ_HUMIDITY, VQ_NUMBER }, 5 },
    { "cloudbase", "cloudbase({t}, {rh})",      VQ_DISTANCE,    2, { "t", "rh", nullptr }, { "temp", "hum", nullptr },
      { VQ_TEMPERATURE, VQ_HUMIDITY, VQ_NUMBER }, 7 },
    { "qnh",       "qnh({p}, {alt})",           VQ_PRESSURE,    1, { "p", nullptr, nullptr }, { "press", nullptr, nullptr },
      { VQ_PRESSURE, VQ_NUMBER, VQ_NUMBER }, 9 },
    { "abshum",    "abshum({t}, {rh})",         VQ_ABS_HUMIDITY, 2, { "t", "rh", nullptr }, { "temp", "hum", nullptr },
      { VQ_TEMPERATURE, VQ_HUMIDITY, VQ_NUMBER }, 10 },
    // solar: W/m2 is a plain number (rf_keys.cpp "solar")
    { "et0_rate",  "et0({t}, {rh}, {wind}, {solar}, {press})", VQ_PRECIPITATION_RATE, 5, { "t", "rh", "wind", "solar", "press" },
      { "temp", "hum", "wind", "solar", "press" }, { VQ_TEMPERATURE, VQ_HUMIDITY, VQ_WIND_SPEED, VQ_NUMBER, VQ_PRESSURE }, 12 },
};
namespace {
constexpr bool slotsPacked(int i, int next)
{
    return i >= DF_COUNT ? next == DF_INPUT_SLOTS : DF_INFO[i].slot == next && slotsPacked(i + 1, next + DF_INFO[i].nIn);
}
}
static_assert(slotsPacked(0, 0), "the input slots follow each other in field order and fill DfRefs::in");

int dfOfKey(const char* key)
{
    if (!key) return -1;
    for (int i = 0; i < DF_COUNT; i++) if (!strcmp(DF_INFO[i].key, key)) return i;
    return -1;
}

namespace {
// The base fields an input may name, by their station key.
const char* const BASE_KEY[SV_COUNT] = { "temp", "wind", nullptr /* rain: no input takes it */, "uv", "lux", "press", "hum" };
}
const char* dfBaseKey(int sv) { return sv >= 0 && sv < SV_COUNT ? BASE_KEY[sv] : nullptr; }

namespace {
bool valueForm(const char* text)
{
    ValueRef r;
    return vrParse(text, r) && r.kind == VR_VALUE && !r.view[0];
}
}

int dfInputStationField(const char* text)
{
    const char* k = text ? compStationKeyOf(text) : nullptr;
    if (!k) return -1;
    for (int sv = 0; sv < SV_COUNT; sv++) if (BASE_KEY[sv] && !strcmp(BASE_KEY[sv], k)) return sv;
    return -1;
}

bool dfInputFormOk(const char* text) { return text && (!text[0] || dfInputStationField(text) >= 0 || valueForm(text)); }
bool dfOwnFormOk(const char* text)   { return text && (!text[0] || valueForm(text)); }

namespace {
// "@L3F9A2C.key" -> "<custom ID>.key" from t; false = the sensor is gone.
bool shownName(const char* ref, const LogicalSensorTable& t, char* out, size_t len)
{
    ValueRef r;
    if (!vrParse(ref, r) || r.kind != VR_VALUE) return false;
    const int e = lsFindByInternalId(t, r.internalId);
    return e >= 0 && (size_t)snprintf(out, len, "%s.%s", t[e].customId, r.key) < len;
}

// The name an input stands for in the formula: the default station field, another one, or a sensor's value.
bool inputName(const char* ref, const char* def, const LogicalSensorTable& t, char* out, size_t len)
{
    if (!ref[0]) return (size_t)snprintf(out, len, "%s.%s", COMP_STATION_NAME, def) < len;
    if (dfInputStationField(ref) >= 0) return strlcpy(out, ref, len) < len;
    return shownName(ref, t, out, len);
}
}

bool dfFormulaOf(int df, const DfRefs& refs, const LogicalSensorTable& t, bool qff, int altitudeM, char* out, size_t len)
{
    if (!len) return false;
    out[0] = '\0';
    if (df < 0 || df >= DF_COUNT || (df == DF_QNH && qff)) return false;
    if (refs.own[df][0]) {
        if (shownName(refs.own[df], t, out, len)) return true;
        out[0] = '\0';
        return false;
    }
    const DfInfo& f = DF_INFO[df];
    size_t o = 0;
    for (const char* p = f.pattern; *p;) {
        char name[FORMULA_NAME_MAX + 1] = "";
        size_t skip = 1;
        if (*p == '{') {
            const char* close = strchr(p, '}');
            const size_t l = close ? (size_t)(close - p - 1) : 0;
            if (l == 3 && !strncmp(p + 1, "alt", 3)) snprintf(name, sizeof name, altitudeKnown(altitudeM) ? "%d" : "?", altitudeM);   // "?": no altitude entered (dfEval gives no value)
            for (int i = 0; i < f.nIn && !name[0] && l; i++) {
                if (strlen(f.inName[i]) != l || strncmp(p + 1, f.inName[i], l)) continue;
                if (!inputName(refs.in[f.slot + i], f.inDefault[i], t, name, sizeof name)) { out[0] = '\0'; return false; }
            }
            if (name[0]) skip = l + 2;
        }
        const size_t nl = name[0] ? strlen(name) : 1;
        if (o + nl >= len || o + nl > FORMULA_MAX_LEN) { out[0] = '\0'; return false; }
        if (name[0]) memcpy(out + o, name, nl);
        else out[o] = *p;
        o += nl;
        out[o] = '\0';
        p += skip;
    }
    return true;
}

bool dfFormula(int df, char* out, size_t len)
{
    if (df < 0 || df >= DF_COUNT) { if (len) out[0] = '\0'; return false; }
    const DfInfo& f = DF_INFO[df];
    DfRefs r;   // only this field's rows (the rest stays empty)
    bool qff;
    int alt;
    bool ok = false;
    TablesGuard g;   // Config::derivedRef is written under it (dfSetRef)
    memcpy(r.own[df], gCfg.derivedRef.own[df], SV_REF_LEN);
    for (int i = 0; i < f.nIn; i++) memcpy(r.in[f.slot + i], gCfg.derivedRef.in[f.slot + i], SV_REF_LEN);
    qff = gCfg.pressReduction == 1;
    alt = gCfg.altitudeM;
    lsWithTable([&](const LogicalSensorTable& t) { ok = dfFormulaOf(df, r, t, qff, alt, out, len); });
    return ok;
}

bool dfIsDefault(int df)
{
    if (df < 0 || df >= DF_COUNT) return false;
    const DfInfo& f = DF_INFO[df];
    TablesGuard g;
    bool def = !gCfg.derivedRef.own[df][0];
    for (int i = 0; i < f.nIn; i++) def = def && !gCfg.derivedRef.in[f.slot + i][0];
    return def;
}

bool dfHasOwnValue(int df)
{
    if (df < 0 || df >= DF_COUNT) return false;
    TablesGuard g;
    return gCfg.derivedRef.own[df][0] != '\0';
}

namespace {
bool srcField(const SrcValues& s, int sv, float& v)
{
    switch (sv) {
        case SV_TEMP:  v = s.tempValid ? s.tempC : NAN; return true;
        case SV_HUM:   v = s.humValid ? s.humidity : NAN; return true;
        case SV_PRESS: v = s.pressValid ? s.pressAbsHpa : NAN; return true;
        case SV_UV:    v = s.uvIndexValid ? s.uvIndex : NAN; return true;
        case SV_LIGHT: v = s.lightValid ? s.lightLux : NAN; return true;
        default:       return false;
    }
}

// station.<base> from the source values; a sensor's value (no view) from the pool. Anything else: unknown (no value).
bool dfLookup(const char* n, float& v, void* ctx)
{
    const DfSource& s = *static_cast<const DfSource*>(ctx);
    v = NAN;
    const int sv = dfInputStationField(n);
    if (sv == SV_WIND) { if (s.windOn) v = s.windMs; return true; }
    if (const char* k = compStationKeyOf(n)) if (!strcmp(k, "solar")) { if (s.solarOn) v = s.solarWm2; return true; }   // et0's default
    if (sv >= 0) return s.src && srcField(*s.src, sv, v);
    NameRef r;
    bool ok = false;
    lsWithTable([&](const LogicalSensorTable& t) { ok = nameParse(n, t, r); });
    if (!ok || r.kind != NK_VALUE || r.view[0]) return false;
    uint32_t age;
    float x;
    if (vrdRead(r.owner, r.key, x, age)) v = x;
    return true;
}
}

bool dfInputNow(int df, int input, const DfSource& s, float& v)
{
    v = NAN;
    if (df < 0 || df >= DF_COUNT || input < 0 || input >= DF_INFO[df].nIn) return false;
    const DfInfo& f = DF_INFO[df];
    char ref[SV_REF_LEN];
    {
        TablesGuard g;
        strlcpy(ref, gCfg.derivedRef.in[f.slot + input], sizeof ref);
    }
    char name[FORMULA_NAME_MAX + 1] = "";
    bool ok = false;
    lsWithTable([&](const LogicalSensorTable& t) { ok = inputName(ref, f.inDefault[input], t, name, sizeof name); });
    if (!ok || !dfLookup(name, v, const_cast<DfSource*>(&s))) { v = NAN; return false; }
    return isfinite(v);
}

bool dfEval(int df, const DfSource& s, float& v)
{
    v = NAN;
    char f[FORMULA_MAX_LEN + 1];
    if (!dfFormula(df, f, sizeof f)) return false;
    if (!altitudeKnown(gCfg.altitudeM) && !dfHasOwnValue(df) && strstr(DF_INFO[df].pattern, "{alt}")) return false;   // needs the altitude, none entered
    FormulaEnv env;
    env.lookup = dfLookup;
    env.site = formulaSiteOf;
    env.ctx = const_cast<DfSource*>(&s);
    env.unknownIsMissing = true;
    const FormulaResult r = formulaEval(f, env);
    if (r.err != FE_OK || !r.has || !isfinite(r.value)) return false;
    v = r.value;
    return true;
}

bool dfRefCheck(int df, int input, const char* text, SvWhy& why, char* path, size_t pathLen)
{
    why = SVW_OK;
    if (path && pathLen) path[0] = '\0';
    if (df < 0 || df >= DF_COUNT || input < -1 || input >= DF_INFO[df].nIn || !text) { why = SVW_FORM; return false; }
    const DfInfo& f = DF_INFO[df];
    if (input < 0 ? !dfOwnFormOk(text) : !dfInputFormOk(text)) { why = SVW_FORM; return false; }
    if (text[0] && dfInputStationField(text) < 0) {   // a sensor's value: it exists and measures what the place takes
        ValueRef r;
        vrParse(text, r);
        LogicalSensor e;
        if (!lsGetByInternalId(r.internalId, e)) { why = SVW_UNKNOWN; return false; }
        if (vmQuantity(r.internalId, r.key) != (input < 0 ? f.quantity : f.inQuantity[input])) { why = SVW_QUANTITY; return false; }
    } else if (text[0]) {   // a station field: of the input's quantity
        if (svQuantity((StationValue)dfInputStationField(text)) != f.inQuantity[input]) { why = SVW_QUANTITY; return false; }
    }
    DfRefs cand;
    {
        TablesGuard g;
        cand = gCfg.derivedRef;
    }
    strlcpy(input < 0 ? cand.own[df] : cand.in[f.slot + input], text, SV_REF_LEN);
    if (!compDerivedCycleOk(cand, path, pathLen)) { why = SVW_CYCLE; return false; }
    return true;
}

void dfSetRef(int df, int input, const char* text)
{
    if (df < 0 || df >= DF_COUNT || input < -1 || input >= DF_INFO[df].nIn) return;
    TablesGuard g;
    char* dst = input < 0 ? gCfg.derivedRef.own[df] : gCfg.derivedRef.in[DF_INFO[df].slot + input];
    strlcpy(dst, text ? text : "", SV_REF_LEN);
}
