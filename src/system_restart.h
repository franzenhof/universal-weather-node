#pragma once
#include <stdint.h>
// Every planned restart goes through here (OTA success, restart command,
// settings that need a restart, factory reset): first saves the
// rain statistics to flash (rainStatsFlush(), only with gCfg.rainPersist and
// only if changed since the last copy), then ESP.restart(). reason: log text.
// Implemented in wx_upload.cpp (the rain record lives there).
void systemRestart(const char* reason);
// A pending firmware update (rollback_guard.h) is confirmed before a planned restart (main.cpp); systemRestart() calls it.
void rollbackConfirmBeforeRestart();
// The same, but the LoRaWAN session is not kept: the node joins anew (restart
// command by downlink 0x02 / MQTT - the deliberate "start over").
void systemRestartRejoin(const char* reason);

// "Restart soon" - the ONE way to ask for a restart from any task (web handlers after a restart-requiring save,
// OTA, restart command, history restore ...). The request holds its reason and due time together (the latest
// request wins, never a reason of an earlier one); restartPoll(), called from loop(), restarts when it is due
// and no settings / data write (StorageWrite) is open and no Wi-Fi change is being tested - it waits for the
// write at most 5 s (log line), for the Wi-Fi test as long as it runs. delayMs lets the HTTP response go out.
// Immediate systemRestart() stays only where the loop does not run (setup) or the state is
// broken (Davis task stuck). keepLoraSession false = join anew (restart command). restart_request.cpp.
void restartRequest(const char* reason, uint32_t delayMs, bool keepLoraSession = true);
void restartPoll();

// Saves every measurement store that keeps data over a restart / deep sleep: rain statistics, the counters' totals,
// records, history (each only if changed). The ONE list - systemRestart(), the battery guard's deep sleep and "reset
// settings" (measurement data stays) all call this; a new store goes in here, not into the callers (a copied list once
// lost the counters on deep sleep and settings reset). Implemented in wx_upload.cpp.
void storesFlushAll();

// Writes the rain record (daily + week/month/year + pending) to NVS now if it
// changed since the last copy - at most once per change. No-op with
// gCfg.rainPersist off or before wxUploadSetup(). Safe from any task.
void rainStatsFlush();
// Settings -> System: rain statistics and "rain since start" back to 0 (wx_upload.cpp).
void rainStatsReset();
// Erase everything (settings_reset.h): the rain totals kept in RTC RAM
// (today, pending, week / month / year) invalid, so they do not survive
// the restart into a new device. No flash write.
void rainStatsForgetRtc();
// Settings -> System: sunshine duration today / yesterday back to 0.
void sunshineStatsReset();
