// The 4.0.x computed sensors -> computed values (config_migrate.h, ivo step 4g).
#include "config_migrate.h"
#include "settings_backup.h"
#include "reset_in_place.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// ---- computed sensors -> computed values ----
const CmComputedField CM_COMPUTED_FIELDS[VF_COUNT] = {
    { "temp",  VQ_TEMPERATURE, VKIND_MEASUREMENT },   // VF_TEMP
    { "hum",   VQ_HUMIDITY,    VKIND_MEASUREMENT },   // VF_HUM
    { "press", VQ_PRESSURE,    VKIND_MEASUREMENT },   // VF_PRESS
    { "wind",  VQ_WIND_SPEED,  VKIND_WIND_SPEED },    // VF_WIND
    { "gust",  VQ_WIND_SPEED,  VKIND_WIND_SPEED },    // VF_GUST
    { "dir",   VQ_NUMBER,      VKIND_DIRECTION },     // VF_DIR
    { "rain",  VQ_NUMBER,      VKIND_COUNTER },       // VF_RAIN
    { "uv",    VQ_NUMBER,      VKIND_MEASUREMENT },   // VF_UV
    { "lux",   VQ_ILLUMINANCE, VKIND_MEASUREMENT },   // VF_LUX
};

static void note(char* notes, size_t len, const char* fmt, const char* a, const char* b)
{
    if (!notes || !len) return;
    const size_t at = strlen(notes);
    if (at + 1 < len) snprintf(notes + at, len - at, fmt, a, b);
}

namespace {
// `<custom ID>_<field>` of a computed sensor (the 4.0.x form) -> `<custom ID>.<field>`
struct RenameCtx { const LogicalSensorTable* t; };
bool renameOld(const char* name, char* repl, size_t replLen, void* ctx)
{
    const LogicalSensorTable& t = *static_cast<RenameCtx*>(ctx)->t;
    for (int j = 0; j < COMP_GROUPS; j++) {
        const int e = lsFindBySourceId(t, compSensorId(j));
        if (e < 0 || !t[e].customId[0]) continue;
        const size_t l = strlen(t[e].customId);
        if (strncasecmp(name, t[e].customId, l) || name[l] != '_') continue;
        for (int f = 0; f < VF_COUNT; f++) {
            if (strcasecmp(name + l + 1, CM_COMPUTED_FIELDS[f].key)) continue;
            return (size_t)snprintf(repl, replLen, "%s.%s", t[e].customId, CM_COMPUTED_FIELDS[f].key) < replLen;
        }
    }
    return false;
}
}

int cmComputed(const CompSettingsV1& old, LogicalSensorTable& t, CompSettings& out, char* notes, size_t notesLen)
{
    resetInPlace(out);
    if (notes && notesLen) notes[0] = '\0';
    int count = 0, n = 0;
    for (int j = 0; j < COMP_SLOTS_V1 && j < COMP_GROUPS; j++) {
        bool any = false;
        for (int f = 0; f < VF_COUNT; f++) any = any || old.slot[j].f[f][0];
        if (!any && !old.slot[j].on) continue;
        if (lsFindBySourceId(t, compSensorId(j)) < 0) lsAdd(t, compSensorId(j), nullptr, lsRandom);
        out.on[j] = old.slot[j].on ? 1 : 0;
        RenameCtx rc{ &t };
        for (int f = 0; f < VF_COUNT; f++) {
            if (!old.slot[j].f[f][0]) continue;
            CompValue& v = out.v[n++];
            v.group = (uint8_t)j;
            v.quantity = CM_COMPUTED_FIELDS[f].quantity;
            v.kind = CM_COMPUTED_FIELDS[f].kind;
            strlcpy(v.key, CM_COMPUTED_FIELDS[f].key, sizeof(v.key));
            char text[FORMULA_MAX_LEN + 1];
            bool changed = false;
            if (formulaRewriteNames(old.slot[j].f[f], renameOld, &rc, text, sizeof(text), &changed)) strlcpy(v.f, text, sizeof(v.f));
            else {
                strlcpy(v.f, old.slot[j].f[f], sizeof(v.f));
                note(notes, notesLen, "%s: formula too long after renaming %s, old names kept\n", v.key, "");
                count++;
            }
        }
    }
    return count;
}

void cmComputedMeta(const CompSettings& s, const LogicalSensorTable& t, ValueMetaTable& vm)
{
    for (const CompValue& v : s.v) {
        if (!v.used()) continue;
        const int e = lsFindBySourceId(t, compSensorId(v.group));
        if (e >= 0) vmSet(vm, t[e].internalId, v.key, v.quantity, true);
    }
}

int cmComputedAlarms(AlarmRule* rules, const LogicalSensorTable& t, char* notes, size_t notesLen)
{
    // The 4.0.x alarms on a measurement of a computed sensor (AS_RF on an E2 entry) are value references since the rules are read
    // (alarms.cpp: `@iid.<key>`, the keys of the computed fields are the old measurement names). What is left to do here: the states
    // (silent / battery / reception / leak) never existed on a computed sensor - those rules are switched off.
    int changed = 0;
    for (int i = 0; i < ALARM_RULES; i++) {
        AlarmRule& r = rules[i];
        if (r.src != AS_STATUS || !r.statusIid[0]) continue;
        const int e = lsFindByInternalId(t, r.statusIid);
        if (e < 0 || compSlotOfId(t[e].sourceId) < 0) continue;
        r.enabled = 0;
        r.src = AS_OFF;
        note(notes, notesLen, "alarm %s: no such value on a computed sensor, switched off%s\n", r.name, "");
        changed++;
    }
    return changed;
}

int cmComputedSeries(SeriesDef defs[SERIES_MAX], const LogicalSensorTable& t, char* notes, size_t notesLen)
{
    int changed = 0;
    for (int i = 0; i < SERIES_MAX; i++) {
        SeriesDef& d = defs[i];
        if (!d.sensorInternalId[0] || seriesIsPool(d.field)) continue;
        const int e = lsFindByInternalId(t, d.sensorInternalId);
        if (e < 0 || compSlotOfId(t[e].sourceId) < 0) continue;
        uint8_t field; const char* key;
        switch (d.field) {
            case SF_TEMP:  field = SF_P_TEMPERATURE; key = "temp";  break;
            case SF_HUM:   field = SF_P_HUMIDITY;    key = "hum";   break;
            case SF_PRESS: field = SF_P_PRESSURE;    key = "press"; break;
            case SF_LUX:   field = SF_P_ILLUMINANCE; key = "lux";   break;
            case SF_UV:    field = SF_P_NUMBER;      key = "uv";    break;
            default:
                note(notes, notesLen, "series %s: no such value on a computed sensor, switched off%s\n", d.name, "");
                d = SeriesDef();
                changed++;
                continue;
        }
        d.field = field;
        strlcpy(d.valueKey, key, sizeof(d.valueKey));
        changed++;
    }
    return changed;
}

bool cmBackupComputed(JsonObject set)
{
    static const char* const fields[VF_COUNT] = { "temp", "hum", "press", "wind", "gust", "dir", "rain", "uv", "lux" };
    bool any = false;
    int row = 0;
    for (int j = 0; j < COMP_SLOTS_V1; j++) {
        char k[16];
        snprintf(k, sizeof(k), "cs%don", j);
        if (set[k].is<JsonVariantConst>() && !set[k].isNull()) {
            char text[8];
            backupValue(set[k], text, sizeof(text));
            set.remove(k);
            snprintf(k, sizeof(k), "cg%don", j);
            set[k] = text;
            any = true;
        }
        for (int f = 0; f < VF_COUNT; f++) {
            snprintf(k, sizeof(k), "cs%d_%s", j, fields[f]);
            if (set[k].isNull()) continue;
            char formula[FORMULA_MAX_LEN + 8];
            backupValue(set[k], formula, sizeof(formula));
            set.remove(k);
            any = true;
            if (!formula[0] || row >= COMP_VALUES) continue;
            char g[12], key[12], fm[12], q[12], kind[12], pos[12];
            snprintf(g, sizeof(g), "cv%dg", row); snprintf(key, sizeof(key), "cv%dk", row); snprintf(fm, sizeof(fm), "cv%df", row);
            snprintf(q, sizeof(q), "cv%dq", row); snprintf(kind, sizeof(kind), "cv%dt", row); snprintf(pos, sizeof(pos), "cv%dp", row);
            set[g] = j;
            set[key] = fields[f];
            set[fm] = formula;
            set[q] = VP_QUANTITIES[CM_COMPUTED_FIELDS[f].quantity].key;
            set[kind] = VALUE_KIND_KEYS[CM_COMPUTED_FIELDS[f].kind];
            set[pos] = row;
            row++;
        }
    }
    return any;
}
