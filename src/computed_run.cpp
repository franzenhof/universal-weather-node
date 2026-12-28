// Computed values: device side (computed.h) - the settings in the PSRAM, the cycle that writes the values into the pool.
#include "computed.h"
#include "astro.h"
#include "globals.h"
#include "lsensors.h"
#include "ph_live.h"
#include "psram.h"
#include "sources.h"
#include "station_table.h"
#include "time_sync.h"
#include "value_pool.h"
#include <ctype.h>
#include <math.h>
#include <memory>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

namespace {
// The store belongs with the sensor table: one lock (TablesGuard, recursive; lsensors.h). Writers: the web task (save,
// restore) and the boot load. The cycle copies one row under the lock and works on the copy; the pool (its own mutex)
// is never written under the lock.
CompSettings* store = nullptr;
uint8_t       lastErr[COMP_VALUES];   // written by the loop task (and cleared by a save); 255 = not run yet
bool          lastErrInit = false;

// Created on first use (under the lock), in the PSRAM on the V4.
CompSettings& storeLocked()
{
    if (!store) {
        void* p = bigAlloc(sizeof(CompSettings));
        if (!p) abort();   // at boot: nothing sensible works without ~9 KB
        store = new (p) CompSettings();
    }
    if (!lastErrInit) { memset(lastErr, 255, sizeof(lastErr)); lastErrInit = true; }
    return *store;
}

// The plan of the stored rows with the station's stored references (Config::stationRef / windPartRef, guarded by the same
// lock as in sources.cpp). Under TablesGuard.
bool planLocked(const CompSettings& s, CompPlan& plan)
{
    bool ok = false;
    lsWithTable([&](const LogicalSensorTable& t) {
        StationInputs in;
        compStationInputs(s, t, gCfg.stationRef, gCfg.windPartRef, in, &gCfg.derivedRef, gCfg.pressReduction == 1);
        ok = compOrder(s, t, in, plan, nullptr, 0);
    });
    return ok;
}

// What a formula run needs: the station's snapshot is taken once per cycle / check (phLiveInit does the derived values).
struct Ctx {
    const char* extra = nullptr;   // compCheck: comma-separated names of rows that only exist on the page
    PhLive*     live = nullptr;
    std::unique_ptr<PhLive> own;
};

PhLive* liveOf(Ctx& c)
{
    if (!c.live) {
        c.own.reset(new (std::nothrow) PhLive());
        if (c.own) { phLiveInit(*c.own, nullptr, false); c.live = c.own.get(); }
    }
    return c.live;
}

// station.<key>: the station's number from the snapshot (ph_live.cpp phStationLookup); known key without a number = NAN.
bool stationValue(Ctx& c, const char* key, float& v)
{
    const StRef sr = stRefParse(key);
    if (sr.ok && sr.view != VW_NONE && sr.base >= 0) {   // a view of a base row (station.hum.max24h): the view engine
        v = NAN;
        PhValue o;
        if (phStationViewRead(sr.key, sr.view, o)) v = o.v;
        return true;
    }
    if (!compStationFind(key)) return false;
    v = NAN;
    PhLive* l = liveOf(c);
    PhValue o;
    if (l && phStationLookup(key, o, *l)) v = o.v;
    return true;
}

bool inExtra(const char* extra, const char* n)
{
    for (const char* p = extra; p && *p;) {
        const char* e = strchr(p, ',');
        const size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == strlen(n) && !strncasecmp(p, n, l)) return true;
        p = e ? e + 1 : nullptr;
    }
    return false;
}

// Every value of every sensor (<custom ID>.<key>, the older forms while they resolve), computed values of any group,
// station.<key>, sunalt, hour.
bool lookup(const char* n, float& v, void* ctx)
{
    Ctx& c = *static_cast<Ctx*>(ctx);
    if (!strcmp(n, "sunalt")) {
        double el; int64_t rise, set, now; int8_t polar;
        v = astroSunNow(el, rise, set, polar, now) ? (float)el : NAN;
        return true;
    }
    if (!strcmp(n, "hour")) {
        struct tm lt;
        v = localTimeNow(lt) ? lt.tm_hour + lt.tm_min / 60.0f + lt.tm_sec / 3600.0f : NAN;
        return true;
    }
    if (const char* sk = compStationKeyOf(n)) return stationValue(c, sk, v);
    NameRef r;
    bool ok = false;
    lsWithTable([&](const LogicalSensorTable& t) { ok = nameParse(n, t, r); });
    if (ok && r.kind == NK_VALUE) {   // a sensor's value (built-in names are no formula names)
        PhValue o;
        bool known;
        if (nameRead(r, nullptr, o, &known)) { v = o.v; return true; }
        if (known) { v = NAN; return true; }   // known, no value now
    }
    if (c.extra && inExtra(c.extra, n)) { v = NAN; return true; }
    return false;
}

float isday(float a, float b, void*)
{
    double el; int64_t rise, set, now; int8_t polar;
    if (!astroSunNow(el, rise, set, polar, now)) return NAN;
    if (polar) return polar > 0 ? 1.0f : 0.0f;
    if (!rise || !set) return NAN;
    return now >= rise + (int64_t)lroundf(a * 60.0f) && now < set + (int64_t)lroundf(b * 60.0f) ? 1.0f : 0.0f;
}

FormulaEnv envFor(Ctx& c)
{
    FormulaEnv e;
    e.lookup = lookup;
    e.isday = isday;
    e.site = formulaSiteOf;
    e.ctx = &c;
    return e;
}
} // namespace

void compSettingsRead(CompSettings& out)
{
    TablesGuard g;
    out = storeLocked();
}

bool compSettingsWrite(const CompSettings& in)
{
    uint8_t resetMask = 0;
    bool ok;
    {
        TablesGuard g;
        CompSettings& cur = storeLocked();
        for (int j = 0; j < COMP_GROUPS; j++) {   // a group whose keys changed starts with an empty pool (old keys vanish)
            for (const CompValue& o : cur.v) {
                if (!o.used() || o.group != j) continue;
                if (compFindRow(in, j, o.key) < 0) resetMask |= (uint8_t)(1u << j);
            }
        }
        cur = in;
        memset(lastErr, 255, sizeof(lastErr));
        CompPlan plan;
        ok = planLocked(cur, plan);
    }
    for (int j = 0; j < COMP_GROUPS; j++) if (resetMask >> j & 1) vpResetOwner(compSensorId(j));
    return ok;
}

bool compOn()
{
    TablesGuard g;
    return compAnyOn(storeLocked());
}

bool compDefinesKey(uint32_t owner, const char* key)
{
    const int j = compSlotOfId(owner);
    if (j < 0 || !key) return false;
    TablesGuard g;
    return compFindRow(storeLocked(), j, key) >= 0;
}

bool compValueQuantity(uint32_t owner, const char* key, uint8_t& q)
{
    const int j = compSlotOfId(owner);
    if (j < 0 || !key) return false;
    TablesGuard g;
    const CompSettings& s = storeLocked();
    const int r = compFindRow(s, j, key);
    if (r < 0) return false;
    q = s.v[r].quantity;
    return true;
}

bool compValueKind(uint32_t owner, const char* key, uint8_t& kind)
{
    const int j = compSlotOfId(owner);
    if (j < 0 || !key) return false;
    TablesGuard g;
    const CompSettings& s = storeLocked();
    const int r = compFindRow(s, j, key);
    if (r < 0) return false;
    kind = s.v[r].kind;
    return true;
}

uint8_t compLastErr(int row)
{
    TablesGuard g;
    storeLocked();
    return row >= 0 && row < COMP_VALUES ? lastErr[row] : 255;
}

namespace {
// The graph with candidate references (a base field's, a wind part's, the derived fields'); the stored ones for the rest. A
// cycle the stored references already have (a wind part stored in 4.1, before the save checked it) is not the candidate's
// fault: refused is only a candidate that makes a cycle the stored references do not have. Under TablesGuard.
bool candidateOk(const CompSettings& s, const char (*refs)[SV_REF_LEN], const char (*parts)[SV_REF_LEN], const DfRefs& df,
                 char* path, size_t pathLen)
{
    std::unique_ptr<CompPlan> plan(new (std::nothrow) CompPlan());
    if (!plan) return true;
    const bool qff = gCfg.pressReduction == 1;
    bool ok = true;
    lsWithTable([&](const LogicalSensorTable& t) {
        StationInputs in;
        compStationInputs(s, t, refs, parts, in, &df, qff);
        char candPath[96];
        ok = compOrder(s, t, in, *plan, candPath, sizeof(candPath));
        if (path && pathLen) strlcpy(path, candPath, pathLen);
        if (ok) return;
        StationInputs stored;
        char storedPath[96];
        compStationInputs(s, t, gCfg.stationRef, gCfg.windPartRef, stored, &gCfg.derivedRef, qff);
        if (!compOrder(s, t, stored, *plan, storedPath, sizeof(storedPath)) && !strcmp(candPath, storedPath)) {
            ok = true;
            if (path && pathLen) path[0] = '\0';
        }
    });
    return ok;
}
} // namespace

bool compStationCycleOk(int sv, int part, const char* text, char* path, size_t pathLen)
{
    if (path && pathLen) path[0] = '\0';
    if (sv < 0 || sv >= SV_COUNT || !text) return true;
    char refs[SV_COUNT][SV_REF_LEN];
    char parts[2][SV_REF_LEN];
    TablesGuard g;
    const CompSettings& s = storeLocked();
    if (!compAnyOn(s)) return true;
    memcpy(refs, gCfg.stationRef, sizeof(refs));
    memcpy(parts, gCfg.windPartRef, sizeof(parts));
    if (part < 0) strlcpy(refs[sv], text, sizeof(refs[sv]));
    else if (part < 2) strlcpy(parts[part], text, sizeof(parts[part]));
    return candidateOk(s, refs, parts, gCfg.derivedRef, path, pathLen);
}

bool compDerivedCycleOk(const DfRefs& candidate, char* path, size_t pathLen)
{
    if (path && pathLen) path[0] = '\0';
    TablesGuard g;
    const CompSettings& s = storeLocked();
    if (!compAnyOn(s)) return true;   // the inputs are base fields or sensors: only a formula row can close a cycle
    return candidateOk(s, gCfg.stationRef, gCfg.windPartRef, candidate, path, pathLen);
}

bool compStationRead(const char* key, float& v)
{
    Ctx c;
    return stationValue(c, key, v) && isfinite(v);
}

bool compPlanNow(CompPlan& plan)
{
    TablesGuard g;
    const CompSettings& s = storeLocked();
    if (!compAnyOn(s)) return false;
    if (planLocked(s, plan)) return true;
    // a cycle through a station field that was stored before the save checked it (a wind gust / direction part in 4.1): the
    // rows without the station's edges, the field in the cycle reads last cycle's value; a cycle among the rows runs nothing
    bool ok = false;
    lsWithTable([&](const LogicalSensorTable& t) { plan = CompPlan(); ok = compOrder(s, t, StationInputs(), plan, nullptr, 0); });
    return ok;
}

int compCycle(const CompPlan& plan, int level)
{
    std::unique_ptr<CompValue> row(new (std::nothrow) CompValue());   // 228 bytes: not on the loop stack
    if (!row) return 0;
    Ctx ctx;   // per level: the station snapshot of a formula is the one published after the level before
    int ran = 0;
    for (int q = 0; q < plan.n; q++) {   // a value sees the new results of the values it uses within the same cycle
        const int i = plan.order[q];
        if (plan.level[i] != level) continue;
        uint32_t owner;
        {
            TablesGuard g;
            const CompSettings& s = storeLocked();
            LogicalSensor grp;
            if (!s.v[i].used() || !s.on[s.v[i].group] || !lsGetBySourceId(compSensorId(s.v[i].group), grp)) continue;
            *row = s.v[i];
            owner = compSensorId(row->group);
        }
        FormulaEnv env = envFor(ctx);
        env.unknownIsMissing = true;   // a sensor gone since the save (chip not found, ★ removed): no value, see default()
        const FormulaResult r = formulaEval(row->f, env);
        const uint32_t now = (uint32_t)millis();
        if (r.err == FE_OK && r.has) vpPut(owner, row->key, r.value, now);
        else vpPutNone(owner, row->key, now);   // no value now: a station source / output behind it delivers nothing
        lastErr[i] = r.err;
        ran++;
    }
    return ran;
}

void compStationCycle()
{
    std::unique_ptr<CompPlan> plan(new (std::nothrow) CompPlan());
    const bool run = plan && compPlanNow(*plan);
    if (run) compCycle(*plan, 0);
    srcUpdateCycle();   // the first publish, with the once-per-cycle parts
    if (!run) return;
    for (int level = 1; level <= plan->maxLevel; level++) {
        compCycle(*plan, level);
        bool publish = false;
        for (uint8_t l : plan->fieldLevel) publish = publish || l == level;
        if (publish) srcRecompute();   // a station field takes a value of this level: the next level reads it
    }
}

FormulaResult compCheck(const char* formula, const char* extraNames)
{
    Ctx ctx;
    ctx.extra = extraNames;
    return formulaEval(formula, envFor(ctx));
}

bool compCustomIdRenameFits(const char* oldId, const char* newId)
{
    if (!oldId || !newId || !oldId[0] || !newId[0] || !strcasecmp(oldId, newId)) return true;
    std::unique_ptr<CompSettings> cur(new (std::nothrow) CompSettings());
    if (!cur) return false;   // cannot check: refused rather than a formula left behind on the old name
    compSettingsRead(*cur);
    int notFit = 0;
    compRenameName(*cur, oldId, newId, false, &notFit);   // on the copy: nothing is written
    return notFit == 0;
}

int compCustomIdRenamed(const char* oldId, const char* newId)
{
    std::unique_ptr<CompSettings> cur(new (std::nothrow) CompSettings());
    if (!cur || !oldId || !newId || !oldId[0] || !newId[0] || !strcasecmp(oldId, newId)) return 0;
    compSettingsRead(*cur);
    const int n = compRenameName(*cur, oldId, newId, false);
    if (n) compSettingsWrite(*cur);
    return n;
}
