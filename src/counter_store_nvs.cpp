// NVS part of counter_store.h: "ctotals"/"v1" in cfgdata (docs/design/storage-layout.md); the old "lstotal"/"v1" converted once and
// removed (a flash back to 4.0.x is not supported)
#include "counter_store.h"
#include "storage_layout.h"
#include "storage_write.h"
#include "time_sync.h"
#include "serial_log.h"
#include "psram.h"
#include "storage_blob.h"
#include <Arduino.h>
#include <Preferences.h>
#include <stdlib.h>

namespace {
const char* NS  = "ctotals";
const char* KEY = "v1";
const char* LEGACY_NS = "lstotal";   // the old key (counter_legacy.h)
bool newerKept = false;               // stored by a newer firmware: not read, not overwritten
volatile bool saveSoon = false;      // counterStoreSaveSoon()
bool savedOnce = false;               // the first change after the start is saved at once
unsigned long lastSaveMs = 0;
int32_t lastSaveYmd = 0;
constexpr unsigned long SAVE_EVERY_MS = 60UL * 60UL * 1000UL;   // a rain shower: one write per hour (the rain rule, rain_stats.h)

bool epochOf(uint32_t& t)
{
    int64_t e;
    if (!epochNow(e) || e <= 0) return false;
    t = (uint32_t)e;
    return true;
}
} // namespace

CtClock ctClockNow()
{
    CtClock c;
    int64_t e;
    if (localTimeNow(c.lt) && epochNow(e) && e > 0) { c.known = true; c.epoch = e; }
    return c;
}

void counterStoreLoad()
{
    bool haveStore = false;
    {
        Preferences prefs;
        if (prefs.begin(NS, true, "cfgdata")) {
            static_assert(CT_BLOB_MAX <= STORED_BLOB_READ_MAX, "counter store beyond the loaders' read ceiling");
            BlobLoad l(prefs, KEY, SF_SENSOR_TOTALS, STORED_COUNTER_STORE_VERSION, 0, CT_BLOB_MAX);
            if (l.read()) {
                if (storedVersionAction(l.storedVersion(), STORED_COUNTER_STORE_VERSION) == STORED_NEWER) {
                    newerKept = true;
                    dbgSerial.println("Counter store: stored by a newer firmware - kept untouched, this one's are not saved.");
                } else if (!l.ok() || !ctUnpack(l.payload(), l.size())) {
                    dbgSerial.println("Counter store: unknown layout - starting from the sensors' counters.");
                } else haveStore = true;
            }
            prefs.end();
        }
    }
    // the old key of 4.0.x (counter_legacy.h): converted when "ctotals" is missing, then saved as "ctotals" and removed
    if (newerKept) return;
    bool found = false, converted = false;
    {
        Preferences prefs;
        if (!prefs.begin(LEGACY_NS, true, "cfgdata")) return;   // never written / already removed
        static_assert(ST_BLOB_MAX <= STORED_BLOB_READ_MAX, "sensor totals beyond the loaders' read ceiling");
        BlobLoad l(prefs, KEY, SF_SENSOR_TOTALS, STORED_SENSOR_TOTALS_VERSION, 0, ST_BLOB_MAX);
        if (l.read()) {
            found = true;
            if (!haveStore && l.ok() && storedVersionAction(l.storedVersion(), STORED_SENSOR_TOTALS_VERSION) != STORED_NEWER) {
                SensorTotals* leg = new SensorTotals();
                converted = leg && stUnpack(l.payload(), l.size(), *leg) && ctLegacyImport(*leg);
                delete leg;
            }
        }
        prefs.end();
    }
    if (!found) return;
    if (converted) {
        dbgSerial.println("Counter store: the running totals of the previous firmware taken over.");
        if (!counterStoreSave()) return;   // the old key stays until its totals are stored in the new one
    }
    StorageWrite w(LEGACY_NS);
    if (w.ok()) w.prefs().remove(KEY);
}

bool counterStoreSave()
{
    lastSaveMs = millis();
    savedOnce = true;
    gCounterStoreDirty = false;
    saveSoon = false;
    CtClock c = ctClockNow();
    lastSaveYmd = c.known ? rainYmd(c.lt) : 0;
    if (newerKept) return false;
    uint8_t* b = static_cast<uint8_t*>(bigAlloc(CT_BLOB_MAX));   // 9.8 KB: PSRAM
    if (!b) return false;
    size_t n;
    uint32_t now = 0;
    {
        TablesGuard lg;   // drop the entries of sensors no longer in the table (lock order: table, then the store)
        lsWithTable([&](const LogicalSensorTable& t) { ctPrune(t); });
        epochOf(now);
        n = ctPack(b, CT_BLOB_MAX, now);   // b is a heap pointer: its size is CT_BLOB_MAX, not sizeof(b)
    }
    if (!n) { free(b); return false; }
    b[0] = STORED_COUNTER_STORE_VERSION;
    bool ok;
    {
        StorageWrite w(NS);   // storage_write.h: refused once a reset sealed the storage
        ok = w.ok() && blobSave(w.prefs(), KEY, b, n);
        if (!ok) dbgSerial.println("Counter store: NVS write failed.");
    }
    free(b);
    return ok;
}

void counterStoreSaveSoon() { saveSoon = true; }

void counterStoreFlush()
{
    if (gCounterStoreDirty) counterStoreSave();
}

void counterStorePoll()
{
    if (saveSoon) { counterStoreSave(); return; }
    if (!gCounterStoreDirty) return;
    bool due = !savedOnce || millis() - lastSaveMs >= SAVE_EVERY_MS;
    if (!due) {   // a new local day since the last write
        const CtClock c = ctClockNow();
        due = c.known && lastSaveYmd && rainYmd(c.lt) != lastSaveYmd;
    }
    if (due) counterStoreSave();
}
