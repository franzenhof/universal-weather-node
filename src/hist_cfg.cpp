#include "hist_cfg.h"
#include "station_table.h"
#include "board_table.h"
#include "computed.h"
#include "value_meta.h"
#include "value_read.h"
#include "view_meta.h"
#include "reset_in_place.h"
#include <string.h>

const char* const HIST_AGG_KEYS[HAGG_COUNT] = { "mean", "sum", "min", "max" };

int histAggByKey(const char* key)
{
    if (!key) return -1;
    for (int i = 0; i < HAGG_COUNT; i++) if (!strcmp(key, HIST_AGG_KEYS[i])) return i;
    return -1;
}

// ---- references ----
namespace {
bool keyOk(const char* s, bool dots = false)   // dots: a station row is "<base>.<view>"
{
    const size_t n = s ? strlen(s) : 0;
    if (!n || n >= VP_KEY_LEN) return false;
    for (size_t i = 0; i < n; i++) if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_' || (dots && s[i] == '.'))) return false;
    return true;
}
constexpr const char* STATION_PREFIX = "station.";
constexpr size_t STATION_PREFIX_LEN = 8;
}

namespace {
bool viewRecordable(uint8_t v) { return v == VW_RATE || v == VW_AVG10M || v == VW_GUST10M || v == VW_TREND1H || v == VW_TREND3H; }
}

bool hcViewAllowed(uint8_t kind, uint8_t view)
{
    if (!viewOffered(kind, (ViewId)view)) return false;
    switch (view) {
        case VW_RATE:    return kind == VKIND_COUNTER;
        case VW_AVG10M:  return true;   // measurement, wind speed (the WMO mean), direction (the vector mean)
        case VW_GUST10M: return kind == VKIND_WIND_SPEED;
        case VW_TREND1H: case VW_TREND3H: return kind == VKIND_MEASUREMENT || kind == VKIND_WIND_SPEED;
        default:         return false;
    }
}

bool hcRefParse(const char* ref, HcRef& r)
{
    r = HcRef();
    if (!ref || !ref[0]) return false;
    if (!strncmp(ref, STATION_PREFIX, STATION_PREFIX_LEN)) {
        const StRef sr = stRefParse(ref + STATION_PREFIX_LEN);
        if (!sr.ok) return false;
        if (sr.view != VW_NONE) {   // a view of a base row that is no named row (a named row is a row of its own)
            if (sr.base < 0 || !hcViewAllowed(COMP_STATION[sr.base].kind, sr.view)) return false;
            r.station = true;
            r.view = sr.view;
            strlcpy(r.key, sr.key, sizeof(r.key));
            return true;
        }
        if (!keyOk(ref + STATION_PREFIX_LEN, true)) return false;   // a named row or a base row
        r.station = true;
        strlcpy(r.key, ref + STATION_PREFIX_LEN, sizeof(r.key));
        return true;
    }
    if (ref[0] != '@' || strlen(ref) < 1 + LS_INTERNAL_ID_LEN + 2 || ref[1 + LS_INTERNAL_ID_LEN] != '.') return false;
    memcpy(r.iid, ref + 1, LS_INTERNAL_ID_LEN);
    r.iid[LS_INTERNAL_ID_LEN] = '\0';
    if (!lsIsInternalId(r.iid)) { r = HcRef(); return false; }
    const char* key = ref + 2 + LS_INTERNAL_ID_LEN;
    const char* dot = strrchr(key, '.');
    char base[VP_KEY_LEN];
    if (dot) {   // "<key>.<view>"
        const ViewId v = viewByName(dot + 1);
        const size_t n = (size_t)(dot - key);
        if (!viewRecordable(v) || !n || n >= sizeof base) { r = HcRef(); return false; }   // the kind is checked by hcResolve()
        memcpy(base, key, n);
        base[n] = '\0';
        r.view = v;
        key = base;
    }
    if (!keyOk(key)) { r = HcRef(); return false; }
    strlcpy(r.key, key, sizeof(r.key));
    return true;
}

size_t hcRefFormat(const HcRef& r, char* out, size_t len)
{
    const char* vn = r.view != VW_NONE ? viewName((ViewId)r.view) : "";
    const char* dot = vn[0] ? "." : "";
    const int n = r.station ? snprintf(out, len, "station.%s%s%s", r.key, dot, vn) : snprintf(out, len, "@%s.%s%s%s", r.iid, r.key, dot, vn);
    return n > 0 && (size_t)n < len && (size_t)n < (size_t)HIST_REF_LEN ? (size_t)n : 0;
}

namespace {
// A recorded view: the column holds the view's result, so kind and quantity are those of the result (rate of a depth = a rate,
// a trend of a temperature = a temperature difference, a gust = a wind speed, a mean of a direction stays a direction).
bool hcViewResult(const HcRef& r, HcInfo& out)
{
    if (r.view == VW_NONE) return true;
    if (!hcViewAllowed(out.kind, r.view)) return false;
    out.view = r.view;
    out.quantity = viewResultQuantity((ViewId)r.view, out.quantity);
    out.wrap = 0;
    if (r.view == VW_RATE || r.view == VW_TREND1H || r.view == VW_TREND3H) out.kind = VKIND_MEASUREMENT;
    return true;
}
}

bool hcResolve(const HcRef& r, HcInfo& out)
{
    out = HcInfo();
    strlcpy(out.key, r.key, sizeof(out.key));
    if (r.station) {
        const CompStationValue* sv = compStationFind(r.key);
        // the base rows of sun and wind run have no increase per cycle to record (their periods are views, not recorded)
        if (!sv || !strcmp(r.key, "sun") || !strcmp(r.key, "wind_run")) return false;
        out.valid = out.station = true;
        out.quantity = sv->quantity;
        out.kind = sv->kind;
        return hcViewResult(r, out);
    }
    LogicalSensor s;
    if (!lsGetByInternalId(r.iid, s)) return false;
    if (lsIsBoard(s)) {
        const int bi = btIndexOfTableId(s.sourceId);
        if (bi < 0 || !btFieldValid(bi, r.key)) return false;
    }
    out.valid = true;
    strlcpy(out.iid, r.iid, sizeof(out.iid));
    out.owner = s.sourceId;
    out.quantity = vmQuantity(r.iid, r.key);   // the entry, else the default
    if (!lsIsBoard(s)) {
        out.kind = vmKind(r.iid, r.key);   // the entry's own kind (Values tab), else the value's (computed, another node's, a radio key's)
        if (vrdIsFixedKey(r.key) && compSlotOfId(s.sourceId) < 0) out.wrap = vrdFixedWrap(r.key);   // a radio key's counter width
    }
    return hcViewResult(r, out);
}

bool hcResolveText(const char* ref, HcInfo& out, HcResolveFn fn)
{
    HcRef r;
    out = HcInfo();
    return hcRefParse(ref, r) && fn(r, out) && out.valid;
}

// ---- aggregation ----
bool hcAggAllowed(uint8_t kind, uint8_t agg)
{
    switch (kind) {
        case VKIND_DIRECTION: return agg == HAGG_MEAN;
        case VKIND_COUNTER:   return agg == HAGG_SUM;
        case VKIND_WIND_SPEED: return agg == HAGG_MEAN || agg == HAGG_MIN || agg == HAGG_MAX;
        default:              return agg < HAGG_COUNT;
    }
}

bool hcBandAllowed(uint8_t kind, uint8_t agg)
{
    return (kind == VKIND_MEASUREMENT || kind == VKIND_WIND_SPEED) && agg == HAGG_MEAN;
}

uint8_t histDefaultAgg(uint8_t kind, const char* key)
{
    if (kind == VKIND_COUNTER) return HAGG_SUM;
    if (key && (!strcmp(key, "gust") || !strcmp(key, "wind.gust10m"))) return HAGG_MAX;
    if (key && !strcmp(key, "lightning_km")) return HAGG_MIN;
    return HAGG_MEAN;
}

// ---- encoding, cost ----
HcEnc hcEncoding(const HcInfo& i)
{
    HcEnc e;
    if (i.kind == VKIND_DIRECTION) { e.f32 = false; e.step = HC_DIR_STEP; return e; }
    const float hs = VP_QUANTITIES[i.quantity < VQ_COUNT ? (int)i.quantity : (int)VQ_NUMBER].hstep;
    e.f32 = hs <= 0.0f;
    e.step = hs;
    return e;
}

bool hcSpec(const HistValue& v, const HcInfo& i, HistSpec& out)
{
    const uint8_t agg = hcEffectiveAgg(v, i);
    if (!hcAggAllowed(i.kind, agg)) return false;
    out = HistSpec();
    strlcpy(out.ref, v.ref, sizeof(out.ref));
    out.agg = agg;
    out.vec = i.kind == VKIND_DIRECTION;
    out.band = v.band && hcBandAllowed(i.kind, agg);
    const HcEnc e = hcEncoding(i);
    out.f32 = e.f32;
    out.step = e.step;
    return true;
}

int hcSpecs(const HistCfg& c, HistSpec* out, int max, HcResolveFn fn)
{
    int n = 0;
    for (int k = 0; k < c.n && n < max; k++) {
        HcInfo i;
        if (hcResolveText(c.v[k].ref, i, fn) && hcSpec(c.v[k], i, out[n])) n++;
    }
    return n;
}

int hcColumns(const HistValue& v) { return v.band ? 3 : 1; }

size_t hcCost(const HistValue& v, const HcInfo& i)
{
    return (size_t)hcColumns(v) * HIST_ENTRIES * (hcEncoding(i).f32 ? 4 : 2);
}

size_t hcBudget(const HistCfg& c, HcResolveFn fn)
{
    size_t sum = 0;
    for (int k = 0; k < c.n; k++) {
        HcInfo i;
        if (!hcResolveText(c.v[k].ref, i, fn)) i = HcInfo();   // unresolvable: costs as the common int16 column
        sum += hcCost(c.v[k], i);
    }
    return sum;
}

// ---- locked ----
namespace {
const char* const LOCKED[] = { "station.temp", "station.hum", "station.qnh", "station.wind", "station.gust", "station.dir",
                               "station.rain", "station.rain.rate" };
}
bool hcLocked(const char* ref)
{
    if (!ref) return false;
    for (const char* l : LOCKED) if (!strcmp(ref, l)) return true;
    return false;
}

// ---- check ----
int hcFind(const HistCfg& c, const char* ref)
{
    if (!ref) return -1;
    for (int i = 0; i < c.n; i++) if (!strcmp(c.v[i].ref, ref)) return i;
    return -1;
}

static bool issue(HcIssue& is, HcErr e, int row, const char* why)
{
    is.err = e;
    is.row = row;
    strlcpy(is.why, why, sizeof(is.why));
    return false;
}

bool hcCheck(const HistCfg& c, size_t budget, HcIssue& is, HcResolveFn fn)
{
    is = HcIssue();
    if (c.n < 0 || c.n > HIST_VALUES_MAX) return issue(is, HCE_COUNT, -1, "too many recorded values");
    size_t sum = 0;
    for (int k = 0; k < c.n; k++) {
        const HistValue& v = c.v[k];
        HcInfo i;
        if (!hcResolveText(v.ref, i, fn)) return issue(is, HCE_REF, k, v.ref);
        for (int j = 0; j < k; j++) if (!strcmp(c.v[j].ref, v.ref)) return issue(is, HCE_DUPLICATE, k, v.ref);
        const uint8_t agg = hcEffectiveAgg(v, i);
        if (v.agg != HAGG_DEFAULT && !hcAggAllowed(i.kind, v.agg)) return issue(is, HCE_AGG, k, v.ref);
        if (v.band && !hcBandAllowed(i.kind, agg)) return issue(is, HCE_BAND, k, v.ref);
        sum += hcCost(v, i);
    }
    for (const char* l : LOCKED) if (hcFind(c, l) < 0) return issue(is, HCE_LOCKED, -1, l);
    if (sum > budget) return issue(is, HCE_BUDGET, -1, "history budget exceeded");
    return true;
}

// ---- prune, rename ----
int hcPrune(HistCfg& c, HcResolveFn fn)
{
    int w = 0, removed = 0;
    for (int k = 0; k < c.n; k++) {
        HcInfo i;
        if (!hcResolveText(c.v[k].ref, i, fn)) { removed++; continue; }
        if (w != k) c.v[w] = c.v[k];
        w++;
    }
    for (int k = w; k < c.n; k++) c.v[k] = HistValue();
    c.n = w;
    return removed;
}

int hcRename(HistCfg& c, const char* iid, const char* from, const char* to)
{
    int changed = 0;
    if (!iid || !from || !to) return 0;
    char oldRef[HIST_REF_LEN], newRef[HIST_REF_LEN];
    if (snprintf(oldRef, sizeof oldRef, "@%s.%s", iid, from) >= (int)sizeof oldRef) return 0;
    if (snprintf(newRef, sizeof newRef, "@%s.%s", iid, to) >= (int)sizeof newRef) return 0;
    const size_t ol = strlen(oldRef);
    for (int k = 0; k < c.n; k++) {
        const char* r = c.v[k].ref;
        if (strncmp(r, oldRef, ol) || (r[ol] != '\0' && r[ol] != '.')) continue;   // the value itself or one of its views
        char moved[HIST_REF_LEN];
        if (snprintf(moved, sizeof moved, "%s%s", newRef, r + ol) >= (int)sizeof moved) continue;
        strlcpy(c.v[k].ref, moved, sizeof(c.v[k].ref));
        changed++;
    }
    return changed;
}

// ---- stored form ----
size_t hcPack(const HistCfg& c, uint8_t* out, size_t len)
{
    size_t at = 0;
    if (len < 2) return 0;
    out[at++] = HC_BLOB_VERSION;
    out[at++] = (uint8_t)c.n;
    for (int k = 0; k < c.n; k++) {
        const size_t rl = strlen(c.v[k].ref);
        if (at + 1 + rl + 2 > len) return 0;
        out[at++] = (uint8_t)rl;
        memcpy(out + at, c.v[k].ref, rl);
        at += rl;
        out[at++] = c.v[k].agg;
        out[at++] = c.v[k].band;
    }
    return at;
}

bool hcUnpack(HistCfg& c, const uint8_t* in, size_t len)
{
    resetInPlace(c);
    if (!in || len < 2 || in[0] != HC_BLOB_VERSION || in[1] > HIST_VALUES_MAX) return false;
    const int n = in[1];
    size_t at = 2;
    for (int k = 0; k < n; k++) {
        if (at >= len) { c = HistCfg(); return false; }
        const size_t rl = in[at++];
        if (rl >= (size_t)HIST_REF_LEN || at + rl + 2 > len) { c = HistCfg(); return false; }
        HistValue v;
        memcpy(v.ref, in + at, rl);
        v.ref[rl] = '\0';
        at += rl;
        v.agg = in[at++];
        v.band = in[at++] ? 1 : 0;
        HcRef r;
        if (!hcRefParse(v.ref, r) || (v.agg != HAGG_DEFAULT && v.agg >= HAGG_COUNT) || hcFind(c, v.ref) >= 0) continue;   // a damaged row is dropped
        c.v[c.n++] = v;
    }
    if (at != len) { c = HistCfg(); return false; }
    return true;
}

// ---- defaults ----
void mdHistory(HistCfg& c, uint8_t present, const LogicalSensorTable& t)
{
    resetInPlace(c);
    auto add = [&](const char* ref, uint8_t band) {
        if (c.n >= HIST_VALUES_MAX || !ref[0]) return;
        HistValue& v = c.v[c.n++];
        strlcpy(v.ref, ref, sizeof(v.ref));
        v.agg = HAGG_DEFAULT;
        v.band = band;
    };
    auto board = [&](int index, const char* key) {
        const int e = btFind(t, index);
        char ref[HIST_REF_LEN] = "";
        if (e >= 0) snprintf(ref, sizeof ref, "@%s.%s", t[e].internalId, key);
        add(ref, 0);
    };
    add("station.temp", 1); add("station.hum", 1); add("station.qnh", 1);
    add("station.wind", 0); add("station.gust", 0); add("station.dir", 0);
    add("station.rain", 0); add("station.rain.rate", 0);
    add("station.dew", 0); add("station.uv", 0); add("station.lux", 0);
    if (present & HMP_BATTERY) board(btIndexOfPcb(BT_PCB_BATTERY), "volt");
    if (present & HMP_UVINPUT) board(btIndexOfPcb(BT_PCB_UVINPUT), "volt");
    for (int s = 0; s < 3; s++) if (present & (HMP_DS1 << s)) board(btIndexOfProbe(s), "temp");
}
