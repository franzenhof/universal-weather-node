// The old running totals "lstotal"/"v1" (4.0.x) at the first start of the new firmware (counter_store_nvs.cpp): converted into
// "ctotals" when that is missing, "ctotals" saved first, then the old key removed; never written again (a flash back to 4.0.x is
// not supported). A store that exists wins; the old key goes. Not removed while the new key could not be written.
#include <Preferences.h>
#include "counter_store.h"
#include "counter_legacy.h"
#include "storage_layout.h"
#include "storage_write.h"
#include "ls_host.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <ctime>

// no clock: the store is saved without an epoch (counter_store_nvs.cpp ctClockNow())
bool epochNow(int64_t&) { return false; }
bool localTimeNow(struct tm&) { return false; }

static bool has(const char* ns) { Preferences p; p.begin(ns, true, "cfgdata"); return p.isKey("v1"); }
static bool near(float a, float b) { return fabsf(a - b) < 0.01f; }

// the old record as 4.0.x wrote it: rain 50 mm for the first ★ sensor, 300 heater counts for the second
static void putLegacy(const char* ia, const char* ib, float rainMm)
{
    SensorTotals leg;
    SensorTotal* a = stGet(leg, ia);
    SensorTotal* b = stGet(leg, ib);
    assert(a && b);
    a->hasRain = a->rainRawKnown = true; a->rainMm = rainMm; a->rainRawMm = 12.0f; a->radioId = 0x40000AAA;
    b->hasHeat = b->heatRawKnown = true; b->heat = 300; b->heatRaw = 9; b->radioId = 0x40000BBB;
    static uint8_t blob[ST_BLOB_MAX];
    const size_t n = stPack(leg, blob, sizeof blob);
    assert(n);
    blob[0] = STORED_SENSOR_TOTALS_VERSION;
    Preferences p; p.begin("lstotal", false, "cfgdata");
    assert(p.putBytes("v1", blob, n) == n);
}

int main()
{
    hostNvs().namespaced = true;   // "ctotals" and "lstotal" both use the key "v1"
    hostSetMine("40000AAA, 40000BBB");
    const char* ia = lsTestTable().s[0].internalId;
    const char* ib = lsTestTable().s[1].internalId;
    float mm;
    uint32_t cnt;

    // the first start: no "ctotals" - converted, saved as "ctotals", "lstotal" removed
    ctClearAll();
    putLegacy(ia, ib, 50.0f);
    assert(has("lstotal") && !has("ctotals"));
    counterStoreLoad();
    assert(ctGetRain(ia, mm) && near(mm, 50.0f) && ctGetHeat(ib, cnt) && cnt == 300);
    assert(!has("lstotal") && has("ctotals"));
    // the next start reads "ctotals" alone; a save never writes "lstotal"
    ctClearAll();
    counterStoreLoad();
    assert(ctGetRain(ia, mm) && near(mm, 50.0f) && ctGetHeat(ib, cnt) && cnt == 300);
    ctSetHeat(ib, 301);
    assert(counterStoreSave() && !has("lstotal"));

    // both there (a node that ran an ivo build that wrote both): the store wins, the old key goes
    putLegacy(ia, ib, 70.0f);
    ctClearAll();
    counterStoreLoad();
    assert(ctGetRain(ia, mm) && near(mm, 50.0f) && ctGetHeat(ib, cnt) && cnt == 301);
    assert(!has("lstotal"));

    // "ctotals" cannot be written (storage sealed by a reset): the old key stays for the next start
    { Preferences p; p.begin("ctotals", false, "cfgdata"); p.clear(); }
    putLegacy(ia, ib, 50.0f);
    ctClearAll();
    assert(storageSeal(0));
    counterStoreLoad();
    assert(ctGetRain(ia, mm) && near(mm, 50.0f));   // in RAM
    assert(has("lstotal") && !has("ctotals"));

    puts("counternvs ok");
    return 0;
}
