#include "config_migrate.h"
#include "out_fields.h"
#include <stdio.h>
#include <string.h>

const char* const CM_EXTRA_DEFAULTS[CMX_COUNT] = { "", "auto", "auto", "auto", "auto", "", "", "", "", "auto", "auto", "auto", "auto", "auto", "auto", "auto", "auto" };

namespace {
int probeOf(const char* v) { return v && v[0] == 'd' && v[1] == 's' && v[2] >= '1' && v[2] <= '3' && !v[3] ? v[2] - '1' : -1; }
bool hasAuto(int slot) { return slot != CMX_INDOOR && !(slot >= CMX_HUM1 && slot <= CMX_HUM4); }
// The old slot and the value of its sensor a field of the new tables stands for.
bool extraUse(const char* id, int& slot, const char* & key)
{
    if (!strcmp(id, "indoor_temp")) { slot = CMX_INDOOR; key = "temp"; return true; }
    if (!strcmp(id, "indoor_hum"))  { slot = CMX_INDOOR; key = "hum"; return true; }
    if (!strcmp(id, "pm1") || !strcmp(id, "pm25") || !strcmp(id, "pm10")) { slot = CMX_AIR; key = id; return true; }
    if (!strcmp(id, "snow")) { slot = CMX_SNOW; key = "dist"; return true; }
    const struct { const char* prefix; int first; int count; const char* key; } n[] = {
        { "soil_temp", CMX_SOIL1, 4, "temp" }, { "hum", CMX_HUM1, 4, "hum" }, { "moist", CMX_MOIST1, 4, "moist" }, { "leaf", CMX_LEAF1, 2, "leaf" } };
    for (size_t i = 0; i < sizeof n / sizeof n[0]; i++) {
        const size_t pl = strlen(n[i].prefix);
        if (strncmp(id, n[i].prefix, pl) || id[pl] < '1' || id[pl] > '0' + n[i].count || id[pl + 1]) continue;
        slot = n[i].first + (id[pl] - '1');
        key = n[i].key;
        return true;
    }
    return false;
}
} // namespace

bool cmExtraValid(int slot, const char* v)
{
    if (!v || !v[0]) return true;
    if (!strcmp(v, "auto")) return hasAuto(slot);
    if (slot == CMX_INDOOR && !strcmp(v, "board")) return true;
    if (probeOf(v) >= 0) return slot == CMX_INDOOR || (slot >= CMX_SOIL1 && slot <= CMX_SOIL4);
    return lsIsInternalId(v);
}

int cmExtraRefs(const char (*extraSrc)[8], const CmExtraIds& ids, OutRefs& out)
{
    int changed = 0;
    for (int t = 0; t < OFT_COUNT; t++) {
        const OfTable tab = ofFields(t);
        for (int f = 0; f < tab.n; f++) {
            int slot;
            const char* key;
            if (!extraUse(tab.f[f].id, slot, key) || slot < 0 || slot >= CMX_COUNT) continue;
            const char* v = extraSrc[slot];
            char ref[VR_TEXT_MAX];
            ref[0] = '\0';
            if (!strcmp(v, "auto")) strlcpy(ref, "auto", sizeof ref);
            else if (!v[0]) ref[0] = '\0';
            else if (!strcmp(v, "board")) { if (ids.board[0]) snprintf(ref, sizeof ref, "@%s.%s", ids.board, key); }
            else if (probeOf(v) >= 0) { if (ids.probe[probeOf(v)][0] && !strcmp(key, "temp")) snprintf(ref, sizeof ref, "@%s.temp", ids.probe[probeOf(v)]); }
            else if (lsIsInternalId(v)) snprintf(ref, sizeof ref, "@%s.%s", v, key);
            if (!strcmp(ref, "auto") && !ofRefValid(t, f, ref)) ref[0] = '\0';   // a field without Auto keeps its default
            if (!ofRefValid(t, f, ref)) continue;
            char cur[VR_TEXT_MAX];
            ofRefOf(out, t, f, cur, sizeof cur);
            if (strcmp(cur, ref) && ofSet(out, t, f, ref)) changed++;
        }
    }
    return changed;
}
