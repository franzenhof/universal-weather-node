#pragma once
// Settings backup / restore (docs/settings.md "Backup and restore"): the
// file format and the comparison with the current settings. The fields are
// the settings form's (name -> value as the form sends it); web_api.cpp
// records them by rendering the settings page into nothing and restores by
// sending them through the normal settings POST. Host-tested
// (test/firmware_backup.cpp).
#include <stddef.h>
#include <ArduinoJson.h>
#include "lsensors.h"

// 5: the station rows named as views (`station.rain.today` for `station.rain_day`, config_migrate_views.h); a bare `station.rain` is the reading.
//    A file of version <= 4 is rewritten when it is read (cmBackupViews()).
// 4: the per-value settings as the structured sections "valueMeta", "history" and "dashboard" (settings_backup_values.h): quantity,
//    kind, input unit, output bits, correction; the recorded values; the dashboard charts. A version-3 file has none: those stay as they are.
// 3: the station values' references as "sv_temp, sv_wind, sv_rain, sv_uv, sv_light, sv_press, sv_hum" (station_ref.h)
//    instead of the numbers "srcair, srcwind, srcrain, srcuv, srclight, srcpress, srchum" (backupConvertSources()).
// 2: the logical sensor table ("sensors") and references by internal ID (A5c).
// A version-1 file restores everything else; its ★ list and its references by
// radio ID (value sources, series) are ignored - not converted. A higher
// version is refused.
constexpr int SETTINGS_BACKUP_VERSION = 5;

// Write-only fields (passwords, keys): only in a backup when asked for. The one list of secret field names, also used by the
// support report (support_report.h): BACKUP_SECRETS plus the network sensor keys "ns<slot>k" / "ns<slot>lk".
extern const char* const BACKUP_SECRETS[];
extern const size_t BACKUP_SECRET_COUNT;
bool backupIsSecret(const char* name);

// "ns<slot>a": the address of a network sensor. Not secret, but a backup WITHOUT secrets carries it without credentials:
// backupStripCredentials() drops "user:pass@" and the values of the query parameters token, key, apikey, api_key, password,
// pass, auth (case-insensitive; "name=" stays). out is always terminated; a longer result is cut.
bool backupIsNetAddress(const char* name);
void backupStripCredentials(const char* in, char* out, size_t outLen);

void backupHeader(JsonDocument& doc, const char* firmware, const char* host, const char* date, bool secrets);

enum BackupCheck { BK_OK = 0, BK_INVALID, BK_NEWER };
BackupCheck backupCheck(JsonDocument& in);

// A field's value as the form would send it: strings as they are, true /
// false as "1" / "0", numbers as text, null as "".
void backupValue(JsonVariantConst v, char* out, size_t len);

// Before a restore: drops the fields the current settings page does not
// have (other hardware, older firmware; secrets are kept), lists what would
// change in `changes` ({key, old, new}; secrets only {key, secret: true}) and
// returns how many. secretSame(key, value): true = the stored secret is the same.
int backupPrepare(JsonObject set, JsonObjectConst cur, JsonArray changes, bool (*secretSame)(const char*, const char*));

// The logical sensor table as the backup's "sensors" array:
// [{"internalId": "L3F9A2C", "customId": "garten", "displayName": "Garten Süd", "sourceId": "17000008", "minRssiDbm": -95}]
// (minRssiDbm only when set; an old "indoor" key is ignored). Includes the board entries (board_table.h); a 4.0.x backup has "radioId"
// instead of "sourceId" and no board entries.
void backupSensors(JsonArray a, const LogicalSensorTable& t);
// The other way: false = not an array; entries that do not fit (lsAppend())
// are left out and counted in *skipped.
bool backupReadSensors(JsonVariantConst a, LogicalSensorTable& t, int* skipped = nullptr);
// Version 1: drops the references by radio ID ("r<ID>" value sources, series
// slots with a wireless source) - not converted; those keep their current setting.
void backupDropV1Refs(JsonObject set);
// Versions 1 and 2: the value-source fields (numbers, or the bound sensor's internal ID) become the "sv_<name>" fields,
// converted against the table the restore brings (`t`) and the air chips found; a field that cannot be converted gets
// the same fallback as the boot migration (config_migrate.h). The humidity's "same as the temperature" uses the
// converted temperature. Old fields are removed; fields the file lacks stay as they are. Returns how many were set.
// (A version-1 reference by radio ID, "r<ID>", is dropped by backupDropV1Refs() before.)
#include "air_chips.h"
int backupConvertSources(JsonObject set, const LogicalSensorTable& t, AirMask chips);
