#include "view_state.h"
#include "hash_util.h"
#include "counter.h"
#include "computed.h"
#include "counter_store.h"
#include "names.h"
#include "history.h"
#include "psram.h"
#include "seqlock.h"
#include "station_table.h"
#include "value_meta.h"
#include "value_read.h"
#include "view_window.h"
#include "reset_in_place.h"
#include <Arduino.h>
#include <atomic>
#include <math.h>
#include <mutex>
#include "locks.h"
#include <new>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#endif

// The history behind the views of a recorded value (history.cpp); the host tests without it get none.
__attribute__((weak)) bool historyAgo(const char*, uint32_t, float&) { return false; }
__attribute__((weak)) float historySum(const char*, uint32_t) { return 0.0f; }
__attribute__((weak)) bool historyRecorded(const char*) { return false; }
__attribute__((weak)) bool historyExtreme(const char*, bool, int64_t, int64_t, float&, int64_t&) { return false; }
__attribute__((weak)) bool historyRestored() { return false; }
// ph_live.cpp (the station's numbers); the host tests without it get none
__attribute__((weak)) bool stReadNumber(const char*, float&) { return false; }
__attribute__((weak)) void stNumbersEach(StNumberFn, void*) {}
// wx_upload.cpp (the rain record); the host tests without it get none
__attribute__((weak)) bool wxStationCounter(uint8_t, uint8_t, float&) { return false; }

namespace {
// ---- the list ----
std::mutex cfgMutex;
ViewCfg* cfg = nullptr;
std::atomic<uint32_t> cfgGen{1};

ViewCfg& cfgGet()
{
    if (!cfg) {
        void* p = bigAlloc(sizeof(ViewCfg));
        if (!p) abort();
        cfg = new (p) ViewCfg();
    }
    return *cfg;
}

// ---- windows ----
struct Entry {
    char       ref[VW_REF_LEN];
    char       iid[LS_INTERNAL_ID_LEN + 1];
    char       key[VP_KEY_LEN];
    uint32_t   owner;        // 0 = not resolved (no such sensor)
    uint8_t    kind;
    VwWindow*  w;            // allocated at the first sample
    float      prevToday;    // the station's sun / wind_run: today's sum at the last cycle (the window gets the increase)
    bool       havePrev;
};
std::mutex winMutex;          // leaf: the table of windows and the buckets (never held with TablesGuard)
Entry* ent = nullptr;
int    entN = 0;
uint32_t winCfgGen = 0, winTabGen = 0, winMetaGen = 0;
size_t winBytes = 0;

Entry* entGet()
{
    if (!ent) {
        void* p = bigAlloc(sizeof(Entry) * VW_MAX);
        if (!p) abort();
        memset(p, 0, sizeof(Entry) * VW_MAX);
        ent = static_cast<Entry*>(p);
    }
    return ent;
}

// ---- cheap state ----
struct ViewCheap { uint32_t owner; uint32_t keyHash; int32_t ymd; float mn, mx; uint32_t lastAtMs; };
SeqBox<ViewCheap>* cheap = nullptr;
SeqBox<ViewCheap>* stCheap = nullptr;   // the station's base rows (index = StationKey)
struct StNums { float v[SK_COUNT]; bool has[SK_COUNT]; };
std::atomic<int32_t> gYmd{0};
std::atomic<uint32_t> gNowSec{0};

uint32_t hashKey(const char* k) { return fnv1aStr(k) | 1u; }

SeqBox<ViewCheap>* cheapGet()
{
    if (!cheap) {
        void* p = bigAlloc(sizeof(SeqBox<ViewCheap>) * VP_SLOTS);
        if (!p) return nullptr;
        memset(p, 0, sizeof(SeqBox<ViewCheap>) * VP_SLOTS);
        cheap = static_cast<SeqBox<ViewCheap>*>(p);
    }
    return cheap;
}

SeqBox<ViewCheap>* stCheapGet()
{
    if (!stCheap) {
        void* p = bigAlloc(sizeof(SeqBox<ViewCheap>) * SK_COUNT);
        if (!p) return nullptr;
        memset(p, 0, sizeof(SeqBox<ViewCheap>) * SK_COUNT);
        stCheap = static_cast<SeqBox<ViewCheap>*>(p);
    }
    return stCheap;
}

// One snapshot of the station's numbers (ph_live.cpp), for today's extremes and the windows of the station's rows.
void collectStation(StNums& n)
{
    memset(&n, 0, sizeof n);
    stNumbersEach([](int row, float v, void* c) { StNums& x = *static_cast<StNums*>(c); if (row >= 0 && row < SK_COUNT) { x.v[row] = v; x.has[row] = true; } }, &n);
}

// Q10: today's extremes live in RAM only; after a restart they are refilled from today's recorded buckets (band min / max where recorded,
// else the means), merged with what the live values gave since the boot. A value that is not recorded keeps only the live ones.
void primeCheap(ViewCheap& c, const char* ref, int64_t from, int64_t to)
{
    float lo, hi;
    int64_t t;
    if (historyExtreme(ref, false, from, to, lo, t) && lo < c.mn) c.mn = lo;
    if (historyExtreme(ref, true, from, to, hi, t) && hi > c.mx) c.mx = hi;
}
int64_t dayStart(const CtClock& c) { return c.epoch - (int64_t)c.lt.tm_hour * 3600 - c.lt.tm_min * 60 - c.lt.tm_sec; }
bool primeRefOfSlot(int slot, uint32_t owner, char* ref, size_t len, char* key)
{
    LogicalSensor ls;
    if (!vpKeyOf(slot, key) || !lsGetBySourceId(owner, ls)) return false;
    snprintf(ref, len, "@%s.%s", ls.internalId, key);
    return true;
}
bool primed = false;   // the one pass after the history is restored (a value that starts later is primed as it starts)

// Today's minimum / maximum of the station's measurement and wind speed base rows. The new state is made on a copy (the history read
// of the priming takes the history's lock and may take a while) and written in one short seqlock write: readers never give up.
void stationCheap(const StNums& n, int32_t ymd, const CtClock* prime)
{
    SeqBox<ViewCheap>* sc = stCheapGet();
    if (!sc || !ymd) return;
    for (int row = 0; row < SK_COUNT; row++) {
        const uint8_t kind = COMP_STATION[row].kind;
        char base[24];
        if (!n.has[row] || (kind != VKIND_MEASUREMENT && kind != VKIND_WIND_SPEED) || stRowView(row, base) != VW_NONE) continue;
        ViewCheap c = sc[row].peek();   // this task is the only writer
        if (c.owner != VW_STATION_OWNER || c.ymd != ymd) { c.owner = VW_STATION_OWNER; c.keyHash = (uint32_t)row + 1; c.ymd = ymd; c.mn = c.mx = n.v[row];
            if (prime && prime->known) { char ref[40]; snprintf(ref, sizeof ref, "station.%s", COMP_STATION[row].key); primeCheap(c, ref, dayStart(*prime), prime->epoch); } }
        else if (n.v[row] >= c.mn && n.v[row] <= c.mx) continue;   // nothing new
        else { if (n.v[row] < c.mn) c.mn = n.v[row]; if (n.v[row] > c.mx) c.mx = n.v[row]; }
        SeqBox<ViewCheap>::Write w(sc[row]);
        *w = c;
    }
}


bool splitRef(const char* ref, char iid[LS_INTERNAL_ID_LEN + 1], char key[VP_KEY_LEN])
{
    if (ref && !strncmp(ref, "station.", 8)) {   // the station's base row (COMP_STATION), a row of its own: no view in the key
        char b[24];
        if (strlen(ref + 8) >= sizeof b) return false;
        strlcpy(b, ref + 8, sizeof b);
        const int row = stKeyIndex(b);
        char base[24];
        if (row < 0 || stRowView(row, base) != VW_NONE) return false;
        strlcpy(iid, VM_STATION, LS_INTERNAL_ID_LEN + 1);
        strlcpy(key, b, VP_KEY_LEN);
        return true;
    }
    if (!ref || ref[0] != '@' || strlen(ref) < 1 + LS_INTERNAL_ID_LEN + 2 || ref[1 + LS_INTERNAL_ID_LEN] != '.') return false;
    memcpy(iid, ref + 1, LS_INTERNAL_ID_LEN);
    iid[LS_INTERNAL_ID_LEN] = '\0';
    if (!lsIsInternalId(iid)) return false;
    const char* k = ref + 2 + LS_INTERNAL_ID_LEN;
    if (strlen(k) >= VP_KEY_LEN) return false;
    strlcpy(key, k, VP_KEY_LEN);
    return true;
}

// Brings the entry table in line with the list and the sensor table (owner, kind): keeps the windows of refs that stay.
void syncEntries()
{
    const uint32_t cg = cfgGen.load(), tg = lsGen(), mg = vmGen();
    {
        LeafLock g(winMutex);
        if (winCfgGen == cg && winTabGen == tg && winMetaGen == mg) return;
    }
    // resolve first (TablesGuard), then install under the leaf lock
    struct Row { char ref[VW_REF_LEN]; char iid[LS_INTERNAL_ID_LEN + 1]; char key[VP_KEY_LEN]; uint32_t owner; uint8_t kind; };
    Row* rows = static_cast<Row*>(malloc(sizeof(Row) * VW_MAX));
    if (!rows) return;
    int n = 0;
    {
        LeafLock g(cfgMutex);
        const ViewCfg& c = cfgGet();
        for (int i = 0; i < c.n && n < VW_MAX; i++) {
            Row& r = rows[n];
            memset(&r, 0, sizeof r);
            strlcpy(r.ref, c.ref[i], sizeof r.ref);
            if (!splitRef(r.ref, r.iid, r.key)) continue;
            n++;
        }
    }
    for (int i = 0; i < n; i++) {
        LogicalSensor e;
        if (!strcmp(rows[i].iid, VM_STATION)) {
            rows[i].owner = VW_STATION_OWNER;
            rows[i].kind = COMP_STATION[stKeyIndex(rows[i].key)].kind;
        } else if (lsGetByInternalId(rows[i].iid, e)) {
            rows[i].owner = e.sourceId;
            rows[i].kind = vmKind(rows[i].iid, rows[i].key);
        }
    }
    LeafLock g(winMutex);
    Entry* old = entGet();
    Entry* nw = static_cast<Entry*>(malloc(sizeof(Entry) * VW_MAX));
    if (!nw) { free(rows); return; }
    memset(nw, 0, sizeof(Entry) * VW_MAX);
    bool moved[VW_MAX] = {};
    for (int i = 0; i < n; i++) {
        Entry& x = nw[i];
        strlcpy(x.ref, rows[i].ref, sizeof x.ref);
        strlcpy(x.iid, rows[i].iid, sizeof x.iid);
        strlcpy(x.key, rows[i].key, sizeof x.key);
        x.owner = rows[i].owner; x.kind = rows[i].kind;
        for (int j = 0; j < entN; j++)
            if (!moved[j] && !strcmp(old[j].ref, x.ref)) {
                moved[j] = true;
                if (old[j].owner == x.owner && old[j].kind == x.kind) { x.w = old[j].w; x.prevToday = old[j].prevToday; x.havePrev = old[j].havePrev; }   // the baseline of sun / wind_run stays
                else { if (old[j].w) { winBytes -= sizeof(VwWindow); free(old[j].w); } }
                break;
            }
    }
    for (int j = 0; j < entN; j++)
        if (!moved[j] && old[j].w) { winBytes -= sizeof(VwWindow); free(old[j].w); }
    memcpy(old, nw, sizeof(Entry) * VW_MAX);
    entN = n;
    free(nw);
    free(rows);
    winCfgGen = cg; winTabGen = tg; winMetaGen = mg;
}

Entry* findEntry(uint32_t owner, const char* key)   // under winMutex
{
    Entry* e = entGet();
    for (int i = 0; i < entN; i++) if (e[i].owner == owner && e[i].w && !strcmp(e[i].key, key)) return &e[i];
    return nullptr;
}
} // namespace

size_t vwBudget() { return psramActive() ? VW_BUDGET : VW_BUDGET_NO_PSRAM; }
size_t vwCost() { return sizeof(VwWindow); }

int vwCfgFind(const ViewCfg& c, const char* ref)
{
    for (int i = 0; i < c.n; i++) if (!strcmp(c.ref[i], ref)) return i;
    return -1;
}

size_t vwCfgPack(const ViewCfg& c, uint8_t* out, size_t len)
{
    size_t at = 0;
    if (len < 2) return 0;
    out[at++] = 1;
    out[at++] = (uint8_t)c.n;
    for (int i = 0; i < c.n; i++) {
        const size_t l = strlen(c.ref[i]);
        if (at + 1 + l > len) return 0;
        out[at++] = (uint8_t)l;
        memcpy(out + at, c.ref[i], l);
        at += l;
    }
    return at;
}

bool vwCfgUnpack(ViewCfg& c, const uint8_t* in, size_t len)
{
    resetInPlace(c);
    if (len < 2 || in[0] != 1) return false;
    const int n = in[1];
    size_t at = 2;
    for (int i = 0; i < n; i++) {
        if (at >= len) { c = ViewCfg(); return false; }
        const size_t l = in[at++];
        if (at + l > len || l >= (size_t)VW_REF_LEN) { c = ViewCfg(); return false; }
        char ref[VW_REF_LEN];
        memcpy(ref, in + at, l);
        ref[l] = '\0';
        at += l;
        char iid[LS_INTERNAL_ID_LEN + 1], key[VP_KEY_LEN];
        if (!splitRef(ref, iid, key) || vwCfgFind(c, ref) >= 0 || c.n >= VW_MAX) continue;   // a damaged row is dropped
        strlcpy(c.ref[c.n++], ref, VW_REF_LEN);
    }
    if (at != len) { c = ViewCfg(); return false; }
    return true;
}

void mdViews(ViewCfg& c, const LogicalSensorTable& t)
{
    resetInPlace(c);
    for (int i = 0; i < LS_MAX && i < t.count(); i++) {
        const LogicalSensor& e = t[i];
        if (!e.internalId[0] || lsKindOf(e) != LSK_RADIO) continue;
        for (const char* k : { "rain", "strikes" }) {
            if (c.n >= VW_MAX) return;
            snprintf(c.ref[c.n++], VW_REF_LEN, "@%s.%s", e.internalId, k);
        }
    }
}

void vwCfgRead(ViewCfg& out) { LeafLock g(cfgMutex); out = cfgGet(); }
void vwCfgWrite(const ViewCfg& c)
{
    { LeafLock g(cfgMutex); cfgGet() = c; }
    cfgGen.fetch_add(1);
}
size_t vwWindowBytes() { LeafLock g(winMutex); return winBytes; }

uint32_t vwClockSec()
{
#ifdef ESP_PLATFORM
    return (uint32_t)(esp_timer_get_time() / 1000000LL);
#else
    return (uint32_t)(millis() / 1000UL);
#endif
}

bool vwKindOf(uint32_t owner, const char* key, char iid[LS_INTERNAL_ID_LEN + 1], uint8_t& kind)
{
    if (owner == VW_STATION_OWNER) {
        const int row = stKeyIndex(key);
        if (row < 0) return false;
        strlcpy(iid, VM_STATION, LS_INTERNAL_ID_LEN + 1);
        kind = COMP_STATION[row].kind;
        return true;
    }
    LogicalSensor e;
    if (!lsGetBySourceId(owner, e)) return false;
    strlcpy(iid, e.internalId, LS_INTERNAL_ID_LEN + 1);
    kind = vmKind(e.internalId, key);
    return true;
}

void viewsCycle(int phase, uint32_t nowSec, int32_t ymd)
{
    const bool derived = phase == VC_DERIVED;
    gYmd.store(ymd);
    gNowSec.store(nowSec);
    // the pool's values: today's minimum / maximum of the measurements and wind speeds that have a new sample; the counters' readings into
    // the counter store (one entry per counter value, the increases of this cycle), which then closes the cycle (delta, rate, periods)
    SeqBox<ViewCheap>* ch = cheapGet();
    CtClock clock = ctClockNow();
    if (!clock.known && ymd) clock = ctClockOfYmd(ymd);
    for (int slot = 0; ch && slot < VP_SLOTS; slot++) {
        const uint32_t owner = vpOwnerOf(slot);
        if (!owner) continue;
        VpSample s;
        if (!vpRead(slot, s) || !s.has) continue;
        char key[VP_KEY_LEN];
        if (!vpKeyOf(slot, key)) continue;
        const uint32_t h = hashKey(key);
        const ViewCheap& c = ch[slot].peek();
        if (ymd && c.owner == owner && c.keyHash == h && c.ymd == ymd && c.lastAtMs == s.atMs) continue;
        LogicalSensor ls;
        if (!lsGetBySourceId(owner, ls)) continue;
        const uint8_t kind = vmKind(ls.internalId, key);
        if (derived && kind == VKIND_COUNTER) continue;
        if ((compSlotOfId(owner) >= 0) != derived && kind != VKIND_COUNTER) continue;   // a computed value is read after its group has run
        if (kind == VKIND_COUNTER) {   // the radio's rain / heater count are fed with their own increase (counter_store.h)
            if (!(lsKindOf(ls) == LSK_RADIO && (!strcmp(key, "rain") || !strcmp(key, "heat")))) {
                float f = 1.0f, o = 0.0f;   // the correction the pool value carries (wrap and reset judged on the raw count: counter.h)
                if (vmCorrectedAtSource(ls.internalId, key)) vmGetCorr(ls.internalId, key, f, o);
                ctFeedReading(ls.internalId, key, vrdFixedWrap(key), s.v, clock, f, o);
            }
            continue;
        }
        if (!ymd || (kind != VKIND_MEASUREMENT && kind != VKIND_WIND_SPEED)) continue;
        {   // on a copy (the priming reads the history and the sensor table), then one short write
            ViewCheap nc = c;
            if (nc.owner != owner || nc.keyHash != h || nc.ymd != ymd) {
                nc.owner = owner; nc.keyHash = h; nc.ymd = ymd; nc.mn = nc.mx = s.v;
                char ref[VW_REF_LEN + 4];
                char k2[VP_KEY_LEN];
                if (primed && clock.known && primeRefOfSlot(slot, owner, ref, sizeof ref, k2)) primeCheap(nc, ref, dayStart(clock), clock.epoch);
            } else { if (s.v < nc.mn) nc.mn = s.v; if (s.v > nc.mx) nc.mx = s.v; }
            nc.lastAtMs = s.atMs;
            SeqBox<ViewCheap>::Write w(ch[slot]);
            *w = nc;
        }
    }
    if (!derived) ctTick(nowSec, clock);
    StNums stn;
    memset(&stn, 0, sizeof stn);
    if (derived) { collectStation(stn); stationCheap(stn, ymd, primed ? &clock : nullptr); }
    if (derived && ymd && clock.known && !primed && historyRestored()) {   // the history is back: today's extremes of what the boot has seen
        primed = true;
        const int64_t from = dayStart(clock);
        for (int slot = 0; ch && slot < VP_SLOTS; slot++) {
            const uint32_t owner = vpOwnerOf(slot);
            char ref[VW_REF_LEN + 4];
            char k2[VP_KEY_LEN];
            if (!owner || !primeRefOfSlot(slot, owner, ref, sizeof ref, k2)) continue;
            ViewCheap c = ch[slot].peek();   // checked and primed on a copy, written only when it changed
            if (c.owner != owner || c.ymd != ymd || c.keyHash != hashKey(k2)) continue;
            const float mn = c.mn, mx = c.mx;
            primeCheap(c, ref, from, clock.epoch);
            if (c.mn == mn && c.mx == mx) continue;
            SeqBox<ViewCheap>::Write w(ch[slot]);
            *w = c;
        }
        SeqBox<ViewCheap>* sc = stCheapGet();
        for (int row = 0; sc && row < SK_COUNT; row++) {
            char base[24], sref[40];
            ViewCheap c = sc[row].peek();
            if (c.owner != VW_STATION_OWNER || c.ymd != ymd || stRowView(row, base) != VW_NONE) continue;
            snprintf(sref, sizeof sref, "station.%s", COMP_STATION[row].key);
            const float mn = c.mn, mx = c.mx;
            primeCheap(c, sref, from, clock.epoch);
            if (c.mn == mn && c.mx == mx) continue;
            SeqBox<ViewCheap>::Write w(sc[row]);
            *w = c;
        }
    }
    // windows: the value is read outside the leaf lock (vrdRead may take the table lock), the bucket update inside
    syncEntries();
    for (int i = 0; ; i++) {
        uint32_t owner = 0;
        char key[VP_KEY_LEN], iid[LS_INTERNAL_ID_LEN + 1];
        uint8_t kind = 0;
        {
            LeafLock g(winMutex);
            if (i >= entN) break;
            const Entry& x = entGet()[i];
            owner = x.owner; kind = x.kind;
            strlcpy(key, x.key, sizeof key);
            strlcpy(iid, x.iid, sizeof iid);
        }
        float v = 0.0f, stToday = 0.0f;
        bool useToday = false;
        uint32_t age;
        // a counter's window sums the increases of the counter store (the one tracker of the value, counter_store.h)
        if (owner == VW_STATION_OWNER) {   // the station's rows come with the derived pass; a counter's window sums the cycle's rain
            if (!derived) continue;
            if (kind == VKIND_COUNTER && strcmp(key, "rain")) {   // sun, wind_run: the window sums the increase of today's total between two cycles
                if (!vwStationRead(key, VW_TODAY, stToday)) continue;
                useToday = true;
            } else {
                const int src = kind == VKIND_COUNTER ? stKeyIndex("rain.delta") : stKeyIndex(key);
                if (src < 0 || !stn.has[src]) continue;
                v = stn.v[src];
            }
        } else {
            if (!owner || (kind == VKIND_COUNTER ? derived : (compSlotOfId(owner) >= 0) != derived)) continue;   // the pass of this value (see ViewPhase)
            if (!(kind == VKIND_COUNTER ? ctDelta(iid, key, v) : vrdRead(owner, key, v, age))) continue;
        }
        LeafLock g(winMutex);
        if (i >= entN) break;
        Entry& x = entGet()[i];
        if (x.owner != owner || strcmp(x.key, key)) continue;   // the list changed in between
        if (!x.w) {
            if (winBytes + sizeof(VwWindow) > vwBudget()) continue;
            void* p = bigAlloc(sizeof(VwWindow));
            if (!p) continue;
            x.w = new (p) VwWindow();
            vwClear(*x.w);
            winBytes += sizeof(VwWindow);
        }
        if (useToday) {   // the first reading is the baseline; a smaller total = the day rolled over (the new day's sum is all increase)
            const bool have = x.havePrev;
            v = !have ? 0.0f : stToday >= x.prevToday ? stToday - x.prevToday : stToday;
            x.prevToday = stToday; x.havePrev = true;
            if (!have) continue;
        }
        switch (kind) {
            case VKIND_COUNTER: vwFeedIncrease(*x.w, nowSec, v); break;
            case VKIND_DIRECTION: vwFeedAngle(*x.w, nowSec, v); break;
            default: vwFeed(*x.w, nowSec, v); break;
        }
    }
}

namespace {
bool cheapRead(uint32_t owner, const char* key, bool max, float& v)
{
    if (owner == VW_STATION_OWNER) {
        SeqBox<ViewCheap>* sc = stCheapGet();
        const int row = stKeyIndex(key);
        const int32_t ymd = gYmd.load();
        ViewCheap c;
        if (!sc || row < 0 || !ymd || !sc[row].read(c) || c.owner != VW_STATION_OWNER || c.ymd != ymd) return false;
        v = max ? c.mx : c.mn;
        return true;
    }
    SeqBox<ViewCheap>* ch = cheapGet();
    const int32_t ymd = gYmd.load();
    const int slot = vpFind(owner, key);
    if (!ch || !ymd || slot < 0) return false;
    ViewCheap c;
    if (!ch[slot].read(c) || c.owner != owner || c.keyHash != hashKey(key) || c.ymd != ymd) return false;
    v = max ? c.mx : c.mn;
    return true;
}

// The window views; windowed = the value has a window at all (it may hold nothing yet).
bool windowRead(uint32_t owner, const char* key, uint8_t kind, ViewId view, uint32_t nowSec, bool& windowed, float& v)
{
    float cur = 0.0f;
    bool haveCur = false;
    if (view == VW_TREND1H || view == VW_TREND3H) {   // before the leaf lock
        uint32_t age;
        haveCur = owner == VW_STATION_OWNER ? stReadNumber(key, cur) : vrdRead(owner, key, cur, age);
    }
    LeafLock g(winMutex);
    Entry* e = findEntry(owner, key);
    windowed = e != nullptr;
    if (!e) return false;
    const VwWindow& w = *e->w;
    switch (view) {
        case VW_10M: case VW_1H: case VW_24H: {
            const VwStat s = vwSpan(w, nowSec, view == VW_10M ? 600 : view == VW_1H ? 3600 : 86400);
            if (!s.any) return false;
            v = s.sum;
            return true;
        }
        case VW_AVG10M: {
            const VwStat s = vwSpan(w, nowSec, 600);
            if (kind == VKIND_DIRECTION) return vwAngleMean(s, v);
            if (!s.any || s.n <= 0.0f) return false;
            v = s.sum / s.n;
            return true;
        }
        case VW_AVG1H: {
            const VwStat s = vwSpan(w, nowSec, 3600);
            if (!s.any || s.n <= 0.0f) return false;
            v = s.sum / s.n;
            return true;
        }
        case VW_GUST10M: { const VwStat s = vwSpan(w, nowSec, 600); if (!s.any) return false; v = s.mx; return true; }
        case VW_MIN24H:  { const VwStat s = vwSpan(w, nowSec, 86400); if (!s.any) return false; v = s.mn; return true; }
        case VW_MAX24H:  { const VwStat s = vwSpan(w, nowSec, 86400); if (!s.any) return false; v = s.mx; return true; }
        case VW_TREND1H: case VW_TREND3H: {
            float ago;
            if (!haveCur || !vwAgo(w, nowSec, view == VW_TREND1H ? 3600 : 10800, ago)) return false;
            v = cur - ago;
            return true;
        }
        default: return false;
    }
}

bool historyView(const char* iid, const char* key, ViewId view, uint32_t owner, float& v)
{
    char ref[VW_REF_LEN + 4];
    if (owner == VW_STATION_OWNER) snprintf(ref, sizeof ref, "station.%s", key);
    else snprintf(ref, sizeof ref, "@%s.%s", iid, key);
    switch (view) {
        case VW_1H: case VW_24H:
            if (!historyRecorded(ref)) return false;
            v = historySum(ref, view == VW_1H ? 3600 : 86400);
            return true;
        case VW_TREND1H: case VW_TREND3H: {
            float ago, cur;
            uint32_t age;
            return historyAgo(ref, view == VW_TREND1H ? 3600 : 10800, ago) && (owner == VW_STATION_OWNER ? stReadNumber(key, cur) : vrdRead(owner, key, cur, age)) && ((v = cur - ago), true);
        }
        default: return false;
    }
}

// A window / cheap view follows its source's freshness: the base value must be current (valueFreshMs), else the view has no value
// (a stale sensor's 10-minute mean is not a reading). The station's rows come from the cycle: always current.
void followSource(ViewLine& l, uint32_t owner, const char* key)
{
    if (owner == VW_STATION_OWNER) return;
    float v;
    uint32_t age;
    if (vrdRead(owner, key, v, age)) { l.ageMs = age; return; }
    l.ok = false; l.v = 0.0f; l.why = VWY_NO_VALUE;
}

// The one answer of a view: value, source, reason.
ViewLine answer(uint32_t owner, const char* key, const char* iid, uint8_t kind, ViewId view)
{
    ViewLine l = { view, false, 0.0f, VWS_NONE, VWY_NO_VALUE, 0 };
    if (owner == VW_STATION_OWNER ? !stViewOffered(stKeyIndex(key), view) : !viewOffered(kind, view)) return l;
    float v;
    uint32_t age;
    if (owner == VW_STATION_OWNER && (view == VW_AGE || (kind == VKIND_COUNTER && (view <= VW_RATE ? view >= VW_TOTAL : view >= VW_TODAY && view <= VW_LAST)))) {
        // the station's counters (rain, sun, wind run): the periods from the rain record; total / delta / rate of the rain from its rows
        if (view == VW_AGE) return l;   // the station is not a value with a last update
        const bool rain = !strcmp(key, "rain");
        const char* row = view == VW_TOTAL && rain ? "rain" : view == VW_DELTA && rain ? "rain.delta" : view == VW_RATE && rain ? "rain.rate" : nullptr;
        if (row ? stReadNumber(row, v) : (view >= VW_TODAY && vwStationRead(key, view, v))) { l.ok = true; l.v = v; l.source = VWS_COUNTER; l.why = VWY_OK; }
        else if (view >= VW_TODAY && view != VW_LAST && !gYmd.load()) l.why = VWY_CLOCK;
        return l;
    }
    switch (view) {
        case VW_AGE:
            if (vrdAge(owner, key, age)) { l.ok = true; l.v = age / 1000.0f; l.source = VWS_CHEAP; l.why = VWY_OK; }   // the sample's own time, no freshness check
            return l;
        case VW_MIN_TODAY: case VW_MAX_TODAY:
            if (!gYmd.load()) { l.why = VWY_CLOCK; return l; }
            if (cheapRead(owner, key, view == VW_MAX_TODAY, v)) { l.ok = true; l.v = v; l.source = VWS_CHEAP; l.why = VWY_OK; followSource(l, owner, key); }
            return l;
        case VW_TOTAL: case VW_DELTA: case VW_RATE: case VW_TODAY: case VW_YESTERDAY: case VW_WEEK: case VW_MONTH: case VW_YEAR: case VW_LAST:
            switch (ctRead(iid, key, view, v)) {
                case CTR_OK: l.ok = true; l.v = v; l.source = VWS_COUNTER; l.why = VWY_OK; break;
                case CTR_NO_ENTRY: l.why = VWY_NO_COUNTER_STORE; break;
                case CTR_CLOCK: l.why = VWY_CLOCK; break;
                default: break;
            }
            return l;
        default: break;
    }
    bool windowed = false;
    if (windowRead(owner, key, kind, view, gNowSec.load(), windowed, v)) { l.ok = true; l.v = v; l.source = VWS_WINDOW; l.why = VWY_OK; followSource(l, owner, key); return l; }
    if (windowed) return l;   // the window has nothing for this yet
    if (viewDef(view).backing == VWB_WINDOW_OR_HISTORY && historyView(iid, key, view, owner, v)) { l.ok = true; l.v = v; l.source = VWS_HISTORY; l.why = VWY_OK; return l; }
    l.why = VWY_NEEDS_WINDOW;
    return l;
}
} // namespace

bool vwRead(uint32_t owner, const char* key, ViewId view, float& v, uint32_t& atMs)
{
    char iid[LS_INTERNAL_ID_LEN + 1];
    uint8_t kind;
    if (!vwKindOf(owner, key, iid, kind)) return false;
    const ViewLine l = answer(owner, key, iid, kind, view);
    if (!l.ok) return false;
    v = l.v;
    atMs = (uint32_t)millis() - l.ageMs;   // the time of the value the view is built on
    return true;
}

bool vwStationRead(const char* key, ViewId view, float& v)
{
    const int which = !strcmp(key, "rain") ? RCT_RAIN : !strcmp(key, "sun") ? RCT_SUN : !strcmp(key, "wind_run") ? RCT_WIND_RUN : -1;
    return which >= 0 && wxStationCounter((uint8_t)which, (uint8_t)view, v);
}

int vwDescribe(uint32_t owner, const char* key, ViewLine* out, int max)
{
    char iid[LS_INTERNAL_ID_LEN + 1];
    uint8_t kind;
    if (!vwKindOf(owner, key, iid, kind)) return 0;
    ViewId ids[VW_COUNT];
    const int n = viewsOfKind(kind, ids, VW_COUNT);
    int c = 0;
    for (int i = 0; i < n && c < max; i++) {
        if (owner == VW_STATION_OWNER && !stViewOffered(stKeyIndex(key), ids[i])) continue;
        out[c++] = answer(owner, key, iid, kind, ids[i]);
    }
    return c;
}

void vwClearAll()
{
    {
        LeafLock g(winMutex);
        if (ent) for (int i = 0; i < entN; i++) if (ent[i].w) free(ent[i].w);
        if (ent) memset(ent, 0, sizeof(Entry) * VW_MAX);
        entN = 0; winBytes = 0; winCfgGen = winTabGen = winMetaGen = 0;
    }
    { LeafLock g(cfgMutex); cfgGet() = ViewCfg(); }
    cfgGen.fetch_add(1);
    if (cheap) memset(static_cast<void*>(cheap), 0, sizeof(SeqBox<ViewCheap>) * VP_SLOTS);   // as allocated (zeroed); void*: GCC -Wclass-memaccess
    gYmd.store(0);
    primed = false;
}

bool vwApiResolve(const char* name, uint32_t& owner, char* key, size_t keyLen)
{
    NameRef r;
    bool ok = false;
    lsWithTable([&](const LogicalSensorTable& t) { ok = nameParse(name, t, r) && (r.kind == NK_VALUE || r.kind == NK_STATION); });
    if (!ok) return false;
    if (r.kind == NK_VALUE) { owner = r.owner; strlcpy(key, r.key, keyLen); return true; }
    char base[24] = "";
    const int row = stKeyIndex(r.key);
    if (row >= 0) stRowView(row, base);   // a named row (rain.today) -> its base
    const char* k = base[0] ? base : r.key;
    if (stKeyIndex(k) < 0) return false;
    owner = VW_STATION_OWNER;
    strlcpy(key, k, keyLen);
    return true;
}
