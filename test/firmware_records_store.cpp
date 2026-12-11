// records_store.cpp (the device part of records.h):
//  - the first start with per-value records takes the station's records of the "v1" blob over (nothing lost) and writes "v2";
//    "v1" goes with that save (no way back to 4.0.x)
//  - recordsCycle() with the wind and rain sources bound to a ★ sensor: resolving them takes the sensor table's lock
//    (lsensors.h), which may block - never inside the records' lock (the host lock aborts there, test/host/runtime.cpp). On the
//    device a portMUX there corrupted the scheduler's wait list: a LoadProhibited crash in tablesUnlock() (V4, 2026-12-05).
//  - today's extremes refilled from the history once per boot; a ticked value of a sensor is read and kept; unticking drops it,
//    the station's five stay; the rebuild after a removal from the history goes by reference
#include "globals.h"
#include "ls_host.h"
#include "sources.h"
#include "params.h"
#include "rf_sensors.h"
#include "records.h"
#include "time_sync.h"
#include "history.h"
#include "hist_cfg.h"
#include "storage_blob.h"
#include <Preferences.h>
#include <cstring>
#include <ctime>
#include <cassert>
#include <cstdio>
#include <memory>

extern int hostLsLockDepth;   // test/host/runtime.cpp

// the clock (time_sync.cpp), the history (history.cpp) and the sampler (hist_sample.cpp) are not part of this build
bool epochNow(int64_t& out) { out = 1765000000; return true; }
bool localTimeNow(struct tm& out) { const time_t t = 1765000000; gmtime_r(&t, &out); return true; }
bool historyRestored() { return true; }
// today's recorded buckets: temperature -3.0 .. 7.5 (band), the globe 20 .. 41; the range asked for is kept
static int64_t gFrom = -1, gTo = -1;
static int gExtremeCalls = 0;
bool historyExtreme(const char* ref, bool wantMax, int64_t from, int64_t to, float& v, int64_t& t)
{
    gExtremeCalls++;
    if (!strcmp(ref, "@L000001.temp")) { v = wantMax ? 41.0f : 20.0f; t = to - 900; return true; }
    if (strcmp(ref, "station.temp")) return false;
    gFrom = from; gTo = to;
    v = wantMax ? 7.5f : -3.0f;
    t = to - 600;
    return true;
}
static float gGlobe = 35.0f;
bool histReadNow(const char* ref, float& v)
{
    if (strcmp(ref, "@L000001.temp")) return false;
    v = gGlobe;
    return true;
}
// the resolver of recordsPrune(): only the globe's sensor is known
bool hcResolve(const HcRef&, HcInfo&) { return false; }
bool hcResolveText(const char* ref, HcInfo& out, HcResolveFn)
{
    out = HcInfo();
    out.valid = !strcmp(ref, "@L000001.temp");
    return out.valid;
}

int main()
{
    {   // the first start: the station's records of 4.0 ("v1") move into the store
        Records old;
        old.ymd = 20251206;
        old.mx[RQ_TEMP][RP_ALL] = RecVal{ 38.2f, 1750000000 };
        old.mn[RQ_TEMP][RP_ALL] = RecVal{ -17.5f, 1740000000 };
        old.mx[RQ_GUST][RP_YEAR] = RecVal{ 24.0f, 1760000000 };
        old.rainDay[2] = RecVal{ 61.3f, 20250714 };
        uint8_t v1[RECORDS_BLOB_SIZE];
        recordsEncode(old, v1);
        Preferences p;
        p.begin("records", false, "cfgdata");
        assert(blobSave(p, "v1", v1, sizeof v1));
        p.end();
    }
    recordsSetup();
    {
        Records r;
        recordsSnapshot(r);
        assert(r.mx[RQ_TEMP][RP_ALL].v == 38.2f && r.mn[RQ_TEMP][RP_ALL].v == -17.5f && r.mx[RQ_GUST][RP_YEAR].v == 24.0f);
        assert(r.rainDay[2].v == 61.3f && r.ymd == 20251206);
    }

    hostSetMine("300000AA");
    assert(applyParam((uint8_t)srcParamId(SV_WIND), (int16_t)(SRC_RF1 + 0)) && gCfg.stationRef[SV_WIND][0] == '@');
    assert(applyParam((uint8_t)srcParamId(SV_RAIN), (int16_t)(SRC_RF1 + 0)) && gCfg.stationRef[SV_RAIN][0] == '@');
    // a sensor's value ticked (the black globe), one that is gone (pruned), and the station's five cannot be unticked
    assert(recordsSetOn("@L000001.temp", true) && recordsSetOn("@L000009.temp", true));
    assert(recordsSetOn("station.temp", false));
    recordsCycle();   // also writes "v2" (the migration, the ticks)
    assert(hostLsLockDepth == 0);
    // restart: today's extremes come back from the recorded buckets of today (local midnight .. now), not only from the live values
    assert(gFrom == 1765000000 - (5 * 3600 + 46 * 60 + 40) && gTo == 1765000000);
    {
        std::unique_ptr<RecStore> s(new RecStore());
        recordsStoreSnapshot(*s);
        assert(recFind(*s, "station.temp") == RQ_TEMP && s->n == RQ_COUNT + 2);
        const RecSet& tmp = s->e[RQ_TEMP].s;
        assert(tmp.mn[RP_TODAY].t && tmp.mn[RP_TODAY].v == -3.0f && tmp.mx[RP_TODAY].v == 7.5f);
        assert(tmp.mn[RP_YEAR].v == -3.0f && tmp.mx[RP_ALL].v == 38.2f && !s->e[RQ_GUST].s.mx[RP_TODAY].t);
        const RecSet& gl = s->e[recFind(*s, "@L000001.temp")].s;
        assert(gl.mx[RP_TODAY].v == 41.0f && gl.mn[RP_TODAY].v == 20.0f && gl.mx[RP_ALL].v == 41.0f);   // primed, then 35 in between
        // saved: "v2" with the globe; the 4.0.x "v1" is gone
        Preferences p;
        p.begin("records", true, "cfgdata");
        BlobRaw v2(p, "v2", REC_BLOB_MAX);
        std::unique_ptr<RecStore> back(new RecStore());
        assert(v2.ok() && recDecode(v2.data(), v2.size(), *back) && recFind(*back, "@L000001.temp") >= 0);
        assert(!p.isKey("v1"));
        assert(recordsAvailable());
    }
    gFrom = -1;
    const int calls = gExtremeCalls;
    gGlobe = 45.0f;
    recordsCycle();   // once per boot
    assert(gFrom == -1 && gExtremeCalls == calls);
    {
        std::unique_ptr<RecStore> s(new RecStore());
        recordsStoreSnapshot(*s);
        assert(s->e[recFind(*s, "@L000001.temp")].s.mx[RP_ALL].v == 45.0f);
    }
    // a removal from the history: the globe's records over the range are rebuilt from what the history holds (41 at to - 900)
    recordsRebuildRequest("@L000001.temp", 1765000000 - 60, 1765000000 + 60);
    recordsRebuildRequest("@L000099.x", 0, 1);   // no records: nothing
    recordsCycle();
    {
        std::unique_ptr<RecStore> s(new RecStore());
        recordsStoreSnapshot(*s);
        assert(s->e[recFind(*s, "@L000001.temp")].s.mx[RP_ALL].v == 41.0f);
    }
    // a gone sensor's records are pruned; a renamed key follows; unticking drops the value
    assert(recordsPrune() == 1);
    recordsRename("L000001", "temp", "globe");
    {
        std::unique_ptr<RecStore> s(new RecStore());
        recordsStoreSnapshot(*s);
        assert(s->n == RQ_COUNT + 1 && recFind(*s, "@L000001.globe") >= 0 && recFind(*s, "@L000009.temp") < 0);
    }
    assert(recordsSetOn("@L000001.globe", false));
    Records today;
    assert(recordsToday(today) && today.mx[RQ_TEMP][RP_TODAY].v == 7.5f);
    std::puts("records store: migration, cycle outside the table lock, per-value entries: ok");
    return 0;
}
