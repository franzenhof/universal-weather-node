#pragma once
// The per-value settings in the settings backup (version 4, docs/settings.md "Backup and restore"): structured sections next to
// "sensors" and "settings", keyed by the sensor's internal ID and the value key (or "station" + key), not as form fields - the
// Values tab and the dashboard editor are built in the browser, so the settings page has no fields to record for them.
//   "valueMeta": [{"id":"L3F9A2C","key":"temp","quantity":"temperature","kind":"counter","inUnit":1,"out":{"mqtt":true,"ha":false},"corrF":"1.016","corrO":"0.5"}]
//   "valueViews": [{"id":"L3F9A2C","key":"rain","view":"today","out":["mqtt","ha"]}]                (the views selected for the free outputs, view_meta.h)
//   "history":   [{"ref":"@L3F9A2C.temp","agg":"max","band":true}]                         (the recorded values)
//   "dashboard": [{"title":"@temperature","group":"","curves":[{"ref":"station.temp","color":"#3b82f6"}]}]
//   "records":   ["station.temp", "@L3F9A2C.temp"]                                          (the values with records, records.h; not their data)
// (the keys of "kind" / "agg" / "inUnit" / "out" are written only when they are not the default.) The station refs, the weather-network
// field refs (of<target>_<field>), the computed values (cg / cv) and the network sensor slots (ns<slot>...) are fields of "settings".
// A restore replaces each stored list by the file's; entries of a sensor that is not in the restored sensor table are skipped and counted.
// Pure code, host-tested (test/firmware_backup.cpp).
#include "settings_backup.h"
#include "value_meta.h"
#include "view_meta.h"
#include "hist_cfg.h"
#include "dash_cfg.h"
#include "records.h"

void backupValueMeta(JsonArray a, const ValueMetaTable& t);
void backupViewMeta(JsonArray a, const ViewMetaTable& t);
void backupHistory(JsonArray a, const HistCfg& h);
void backupDashboard(JsonArray a, const DashCfg& d);
void backupRecords(JsonArray a, const RecStore& s);   // the refs of the values with records (the ticks; no data)

// Read the other way. false = not an array (the file has no such section: the stored list stays). *skipped counts entries dropped (unknown
// sensor, damaged, over a limit). The result is not checked against the stored values (hcCheck() / dashCheck() on the node).
bool backupReadValueMeta(JsonVariantConst a, const LogicalSensorTable& sensors, ValueMetaTable& t, int* skipped = nullptr);
bool backupReadViewMeta(JsonVariantConst a, const LogicalSensorTable& sensors, ViewMetaTable& t, int* skipped = nullptr);
bool backupReadHistory(JsonVariantConst a, const LogicalSensorTable& sensors, HistCfg& h, int* skipped = nullptr);
bool backupReadDashboard(JsonVariantConst a, const LogicalSensorTable& sensors, DashCfg& d, int* skipped = nullptr);
// The refs of "records" into refs[0 .. n-1] (each once, at most REC_VALUES_MAX; a ref of an unknown sensor or a damaged one is skipped).
bool backupReadRecords(JsonVariantConst a, const LogicalSensorTable& sensors, char (*refs)[REC_REF_LEN], int& n, int* skipped = nullptr);
