#include "history_json.h"
#include "json_copy.h"
#include <string>
#include "board_table.h"
#include "computed.h"
#include "api_info.h"
#include "config.h"
#include "globals.h"
#include "lsensors.h"
#include "units.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

const char* quantityUnitLabel(const VpQuantityInfo& qi) { return unitLabelOf(qi.kind, qi.unit, gCfg, true); }

float quantityForOutput(const VpQuantityInfo& qi, float v) { return unitOut(qi.kind, v, gCfg); }

// rain and rain rate keep one decimal more also in mm (small sums per bucket); inches / inHg by units.h
int quantityDecimals(const VpQuantityInfo& qi)
{
    const int dec = qi.decimals + (qi.kind == PK_RAIN || qi.kind == PK_RATE ? 1 : 0);
    const int shown = unitDecimals(qi.kind, unitDefault(qi.kind, gCfg), qi.decimals);
    return shown > dec ? shown : dec;
}

void addHistoryNumber(JsonArray a, const VpQuantityInfo& qi, float v)
{
    if (std::isnan(v)) { a.add(nullptr); return; }
    const float m = powf(10.0f, (float)quantityDecimals(qi));
    a.add(roundf(quantityForOutput(qi, v) * m) / m);
}

void historyMetaOf(const char* ref, const HistCfg* cfg, HistMeta& m)
{
    m = HistMeta();
    HcRef r;
    if (!hcRefParse(ref, r)) return;
    TablesGuard g;
    if (!hcResolve(r, m.info) || !m.info.valid) return;
    m.qi = &VP_QUANTITIES[m.info.quantity < VQ_COUNT ? (int)m.info.quantity : (int)VQ_NUMBER];
    uint8_t agg = HAGG_DEFAULT;
    if (cfg) { const int row = hcFind(*cfg, ref); if (row >= 0) agg = cfg->v[row].agg; }
    m.agg = agg == HAGG_DEFAULT ? hcDefaultAgg(m.info) : agg;
    const char* vn = r.view != VW_NONE ? viewName((ViewId)r.view) : "";
    const char* vd = vn[0] ? "." : "";
    if (r.station) { snprintf(m.name, sizeof m.name, "%s.%s%s%s", COMP_STATION_NAME, r.key, vd, vn); m.ok = true; return; }
    LogicalSensor s;
    if (!lsGetByInternalId(r.iid, s)) return;
    char cid[BS_ID_MAX + 1] = "";
    if (lsIsBoard(s)) {
        const int bi = btIndexOfTableId(s.sourceId);
        if (bi >= 0) {
            btGetId(bi, cid, sizeof cid);
            if (!cid[0]) btDefaultId(bi, cid, sizeof cid);
            btGetName(bi, m.sensor, sizeof m.sensor);
        }
    } else {
        strlcpy(cid, s.customId, sizeof cid);
        strlcpy(m.sensor, s.displayName, sizeof m.sensor);
    }
    snprintf(m.name, sizeof m.name, "%s.%s%s%s", cid[0] ? cid : r.iid, r.key, vd, vn);
    m.ok = true;
}

void historyHeadJson(JsonDocument& doc, const HistoryQuery& q, const HistSnapshot& s)
{
    doc["apiVersion"] = API_VERSION;
    doc["range"] = q.range;
    doc["res"] = HISTORY_TIER_NAMES[s.tier];
    doc["bucketSec"] = s.bucketSec;
    if (s.synced) doc["nowEpoch"] = (long long)s.nowEpoch;
    JsonArray age = doc["ageSec"].to<JsonArray>();
    for (size_t i = 0; i < s.points; i++) age.add(s.age[i]);
}

bool historyValueJson(JsonDocument& doc, const HistSnapshot& s, int k, const HistCfg* cfg)
{
    const HistSnapshotValue& sv = s.val[k];
    HistMeta m;
    historyMetaOf(sv.ref, cfg, m);
    if (!m.ok) return false;
    doc["ref"] = jcopy(sv.ref);   // copied: the snapshot is gone before a buffered document is read
    doc["name"] = jcopy(m.name);
    if (m.sensor[0]) doc["sensor"] = jcopy(m.sensor);
    doc["quantity"] = m.qi->key;
    doc["unit"] = quantityUnitLabel(*m.qi);
    doc["decimals"] = quantityDecimals(*m.qi);
    doc["kind"] = VALUE_KIND_KEYS[m.info.kind < VKIND_COUNT ? m.info.kind : 0];
    doc["agg"] = HIST_AGG_KEYS[m.agg < HAGG_COUNT ? m.agg : 0];
    doc["zero"] = m.qi->zeroBase || m.agg == HAGG_SUM;
    JsonArray a = doc["v"].to<JsonArray>();
    for (size_t i = 0; i < s.points; i++) addHistoryNumber(a, *m.qi, sv.v[i]);
    if (sv.mn) { JsonArray b = doc["min"].to<JsonArray>(); for (size_t i = 0; i < s.points; i++) addHistoryNumber(b, *m.qi, sv.mn[i]); }
    if (sv.mx) { JsonArray b = doc["max"].to<JsonArray>(); for (size_t i = 0; i < s.points; i++) addHistoryNumber(b, *m.qi, sv.mx[i]); }
    return true;
}

bool buildHistoryJson(JsonDocument& doc, const HistoryQuery& q, const HistCfg* cfg, const char* const* refs, int nRefs)
{
    doc.clear();
    HistSnapshot s;
    if (!historySnapshot(q, refs, nRefs, s)) return false;
    historyHeadJson(doc, q, s);
    JsonArray vals = doc["values"].to<JsonArray>();
    for (int k = 0; k < s.n; k++) {
        JsonDocument one;
        if (!historyValueJson(one, s, k, cfg)) continue;
        vals.add(one.as<JsonVariant>());
    }
    historySnapshotFree(s);
    return true;
}

// format=1: the flat fields of 4.0.x for the values that had one (temp, humidityPct, pressureQnh, windSpeed, windGust, windDirDeg,
// rainRate, rainMm, uvIndex ... the board's battery / UV input / probes by their entries); every other value under series[].
void buildHistoryJsonV1(JsonDocument& doc, const HistoryQuery& q, const HistSnapshot& s, const HistCfg* cfg)
{
    struct L { const char* ref; const char* a; const char* mn; const char* mx; };
    static const L STN[] = {
        { "station.temp", "temp", "tempMin", "tempMax" }, { "station.hum", "humidityPct", "humMin", "humMax" },
        { "station.qnh", "pressureQnh", "pressMin", "pressMax" }, { "station.wind", "windSpeed", nullptr, nullptr },
        { "station.gust", "windGust", nullptr, nullptr }, { "station.dir", "windDirDeg", nullptr, nullptr },
        { "station.rain", "rainMm", nullptr, nullptr }, { "station.rain.rate", "rainRate", nullptr, nullptr },
        { "station.uv", "uvIndex", nullptr, nullptr } };
    doc.clear();
    doc["apiVersion"] = API_VERSION;
    doc["range"] = q.range;
    doc["res"] = HISTORY_TIER_NAMES[s.tier];
    doc["bucketSec"] = s.bucketSec;
    JsonArray age = doc["ageSec"].to<JsonArray>();
    for (size_t i = 0; i < s.points; i++) age.add(s.age[i]);
    // the board's entries' refs (battery, UV input, probes)
    char bat[HIST_REF_LEN] = "", uvi[HIST_REF_LEN] = "", ds[3][HIST_REF_LEN] = {};
    {
        auto refOf = [&](int bidx, const char* key, char* out) { LogicalSensor e; if (btGet(bidx, e)) snprintf(out, HIST_REF_LEN, "@%s.%s", e.internalId, key); };
        refOf(btIndexOfPcb(BT_PCB_BATTERY), "volt", bat);
        refOf(btIndexOfPcb(BT_PCB_UVINPUT), "volt", uvi);
        for (int i = 0; i < 3; i++) refOf(btIndexOfProbe(i), "temp", ds[i]);
    }
    JsonArray series;
    for (int k = 0; k < s.n; k++) {
        const HistSnapshotValue& sv = s.val[k];
        HistMeta m;
        historyMetaOf(sv.ref, cfg, m);
        if (!m.ok) continue;
        const char* names[3] = { nullptr, nullptr, nullptr };
        for (const L& l : STN) if (!strcmp(l.ref, sv.ref)) { names[0] = l.a; names[1] = l.mn; names[2] = l.mx; }
        if (!strcmp(sv.ref, bat)) names[0] = "batteryVolt";
        else if (!strcmp(sv.ref, uvi)) names[0] = "uvSensorVolts";
        for (int i = 0; i < 3; i++) if (!strcmp(sv.ref, ds[i])) { static const char* const dn[3] = { "ds18b20_0", "ds18b20_1", "ds18b20_2" }; names[0] = dn[i]; }
        const float* arr[3] = { sv.v, sv.mn, sv.mx };
        if (names[0]) {
            for (int p = 0; p < 3; p++) {
                if (!names[p] || !arr[p]) continue;
                JsonArray a = doc[names[p]].to<JsonArray>();
                for (size_t i = 0; i < s.points; i++) addHistoryNumber(a, *m.qi, arr[p][i]);
            }
        } else {
            if (series.isNull()) series = doc["series"].to<JsonArray>();
            JsonObject o = series.add<JsonObject>();
            o["name"] = jcopy(m.name); o["field"] = jcopy(m.info.key); o["unit"] = quantityUnitLabel(*m.qi);
            o["agg"] = HIST_AGG_KEYS[m.agg < HAGG_COUNT ? m.agg : 0];
            JsonArray a = o["values"].to<JsonArray>();
            for (size_t i = 0; i < s.points; i++) addHistoryNumber(a, *m.qi, sv.v[i]);
        }
    }
    doc["tempUnit"] = temperatureUnitLabel(gCfg);
    doc["pressureUnit"] = pressureUnitLabel(gCfg);
    doc["windUnit"] = windSpeedUnitLabel(gCfg);
    doc["rainUnit"] = rainUnitLabel(gCfg);
    doc["rainRateUnit"] = rainRateUnitLabel(gCfg);
}


// GET /api/dashboard: the charts (dash_cfg.h) with what follows from their values: per curve the axis (0 left, 1 right), unit,
// colour, bars (aggregation sum), band (the value has min / max columns), and per chart whether it starts at zero. Titles
// starting with '@' are keys of the dashboard page's own texts.
void buildDashboardJson(JsonDocument& doc, const DashCfg& dcfg, const HistCfg& hcfg)
{
    const DashCfg* d = &dcfg;
    const HistCfg* h = &hcfg;
    doc.clear();
    JsonArray cards = doc["cards"].to<JsonArray>();   // the cards beside the hero card: the ones that are on, in order
    for (int i = 0; i < DASH_CARDS; i++) if (d->cardOn >> d->cardOrder[i] & 1) cards.add(DASH_CARD_KEYS[d->cardOrder[i]]);
    JsonArray charts = doc["charts"].to<JsonArray>();
    for (int i = 0; i < d->n; i++) {
        const DashChart& c = d->ch[i];
        JsonObject o = charts.add<JsonObject>();
        o["title"] = jcopy(c.title);
        if (c.group[0]) o["group"] = jcopy(c.group);
        uint8_t axis[DASH_CURVES_MAX];
        { TablesGuard g; dashAxes(c, axis); }
        bool zero = false;
        JsonArray curves = o["curves"].to<JsonArray>();
        for (int j = 0; j < c.n; j++) {
            HistMeta m;
            historyMetaOf(c.c[j].ref, h, m);
            JsonObject k = curves.add<JsonObject>();
            k["ref"] = jcopy(c.c[j].ref);
            char col[8];
            dashColorText(c.c[j], col);
            k["color"] = jcopy(col);
            if (!m.ok) continue;
            const int row = hcFind(*h, c.c[j].ref);
            k["axis"] = axis[j];
            k["unit"] = quantityUnitLabel(*m.qi);
            k["name"] = jcopy(m.name);
            k["bars"] = m.agg == HAGG_SUM;
            k["band"] = row >= 0 && h->v[row].band;
            if (j == 0 && (m.qi->zeroBase || m.agg == HAGG_SUM)) zero = true;
        }
        o["zero"] = zero;
    }
}

