// Records: device part (see records.h).
#include "records.h"
#include "storage_blob.h"
#include "history.h"
#include "hist_sample.h"
#include "hist_cfg.h"
#include "globals.h"
#include "locks.h"
#include "psram.h"
#include "sources.h"
#include "station_table.h"
#include "sensors.h"
#include "tables_lock.h"
#include "time_source.h"
#include "time_sync.h"
#include "wx_upload.h"
#include "serial_log.h"
#include "storage_layout.h"
#include "storage_write.h"
#include <Preferences.h>
#include <mutex>
#include <new>
#include <stdlib.h>

namespace {
// The store (PSRAM, ~4 KB) behind a leaf lock: written by the loop task (cycle) and the web task (ticks, rename, prune, reset /
// rebuild requests); readers copy. Nothing else is taken while it is held (no table lock, no history, no NVS).
struct Pending { char ref[REC_REF_LEN]; int64_t from, to; };
struct State {
    RecStore s;
    Pending  rb[REC_VALUES_MAX];   // recordsRebuildRequest(): per value the union of the requested ranges
    int      nrb = 0;
};
State*        st = nullptr;
std::mutex    mtx;
bool          dirty = false;
bool          saveSoon = false;   // a tick / rename / migration: written at the next cycle
unsigned long lastSaveMs = 0;
volatile int  resetReq = 0;       // 1 = periods, 2 = all (from the web / downlink task)
// The stored records are a newer firmware's (a downgrade): kept untouched in flash until the user resets the records; this
// firmware's stay in RAM.
bool          newerRecordsKept = false;
constexpr unsigned long SAVE_EVERY_MS = 3600000UL;
bool          primed = false;     // today's extremes refilled from the history (once per boot)

bool          noMemory = false;   // the store could not be allocated at start: records off (recordsAvailable())

// The store, nullptr = no memory (allocated once by recordsSetup(); every user checks). Under mtx, or before the tasks run.
State* state()
{
    if (!st && !noMemory) {
        void* p = bigAlloc(sizeof(State));
        if (!p) {
            noMemory = true;
            dbgSerial.printf("Records: not enough memory for the records (%u bytes needed) - records are off until the next restart.\n",
                             (unsigned)sizeof(State));
            return nullptr;
        }
        st = new (p) State();
    }
    return st;
}

// What the loop task reads per cycle (only that task: one buffer, PSRAM)
struct Work {
    char   ref[REC_VALUES_MAX][REC_REF_LEN];
    float  v[REC_VALUES_MAX];
    bool   ok[REC_VALUES_MAX];
    RecVal mn[REC_VALUES_MAX], mx[REC_VALUES_MAX];
    int    n;
    Pending rb[REC_VALUES_MAX];
    int    nrb;
};
Work* work = nullptr;

uint32_t ymdOf(const struct tm& t) { return (uint32_t)((t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday); }

// history.h's extremes as records (base units): the recorded columns of the value (band min / max where recorded)
bool historyExtremeFn(const char* ref, bool wantMax, int64_t from, int64_t to, RecVal& out, void*)
{
    float v;
    int64_t t;
    if (!historyExtreme(ref, wantMax, from, to, v, t) || t <= 0) return false;
    out = RecVal{ v, (uint32_t)t };
    return true;
}

// The value of a reference now: the station's five as the records always read them (the station snapshot, wind / rain only
// with a source), every other value through the sampler's reader (hist_sample.h).
bool readNow(const char* ref, const StationSnap& stn, bool wind, bool rain, float& v)
{
    if (!strcmp(ref, REC_STATION_REFS[RQ_TEMP]))  { v = stn.tempC; return stn.tempValid; }
    if (!strcmp(ref, REC_STATION_REFS[RQ_HUM]))   { v = stn.humidity; return stn.humValid; }
    if (!strcmp(ref, REC_STATION_REFS[RQ_PRESS])) { v = stn.pressSeaHpa; return stn.pressValid; }
    if (!strcmp(ref, REC_STATION_REFS[RQ_GUST]))  { v = stn.base.windGustMs; return wind; }
    if (!strcmp(ref, REC_STATION_REFS[RQ_RAINRATE])) { v = stn.base.rainRateMmH; return rain; }
    return histReadNow(ref, v);
}

// A restart loses what the records saw since the last save (at most an hour; hourly NVS write): today's recorded 5-min buckets
// (band min / max where recorded) are merged in once the history is back (historyRestored()).

void save()
{
    if (newerRecordsKept || !st) { dirty = saveSoon = false; lastSaveMs = millis(); return; }
    uint8_t* blob = (uint8_t*)bigAlloc(REC_BLOB_MAX);
    if (!blob) return;
    size_t n;
    {
        LeafLock g(mtx);
        n = recEncode(st->s, blob, REC_BLOB_MAX);
        dirty = saveSoon = false;
    }
    {
        StorageWrite w("records");   // storage_write.h: refused once a reset sealed the storage
        if (w.ok()) {
            // only "v2" (no way back to 4.0.x); the 4.0.x "v1" goes once "v2" is stored (records.h)
            if (!n || !blobSave(w.prefs(), "v2", blob, n)) dbgSerial.println("Records: NVS write failed.");
            else if (w.prefs().isKey("v1")) w.prefs().remove("v1");
        }
    }
    free(blob);
    lastSaveMs = millis();
}
} // namespace

void recordsSetup()
{
    bool have = false, migrated = false;
    if (!state()) return;   // no memory: records off (said once by state())
    // decoded straight into the store (PSRAM): setup() runs before the tasks that use it, the lock is taken at the end anyway
    RecStore& s = st->s;
    Preferences prefs;
    if (prefs.begin("records", true, "cfgdata")) {
        {
            BlobRaw v2(prefs, "v2", REC_BLOB_MAX + 1024);   // a newer one may be longer
            if (v2.ok()) {
                if (recDecode(v2.data(), v2.size(), s)) have = true;
                else if (recBlobIsNewer(v2.data(), v2.size())) newerRecordsKept = true;
            }
        }
        if (!have && !newerRecordsKept) {   // the first start with per-value records: the station's records of "v1" move in
            BlobRaw v1(prefs, "v1");
            Records* r = (Records*)bigAlloc(sizeof(Records));
            if (v1.ok() && r) {
                new (r) Records();
                if (recordsDecode(v1.data(), v1.size(), *r)) { recFromLegacy(*r, s); have = migrated = true; }
                else if (recordsBlobIsNewer(v1.data(), v1.size())) newerRecordsKept = true;
            }
            free(r);
        }
        prefs.end();
    }
    if (newerRecordsKept)
        dbgSerial.println("Records: stored by a newer firmware - kept untouched, not saved by this one "
                          "(Settings -> System -> reset all records to save again).");
    {
        LeafLock g(mtx);
        if (!have) { recClear(s); migrated = true; }
        recDefaults(s);   // the station's five are always there
        saveSoon = migrated && !newerRecordsKept;
    }
    if (migrated && have) dbgSerial.println("Records: the station's records moved into the per-value store.");
    lastSaveMs = millis();
}

void recordsResetRequest(bool allTime) { resetReq = allTime ? 2 : 1; }

void recordsRebuildRequest(const char* ref, int64_t from, int64_t to)
{
    if (!ref || from > to) return;
    LeafLock g(mtx);
    if (!st) return;
    State& x = *st;
    if (recFind(x.s, ref) < 0) return;
    for (int i = 0; i < x.nrb; i++) {
        if (strcmp(x.rb[i].ref, ref)) continue;
        if (from < x.rb[i].from) x.rb[i].from = from;
        if (to > x.rb[i].to) x.rb[i].to = to;
        return;
    }
    if (x.nrb >= REC_VALUES_MAX) return;
    Pending& p = x.rb[x.nrb++];
    strlcpy(p.ref, ref, sizeof p.ref);
    p.from = from; p.to = to;
}

void recordsCycle()
{
    if (!st) return;   // no memory: records off
    if (!work) {
        void* p = bigAlloc(sizeof(Work));
        if (!p) return;
        work = new (p) Work();
    }
    Work& w = *work;
    const StationSnap stn = stSnap();
    if (resetReq) {
        {
            LeafLock g(mtx);
            const bool allTime = resetReq == 2;
            recReset(st->s, allTime);
            resetReq = 0;
            dirty = true;
            if (allTime) newerRecordsKept = false;   // the user reset all of them: the newer firmware's are replaced from now on
        }
        save();
    }
    struct tm lt;
    int64_t now;
    if (!localTimeNow(lt) || !epochNow(now)) return;   // records need the date
    const uint32_t t = (uint32_t)now;
    WxDailyStats ds;
    wxDailyStats(ds);
    // Before the lock: resolving a source bound to a ★ sensor takes the sensor table's lock (lsensors.h), and a value is read
    // through the pool / the tables - never while the records' lock is held (lock order, locks.h).
    const bool wind = stn.windOk();
    const bool rain = srcActive(SV_RAIN);
    {
        LeafLock g(mtx);
        const RecStore& s = st->s;
        w.n = s.n;
        for (int i = 0; i < s.n; i++) strlcpy(w.ref[i], s.e[i].ref, REC_REF_LEN);
    }
    for (int i = 0; i < w.n; i++) w.ok[i] = readNow(w.ref[i], stn, wind, rain, w.v[i]);
    bool prime = false;
    if (!primed && historyRestored()) {   // outside the lock: the history has its own mutex
        primed = prime = true;
        const int64_t from = now - (int64_t)lt.tm_hour * 3600 - lt.tm_min * 60 - lt.tm_sec;
        for (int i = 0; i < w.n; i++) {
            w.mn[i] = w.mx[i] = RecVal{};
            historyExtremeFn(w.ref[i], false, from, now, w.mn[i], nullptr);
            historyExtremeFn(w.ref[i], true, from, now, w.mx[i], nullptr);
        }
    }
    bool newDay;
    {
        LeafLock g(mtx);
        State& x = *st;
        newDay = recRoll(x.s, lt);
        for (int k = 0; k < w.n; k++) {
            const int i = recFind(x.s, w.ref[k]);   // the web task may have changed the list meanwhile
            if (i < 0) continue;
            if (prime) {
                if (w.mn[k].t && !x.s.e[i].maxOnly) recUpdate(x.s, i, w.mn[k].v, w.mn[k].t, REC_PRIME_TOL);
                if (w.mx[k].t) recUpdate(x.s, i, w.mx[k].v, w.mx[k].t, REC_PRIME_TOL);
            }
            if (w.ok[k]) recUpdate(x.s, i, w.v[k], t);
        }
        if (rain && ds.valid) recDailyRain(x.s, ds.rainTodayMm);
        dirty = true;
        w.nrb = x.nrb;
        for (int i = 0; i < x.nrb; i++) w.rb[i] = x.rb[i];
        x.nrb = 0;
    }
    if (w.nrb) {
        // after values were removed from the history: outside the lock (the history has its own mutex), on a copy; the rebuilt
        // entries go back by reference
        RecStore* copy = (RecStore*)bigAlloc(sizeof(RecStore));
        if (copy) {
            new (copy) RecStore();
            recordsStoreSnapshot(*copy);
            for (int k = 0; k < w.nrb; k++)
                recRebuild(*copy, recFind(*copy, w.rb[k].ref), w.rb[k].from, w.rb[k].to, lt, now, historyExtremeFn, nullptr);
            {
                LeafLock g(mtx);
                State& x = *st;
                for (int k = 0; k < w.nrb; k++) {
                    const int a = recFind(*copy, w.rb[k].ref), b = recFind(x.s, w.rb[k].ref);
                    if (a >= 0 && b >= 0) x.s.e[b].s = copy->e[a].s;
                }
            }
            free(copy);
        }
        save();
        return;
    }
    if (newDay || saveSoon || millis() - lastSaveMs >= SAVE_EVERY_MS) save();
}

void recordsFlush()
{
    if (dirty || saveSoon) save();
}

void recordsSnapshot(Records& out)
{
    LeafLock g(mtx);
    if (!st) { out = Records(); return; }
    recToLegacy(st->s, out);
}

void recordsStoreSnapshot(RecStore& out)
{
    LeafLock g(mtx);
    if (!st) { recClear(out); return; }
    out = st->s;
}

bool recordsAvailable() { return st != nullptr; }

bool recordsToday(Records& out)
{
    struct tm lt;
    if (!localTimeNow(lt)) return false;
    recordsSnapshot(out);
    const uint32_t ymd = ymdOf(lt);
    // a stale "today" (no cycle since midnight) does not count; a clock stepped back over midnight keeps today
    return out.ymd != 0 && (out.ymd == ymd || ymdSteppedBack((int32_t)ymd, (int32_t)out.ymd));
}

bool recordsSetOn(const char* ref, bool on)
{
    LeafLock g(mtx);
    if (!st) return !on;   // records off: nothing can be ticked
    RecStore& s = st->s;
    bool ok = true;
    if (on) { const bool had = recFind(s, ref) >= 0; ok = recAdd(s, ref); if (ok && !had) saveSoon = true; }
    else if (recRemove(s, ref)) saveSoon = true;
    return ok;
}

void recordsRename(const char* iid, const char* from, const char* to)
{
    LeafLock g(mtx);
    if (st && recRename(st->s, iid, from, to)) saveSoon = true;
}

int recordsPrune()
{
    RecStore* s = (RecStore*)bigAlloc(sizeof(RecStore));
    if (!s) return 0;
    new (s) RecStore();
    recordsStoreSnapshot(*s);
    bool gone[REC_VALUES_MAX] = {};
    int n = 0;
    {
        TablesGuard g;   // before the records' lock (locks.h)
        for (int i = 0; i < s->n; i++) {
            if (recLocked(s->e[i].ref)) continue;
            HcInfo info;
            gone[i] = !hcResolveText(s->e[i].ref, info) || !info.valid;
        }
    }
    {
        LeafLock g(mtx);
        for (int i = 0; st && i < s->n; i++) if (gone[i] && recRemove(st->s, s->e[i].ref)) { n++; saveSoon = true; }
    }
    free(s);
    return n;
}
