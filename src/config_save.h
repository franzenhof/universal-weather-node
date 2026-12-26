#pragma once
// Outcome of saveConfig(): true = the settings are in the flash (or the save is deliberately held for a pending restart, whose
// earlier save stays); false = NVS could not be opened, storage is sealed or a write failed. The pages that answer a user
// report false in plain words (T_set_save_failed) instead of "saved".
// Host-tested (test/firmware_configsave.cpp).
inline bool configSaveOk(bool held, bool opened, bool keysOk) { return held || (opened && keysOk); }
