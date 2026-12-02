#pragma once
// Every planned restart goes through here (OTA success, restart command,
// settings that need a restart, factory reset, portal exit): first saves the
// rain statistics to flash (rainStatsFlush(), only with gCfg.rainPersist and
// only if changed since the last copy), then ESP.restart(). reason: log text.
// Implemented in wx_upload.cpp (the rain record lives there).
void systemRestart(const char* reason);
// The same, but the LoRaWAN session is not kept: the node joins anew (restart
// command by downlink 0x02 / MQTT - the deliberate "start over").
void systemRestartRejoin(const char* reason);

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
