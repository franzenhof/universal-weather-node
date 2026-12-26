#include "settings_backup_values.h"
#include "json_copy.h"
#include "station_table.h"
#include "reset_in_place.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {
// A correction as text, like the Values tab shows it ("1.016", 7 digits; strtof() gives the same float back - the JSON number parser would not).
void putNum(JsonObject o, const char* name, float f) { char b[24]; snprintf(b, sizeof b, "%.7g", (double)f); o[jcopy(name)] = jcopy(b); }
float getNum(JsonObjectConst o, const char* name, float def)
{
    JsonVariantConst v = o[name];
    if (v.is<const char*>()) { char* e; const float f = strtof(v.as<const char*>(), &e); return *e ? NAN : f; }
    return v.is<float>() ? v.as<float>() : def;
}

bool ownerKnown(const LogicalSensorTable& s, const char* iid) { return !strcmp(iid, VM_STATION) || lsFindByInternalId(s, iid) >= 0; }

bool keyOk(const char* k, bool station = false)
{
    if (station && k && stKeyIndex(k) >= 0) return true;   // a row of the station table: "rain.week" is a named view
    const size_t n = k ? strlen(k) : 0;
    if (!n || n >= VP_KEY_LEN) return false;
    for (size_t i = 0; i < n; i++) if (!((k[i] >= 'a' && k[i] <= 'z') || (k[i] >= '0' && k[i] <= '9') || k[i] == '_')) return false;
    return true;
}

// "@L3F9A2C.temp" / "station.temp": the owner is known; refs of other forms are damaged
bool refKnown(const LogicalSensorTable& s, const char* ref)
{
    HcRef r;
    if (!hcRefParse(ref, r)) return false;
    return r.station || lsFindByInternalId(s, r.iid) >= 0;
}
}

void backupValueMeta(JsonArray a, const ValueMetaTable& t)
{
    for (int i = 0; i < t.n; i++) {
        const ValueMeta& m = t.e[i];
        if (!m.internalId[0]) continue;
        JsonObject o = a.add<JsonObject>();
        o["id"] = jcopy(m.internalId);
        o["key"] = jcopy(m.key);
        o["quantity"] = VP_QUANTITIES[m.quantity < VQ_COUNT ? (int)m.quantity : (int)VQ_NUMBER].key;
        if (m.kind && m.kind < VKIND_COUNT) o["kind"] = VALUE_KIND_KEYS[m.kind];
        if (m.inUnit) o["inUnit"] = m.inUnit;
        if (m.outSet) {
            JsonObject out = o["out"].to<JsonObject>();
            for (int b = 0; b < OB_COUNT; b++) if (m.outSet & obMask((OutBit)b)) out[jcopy(OUT_BIT_KEYS[b])] = (m.outMask & obMask((OutBit)b)) != 0;
        }
        if (m.corrF != 1.0f) putNum(o, "corrF", m.corrF);
        if (m.corrO != 0.0f) putNum(o, "corrO", m.corrO);
    }
}

bool backupReadValueMeta(JsonVariantConst a, const LogicalSensorTable& sensors, ValueMetaTable& t, int* skipped)
{
    resetInPlace(t);
    if (skipped) *skipped = 0;
    if (!a.is<JsonArrayConst>()) return false;
    for (JsonObjectConst o : a.as<JsonArrayConst>()) {
        const char* id = o["id"] | "";
        const char* key = o["key"] | "";
        const int q = vpQuantityByKey(o["quantity"] | "");
        const char* kk = o["kind"] | "";
        const int kind = kk[0] ? vmKindByKey(kk) : 0;
        const int unit = o["inUnit"] | 0;
        const float cf = getNum(o, "corrF", 1.0f), co = getNum(o, "corrO", 0.0f);
        bool ok = keyOk(key, !strcmp(id, VM_STATION)) && strlen(id) <= LS_INTERNAL_ID_LEN && ownerKnown(sensors, id) && q >= 0 && q < VQ_COUNT && kind >= 0
                  && unit >= 0 && unit <= 255 && isfinite(cf) && cf != 0.0f && isfinite(co) && t.n < VM_MAX;
        ValueMeta m;
        if (ok) {
            for (int i = 0; i < t.n; i++) if (!strcmp(t.e[i].internalId, id) && !strcmp(t.e[i].key, key)) ok = false;   // twice
        }
        if (ok) {
            strlcpy(m.internalId, id, sizeof(m.internalId));
            strlcpy(m.key, key, sizeof(m.key));
            m.quantity = (uint8_t)q; m.kind = (uint8_t)kind; m.inUnit = (uint8_t)unit; m.corrF = cf; m.corrO = co;
            if (o["out"].is<JsonObjectConst>()) {
                for (JsonPairConst kv : o["out"].as<JsonObjectConst>()) {
                    const int b = obByKey(kv.key().c_str());
                    if (b < 0) continue;   // an output this firmware does not have
                    m.outSet |= obMask((OutBit)b);
                    if (kv.value().as<bool>()) m.outMask |= obMask((OutBit)b);
                }
            }
            t.e[t.n++] = m;
        } else if (skipped) (*skipped)++;
    }
    return true;
}

void backupViewMeta(JsonArray a, const ViewMetaTable& t)
{
    for (int i = 0; i < t.n; i++) {
        const ViewMeta& m = t.e[i];
        JsonObject o = a.add<JsonObject>();
        o["id"] = jcopy(m.internalId);
        o["key"] = jcopy(m.key);
        o["view"] = jcopy(viewName((ViewId)m.view));
        JsonArray out = o["out"].to<JsonArray>();
        for (int b = 0; b < OB_COUNT; b++) if (m.outMask & obMask((OutBit)b)) out.add(OUT_BIT_KEYS[b]);
    }
}

bool backupReadViewMeta(JsonVariantConst a, const LogicalSensorTable& sensors, ViewMetaTable& t, int* skipped)
{
    resetInPlace(t);
    if (skipped) *skipped = 0;
    if (!a.is<JsonArrayConst>()) return false;
    for (JsonObjectConst o : a.as<JsonArrayConst>()) {
        const char* id = o["id"] | "";
        const char* key = o["key"] | "";
        const ViewId view = viewByName(o["view"] | "");
        bool ok = view != VW_NONE && keyOk(key) && strlen(id) <= LS_INTERNAL_ID_LEN && (!strcmp(id, VM_STATION) || lsFindByInternalId(sensors, id) >= 0);
        if (ok && o["out"].is<JsonArrayConst>()) {
            bool any = false;
            for (JsonVariantConst v : o["out"].as<JsonArrayConst>()) {
                const int b = obByKey(v | "");
                if (b < 0) continue;   // an output this firmware does not have
                ok = vwmSetBitIn(t, id, key, view, (OutBit)b, true) && ok;
                any = true;
            }
            ok = ok && any;
        } else ok = false;
        if (!ok && skipped) (*skipped)++;
    }
    return true;
}

void backupHistory(JsonArray a, const HistCfg& h)
{
    for (int i = 0; i < h.n; i++) {
        JsonObject o = a.add<JsonObject>();
        o["ref"] = jcopy(h.v[i].ref);
        if (h.v[i].agg < HAGG_COUNT) o["agg"] = HIST_AGG_KEYS[h.v[i].agg];
        if (h.v[i].band) o["band"] = true;
    }
}

bool backupReadHistory(JsonVariantConst a, const LogicalSensorTable& sensors, HistCfg& h, int* skipped)
{
    resetInPlace(h);
    if (skipped) *skipped = 0;
    if (!a.is<JsonArrayConst>()) return false;
    for (JsonObjectConst o : a.as<JsonArrayConst>()) {
        const char* ref = o["ref"] | "";
        const char* ak = o["agg"] | "";
        const int agg = ak[0] ? histAggByKey(ak) : (int)HAGG_DEFAULT;
        bool ok = strlen(ref) < HIST_REF_LEN && refKnown(sensors, ref) && agg != -1 && h.n < HIST_VALUES_MAX && hcFind(h, ref) < 0;
        if (!ok) { if (skipped) (*skipped)++; continue; }
        HistValue& v = h.v[h.n++];
        strlcpy(v.ref, ref, sizeof(v.ref));
        v.agg = (uint8_t)agg;
        v.band = o["band"].as<bool>() ? 1 : 0;
    }
    return true;
}

void backupDashboard(JsonArray a, const DashCfg& d)
{
    for (int i = 0; i < d.n; i++) {
        const DashChart& c = d.ch[i];
        JsonObject o = a.add<JsonObject>();
        o["title"] = jcopy(c.title);
        o["group"] = jcopy(c.group);
        JsonArray cv = o["curves"].to<JsonArray>();
        for (int j = 0; j < c.n; j++) {
            JsonObject k = cv.add<JsonObject>();
            k["ref"] = jcopy(c.c[j].ref);
            char col[8];
            dashColorText(c.c[j], col);
            k["color"] = jcopy(col);
        }
    }
}

bool backupReadDashboard(JsonVariantConst a, const LogicalSensorTable& sensors, DashCfg& d, int* skipped)
{
    resetInPlace(d);
    if (skipped) *skipped = 0;
    if (!a.is<JsonArrayConst>()) return false;
    for (JsonObjectConst o : a.as<JsonArrayConst>()) {
        if (d.n >= DASH_CHARTS_MAX) { if (skipped) (*skipped)++; continue; }
        DashChart& c = d.ch[d.n];
        c = DashChart();
        strlcpy(c.title, o["title"] | "", sizeof(c.title));
        strlcpy(c.group, o["group"] | "", sizeof(c.group));
        for (JsonObjectConst k : o["curves"].as<JsonArrayConst>()) {
            const char* ref = k["ref"] | "";
            if (c.n >= DASH_CURVES_MAX || strlen(ref) >= HIST_REF_LEN || !refKnown(sensors, ref)) { if (skipped) (*skipped)++; continue; }
            DashCurve& cv = c.c[c.n++];
            strlcpy(cv.ref, ref, sizeof(cv.ref));
            if (!dashColorParse(k["color"] | "", cv)) { cv.r = 0x80; cv.g = 0x80; cv.b = 0x80; }
        }
        if (c.n || c.title[0]) d.n++; else if (skipped) (*skipped)++;   // a chart without curve and title is nothing
    }
    return true;
}

void backupRecords(JsonArray a, const RecStore& s)
{
    for (int i = 0; i < s.n; i++) a.add(jcopy(s.e[i].ref));
}

bool backupReadRecords(JsonVariantConst a, const LogicalSensorTable& sensors, char (*refs)[REC_REF_LEN], int& n, int* skipped)
{
    n = 0;
    if (skipped) *skipped = 0;
    if (!a.is<JsonArrayConst>()) return false;
    for (JsonVariantConst v : a.as<JsonArrayConst>()) {
        const char* ref = v | "";
        bool ok = strlen(ref) < REC_REF_LEN && refKnown(sensors, ref) && n < REC_VALUES_MAX;
        for (int i = 0; ok && i < n; i++) ok = strcmp(refs[i], ref) != 0;
        if (!ok) { if (skipped) (*skipped)++; continue; }
        strlcpy(refs[n++], ref, REC_REF_LEN);
    }
    return true;
}
