#include "hist_sample.h"
#include "storage_blob.h"
#include "history_migrate.h"
#include "config_migrate_history.h"
#include "board_table.h"
#include "serial_log.h"
#include <Preferences.h>
#include "computed.h"
#include "counter_store.h"
#include "history.h"
#include "lsensors.h"
#include "psram.h"
#include "value_read.h"
#include "view_state.h"
#include "board_io.h"
#include "config.h"
#include "globals.h"
#include "sources.h"
#include <memory>
#include <mutex>
#include <new>
#include <stdlib.h>
#include <string.h>

namespace {
struct Store {
    HistCfg h;
    DashCfg d;
};
Store* store = nullptr;
std::recursive_mutex mtx;

Store& get()
{
    if (!store) {
        void* p = bigAlloc(sizeof(Store));   // ~9 KB: PSRAM on the V4
        if (!p) abort();
        store = new (p) Store();
    }
    return *store;
}

// What the sampler keeps of the engine's value list (the resolved rows, same order as the last historyConfigure())
struct Entry {
    HistSpec spec;
    bool     station;
    uint32_t owner;
    char     iid[LS_INTERNAL_ID_LEN + 1];
    char     key[VP_KEY_LEN];
    bool     counter;
    uint8_t  view;      // ViewId: a recorded view is read through the view engine (view_state.h)
};
struct Sampler {
    Entry     e[HIST_VALUES_MAX];
    int       n;
    float     v[HIST_VALUES_MAX];
    bool      ok[HIST_VALUES_MAX];
};
Sampler* smp = nullptr;
std::recursive_mutex smpMutex;

Sampler& sampler()
{
    if (!smp) {
        void* p = bigAlloc(sizeof(Sampler));
        if (!p) abort();
        smp = new (p) Sampler();
        smp->n = -1;   // nothing configured yet
    }
    return *smp;
}

bool sameSpec(const HistSpec& a, const HistSpec& b)
{
    return !strcmp(a.ref, b.ref) && a.agg == b.agg && a.vec == b.vec && a.band == b.band && a.f32 == b.f32 && a.step == b.step;
}
} // namespace

size_t histBudget() { return psramActive() ? HIST_BUDGET : HIST_BUDGET_NO_PSRAM; }

void histCfgRead(HistCfg& out) { std::lock_guard<std::recursive_mutex> g(mtx); out = get().h; }
void dashCfgRead(DashCfg& out) { std::lock_guard<std::recursive_mutex> g(mtx); out = get().d; }
void histCfgWrite(const HistCfg& c)
{
    { std::lock_guard<std::recursive_mutex> g(mtx); get().h = c; }
    histSync();
}
void dashCfgWrite(const DashCfg& d) { std::lock_guard<std::recursive_mutex> g(mtx); get().d = d; }
size_t histCfgPackLocked(uint8_t* out, size_t len) { std::lock_guard<std::recursive_mutex> g(mtx); return hcPack(get().h, out, len); }
bool   histCfgUnpackLocked(const uint8_t* in, size_t len) { std::lock_guard<std::recursive_mutex> g(mtx); return hcUnpack(get().h, in, len); }
size_t dashCfgPackLocked(uint8_t* out, size_t len) { std::lock_guard<std::recursive_mutex> g(mtx); return dashPack(get().d, out, len); }
bool   dashCfgUnpackLocked(const uint8_t* in, size_t len) { std::lock_guard<std::recursive_mutex> g(mtx); return dashUnpack(get().d, in, len); }

void histSync()
{
    std::lock_guard<std::recursive_mutex> sg(smpMutex);
    Sampler& s = sampler();
    HistCfg* cfg = (HistCfg*)bigAlloc(sizeof(HistCfg));
    HistSpec* specs = (HistSpec*)bigAlloc(sizeof(HistSpec) * HIST_VALUES_MAX);
    Entry* ne = (Entry*)bigAlloc(sizeof(Entry) * HIST_VALUES_MAX);
    if (!cfg || !specs || !ne) { free(cfg); free(specs); free(ne); return; }
    new (cfg) HistCfg();
    histCfgRead(*cfg);
    int n = 0;
    {
        TablesGuard g;   // the resolver reads the sensor table and the value meta
        for (int i = 0; i < cfg->n && n < HIST_VALUES_MAX; i++) {
            HcInfo info;
            HcRef r;
            if (!hcRefParse(cfg->v[i].ref, r) || !hcResolve(r, info) || !info.valid) continue;
            HistSpec sp;
            if (!hcSpec(cfg->v[i], info, sp)) continue;
            Entry& x = ne[n];
            x.spec = sp;
            x.station = info.station;
            x.owner = info.owner;
            strlcpy(x.iid, info.iid, sizeof x.iid);
            // the column of the station's rain holds the cycle's increases (a counter column): the row of the increase, not the reading
            x.view = info.view;
            strlcpy(x.key, info.station && !strcmp(info.key, "rain") && info.view == VW_NONE ? "rain.delta" : info.key, sizeof x.key);
            x.counter = info.kind == VKIND_COUNTER;
            specs[n++] = sp;
        }
    }
    bool same = s.n == n;
    for (int i = 0; same && i < n; i++) same = sameSpec(s.e[i].spec, ne[i].spec);
    if (!same) {
        for (int i = 0; i < n; i++) s.e[i] = ne[i];
        s.n = n;
        historyConfigure(specs, n);
    } else {
        for (int i = 0; i < n; i++) s.e[i] = ne[i];   // owners may have moved
    }
    free(cfg); free(specs); free(ne);
}

void histCycle()
{
    histSync();
    std::lock_guard<std::recursive_mutex> sg(smpMutex);
    Sampler& s = sampler();
    const int n = s.n < 0 ? 0 : s.n;
    for (int i = 0; i < n; i++) {
        const Entry& e = s.e[i];
        float x = 0;
        bool have = false;
        if (e.view != VW_NONE) { uint32_t at; have = vwRead(e.station ? VW_STATION_OWNER : e.owner, e.key, (ViewId)e.view, x, at); }   // rate, avg10m, trend ...
        else if (e.station) have = compStationRead(e.key, x);
        else if (e.counter) have = ctDelta(e.iid, e.key, x);   // a counter column holds the increases: the counter store's delta of this cycle
        else { uint32_t age; have = vrdRead(e.owner, e.key, x, age); }
        s.ok[i] = false;
        s.v[i] = 0;
        if (!have) continue;
        s.v[i] = x;
        s.ok[i] = true;
    }
    pushHistorySample(s.v, s.ok);
}

bool histReadNow(const char* ref, float& v)
{
    HcRef r;
    HcInfo info;
    if (!hcRefParse(ref, r)) return false;
    { TablesGuard g; if (!hcResolve(r, info) || !info.valid) return false; }
    if (info.view != VW_NONE) { uint32_t at; return vwRead(info.station ? VW_STATION_OWNER : info.owner, info.key, (ViewId)info.view, v, at); }
    if (info.station) return compStationRead(info.key, v);
    uint32_t age;
    return vrdRead(info.owner, info.key, v, age);
}

void histCfgDefaults(HistCfg& h, DashCfg& d)
{
    uint8_t mask = 0;
    if (gCfg.lipoEn) mask |= HMP_BATTERY;
    if (srcBoardHas(SV_UV) && ioFull()) mask |= HMP_UVINPUT;
    for (int i = 0; i < 3 && i < bus1Count; i++) mask |= (uint8_t)(HMP_DS1 << i);
    lsWithTable([&](const LogicalSensorTable& t) { mdHistory(h, mask, t); mdDashboard(d, h, t); });
}

int histPrune()
{
    std::unique_ptr<HistCfg> h(new (std::nothrow) HistCfg());
    std::unique_ptr<DashCfg> d(new (std::nothrow) DashCfg());
    if (!h || !d) return 0;
    histCfgRead(*h);
    dashCfgRead(*d);
    int n;
    { TablesGuard g; n = hcPrune(*h); }
    if (!n) return 0;
    dashPrune(*d, *h);
    histCfgWrite(*h);
    dashCfgWrite(*d);
    return n;
}

// What the 4.0.x -> 5 tier conversion needs (history_migrate.h): the refs of the board entries the old fixed fields belong to and
// the series mapping the boot migration kept ("histmig"). Called from the history task while a stored tier is restored.
bool histMigrateContext(HistMigRefs& refs, HistMigSeries* ser, int max, int& nSer)
{
    nSer = 0;
    lsWithTable([&](const LogicalSensorTable& t) { histMigRefsFrom(t, refs); });
    Preferences prefs;
    if (prefs.begin("config", true, "cfgdata")) {
        BlobRaw blob(prefs, "histmig", HIST_MIG_BLOB_MAX);
        if (blob.ok()) { const int c = histMigUnpack(blob.data(), blob.size(), ser, max); if (c > 0) nSer = c; }
        prefs.end();
    }
    return true;
}

