#pragma once
#include "conn_error.h"
#include "wind_window.h"

#include <stddef.h>
#include <stdint.h>

// Direct uploads to community weather networks (AWEKAS, Weather Underground,
// Weathercloud, Wetternetzwerk.pro) over WiFi — the same targets and wire
// formats as the separate weather-data-bridge (Python, MQTT-fed), but built
// into the node so a WiFi-connected station needs no extra server. Each
// network is enabled by a non-empty station ID/user in Config and has its
// own interval; uploads run on their own FreeRTOS task, so a slow or
// unreachable server never delays sampling or the LoRaWAN uplink.
//
// Only ever enable a given network in ONE place (here or in the bridge),
// otherwise it receives every reading twice.

// Spawns the upload task. Call once from setup(), after wifiMqttSetup().
void wxUploadSetup();

// Feeds the just-finished measurement cycle's values into every network's
// aggregation window and the daily rain total. Call once per cycle, at the
// same point as pushHistorySample().
// w10: 10-min wind statistics (WindRing::stats) used for every network.
void wxUploadPushCycle(const WindStats& w10);

// Guards the Config fields the upload task reads (station IDs/keys,
// intervals, latitude/longitude). Writers outside the main setup path
// (the web settings page) must hold it while changing them.
void wxUploadLock();
void wxUploadUnlock();

struct WxTargetStatus {
    const char*   name;
    bool          enabled;
    int           intervalSec;
    uint32_t      okCount;
    uint32_t      failCount;
    unsigned long lastAttemptMs;   // millis(); 0 = never
    unsigned long lastOkMs;        // millis(); 0 = never
    int           lastHttpCode;    // HTTPClient code (negative = connection error)
    char          lastReply[48];   // server reply (trimmed) or a local reason
    ConnErr       lastErr;         // the last failure in plain words (conn_error.h), CE_NONE after a success
};

constexpr size_t WX_TARGET_COUNT = 9;   // AWEKAS, WU, Weathercloud, Wetternetzwerk.pro, Windy, openSenseMap, WOW, CWOP, HetWeerActueel (field-table target: wxTargetOf, out_fields.h)

// Copies a consistent snapshot of every network's status (WX_TARGET_COUNT
// entries) for the status page.
void wxUploadStatus(WxTargetStatus out[WX_TARGET_COUNT]);

// Rain since local midnight (mm). `valid` is false until NTP has synced at
// least once — before that, the "day" the total belongs to is unknown.
float wxDailyRainMm(bool& valid);

// Daily bookkeeping (local days) plus rain this week (ISO, Monday start) /
// month / year: RTC RAM (survives restarts) and, with gCfg.rainPersist, a
// flash copy at most hourly, at the day roll-over and before every planned
// restart (systemRestart(), system_restart.h): also survives OTA updates
// that move the RTC layout and power loss (losing at most the last hour).
// All totals belong to the periods of the current local date when valid.
struct WxDailyStats {
    bool    valid = false;            // NTP synced at least once (the day is known)
    float   rainTodayMm = 0, sunTodaySec = 0;
    bool    yesterdayValid = false;   // the "yesterday" values really belong to yesterday
    float   rainYesterdayMm = 0, sunYesterdaySec = 0;
    int64_t lastRainEpoch = 0;        // UTC seconds of the last rain, 0 = unknown
    float   rainWeekMm = 0, rainMonthMm = 0, rainYearMm = 0;   // only meaningful while valid
    float   windRunTodayM = 0;        // wind run today, m (while valid)
    bool    rainEventValid = false;   // a rain event is running (rain_stats.h RAIN_EVENT_GAP_SEC)
    float   rainEventMm = 0;
    int64_t rainEventStartEpoch = 0;  // UTC
    WindStats wind10;                 // the last cycle's 10-min wind statistics (WMO: mean, highest 3-s gust, vector direction)
};
void wxDailyStats(WxDailyStats& out);
// Settings: start values for rain this week / month / year (mm, e.g. the
// console's totals; < 0 = keep), counted on from there and saved to flash at
// once. false = the clock is not set (the periods are not known).
bool rainPeriodsSet(float weekMm, float monthMm, float yearMm);

// History backup (history_backup.h): the rain record as its NVS blob
// (rain_stats.h, RAIN_BLOB_SIZE); false before wxUploadSetup().
bool rainStatsBlob(uint8_t out[]);   // RAIN_BLOB4_SIZE bytes (version 4)
// Restore: a blob from rainStatsBlob() into RTC RAM (taken by the next start
// with or without rainPersist) and the NVS copy - written past the storage
// seal (the caller sealed it and restarts). false = not a valid blob.
bool rainStatsRestoreBlob(const uint8_t* in, size_t n);

// The period views (today yesterday week month year last) of the station's counters: which = RainCounter (rain_stats.h: rain mm,
// sunshine s, wind run m). false = no value (clock not set, yesterday unknown, no rain yet).
bool wxStationCounter(uint8_t which, uint8_t view, float& v);

// Sunshine seconds from the selected light source (sources.cpp).
void wxAddSunshine(float sec);

// Firmware update check (gCfg.updateCheckEn, daily): the newer version
// found (empty = none / not checked) and a short status text.
void wxUpdateAvailable(char* out, size_t len, bool* test = nullptr);   // test: it is a test version (pre-release)
void wxUpdateStatus(char* out, size_t len);
// Release notes link of the newer version (https, gh_update.h ghNotesUrlOk), "" = none.
void wxUpdateNotes(char* out, size_t len);

// A version name from the update server is only accepted if it is non-empty
// and consists of [0-9A-Za-z.+-] (e.g. "2.0.0-beta.3", "v2.1.0+build.7"):
// it ends up on the status page and in MQTT/JSON.
inline bool wxValidVersionTag(const char* s)
{
    if (!s || !*s) return false;
    for (; *s; s++) {
        char c = *s;
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              c == '.' || c == '+' || c == '-')) return false;
    }
    return true;
}
