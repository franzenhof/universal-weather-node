#pragma once
// Rollback of a firmware update (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE): a freshly installed image stays "pending verify" until
// the firmware itself confirms it; a reset before that makes the bootloader start the previous firmware again. Arduino-ESP32
// would confirm before setup() - verifyRollbackLater() (main.cpp) turns that off, and the loop confirms once the firmware has
// shown that it really runs: 60 s up AND the first measurement cycle completed. No Wi-Fi condition (a LoRa-only node has none).
// Host-tested (test/firmware_rollbackguard.cpp).
#include <stdint.h>

constexpr uint32_t ROLLBACK_CONFIRM_MS = 60000;

inline bool rollbackMayMarkValid(uint32_t uptimeMs, bool firstCycleDone)
{
    return firstCycleDone && uptimeMs >= ROLLBACK_CONFIRM_MS;
}

// A planned restart (systemRestart()) confirms a pending update once the firmware has been up this long: it reached the point
// where someone could save settings or send a restart command. A crash in setup() stays a crash (rollback).
constexpr uint32_t ROLLBACK_PLANNED_MIN_MS = 15000;
inline bool rollbackPlannedRestartConfirms(uint32_t uptimeMs) { return uptimeMs >= ROLLBACK_PLANNED_MIN_MS; }
