#pragma once
// The JSON of /api/history and /api/dashboard (docs/api): one object per recorded value (`values[]`), the old flat fields as
// format=1. Pure of the web server (host-tested through test/firmware_api.cpp and the API contract test).
#include <ArduinoJson.h>
#include "dash_cfg.h"
#include "history.h"
#include "hist_cfg.h"
#include "value_pool.h"

// What the API says about one recorded value: name ("garten.temp", "station.temp"), sensor, quantity, unit (device units),
// decimals, kind, effective aggregation. Resolved under the sensor table's lock (takes TablesGuard).
struct HistMeta {
    bool        ok = false;
    HcInfo      info;
    uint8_t     agg = HAGG_MEAN;
    char        name[8 + 1 + VP_KEY_LEN + 1 + VR_VIEW_LEN + 8] = "";   // incl. a view ("garten.rain.rate")
    char        sensor[40] = "";
    const VpQuantityInfo* qi = nullptr;
};
// cfg = the recorded values (for the aggregation in effect); nullptr = the value's default.
void historyMetaOf(const char* ref, const HistCfg* cfg, HistMeta& m);
const char* quantityUnitLabel(const VpQuantityInfo& qi);   // in the device units (gCfg)
float       quantityForOutput(const VpQuantityInfo& qi, float v);
int         quantityDecimals(const VpQuantityInfo& qi);    // shown decimals in the device units (inches / mm differ)
void        addHistoryNumber(JsonArray a, const VpQuantityInfo& qi, float v);   // converted, rounded, null = gap

// The window: range, res, bucketSec, now (synced), ageSec[]
void historyHeadJson(JsonDocument& doc, const HistoryQuery& q, const HistSnapshot& s);
// One value of a snapshot: ref, name, sensor, quantity, unit, decimals, kind, agg, zero, v[], min[], max[]; false = not resolvable.
bool historyValueJson(JsonDocument& doc, const HistSnapshot& s, int k, const HistCfg* cfg);
// The whole answer as one document (host tests, small windows): the head and values[]. refs = nullptr: every recorded value.
bool buildHistoryJson(JsonDocument& doc, const HistoryQuery& q, const HistCfg* cfg, const char* const* refs = nullptr, int nRefs = 0);
// format=1: the flat fields of 4.0.x for the values that had one; every other value under series[].
void buildHistoryJsonV1(JsonDocument& doc, const HistoryQuery& q, const HistSnapshot& s, const HistCfg* cfg);
// /api/dashboard
void buildDashboardJson(JsonDocument& doc, const DashCfg& d, const HistCfg& h);
