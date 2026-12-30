#include "config_migrate_history.h"
#include "board_table.h"
#include "value_read.h"
#include <stdio.h>
#include <string.h>
#include <memory>
#include <string>
#include <stdlib.h>

namespace {
// The key of a wireless sensor's value by series field (the placeholders' / pool's names)
const char* radioKey(uint8_t f)
{
    switch (f) {
        case SF_TEMP: return "temp";   case SF_HUM: return "hum";      case SF_PRESS: return "press";
        case SF_UV: return "uv";       case SF_LUX: return "lux";      case SF_MOIST: return "moist";
        case SF_LEAF: return "leaf";   case SF_PM25: return "pm25";    case SF_PM10: return "pm10";
        case SF_CO2: return "co2";     case SF_LDIST: return "dist";   case SF_STRIKES: return "strikes";
        case SF_DIST: return "lightning_km"; case SF_EC: return "ec"; case SF_BATT: return "battv";
        case SF_SUPERCAP: return "supercap";
        default: return nullptr;
    }
}

// the board entry and key of a board series
bool boardEntry(uint8_t f, AirMask chips, int& index, const char*& key)
{
    int chip = -1;
    switch (f) {
        case SF_DS1: case SF_DS2: case SF_DS3: index = btIndexOfProbe(f - SF_DS1); key = "temp"; return true;
        case SF_SKY:   chip = AIR_MLX90614; key = "sky"; break;
        case SF_CLOUD: chip = AIR_MLX90614; key = "cloud"; break;
        case SF_BCO2:  chip = AIR_SCD41; key = "co2"; break;
        case SF_VBUS:  chip = airPowerChip(chips); key = "volt"; break;
        case SF_AMPS:  chip = airPowerChip(chips); key = "amps"; break;
        case SF_WATTS: chip = airPowerChip(chips); key = "watts"; break;
        case SF_AIN1: case SF_AIN2: case SF_AIN3: case SF_AIN4: {
            static const char* const k[4] = { "ain1", "ain2", "ain3", "ain4" };
            chip = AIR_ADS1115; key = k[f - SF_AIN1]; break;
        }
        case SF_BTEMP:  chip = airThChip(chips); key = "temp"; break;
        case SF_BHUM:   chip = airThChip(chips); key = "hum"; break;
        case SF_BPRESS: chip = airPressChip(chips); key = "press"; break;
        default: return false;
    }
    if (chip < 0) return false;
    index = btIndexOfChip(chip);
    return true;
}

bool refOf(const SeriesDef& d, const LogicalSensorTable& t, AirMask chips, char iid[LS_INTERNAL_ID_LEN + 1], char key[VP_KEY_LEN])
{
    if (!d.used()) return false;
    if (SERIES_FIELDS[d.field].board) {
        int index;
        const char* k;
        if (!boardEntry(d.field, chips, index, k)) return false;
        const int e = btFind(t, index);
        if (e < 0) return false;
        strlcpy(iid, t[e].internalId, LS_INTERNAL_ID_LEN + 1);
        strlcpy(key, k, VP_KEY_LEN);
        return true;
    }
    if (lsFindByInternalId(t, d.sensorInternalId) < 0) return false;
    strlcpy(iid, d.sensorInternalId, LS_INTERNAL_ID_LEN + 1);
    if (seriesIsPool(d.field)) { strlcpy(key, d.valueKey, VP_KEY_LEN); return true; }
    const char* k = radioKey(d.field);
    if (!k) return false;
    strlcpy(key, k, VP_KEY_LEN);
    return true;
}

const uint8_t PALETTE[8][3] = { { 0x3b, 0x82, 0xf6 }, { 0x22, 0xc5, 0x5e }, { 0xf5, 0x9e, 0x0b }, { 0xef, 0x44, 0x44 },
                                { 0xa8, 0x55, 0xf7 }, { 0x14, 0xb8, 0xa6 }, { 0xec, 0x48, 0x99 }, { 0x84, 0xcc, 0x16 } };

void note(char* notes, size_t len, const char* fmt, const char* a, const char* b = "")
{
    if (!notes || !len) return;
    const size_t at = strlen(notes);
    if (at + 1 < len) snprintf(notes + at, len - at, fmt, a, b);
}
} // namespace

bool cmSeriesRef(const SeriesDef& d, const LogicalSensorTable& t, AirMask chips, char out[HIST_REF_LEN])
{
    char iid[LS_INTERNAL_ID_LEN + 1], key[VP_KEY_LEN];
    if (!refOf(d, t, chips, iid, key)) return false;
    HcRef r;
    strlcpy(r.iid, iid, sizeof r.iid);
    strlcpy(r.key, key, sizeof r.key);
    return hcRefFormat(r, out, HIST_REF_LEN) > 0;
}

int cmSeries(const SeriesDef defs[SERIES_MAX], const LogicalSensorTable& t, AirMask chips, HistCfg& h, DashCfg& d,
             HistMigSeries* map, int& nMap, char* notes, size_t notesLen, HcResolveFn fn)
{
    int count = 0;
    nMap = 0;
    if (notes && notesLen) notes[0] = '\0';
    int color = 0;
    for (int i = 0; i < SERIES_MAX; i++) {
        const SeriesDef& s = defs[i];
        if (!s.used()) continue;
        char ref[HIST_REF_LEN];
        if (!cmSeriesRef(s, t, chips, ref)) { count++; note(notes, notesLen, "series \"%s\": sensor not found, dropped\n", s.name); continue; }
        HcInfo info;
        if (!hcResolveText(ref, info, fn)) { count++; note(notes, notesLen, "series \"%s\": value not resolvable, dropped\n", s.name); continue; }
        // the aggregation: the series' own where the kind allows it, else the default
        uint8_t agg = s.agg == SA_DEFAULT ? (uint8_t)HAGG_DEFAULT : s.agg;
        if (agg != HAGG_DEFAULT && !hcAggAllowed(info.kind, agg)) {
            count++;
            note(notes, notesLen, "series \"%s\": aggregation not allowed for this value, default used\n", s.name);
            agg = HAGG_DEFAULT;
        }
        const uint8_t eff = agg == HAGG_DEFAULT ? histDefaultAgg(info.kind, info.key) : agg;
        // the recorded value: an existing one stays
        int row = hcFind(h, ref);
        if (row < 0) {
            if (h.n >= HIST_VALUES_MAX) { count++; note(notes, notesLen, "series \"%s\": too many recorded values, dropped\n", s.name); continue; }
            row = h.n++;
            h.v[row] = HistValue();
            strlcpy(h.v[row].ref, ref, sizeof h.v[row].ref);
            h.v[row].agg = agg;
        } else if (hcEffectiveAgg(h.v[row], info) != eff) {
            count++;
            note(notes, notesLen, "series \"%s\": the value is recorded with another aggregation already, kept\n", s.name);
        }
        // the history mapping for the tier conversion (the effective aggregation of the recorded value)
        if (nMap < HIST_MIG_SERIES_MAX) {
            map[nMap] = HistMigSeries();
            map[nMap].key = seriesKey(s);
            strlcpy(map[nMap].ref, ref, sizeof map[nMap].ref);
            map[nMap].step = SERIES_FIELDS[s.field].step;
            map[nMap].agg = hcEffectiveAgg(h.v[row], info);
            nMap++;
        }
        // its chart
        if (d.n < DASH_CHARTS_MAX) {
            DashChart& c = d.ch[d.n++];
            c = DashChart();
            strlcpy(c.title, s.name, sizeof c.title);
            c.n = 1;
            strlcpy(c.c[0].ref, ref, sizeof c.c[0].ref);
            c.c[0].r = PALETTE[color % 8][0]; c.c[0].g = PALETTE[color % 8][1]; c.c[0].b = PALETTE[color % 8][2];
            color++;
        } else {
            count++;
            note(notes, notesLen, "series \"%s\": too many charts, no chart made\n", s.name);
        }
    }
    return count;
}

int cmSeriesMeta(const SeriesDef defs[SERIES_MAX], const LogicalSensorTable& t, AirMask chips, ValueMetaTable& vm)
{
    int changed = 0;
    for (int i = 0; i < SERIES_MAX; i++) {
        char iid[LS_INTERNAL_ID_LEN + 1], key[VP_KEY_LEN];
        if (!refOf(defs[i], t, chips, iid, key)) continue;
        const int m = vmFind(vm, iid, key);
        uint8_t q = m >= 0 ? vm.e[m].quantity : seriesIsPool(defs[i].field) ? seriesPoolQuantity(defs[i].field) : vmDefaultQuantity(iid, key);
        if (m >= 0 && vmMetaOut(vm.e[m]) && seriesIsPool(defs[i].field) == false) continue;
        if (m >= 0 && seriesIsPool(defs[i].field)) q = vm.e[m].quantity;   // the user's choice stays
        if (m >= 0 && vmMetaOut(vm.e[m])) continue;
        if (vmSet(vm, iid, key, q, true)) changed++;
    }
    return changed;
}

int cmSeriesPlaceholders(const SeriesDef defs[SERIES_MAX], const LogicalSensorTable& t, AirMask chips, const char* in, char* out,
                         size_t len, int* kept)
{
    int done = 0;
    size_t o = 0;
    if (!len) return 0;
    auto put = [&](const char* s, size_t n) {
        for (size_t i = 0; i < n; i++) { if (o + 1 >= len) { if (kept) (*kept)++; return false; } out[o++] = s[i]; }
        return true;
    };
    for (const char* p = in; *p;) {
        if (*p == '{' && !strncmp(p + 1, "series_", 7) && p[8] >= '1' && p[8] <= '9') {
            const char* q = p + 8;
            int n = 0;
            while (*q >= '0' && *q <= '9' && n < 1000) n = n * 10 + (*q++ - '0');
            const char* rest = q;   // ":fmt}" or "}"
            const char* close = strchr(rest, '}');
            char iid[LS_INTERNAL_ID_LEN + 1], key[VP_KEY_LEN];
            if (close && (*rest == '}' || *rest == ':') && n >= 1 && n <= SERIES_MAX && refOf(defs[n - 1], t, chips, iid, key) && !strchr(key, '_')) {
                char head[64];
                const int hl = snprintf(head, sizeof head, "{@%s_%s", iid, key);
                if (!put(head, (size_t)hl) || !put(rest, (size_t)(close - rest + 1))) { out[o] = '\0'; return done; }
                p = close + 1;
                done++;
                continue;
            }
            if (kept) (*kept)++;
        }
        if (!put(p, 1)) break;
        p++;
    }
    out[o] = '\0';
    return done;
}

namespace {
// A form value (text or number) as text; "" when absent
struct FieldText {
    char b[64];
    explicit FieldText(JsonVariantConst v)
    {
        b[0] = '\0';
        if (v.isNull()) return;
        if (v.is<const char*>()) strlcpy(b, v.as<const char*>(), sizeof b);
        else snprintf(b, sizeof b, "%ld", v.as<long>());
    }
    const char* c_str() const { return b; }
    long toInt() const { return strtol(b, nullptr, 10); }
};
FieldText fieldString(JsonVariantConst v) { return FieldText(v); }
// "station.temp" / "@L3F9A2C.moist" -> "station_temp" / "L3F9A2C_moist" (the tail of the field names)
void fieldTail(const char* ref, char* out, size_t len)
{
    snprintf(out, len, "%s", ref[0] == '@' ? ref + 1 : ref);
    for (char* c = out; *c; c++) if (*c == '.') { *c = '_'; break; }
}
}

bool cmBackupSeries(JsonObject set, const LogicalSensorTable& t, AirMask chips, HcResolveFn fn)
{
    if (set["se0n"].isNull() && set["se0v"].isNull() && set["se0s"].isNull()) return false;
    std::unique_ptr<SeriesDef[]> defs(new (std::nothrow) SeriesDef[SERIES_MAX]);
    std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
    std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
    std::unique_ptr<HistMigSeries[]> map(new (std::nothrow) HistMigSeries[HIST_MIG_SERIES_MAX]);
    if (!defs || !h || !d || !map) return false;
    char k[12];
    for (int i = 0; i < SERIES_MAX; i++) {
        SeriesDef& s = defs[i];
        snprintf(k, sizeof k, "se%dn", i);
        seriesCleanName(fieldString(set[k]).c_str(), s.name, sizeof s.name);
        char key[VP_KEY_LEN] = "";
        char src[8] = "";
        int field = -1;
        snprintf(k, sizeof k, "se%dv", i);
        if (!set[k].isNull()) {
            if (!seriesChoiceParse(fieldString(set[k]).c_str(), src, field, key)) field = -1;
        } else {
            snprintf(k, sizeof k, "se%ds", i);
            strlcpy(src, fieldString(set[k]).c_str(), sizeof src);
            snprintf(k, sizeof k, "se%df", i);
            field = (int)fieldString(set[k]).toInt();
            snprintf(k, sizeof k, "se%dk", i);
            strlcpy(key, fieldString(set[k]).c_str(), sizeof key);
        }
        snprintf(k, sizeof k, "se%dq", i);
        if (field >= SF_POOL_FIRST && field < SF_COUNT && !set[k].isNull()) {
            const long q = fieldString(set[k]).toInt();
            if (q >= 0 && q < VQ_COUNT) field = SF_POOL_FIRST + (int)q;
        }
        if (field < 0 || field >= SF_COUNT) continue;
        s.field = (uint8_t)field;
        if (strcmp(src, "B")) strlcpy(s.sensorInternalId, src, sizeof s.sensorInternalId);
        if (seriesIsPool(s.field)) strlcpy(s.valueKey, key, sizeof s.valueKey);
        snprintf(k, sizeof k, "se%da", i);
        const long a = set[k].isNull() ? -1 : fieldString(set[k]).toInt();
        seriesSetAgg(s, a >= 0 && a < SA_COUNT ? (uint8_t)a : (uint8_t)SA_DEFAULT);
        if (!s.name[0]) strlcpy(s.name, seriesIsPool(s.field) ? key : SERIES_FIELDS[s.field].key, sizeof s.name);
        if (!s.used()) s = SeriesDef();
    }
    mdHistory(*h, HMP_BATTERY | HMP_UVINPUT | HMP_DS1 | HMP_DS2 | HMP_DS3, t);
    mdDashboard(*d, *h, t);
    int nMap = 0;
    cmSeries(defs.get(), t, chips, *h, *d, map.get(), nMap, nullptr, 0, fn);
    for (int i = 0; i < h->n; i++) {
        char tail[48], f[56];
        fieldTail(h->v[i].ref, tail, sizeof tail);
        snprintf(f, sizeof f, "vh_%s", tail); set[f] = "1";
        if (h->v[i].agg != HAGG_DEFAULT) { snprintf(f, sizeof f, "va_%s", tail); set[f] = HIST_AGG_KEYS[h->v[i].agg]; }
        if (h->v[i].band) { snprintf(f, sizeof f, "vb_%s", tail); set[f] = "1"; }
    }
    for (int i = 0; i < SERIES_MAX; i++) {   // the out flags (cmSeriesMeta): the converted sensors' values
        char ref[HIST_REF_LEN];
        if (!defs[i].used() || !cmSeriesRef(defs[i], t, chips, ref) || ref[0] != '@') continue;
        char tail[48], f[56];
        fieldTail(ref, tail, sizeof tail);
        snprintf(f, sizeof f, "vo_%s", tail); set[f] = "1";
    }
    set["dhn"] = d->n;
    for (int i = 0; i < d->n; i++) {
        const DashChart& c = d->ch[i];
        char f[32];   // "dh<int>c<int>" fits for any int (GCC checks the full range)
        snprintf(f, sizeof f, "dh%dt", i); set[f] = std::string(c.title);
        snprintf(f, sizeof f, "dh%dg", i); set[f] = std::string(c.group);
        for (int j = 0; j < c.n; j++) {
            char col[8];
            dashColorText(c.c[j], col);
            snprintf(f, sizeof f, "dh%dc%d", i, j); set[f] = std::string(c.c[j].ref);
            snprintf(f, sizeof f, "dh%dk%d", i, j); set[f] = std::string(col);
        }
    }
    for (int i = 0; i < SERIES_MAX; i++)
        for (const char* x : { "n", "v", "s", "f", "k", "q", "a" }) { snprintf(k, sizeof k, "se%d%s", i, x); set.remove(k); }
    return true;
}

void histMigRefsFrom(const LogicalSensorTable& t, HistMigRefs& refs)
{
    auto refOf = [&](int bidx, const char* key, char* out) {
        const int e = btFind(t, bidx);
        out[0] = '\0';
        if (e >= 0) snprintf(out, HIST_REF_LEN, "@%s.%s", t[e].internalId, key);
    };
    refOf(btIndexOfPcb(BT_PCB_BATTERY), "volt", refs.battery);
    refOf(btIndexOfPcb(BT_PCB_UVINPUT), "volt", refs.uvinput);
    for (int i = 0; i < 3; i++) refOf(btIndexOfProbe(i), "temp", refs.ds[i]);
}
