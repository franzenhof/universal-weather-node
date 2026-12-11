// History backup and restore, device part (history_backup_esp.h).
#include "history_backup_esp.h"
#include "storage_blob.h"
#include "history_backup.h"
#include "history.h"
#include "records.h"
#include "counter_store.h"
#include "rain_stats.h"
#include "wx_upload.h"
#include "storage_layout.h"
#include "storage_write.h"
#include "time_sync.h"
#include "psram.h"
#include "serial_log.h"
#include <Arduino.h>
#include <Preferences.h>
#include <nvs_flash.h>
#include <stdlib.h>
#include <memory>
#include <new>

namespace {
const char* const TIER_KEYS[HT_COUNT] = { "fine", "coarse", "daily" };   // history_store.cpp

const HbSection* find(const HbSection* s, int n, uint8_t tag)
{
    for (int i = 0; i < n; i++) if (s[i].tag == tag) return &s[i];
    return nullptr;
}

// One blob to (ns, key) in a partition, or the key removed (data nullptr).
// Plain Preferences: the restore writes past its own seal (storage_write.h).
bool writeBlob(const char* part, const char* ns, const char* key, const uint8_t* data, size_t len)
{
    Preferences p;
    if (!p.begin(ns, false, part)) return false;
    bool ok;
    if (data) ok = blobSave(p, key, data, len);
    else      ok = !p.isKey(key) || p.remove(key);
    p.end();
    return ok;
}

// A counter store section: [version][payload] as counterStoreLoad() reads it; a newer version is refused (the file says newer).
bool ctotalsValid(const uint8_t* b, size_t n, bool& newer)
{
    newer = n && storedVersionAction(b[0], STORED_COUNTER_STORE_VERSION) == STORED_NEWER;
    if (!n || newer) return false;
    uint8_t* scratch = (uint8_t*)bigAlloc(CT_BLOB_MAX);
    bool ok = false;
    if (scratch) {
        size_t len = 0;
        const uint8_t* p = storedBlobLoad(SF_SENSOR_TOTALS, b, n, STORED_COUNTER_STORE_VERSION, 0, scratch, CT_BLOB_MAX, &len);
        ok = p && ctCheck(p, len);
    }
    free(scratch);
    return ok;
}

bool totalsValid(const uint8_t* b, size_t n)
{
    if (!n || storedVersionAction(b[0], STORED_SENSOR_TOTALS_VERSION) == STORED_NEWER) return false;
    uint8_t* scratch = (uint8_t*)malloc(ST_BLOB_MAX);
    std::unique_ptr<SensorTotals> t(new (std::nothrow) SensorTotals());
    bool ok = false;
    if (scratch && t) {
        size_t len = 0;
        const uint8_t* p = storedBlobLoad(SF_SENSOR_TOTALS, b, n, STORED_SENSOR_TOTALS_VERSION, 0, scratch, ST_BLOB_MAX, &len);
        ok = p && stUnpack(p, len, *t);
    }
    free(scratch);
    return ok;
}
} // namespace

uint8_t* historyBackupBuild(size_t& len, const char* firmware)
{
    len = 0;
    int64_t now;
    if (!epochNow(now)) return nullptr;
    size_t cap = HB_HEADER + HB_TRAILER + 8 * HB_SECTION_HEADER + RECORDS_BLOB_SIZE + REC_BLOB_MAX + RAIN_BLOB4_SIZE + ST_BLOB_MAX + CT_BLOB_MAX;
    for (int t = 0; t < HT_COUNT; t++) cap += historyBlobMaxSize((HistoryTier)t);
    uint8_t* out = (uint8_t*)bigAlloc(cap);
    if (!out) return nullptr;
    size_t pos = hbBegin(out, cap, (uint32_t)now, firmware);
    for (int t = 0; t < HT_COUNT && pos; t++) {
        const size_t tcap = historyBlobMaxSize((HistoryTier)t);
        uint8_t* blob = (uint8_t*)bigAlloc(tcap);   // up to 91 kB
        const size_t n = blob ? historyExport((HistoryTier)t, blob, tcap) : 0;   // 0 = tier empty
        if (n) pos = hbAdd(out, cap, pos, (uint8_t)(HB_TIER_FINE + t), blob, (uint32_t)n);
        free(blob);
    }
    {   // the records: the station's part in the old layout (a file for an older firmware), then the whole per-value store
        RecStore* rs = (RecStore*)bigAlloc(sizeof(RecStore));
        uint8_t* blob = (uint8_t*)bigAlloc(REC_BLOB_MAX);
        if (rs && blob) {
            new (rs) RecStore();
            recordsStoreSnapshot(*rs);
            Records r;
            recToLegacy(*rs, r);
            uint8_t v1[RECORDS_BLOB_SIZE];
            recordsEncode(r, v1);
            if (pos) pos = hbAdd(out, cap, pos, HB_RECORDS, v1, sizeof(v1));
            const size_t n = recEncode(*rs, blob, REC_BLOB_MAX);
            if (pos && n) pos = hbAdd(out, cap, pos, HB_VRECORDS, blob, (uint32_t)n);
        }
        free(rs); free(blob);
    }
    {
        uint8_t blob[RAIN_BLOB4_SIZE];
        if (pos && rainStatsBlob(blob)) pos = hbAdd(out, cap, pos, HB_RAIN, blob, sizeof(blob));
    }
    {
        uint8_t* blob = (uint8_t*)malloc(ST_BLOB_MAX);
        size_t n = 0;
        std::unique_ptr<SensorTotals> leg(new (std::nothrow) SensorTotals());
        if (blob && leg) {   // the old record format (counter_legacy.h): the backup file keeps its layout
            ctLegacyExport(*leg, (uint32_t)now);
            n = stPack(*leg, blob, ST_BLOB_MAX);
        }
        if (n) {
            blob[0] = STORED_SENSOR_TOTALS_VERSION;   // as 4.0.x stored it (only read from a file without HB_CTOTALS)
            if (pos) pos = hbAdd(out, cap, pos, HB_TOTALS, blob, (uint32_t)n);
        }
        free(blob);
    }
    {   // the whole counter store as it is kept in flash: every counter with its periods (meters, lightning, rain, heater)
        uint8_t* blob = (uint8_t*)bigAlloc(CT_BLOB_MAX);   // ~10 KB
        const size_t n = blob ? ctPack(blob, CT_BLOB_MAX, (uint32_t)now) : 0;
        if (n) {
            blob[0] = STORED_COUNTER_STORE_VERSION;
            if (pos) pos = hbAdd(out, cap, pos, HB_CTOTALS, blob, (uint32_t)n);
        }
        free(blob);
    }
    if (pos) pos = hbFinish(out, cap, pos);
    if (!pos) { free(out); return nullptr; }
    len = pos;
    return out;
}

HistoryRestoreResult historyBackupRestore(const uint8_t* in, size_t n, uint8_t& restored, uint8_t& failed, bool* recordsTicksReset)
{
    if (recordsTicksReset) *recordsTicksReset = false;
    HbSection s[HB_MAX_SECTIONS];
    int count = 0;
    uint32_t created = 0;
    char fw[HB_FW_LEN + 1];
    const HbParse p = hbParse(in, n, s, count, created, fw);
    if (p == HB_NEWER) return HR_NEWER;
    if (p != HB_OK) return HR_INVALID;

    // everything checked before the first write
    const HbSection* tier[HT_COUNT];
    for (int t = 0; t < HT_COUNT; t++) {
        tier[t] = find(s, count, (uint8_t)(HB_TIER_FINE + t));
        if (tier[t] && !historyBlobCheck((HistoryTier)t, tier[t]->data, tier[t]->len)) return HR_INVALID;
    }
    const HbSection* rec = find(s, count, HB_RECORDS);
    Records r;
    if (rec && !recordsDecode(rec->data, rec->len, r)) return HR_INVALID;
    const HbSection* vrec = find(s, count, HB_VRECORDS);
    if (vrec) {   // ~4 KB: not on the web task's stack
        RecStore* rs = (RecStore*)bigAlloc(sizeof(RecStore));
        const bool ok = rs && recDecode(vrec->data, vrec->len, *new (rs) RecStore());
        free(rs);
        if (!ok) return HR_INVALID;
    }
    const HbSection* rain = find(s, count, HB_RAIN);
    RainRecord rr;
    if (rain && !rainBlobDecode(rain->data, rain->len, rr)) return HR_INVALID;
    const HbSection* ct = find(s, count, HB_CTOTALS);
    if (ct) {
        bool newer = false;
        if (!ctotalsValid(ct->data, ct->len, newer)) return newer ? HR_NEWER : HR_INVALID;
    }
    const HbSection* tot = ct ? nullptr : find(s, count, HB_TOTALS);   // the 4.0.x layout only from a file without the counter store
    if (tot && !totalsValid(tot->data, tot->len)) return HR_INVALID;
    if (!tier[0] && !tier[1] && !tier[2] && !rec && !vrec && !rain && !tot && !ct) return HR_EMPTY;

    // from here on no store saves its RAM copy over the restored data
    // the seal holds from its first call on; wait (like "Reset settings") until
    // the write sessions already open are closed, so none lands after ours
    while (!storageSeal()) dbgSerial.println("History restore: a write session is still open - waiting for it to close.");
    nvs_flash_init_partition("history");   // normally done by history_store.cpp already
    restored = failed = 0;
    auto note = [&](uint8_t tag, bool ok) { restored |= 1u << tag; if (!ok) failed |= 1u << tag; };
    for (int t = 0; t < HT_COUNT; t++) {
        const bool ok = writeBlob("history", "history", TIER_KEYS[t], tier[t] ? tier[t]->data : nullptr, tier[t] ? tier[t]->len : 0);
        if (tier[t]) note((uint8_t)(HB_TIER_FINE + t), ok);
    }
    // the per-value store; a file without it (4.0.x) has the station's part only: written as "v1", the store removed, so that the
    // next start takes the station's records over from "v1" (records_store.cpp) - the other values' ticks are gone then
    if (vrec) note(HB_RECORDS, writeBlob("cfgdata", "records", "v2", vrec->data, vrec->len) && writeBlob("cfgdata", "records", "v1", nullptr, 0));
    else if (rec) {
        note(HB_RECORDS, writeBlob("cfgdata", "records", "v1", rec->data, rec->len) && writeBlob("cfgdata", "records", "v2", nullptr, 0));
        if (recordsTicksReset) *recordsTicksReset = true;
    }
    if (rain) note(HB_RAIN, rainStatsRestoreBlob(rain->data, rain->len));
    // the counter store as it was (the old record of 4.0.x removed); a file without it: the old record, the counter store removed
    // so that the next start converts that one (counter_store_nvs.cpp)
    if (ct)        note(HB_TOTALS, writeBlob("cfgdata", "ctotals", "v1", ct->data, ct->len) && writeBlob("cfgdata", "lstotal", "v1", nullptr, 0));
    else if (tot)  note(HB_TOTALS, writeBlob("cfgdata", "lstotal", "v1", tot->data, tot->len) && writeBlob("cfgdata", "ctotals", "v1", nullptr, 0));
    dbgSerial.printf("History restore (file of firmware %s): parts 0x%02X, write failed 0x%02X - restarting.\n",
                     fw, (unsigned)restored, (unsigned)failed);
    return HR_OK;
}
