// Computed values: the pure part (computed.h).
#include "computed.h"
#include "storage_layout.h"
#include "value_meta.h"
#include "station_table.h"
#include "value_ref.h"
#include "reset_in_place.h"
#include <math.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>
#include <strings.h>

int compRowCount(const CompSettings& s)
{
    int n = 0;
    for (const auto& r : s.v) n += r.used();
    return n;
}

int compFindRow(const CompSettings& s, int group, const char* key)
{
    if (!key) return -1;
    for (int i = 0; i < COMP_VALUES; i++)
        if (s.v[i].used() && s.v[i].group == group && !strcmp(s.v[i].key, key)) return i;
    return -1;
}

int compGroupRows(const CompSettings& s, int group)
{
    int n = 0;
    for (const auto& r : s.v) n += r.used() && r.group == group;
    return n;
}

bool compKeyCheck(const char* key)
{
    if (!key || !key[0] || strlen(key) >= VP_KEY_LEN) return false;
    if (!(key[0] >= 'a' && key[0] <= 'z')) return false;
    char k[VP_KEY_LEN];
    return vpMakeKey(key, k) && !strcmp(k, key);   // a-z 0-9 _ only, no doubled / trailing '_'
}

// ---- storage ----

size_t compPack(const CompSettings& s, uint8_t* out, size_t len)
{
    size_t n = 0;
    auto put = [&](uint8_t b) { if (n < len) out[n] = b; n++; };
    put(STORED_COMPUTED_VALUES_VERSION);
    uint8_t mask = 0;
    for (int j = 0; j < COMP_GROUPS; j++) if (s.on[j]) mask |= (uint8_t)(1u << j);
    put(mask);
    int rows = 0;
    for (const auto& r : s.v) rows += r.used();
    put((uint8_t)rows);
    for (const auto& r : s.v) {
        if (!r.used()) continue;
        put(r.group); put(r.quantity); put(r.kind);
        const size_t kl = strnlen(r.key, VP_KEY_LEN - 1);
        put((uint8_t)kl);
        for (size_t i = 0; i < kl; i++) put((uint8_t)r.key[i]);
        const size_t fl = strnlen(r.f, FORMULA_MAX_LEN);
        put((uint8_t)fl);
        for (size_t i = 0; i < fl; i++) put((uint8_t)r.f[i]);
    }
    return n <= len ? n : 0;
}

bool compFromPayload(const uint8_t* p, size_t len, CompSettings& s)
{
    resetInPlace(s);
    auto bad = [&]() { resetInPlace(s); return false; };
    if (len < 2) return bad();
    const uint8_t mask = p[0];
    const int rows = p[1];
    if (rows > COMP_VALUES) return bad();
    for (int j = 0; j < COMP_GROUPS; j++) s.on[j] = (mask >> j) & 1;
    size_t i = 2;
    for (int r = 0; r < rows; r++) {
        if (i + 4 > len) return bad();
        CompValue& v = s.v[r];
        v.group = p[i++]; v.quantity = p[i++]; v.kind = p[i++];
        const size_t kl = p[i++];
        if (v.group >= COMP_GROUPS || v.quantity >= VQ_COUNT || v.kind >= VKIND_COUNT || kl >= VP_KEY_LEN || i + kl + 1 > len) return bad();
        memcpy(v.key, p + i, kl); v.key[kl] = '\0';
        i += kl;
        const size_t fl = p[i++];
        if (fl > FORMULA_MAX_LEN || i + fl > len || !compKeyCheck(v.key)) return bad();
        memcpy(v.f, p + i, fl); v.f[fl] = '\0';
        i += fl;
        for (int q = 0; q < r; q++) if (s.v[q].group == v.group && !strcmp(s.v[q].key, v.key)) return bad();   // duplicate
    }
    if (i != len) return bad();
    return true;
}

bool compFromPayloadV1(const uint8_t* p, size_t len, CompSettingsV1& s)
{
    resetInPlace(s);
    size_t i = 0;
    for (auto& c : s.slot) {
        if (i >= len) { s = CompSettingsV1(); return false; }
        c.on = p[i++] ? 1 : 0;
        for (int f = 0; f < VF_COUNT; f++) {
            if (i >= len) { s = CompSettingsV1(); return false; }
            const size_t l = p[i++];
            if (l > FORMULA_MAX_LEN || i + l > len) { s = CompSettingsV1(); return false; }
            memcpy(c.f[f], p + i, l);
            c.f[f][l] = '\0';
            i += l;
        }
    }
    if (i != len) { s = CompSettingsV1(); return false; }
    return true;
}

// ---- order ----

namespace {
// Name -> row: "<custom ID>.<key>[.age]" of a computed group (a group has a table entry).
int rowOf(const CompSettings& s, const LogicalSensorTable& t, const char* name)
{
    for (int j = 0; j < COMP_GROUPS; j++) {
        const int e = lsFindBySourceId(t, compSensorId(j));
        if (e < 0) continue;
        const char* cid = t[e].customId;
        const size_t l = strlen(cid);
        if (!l || strncasecmp(name, cid, l) || name[l] != '.') continue;
        char key[VP_KEY_LEN];
        const char* k = name + l + 1;
        const char* dot = strchr(k, '.');
        const size_t kl = dot ? (size_t)(dot - k) : strlen(k);
        if (!kl || kl >= VP_KEY_LEN || (dot && strcmp(dot + 1, "age"))) continue;
        for (size_t q = 0; q < kl; q++) key[q] = (char)tolower((unsigned char)k[q]);
        key[kl] = '\0';
        const int r = compFindRow(s, j, key);
        if (r >= 0) return r;
    }
    return -1;
}

struct Collect {
    const CompSettings* s;
    const LogicalSensorTable* t;
    uint64_t deps;
    uint16_t fields;   // the station fields read through station.<key> (stfBit)
};

bool collectLookup(const char* n, float& v, void* ctx)
{
    Collect& c = *static_cast<Collect*>(ctx);
    v = 1.0f;   // every name counts as known: the parse must go through every branch
    if (const char* sk = compStationKeyOf(n)) { c.fields |= compStationReads(sk); return true; }
    const int r = rowOf(*c.s, *c.t, n);
    if (r >= 0) c.deps |= 1ull << r;
    return true;
}
float collectIsday(float, float, void*) { return 1.0f; }

void rowName(const CompSettings& s, const LogicalSensorTable& t, int row, char* out, size_t len)
{
    const int e = lsFindBySourceId(t, compSensorId(s.v[row].group));
    snprintf(out, len, "%s.%s", e >= 0 ? t[e].customId : "?", s.v[row].key);
}

// The graph's nodes: the formula rows (bit = row), then the station fields (bit = FIELD0 + STF_*: the base fields, then the
// derived ones).
constexpr int FIELD0 = COMP_VALUES;
static_assert(COMP_VALUES + STF_COUNT <= 64, "dependency bit mask");
constexpr uint64_t FIELD_BITS = (uint64_t)STFB_ALL << FIELD0;

// The station key of a field (COMP_STATION, the name a formula reads it by).
const char* fieldKey(int sf)
{
    static const int ROW[SV_COUNT] = { SK_TEMP, SK_WIND, SK_RAIN_TOTAL, SK_UV, SK_LUX, SK_PRESS, SK_HUM };
    return sf < SV_COUNT ? COMP_STATION[ROW[sf]].key : DF_INFO[sf - STF_DERIVED].key;
}

// The computed row a station reference names: a single value, or a whole group read by `key`. -1 = none.
int refRow(const CompSettings& s, const LogicalSensorTable& t, const char* text, const char* key, bool* whole = nullptr)
{
    ValueRef r;
    if (!text || !vrParse(text, r) || (r.kind != VR_SENSOR && r.kind != VR_VALUE)) return -1;
    const int e = lsFindByInternalId(t, r.internalId);
    const int g = e >= 0 ? compSlotOfId(t[e].sourceId) : -1;
    if (g < 0) return -1;
    if (whole) *whole = r.kind == VR_SENSOR;
    return compFindRow(s, g, r.kind == VR_VALUE ? r.key : key);
}
}

int compRowOfName(const CompSettings& s, const LogicalSensorTable& t, const char* name) { return name ? rowOf(s, t, name) : -1; }

uint16_t compStationReads(const char* key)
{
    int row = stKeyIndex(key);
    if (row < 0) {   // a view of a row (station.hum.max24h)
        const StRef r = stRefParse(key);
        if (r.ok) row = r.base;
    }
    return row >= 0 ? COMP_STATION[row].reads : STFB_ALL;
}

void compStationInputs(const CompSettings& s, const LogicalSensorTable& t, const char (*refs)[SV_REF_LEN],
                       const char (*windParts)[SV_REF_LEN], StationInputs& out, const DfRefs* df, bool qff)
{
    out = StationInputs();
    static const DfRefs DEFAULTS;
    for (int d = 0; d < DF_COUNT; d++) {   // a derived field reads what its formula reads (the QFF: pressure, temperature, humidity)
        const int sf = STF_DERIVED + d;
        if (d == DF_QNH && qff) { out.fields[sf] = svBit(SV_PRESS) | svBit(SV_TEMP) | svBit(SV_HUM); continue; }
        char f[FORMULA_MAX_LEN + 1];
        if (!dfFormulaOf(d, df ? *df : DEFAULTS, t, false, 0, f, sizeof f)) continue;
        Collect c{ &s, &t, 0, 0 };
        FormulaEnv env;
        env.lookup = collectLookup;
        env.isday = collectIsday;
        env.ctx = &c;
        formulaEval(f, env);
        out.rows[sf] = c.deps;
        out.fields[sf] = c.fields;
    }
    for (int sv = 0; sv < SV_COUNT; sv++) {
        bool whole = false;
        const int r = refRow(s, t, refs[sv], svNaturalKey((StationValue)sv), &whole);
        if (r >= 0) out.rows[sv] |= 1ull << r;
        if (sv != SV_WIND) continue;
        // the wind's gust and direction: a whole group's own keys, or the two parts of a single value
        const char* const part[2] = { "gust", "dir" };
        for (int p = 0; p < 2; p++) {
            int pr = -1;
            if (r >= 0 && whole) pr = refRow(s, t, refs[sv], part[p]);
            else if (windParts && windParts[p][0]) {
                ValueRef v;
                if (vrParse(refs[sv], v) && v.kind == VR_VALUE) pr = refRow(s, t, windParts[p], nullptr);
            }
            if (pr >= 0) out.rows[sv] |= 1ull << pr;
        }
    }
}

bool compOrder(const CompSettings& s, const LogicalSensorTable& t, const StationInputs& in, CompPlan& plan, char* why, size_t whyLen)
{
    plan = CompPlan();
    if (why && whyLen) why[0] = '\0';
    constexpr int NODES = COMP_VALUES + STF_COUNT;
    uint64_t dep[NODES] = {};   // node -> the nodes it reads
    uint64_t all = FIELD_BITS;
    for (int i = 0; i < COMP_VALUES; i++)
        if (s.v[i].used() && lsFindBySourceId(t, compSensorId(s.v[i].group)) >= 0) all |= 1ull << i;
    for (int i = 0; i < COMP_VALUES; i++) {
        if (!(all >> i & 1)) continue;
        Collect c{ &s, &t, 0, 0 };
        FormulaEnv env;
        env.lookup = collectLookup;
        env.isday = collectIsday;
        env.ctx = &c;
        formulaEval(s.v[i].f, env);   // errors are the caller's business (compCheck); the names seen so far count
        dep[i] = (c.deps & all) | ((uint64_t)c.fields << FIELD0);
    }
    for (int sf = 0; sf < STF_COUNT; sf++)
        dep[FIELD0 + sf] = (in.rows[sf] & all & ~FIELD_BITS) | (((uint64_t)in.fields[sf] << FIELD0) & FIELD_BITS);
    // Kahn: a node is ready when everything it reads is placed; its level follows from theirs
    uint8_t level[NODES] = {};
    uint8_t seq[COMP_VALUES];
    int n = 0;
    uint64_t placed = 0;
    for (bool progress = true; progress;) {
        progress = false;
        for (int i = 0; i < NODES; i++) {
            if (!(all >> i & 1) || (placed >> i & 1) || (dep[i] & ~placed)) continue;
            uint8_t lv = 0;
            for (int k = 0; k < NODES; k++) {
                if (!(dep[i] >> k & 1)) continue;
                // a row reads a field after its publish (or, dew ..., once its inputs are there); a field reads a field directly
                const uint8_t need = (uint8_t)(level[k] + (i < FIELD0 && k >= FIELD0 ? 1 : 0));
                if (need > lv) lv = need;
            }
            level[i] = lv;
            if (i < FIELD0) seq[n++] = (uint8_t)i;
            placed |= 1ull << i;
            progress = true;
        }
    }
    if (placed != all) {   // a cycle among the rest: walk "reads" edges until a node repeats
        if (why && whyLen) {
            int cur = -1;
            for (int i = 0; i < NODES && cur < 0; i++) if ((all >> i & 1) && !(placed >> i & 1)) cur = i;
            int path[NODES + 1], np = 0;
            int seenAt[NODES];
            for (int& x : seenAt) x = -1;
            while (cur >= 0 && seenAt[cur] < 0) {
                seenAt[cur] = np;
                path[np++] = cur;
                int next = -1;
                for (int k = 0; k < NODES && next < 0; k++) if ((dep[cur] >> k & 1) && !(placed >> k & 1)) next = k;
                cur = next;
            }
            size_t o = 0;
            const int from = cur >= 0 ? seenAt[cur] : 0;
            for (int p = from; p <= np && o + 1 < whyLen; p++) {
                const int node = p < np ? path[p] : path[from];
                char nm[LS_CUSTOM_ID_MAX + VP_KEY_LEN + 2];
                if (node >= FIELD0) snprintf(nm, sizeof(nm), "%s.%s", COMP_STATION_NAME, fieldKey(node - FIELD0));
                else rowName(s, t, node, nm, sizeof(nm));
                o += (size_t)snprintf(why + o, whyLen - o, "%s%s", p > from ? " -> " : "", nm);
            }
        }
        return false;
    }
    for (int q = 0; q < n; q++) if (level[seq[q]] > plan.maxLevel) plan.maxLevel = level[seq[q]];
    for (int sf = 0; sf < STF_COUNT; sf++) {
        plan.fieldLevel[sf] = level[FIELD0 + sf];
        if (plan.fieldLevel[sf] > plan.maxLevel) plan.maxLevel = plan.fieldLevel[sf];
    }
    // by level, within a level in placement (= dependency) order
    for (int lv = 0; lv <= plan.maxLevel; lv++)
        for (int q = 0; q < n; q++) if (level[seq[q]] == lv) plan.order[plan.n++] = seq[q];
    for (int i = 0; i < COMP_VALUES; i++) plan.level[i] = level[i];
    return true;
}

bool compValidate(const CompSettings& s, const LogicalSensorTable& t, const StationInputs& in, CompPlan& plan, CompIssue& issue)
{
    issue = CompIssue();
    auto fail = [&](CompErr e, int row, const char* why) { issue.err = e; issue.row = row; snprintf(issue.why, sizeof(issue.why), "%s", why); return false; };
    int perGroup[COMP_GROUPS] = {};
    for (int i = 0; i < COMP_VALUES; i++) {
        const CompValue& v = s.v[i];
        if (!v.used()) continue;
        if (v.group >= COMP_GROUPS || lsFindBySourceId(t, compSensorId(v.group)) < 0) return fail(CE_GROUP, i, "unknown group");
        if (!compKeyCheck(v.key)) return fail(CE_KEY, i, "invalid key");
        if (v.quantity >= VQ_COUNT) return fail(CE_QUANTITY, i, "unknown quantity");
        if (v.kind >= VKIND_COUNT) return fail(CE_KIND, i, "unknown kind");
        for (int q = 0; q < i; q++)
            if (s.v[q].used() && s.v[q].group == v.group && !strcmp(s.v[q].key, v.key)) return fail(CE_DUPLICATE, i, "duplicate key");
        if (++perGroup[v.group] > COMP_GROUP_MAX) return fail(CE_GROUP_FULL, i, "group full");
    }
    char why[96];
    if (!compOrder(s, t, in, plan, why, sizeof(why))) return fail(CE_CYCLE, -1, why);
    return true;
}

// ---- templates ----
const CompTemplate COMP_TEMPLATES[] = {
    { "dewpoint",  "dewpoint",  "dew",       VQ_TEMPERATURE,  VKIND_MEASUREMENT, { CI_TEMP, CI_HUM, CI_COUNT, CI_COUNT },           "dewpoint({t}, {rh})" },
    { "feelslike", "feelslike", "feels",     VQ_TEMPERATURE,  VKIND_MEASUREMENT, { CI_TEMP, CI_HUM, CI_WIND, CI_COUNT },            "feelslike({t}, {rh}, {w})" },
    { "cloudbase", "cloudbase", "cloudbase", VQ_DISTANCE,     VKIND_MEASUREMENT, { CI_TEMP, CI_HUM, CI_COUNT, CI_COUNT },           "cloudbase({t}, {rh})" },
    { "abshum",    "abshum",    "abshum",    VQ_ABS_HUMIDITY, VKIND_MEASUREMENT, { CI_TEMP, CI_HUM, CI_COUNT, CI_COUNT },           "abshum({t}, {rh})" },
    { "vpd",       "vpd",       "vpd",       VQ_VPD,          VKIND_MEASUREMENT, { CI_TEMP, CI_HUM, CI_COUNT, CI_COUNT },           "vpd({t}, {rh})" },
    { "vpdleaf",   "vpdleaf",   "vpd_leaf",  VQ_VPD,          VKIND_MEASUREMENT, { CI_TEMP, CI_HUM, CI_LEAF_TEMP, CI_COUNT },       "vpd({t}, {rh}, {tl})" },
    { "rhat",      "rhat",      "hum_at",    VQ_HUMIDITY,     VKIND_MEASUREMENT, { CI_HUM, CI_TEMP_MEASURED, CI_TEMP_TARGET, CI_COUNT }, "rh_at({rh}, {tm}, {tt})" },
    { "wbgt",      "wbgt",      "wbgt",      VQ_TEMPERATURE,  VKIND_MEASUREMENT, { CI_GLOBE, CI_AIR_TEMP, CI_AIR_HUM, CI_COUNT },  "wbgt({tg}, {ta}, {ha})" },
    // the pressure left out: et0() takes it from the altitude (formula.h)
    { "et0",       "et0",       "et0",       VQ_PRECIPITATION_RATE, VKIND_MEASUREMENT, { CI_TEMP, CI_HUM, CI_WIND, CI_SOLAR },    "et0({t}, {rh}, {w}, {s})" },
    // unit templates: out of the metric unit, so the quantity is Number (a temperature quantity would be converted a second time);
    // the page puts the input's custom ID in front of the key (bme280_temp_f)
    { "to_f",      "to_f",      "temp_f",    VQ_NUMBER,       VKIND_MEASUREMENT, { CI_TEMP, CI_COUNT, CI_COUNT, CI_COUNT },         "convert({t}, \"C\", \"F\")" },
    { "to_inhg",   "to_inhg",   "press_inhg", VQ_NUMBER,      VKIND_MEASUREMENT, { CI_PRESS, CI_COUNT, CI_COUNT, CI_COUNT },        "convert({p}, \"hPa\", \"inHg\")" },
    { "to_mph",    "to_mph",    "wind_mph",  VQ_NUMBER,       VKIND_MEASUREMENT, { CI_WIND, CI_COUNT, CI_COUNT, CI_COUNT },         "convert({w}, \"m/s\", \"mph\")" },
    { "to_in",     "to_in",     "rain_in",   VQ_NUMBER,       VKIND_MEASUREMENT, { CI_RAIN, CI_COUNT, CI_COUNT, CI_COUNT },         "convert({r}, \"mm\", \"in\")" },
    { "free",      "free",      "",          VQ_NUMBER,       VKIND_MEASUREMENT, { CI_COUNT, CI_COUNT, CI_COUNT, CI_COUNT },        "" },
};
const int COMP_TEMPLATE_COUNT = sizeof(COMP_TEMPLATES) / sizeof(COMP_TEMPLATES[0]);

bool compTemplateFormula(const CompTemplate& t, const char* const* names, int nNames, char* out, size_t len)
{
    if (!len) return false;
    out[0] = '\0';
    size_t o = 0;
    for (const char* p = t.pattern; *p;) {
        const char* repl = nullptr;
        size_t skip = 1;
        if (*p == '{') {
            const char* close = strchr(p, '}');
            if (close) {
                const size_t l = (size_t)(close - p - 1);
                CompInput want = CI_COUNT;
                if (l == 1 && p[1] == 't') want = CI_TEMP;
                else if (l == 2 && !strncmp(p + 1, "rh", 2)) want = CI_HUM;
                else if (l == 1 && p[1] == 'w') want = CI_WIND;
                else if (l == 2 && !strncmp(p + 1, "tm", 2)) want = CI_TEMP_MEASURED;
                else if (l == 2 && !strncmp(p + 1, "tt", 2)) want = CI_TEMP_TARGET;
                else if (l == 2 && !strncmp(p + 1, "tl", 2)) want = CI_LEAF_TEMP;
                else if (l == 2 && !strncmp(p + 1, "tg", 2)) want = CI_GLOBE;
                else if (l == 2 && !strncmp(p + 1, "ta", 2)) want = CI_AIR_TEMP;
                else if (l == 2 && !strncmp(p + 1, "ha", 2)) want = CI_AIR_HUM;
                else if (l == 1 && p[1] == 'p') want = CI_PRESS;
                else if (l == 1 && p[1] == 'r') want = CI_RAIN;
                else if (l == 1 && p[1] == 's') want = CI_SOLAR;
                for (int i = 0; i < 4 && want != CI_COUNT; i++)
                    if (t.inputs[i] == want && i < nNames) repl = names[i];
                if (repl) skip = l + 2;
            }
        }
        if (repl) {
            const size_t rl = strlen(repl);
            if (o + rl > FORMULA_MAX_LEN || o + rl + 1 > len) return false;
            memcpy(out + o, repl, rl); o += rl;
        } else {
            if (o + 1 > FORMULA_MAX_LEN || o + 2 > len) return false;
            out[o++] = *p;
        }
        p += skip;
        out[o] = '\0';
    }
    return true;
}

// ---- renames ----
namespace {
struct RenameCtx { const char* from; const char* to; bool exact; };
bool renameMap(const char* name, char* repl, size_t replLen, void* ctx)
{
    const RenameCtx& c = *static_cast<RenameCtx*>(ctx);
    const size_t l = strlen(c.from);
    if (strncasecmp(name, c.from, l)) return false;
    if (name[l] == '\0') { if (!c.exact) return false; }
    else if (name[l] != '.') return false;
    return (size_t)snprintf(repl, replLen, "%s%s", c.to, name + l) < replLen;
}
}

int compRenameName(CompSettings& s, const char* from, const char* to, bool exact, int* notFit)
{
    if (notFit) *notFit = 0;
    if (!from || !from[0] || !to) return 0;
    RenameCtx c{ from, to, exact };
    int changed = 0;
    for (CompValue& v : s.v) {
        if (!v.used() || !v.f[0]) continue;
        char out[FORMULA_MAX_LEN + 1];
        bool ch = false;
        if (!formulaRewriteNames(v.f, renameMap, &c, out, sizeof(out), &ch)) { if (notFit) (*notFit)++; continue; }
        if (ch) { strlcpy(v.f, out, sizeof(v.f)); changed++; }
    }
    return changed;
}
