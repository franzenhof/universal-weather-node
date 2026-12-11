#pragma once
// The keys of the 4.0.x settings (and of earlier ivo builds) that the new build only READS to convert them. Nothing is removed
// during setup(): every boot migration first stores its new key, then cmOldKeysArm() at the end of setup() removes the old keys
// whose replacement is stored (guard) - a power failure between two migrations never loses one that is not converted yet. After
// that a key goes with the save that writes its guard (settings save, alarms, announced HA entities, converted history). The
// decisions of the migrations are taken when the stores are loaded, before any save of the start (config.cpp: a store whose old
// key is still to be converted does not write its new key until the conversion ran). The old HA keys go once "haann" says their
// own kind was converted. "histmig" stays (a 4.0.x history backup restored later needs it). A flash back to 4.0.x is not
// supported. Host-tested (test/firmware_oldkeys.cpp).
class Preferences;   // (not included: web_api.cpp must not see its PT_INVALID before wifi_ap_logic.h)

struct CmOldKeysResult {
    int removed = 0;       // keys removed by this call
    bool waiting = false;  // an old key is still there: its guard is not stored yet ("series" / "histmig": the converted history)
};

// The converted history tiers are all stored in the new format: the 4.0.x series definition and its mapping may go.
void cmHistoryConverted();

// Pure part (namespace "config" of cfgdata and namespace "alarms"): removes every old key whose replacement is stored.
CmOldKeysResult cmOldKeysRemove(Preferences& config, Preferences& alarms);

// Removes the old keys whose guard is stored (opens the namespaces through the storage gate), once armed: after every save that
// writes a guard. Before cmOldKeysArm() (during setup()) it does nothing. Later calls cost nothing once everything is gone.
void cmOldKeysCommit();
// The end of setup(): every boot migration has run and saved - from now on the old keys go (and the first removal runs now).
void cmOldKeysArm();
