#include "config_oldkeys.h"
#include <Preferences.h>
#include "config_migrate.h"
#include "serial_log.h"
#include "storage_write.h"
#include <atomic>
#include <stdio.h>
#include <stdlib.h>

namespace {
std::atomic<bool> gHistConverted{false};
std::atomic<bool> gAllGone{false};     // nothing left to wait for
std::atomic<bool> gArmed{false};       // the boot migrations have all run and saved (cmOldKeysArm(), end of setup())

struct OldKey { const char* old; const char* guard; };   // guard: the key that replaces it
const OldKey CONFIG_KEYS[] = {
    { "srchum", "sref0" }, { "srchiid", "sref0" },
    { "vmeta", "vmeta3" }, { "vmeta2", "vmeta3" }, { "rfcal", "vmeta3" }, { "caltemp", "vmeta3" }, { "calhum", "vmeta3" },
    { "calpress", "vmeta3" }, { "calrain", "vmeta3" }, { "calwind", "vmeta3" },
    { "netsens", "netsens2" },
    { "compsens", "compvals" },
    { "rfids", nullptr },
};
// guard "histvals" + the converted history. The small "histmig" (the series mapping) stays: a 4.0.x history backup restored
// later still needs it to convert its series columns (hist_sample.cpp histMigrateContext()).
const char* const HIST_KEYS[] = { "series" };

void drop(Preferences& p, const char* key, const char* guard, CmOldKeysResult& r)
{
    if (!p.isKey(key)) return;
    if (guard && !p.isKey(guard)) { r.waiting = true; return; }
    if (p.remove(key)) r.removed++;
}

// The kinds the stored "haann" blob says were seeded from the old keys (ha_announced.h: byte 1, a bit per HaAnnKind); 0 = none /
// no blob. Read from the blob itself, not the RAM copy: a kind marked converted but not yet saved does not count.
uint8_t haannConverted(Preferences& p)
{
    const size_t n = p.getBytesLength("haann");
    if (n < 4) return 0;
    uint8_t* b = static_cast<uint8_t*>(malloc(n));   // up to ~18 KB, only while the old keys exist
    if (!b) return 0;
    const uint8_t conv = p.getBytes("haann", b, n) == n ? b[1] : 0;
    free(b);
    return conv;
}

// An old HA key goes once its own kind is stored as converted ("harfids": the ★ sensors' entities, "haseen": the node's groups);
// another kind's save does not count.
void dropHa(Preferences& p, const char* key, uint8_t kindBit, uint8_t& conv, bool& convRead, CmOldKeysResult& r)
{
    if (!p.isKey(key)) return;
    if (!convRead) { conv = haannConverted(p); convRead = true; }
    if (!(conv & kindBit)) { r.waiting = true; return; }
    if (p.remove(key)) r.removed++;
}
}

static void flush()
{
    if (!gArmed.load() || gAllGone.load()) return;
    StorageWrite c("config"), a("alarms");   // storage_write.h: refused once a reset sealed the storage
    if (!c.ok() || !a.ok()) return;
    const CmOldKeysResult r = cmOldKeysRemove(c.prefs(), a.prefs());
    if (r.removed) dbgSerial.printf("Config: %d key%s of the 4.0.x settings removed (converted)\n", r.removed, r.removed == 1 ? "" : "s");
    if (!r.waiting) gAllGone = true;
}

void cmOldKeysCommit() { flush(); }

void cmOldKeysArm()
{
    gArmed = true;
    flush();
}

void cmHistoryConverted()
{
    gHistConverted = true;
    flush();
}

CmOldKeysResult cmOldKeysRemove(Preferences& config, Preferences& alarms)
{
    CmOldKeysResult r;
    char k[12];
    for (int i = 0; i < 6; i++) {
        for (const char* f : { "src%d", "srciid%d", "srcid%d" }) { snprintf(k, sizeof k, f, i); drop(config, k, "sref0", r); }
    }
    for (int i = 0; i < CMX_COUNT; i++) { snprintf(k, sizeof k, "xsrc%d", i); drop(config, k, "orefs", r); }
    for (const OldKey& o : CONFIG_KEYS) drop(config, o.old, o.guard, r);
    uint8_t conv = 0;
    bool convRead = false;
    dropHa(config, "harfids", 1u << 1, conv, convRead, r);   // HAK_RF
    dropHa(config, "haseen", 1u << 0, conv, convRead, r);    // HAK_NODE
    for (const char* h : HIST_KEYS) {
        if (!config.isKey(h)) continue;
        if (gHistConverted.load() && config.isKey("histvals")) drop(config, h, nullptr, r);
        else r.waiting = true;
    }
    drop(alarms, "rules", "alarms4", r);
    return r;
}
