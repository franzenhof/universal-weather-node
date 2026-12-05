// Records: device part (see records.h).
#include "records.h"
#include "history.h"
#include "globals.h"
#include "sources.h"
#include "sensors.h"
#include "time_sync.h"
#include "wx_upload.h"
#include "serial_log.h"
#include "storage_layout.h"
#include "storage_write.h"
#include <Preferences.h>
#include <stdlib.h>
#include <freertos/FreeRTOS.h>

namespace {
Records       rec;
portMUX_TYPE  mux = portMUX_INITIALIZER_UNLOCKED;
bool          dirty = false;
unsigned long lastSaveMs = 0;
volatile int  resetReq = 0;   // 1 = periods, 2 = all (from the web / downlink task)
// The stored records are a newer firmware's (a downgrade): kept untouched in
// flash until the user resets the records; this firmware's stay in RAM.
bool          newerRecordsKept = false;
constexpr unsigned long SAVE_EVERY_MS = 3600000UL;
// recordsRebuildRequest(): per quantity the union of the requested ranges (to 0 = none)
int64_t rebuildFrom[RQ_COUNT] = {}, rebuildTo[RQ_COUNT] = {};

// history.h's extremes as records (base units; rain rate is not in the history)
bool historyExtremeFn(RecQty q, bool wantMax, int64_t from, int64_t to, RecVal& out, void*)
{
    static const HistoryGroup groups[RQ_COUNT] = { HG_TEMP, HG_HUM, HG_PRESS, HG_WIND, HG_COUNT };
    float v;
    int64_t t;
    if (q >= RQ_COUNT || groups[q] == HG_COUNT || !historyExtreme(groups[q], wantMax, from, to, v, t) || t <= 0) return false;
    out = RecVal{ v, (uint32_t)t };
    return true;
}

void save()
{
    if (newerRecordsKept) { dirty = false; lastSaveMs = millis(); return; }
    uint8_t blob[RECORDS_BLOB_SIZE];
    portENTER_CRITICAL(&mux);
    recordsEncode(rec, blob);
    dirty = false;
    portEXIT_CRITICAL(&mux);
    StorageWrite w("records");   // storage_write.h: refused once a reset sealed the storage
    if (!w.ok()) return;
    if (w.prefs().putBytes("v1", blob, sizeof(blob)) != sizeof(blob)) dbgSerial.println("Records: NVS write failed.");
    lastSaveMs = millis();
}
} // namespace

void recordsSetup()
{
    Preferences prefs;
    if (!prefs.begin("records", true, "cfgdata")) return;   // never written
    const size_t n = prefs.getBytesLength("v1");
    uint8_t* blob = storedBlobLengthReadable(n) ? (uint8_t*)malloc(n) : nullptr;   // any length: a newer one too
    Records r;
    if (blob && prefs.getBytes("v1", blob, n) == n) {
        if (recordsDecode(blob, n, r)) {
            portENTER_CRITICAL(&mux);
            rec = r;
            portEXIT_CRITICAL(&mux);
        } else if (recordsBlobIsNewer(blob, n)) {
            newerRecordsKept = true;
            dbgSerial.println("Records: stored by a newer firmware - kept untouched, not saved by this one "
                              "(Settings -> System -> reset all records to save again).");
        }
    }
    free(blob);
    prefs.end();
    lastSaveMs = millis();
}

void recordsResetRequest(bool allTime) { resetReq = allTime ? 2 : 1; }

void recordsRebuildRequest(RecQty q, int64_t from, int64_t to)
{
    if (q >= RQ_COUNT || from > to) return;
    portENTER_CRITICAL(&mux);
    if (!rebuildTo[q]) { rebuildFrom[q] = from; rebuildTo[q] = to; }
    else { if (from < rebuildFrom[q]) rebuildFrom[q] = from; if (to > rebuildTo[q]) rebuildTo[q] = to; }
    portEXIT_CRITICAL(&mux);
}

void recordsCycle()
{
    if (resetReq) {
        portENTER_CRITICAL(&mux);
        const bool allTime = resetReq == 2;
        recordsReset(rec, allTime);
        resetReq = 0;
        dirty = true;
        portEXIT_CRITICAL(&mux);
        if (allTime) newerRecordsKept = false;   // the user reset all of them: the newer firmware's are replaced from now on
        save();
    }
    struct tm lt;
    int64_t now;
    if (!localTimeNow(lt) || !epochNow(now)) return;   // records need the date
    const uint32_t t = (uint32_t)now;
    WxDailyStats ds;
    wxDailyStats(ds);
    // Before the critical section: resolving a source bound to a ★ sensor takes
    // the sensor table's lock (lsensors.h), which can block - inside a portMUX
    // that corrupted the scheduler's wait list (crash in lsUnlock, 2026-12-05).
    const bool wind = srcActive(SG_WIND) && windCycleValid;
    const bool rain = srcActive(SG_RAIN);
    portENTER_CRITICAL(&mux);
    const bool newDay = recordsRoll(rec, lt);
    if (gSrc.tempValid)  recordsUpdate(rec, RQ_TEMP, gSrc.tempC, t);
    if (gSrc.humValid)   recordsUpdate(rec, RQ_HUM, gSrc.humidity, t);
    if (gSrc.pressValid) recordsUpdate(rec, RQ_PRESS, gSrc.pressSeaHpa, t);
    if (wind) recordsUpdate(rec, RQ_GUST, windGustMs, t);
    if (rain) {
        recordsUpdate(rec, RQ_RAINRATE, rainRateMmH, t);
        if (ds.valid) recordsDailyRain(rec, ds.rainTodayMm);
    }
    dirty = true;
    int64_t rbFrom[RQ_COUNT], rbTo[RQ_COUNT];
    bool anyRebuild = false;
    for (int q = 0; q < RQ_COUNT; q++) {
        rbFrom[q] = rebuildFrom[q]; rbTo[q] = rebuildTo[q];
        rebuildFrom[q] = rebuildTo[q] = 0;
        anyRebuild |= rbTo[q] != 0;
    }
    portEXIT_CRITICAL(&mux);
    if (anyRebuild) {
        // after values were removed from the history: outside the portMUX (the history has its own mutex).
        // This task is the only writer of `rec`, so the copy goes back unchanged otherwise.
        Records copy;
        recordsSnapshot(copy);
        for (int q = 0; q < RQ_COUNT; q++)
            if (rbTo[q]) recordsRebuild(copy, (RecQty)q, rbFrom[q], rbTo[q], lt, now, historyExtremeFn, nullptr);
        portENTER_CRITICAL(&mux);
        rec = copy;
        portEXIT_CRITICAL(&mux);
        save();
        return;
    }
    if (newDay || millis() - lastSaveMs >= SAVE_EVERY_MS) save();
}

void recordsFlush()
{
    if (dirty) save();
}

bool recordsToday(Records& out)
{
    struct tm lt;
    if (!localTimeNow(lt)) return false;
    recordsSnapshot(out);
    return recordsRoll(out, lt) ? false : out.ymd != 0;   // a stale "today" (no cycle since midnight) does not count
}

void recordsSnapshot(Records& out)
{
    portENTER_CRITICAL(&mux);
    out = rec;
    portEXIT_CRITICAL(&mux);
}
