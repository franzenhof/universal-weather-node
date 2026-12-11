// The 4.0.x keys go only after every boot migration has stored its new key (config_oldkeys.h): nothing during setup(), then at
// cmOldKeysArm() (the end of setup()) those whose replacement is stored, later with the save that writes the guard. No flash back
// to 4.0.x.
#include <Preferences.h>
#include "config_oldkeys.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

static void put(const char* k) { Preferences p; const uint8_t b[2] = { 1, 2 }; p.putBytes(k, b, 2); }
static bool has(const char* k) { Preferences p; return p.isKey(k); }
// "haann" as ha_announced.cpp stores it: [version][converted kinds][count lo][count hi], no entries
static void putHaann(uint8_t conv) { Preferences p; const uint8_t b[4] = { 1, conv, 0, 0 }; p.putBytes("haann", b, 4); }

static const std::vector<std::string> OLD = { "src0", "src5", "srciid0", "srcid3", "srchum", "srchiid", "xsrc0", "xsrc16", "vmeta", "vmeta2", "rfcal",
    "caltemp", "calhum", "calpress", "calrain", "calwind", "netsens", "compsens", "rfids", "harfids", "haseen", "rules" };
static const std::vector<std::string> NEW = { "sref0", "orefs", "vmeta3", "rfcal2", "netsens2", "compvals", "alarms4", "histvals", "lsens" };

static void fill(bool withNew)
{
    Preferences p; p.clear();
    for (const std::string& k : OLD) put(k.c_str());
    put("series"); put("histmig");
    if (withNew) { for (const std::string& k : NEW) put(k.c_str()); putHaann(3); }
}

int main()
{
    // a 4.0.12 node's first start: the migrations store their new keys one by one (station references, alarms, computed values,
    // the history ...) and some of those saves ask for the commit - nothing goes before the end of setup(), so a power failure
    // between two migrations never loses one whose old key is the only copy
    {
        Preferences p; p.clear();
        for (const std::string& k : OLD) put(k.c_str());
        put("series"); put("histmig");
        put("sref0"); put("vmeta3"); cmOldKeysCommit();                  // configMigrateStationRefs(): saveConfig
        put("alarms4"); cmOldKeysCommit();                               // alarmsSetup(): alarmsSave() during setup
        cmHistoryConverted();                                            // the history task saved the converted tiers early
        for (const std::string& k : OLD) assert(has(k.c_str()));         // all still there
        assert(has("series") && has("histmig"));
        put("orefs"); put("compvals"); put("netsens2"); put("histvals");  // the later migrations
        cmOldKeysArm();                                                  // the end of setup()
        for (const char* k : { "src0", "xsrc0", "vmeta", "caltemp", "netsens", "compsens", "rules", "rfids", "series" }) assert(!has(k));
        assert(has("histmig"));                                          // kept: a 4.0.x history backup restored later needs it
        assert(has("harfids") && has("haseen"));                         // no "haann" yet: Home Assistant not converted
    }

    // the HA keys: each goes when "haann" says its own kind was converted (another kind's save does not count)
    {
        putHaann(1);                                                     // HAK_NODE only (publishHomeAssistantDiscovery saved first)
        cmOldKeysCommit();
        assert(!has("haseen") && has("harfids"));
        putHaann(3);                                                     // haRfPoll converted harfids, saved
        cmOldKeysCommit();
        assert(!has("harfids"));
    }

    // every guard stored: the old keys go, the 4.0.x series wait for the converted history ("histmig" stays)
    // (cmOldKeysCommit() has nothing left to do: everything went above)
    fill(true);
    { Preferences c, a; cmOldKeysRemove(c, a); }
    for (const std::string& k : OLD) assert(!has(k.c_str()));
    assert(!has("series") && has("histmig"));                            // the history was converted above
    for (const std::string& k : NEW) assert(has(k.c_str()));
    { Preferences c, a; const CmOldKeysResult r = cmOldKeysRemove(c, a); assert(!r.removed && !r.waiting); }   // idempotent

    // a key goes only when the key that replaces it is stored
    fill(false);
    Preferences c, a;
    CmOldKeysResult r = cmOldKeysRemove(c, a);
    assert(r.removed == 1 && r.waiting);   // "rfids" has no replacement; the rest stays
    for (const std::string& k : OLD) assert(has(k.c_str()) == (k != "rfids"));
    put("vmeta3");
    r = cmOldKeysRemove(c, a);
    assert(!has("vmeta") && !has("vmeta2") && !has("rfcal") && !has("caltemp") && !has("calwind") && has("netsens") && has("src0"));
    // "histvals" stored, the history converted: the series go; "rules" still waits for "alarms4" (alarmsSetup() saves it)
    put("histvals");
    r = cmOldKeysRemove(c, a);
    assert(!has("series") && has("histmig") && has("rules") && r.waiting);
    put("alarms4");
    r = cmOldKeysRemove(c, a);
    assert(!has("rules"));
    putHaann(0);                                                         // stored, but nothing converted yet
    r = cmOldKeysRemove(c, a);
    assert(has("harfids") && has("haseen") && r.waiting);
    puts("oldkeys ok");
    return 0;
}
