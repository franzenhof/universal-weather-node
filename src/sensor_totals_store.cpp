// NVS part of sensor_totals.h: "lstotal"/"v1" in cfgdata (docs/design/storage-layout.md)
#include "sensor_totals.h"
#include "storage_layout.h"
#include "storage_write.h"
#include "time_sync.h"
#include "serial_log.h"
#include <Arduino.h>
#include <Preferences.h>
#include <stdlib.h>

namespace {
const char* NS  = "lstotal";
const char* KEY = "v1";
bool newerKept = false;               // stored by a newer firmware: not read, not overwritten
volatile bool saveSoon = false;      // sensorTotalsSaveSoon()
bool savedOnce = false;               // the first change after the start is saved at once
unsigned long lastSaveMs = 0;
constexpr unsigned long SAVE_EVERY_MS = 10UL * 60UL * 1000UL;   // a rain shower: one write per 10 min
} // namespace

bool sensorTotalsEpoch(uint32_t& t)
{
    int64_t e;
    if (!epochNow(e) || e <= 0) return false;
    t = (uint32_t)e;
    return true;
}

void sensorTotalsLoad()
{
    Preferences prefs;
    if (!prefs.begin(NS, true, "cfgdata")) return;   // never written
    static_assert(ST_BLOB_MAX <= STORED_BLOB_READ_MAX, "sensor totals beyond the loaders' read ceiling");
    const size_t n = prefs.isKey(KEY) ? prefs.getBytesLength(KEY) : 0;
    uint8_t* b = storedBlobLengthReadable(n) ? (uint8_t*)malloc(n) : nullptr;
    uint8_t* scratch = b ? (uint8_t*)malloc(ST_BLOB_MAX) : nullptr;
    if (scratch && prefs.getBytes(KEY, b, n) == n) {
        size_t len = 0;
        const uint8_t* p = storedBlobLoad(SF_SENSOR_TOTALS, b, n, STORED_SENSOR_TOTALS_VERSION, 0, scratch, ST_BLOB_MAX, &len);
        if (storedVersionAction(b[0], STORED_SENSOR_TOTALS_VERSION) == STORED_NEWER) {
            newerKept = true;
            dbgSerial.println("Sensor totals: stored by a newer firmware - kept untouched, this one's are not saved.");
        } else if (!p || !stUnpack(p, len, gSensorTotals)) {
            dbgSerial.println("Sensor totals: unknown layout - starting from the sensors' counters.");
        }
    }
    free(scratch);
    free(b);
    prefs.end();
}

void sensorTotalsSave()
{
    lastSaveMs = millis();
    savedOnce = true;
    gSensorTotalsDirty = false;
    if (newerKept) return;
    static uint8_t b[ST_BLOB_MAX];   // saves come from the main loop only
    size_t n;
    {
        LsGuard lg;   // drop the totals of sensors no longer ★ (lock order: ★ table, then totals)
        StGuard g;
        stPrune(gSensorTotals, gLogicalSensors);
        uint32_t now;
        if (sensorTotalsEpoch(now)) gSensorTotals.savedEpoch = now;
        n = stPack(gSensorTotals, b, sizeof(b));
    }
    if (!n) return;
    b[0] = STORED_SENSOR_TOTALS_VERSION;
    StorageWrite w(NS);   // storage_write.h: refused once a reset sealed the storage
    if (!w.ok() || w.prefs().putBytes(KEY, b, n) != n) dbgSerial.println("Sensor totals: NVS write failed.");
}

void sensorTotalsSaveSoon() { saveSoon = true; }

void sensorTotalsPoll()
{
    if (saveSoon || (gSensorTotalsDirty && (!savedOnce || millis() - lastSaveMs >= SAVE_EVERY_MS))) {
        saveSoon = false;
        sensorTotalsSave();
    }
}
