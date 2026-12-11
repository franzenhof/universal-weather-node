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
        lsWithTable([&](const LogicalSensorTable& t) { ok = compOrder(cur, t, plan, nullptr, 0); });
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

int compStationUse(uint32_t owner, const char* key)
{
    const int j = compSlotOfId(owner);
    if (j < 0 || !key) return 0;
    std::unique_ptr<CompPlan> plan(new (std::nothrow) CompPlan());
    if (!plan) return 2;
    TablesGuard g;
    const CompSettings& s = storeLocked();
    const int r = compFindRow(s, j, key);
    int use = 0;
    if (r >= 0) lsWithTable([&](const LogicalSensorTable& t) { if (!compOrder(s, t, *plan, nullptr, 0)) use = 2; else use = !plan->stageB[r] ? 0 : plan->stageT[r] ? 1 : 2; });
    return use;
}

bool compStationRead(const char* key, float& v)
{
    Ctx c;
    return stationValue(c, key, v) && isfinite(v);
}

int compCycle(int phase)
{
    std::unique_ptr<CompValue> row(new (std::nothrow) CompValue());   // 228 bytes: not on the loop stack
    std::unique_ptr<CompPlan> plan(new (std::nothrow) CompPlan());
    if (!row || !plan) return 0;
    {
        TablesGuard g;
        const CompSettings& s = storeLocked();
        bool ordered = false;
        if (compAnyOn(s)) lsWithTable([&](const LogicalSensorTable& t) { ordered = compOrder(s, t, *plan, nullptr, 0); });
        if (!ordered) return 0;   // by dependency; a cycle runs nothing
    }
    Ctx ctx;
    const int from = phase == CP_A ? 0 : phase == CP_TEMP ? plan->nA : plan->nA + plan->nT;
    const int to = phase == CP_A ? plan->nA : phase == CP_TEMP ? plan->nA + plan->nT : plan->n;
    int ran = 0;
    for (int q = from; q < to; q++) {   // a value sees the new results of the values it uses within the same cycle
        const int i = plan->order[q];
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

FormulaResult compCheck(const char* formula, const char* extraNames)
{
    Ctx ctx;
    ctx.extra = extraNames;
    return formulaEval(formula, envFor(ctx));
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
