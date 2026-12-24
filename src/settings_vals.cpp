#include "settings_vals.h"
#include "station_derived.h"
#include <memory>
#include <string>
#include <vector>
#include "globals.h"
#include "board_table.h"
#include "board_io.h"
#include "sources.h"
#include "sensors.h"
#include "value_read.h"
#include "rf_sensors.h"
#include "value_meta.h"
#include "computed.h"
#include "net_sensor.h"
#include "ph_live.h"
#include "units.h"
#include "i18n.h"
#include "names.h"
#include "tables_lock.h"
#include "view_meta.h"
#include "view_state.h"
#include "station_table.h"
#include "records.h"

// ---- board sensors (board_sensors.h): DS18B20 probe slots and I2C chips ----
AirMask boardAirMask()
{
    AirMask m = 0; uint8_t a;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) if (sensorsAirChip((AirChip)i, a)) m |= airBit((AirChip)i);
    return m;
}


// The current number of a value with its unit, in the configured units (units.h: every kind converts, like /api/data and
// the dashboard), "–" when nothing arrived or it is older than the sensor's freshness window.
std::string svValueText(float v, uint8_t q)
{
    const VpQuantityInfo& qi = VP_QUANTITIES[q < VQ_COUNT ? q : VQ_NUMBER];
    const bool imperialDepth = (qi.kind == PK_RAIN || qi.kind == PK_RATE) && unitDefault(qi.kind, gCfg) == UNIT_IN;   // inches need a decimal more
    char num[32];
    snprintf(num, sizeof num, "%.*f", (int)(qi.decimals + (imperialDepth ? 1 : 0)), (double)unitOut(qi.kind, v, gCfg));
    std::string t = num;
    const char* u = unitLabelOf(qi.kind, qi.unit, gCfg);
    if (qi.kind == PK_TEMP) { t += "&deg;"; t += u; }
    else if (u[0]) { t += ' '; t += u; }
    return t;
}

std::string svValueNow(uint32_t owner, const char* key, uint8_t q)
{
    float v;
    uint32_t age;
    if (!owner || !vrdRead(owner, key, v, age)) return "&ndash;";   // nothing arrived, or older than the sensor's freshness window
    return svValueText(v, q);
}

// The name of a quantity in the page language.
const char* quantityName(uint8_t q)
{
    static const TextId QT[VQ_COUNT] = { T_set_vq_number, T_set_vq_temperature, T_set_vq_humidity, T_set_vq_pressure, T_set_vq_voltage,
        T_set_vq_current, T_set_vq_power, T_set_vq_soil_moisture, T_set_vq_co2, T_set_vq_pm, T_set_vq_illuminance, T_set_vq_percent,
        T_set_vq_wind_speed, T_set_vq_distance, T_set_vq_absolute_humidity, T_set_vq_vpd, T_set_vq_precipitation, T_set_vq_precipitation_rate, T_set_vq_uv_index, T_set_vq_energy };
    return T(QT[q < VQ_COUNT ? q : VQ_NUMBER]);
}


// Is a PCB entry shown: its input / function is on (the I/O block needs the V4 Full PCB).
bool pcbListed(int k)
{
    switch (k) {
        case BT_PCB_BATTERY:  return gCfg.lipoEn != 0;
        case BT_PCB_ANEMOMETER: return srcBoardHas(SV_WIND);
        case BT_PCB_RAINGAUGE:  return srcBoardHas(SV_RAIN);
        case BT_PCB_UVINPUT:    return srcBoardHas(SV_UV);
        case BT_PCB_AUX:     return ioFull() && (ioAuxAinActive() || (gCfg.auxPulseEn && !gCfg.wind2Mode));
        case BT_PCB_WIND2:   return ioFull() && gCfg.wind2Mode != 0;
        case BT_PCB_HEATER:  return ioFull() && gCfg.heaterMode != 0;
        case BT_PCB_FAN:     return ioFull() && (gCfg.fanMode != 0 || gCfg.tachoEn != 0);
        case BT_PCB_VICTRON: return ioFull() && gCfg.veDirectEn != 0;
        default: return false;
    }
}

// Is this entry shown (a board entry only while it exists: probe slot taken, chip found, PCB input on)?
bool entryListed(const LogicalSensor& e)
{
    if (!lsIsBoard(e)) return true;
    const int bidx = btIndexOfTableId(e.sourceId);
    if (bidx < 0) return false;
    if (btIsPcb(bidx)) return pcbListed(btPcbOfIndex(bidx));
    if (bidx < BS_PROBES) return gCfg.probeRom[bidx] != 0;
    uint8_t addr;
    return sensorsAirChip((AirChip)(bidx - BS_PROBES), addr);
}

// The effective custom ID of an entry (a board entry's stored ID or its default).
void entryCustomId(const LogicalSensor& e, char out[BS_ID_MAX + 1])
{
    out[0] = '\0';
    if (!lsIsBoard(e)) { strlcpy(out, e.customId, BS_ID_MAX + 1); return; }
    const int bidx = btIndexOfTableId(e.sourceId);
    if (bidx < 0) return;
    btGetId(bidx, out, BS_ID_MAX + 1);
    if (!out[0]) btDefaultId(bidx, out, BS_ID_MAX + 1);
}

// The keys of an entry's values: board entries the chosen chip's natural keys and the chip's other values; the others
// every value they deliver (fixed fields of a radio sensor, then the pool). Returns how many.
int entryValueKeys(const LogicalSensor& e, AirMask mask, VrdKeyList& out)
{
    int n = 0;
    auto add = [&](const char* key) { if (n < VP_PER_OWNER) { strlcpy(out.k[n], key, VP_KEY_LEN); n++; } };
    if (!lsIsBoard(e)) {
        n = vrdKeys(e.sourceId, out.k, VP_PER_OWNER);
        if (n) return n;
        // a ★ entry without a reading (not received since the start, or bound to an ID that sends no more): the keys known without one -
        // an IT+ thermo-hygro's by its radio ID, then the value table's entries of the entry - so it stays in the value list and the trees
        const uint32_t base = e.sourceId & 0xFF000000UL;
        if (base == RF_ID_ITPLUS17 || base == RF_ID_ITPLUS9) { add("temp"); if (e.sourceId & RF_ID_ITPLUS_HUM) add("hum"); }
        vmWithTable([&](const ValueMetaTable& t) {
            for (int i = 0; i < t.n; i++) {
                if (strcmp(t.e[i].internalId, e.internalId)) continue;
                bool dup = false;
                for (int j = 0; j < n && !dup; j++) dup = !strcmp(out.k[j], t.e[i].key);
                if (!dup) add(t.e[i].key);
            }
        });
        return n;
    }
    const int bidx = btIndexOfTableId(e.sourceId);
    if (bidx < 0) return 0;
    if (btIsPcb(bidx)) {   // what boardPublish() puts for the PCB entries (the anemometer and the rain gauge publish no pool value)
        const int k = btPcbOfIndex(bidx);
        if (k == BT_PCB_UVINPUT) { add("volt"); if (gIo.uvIndexCalibrated) add("uv"); return n; }
        // the anemometer and the rain gauge publish no pool value, but their correction is set here (sources.cpp srcBoardCorr):
        // their rows show the station's number
        if (k == BT_PCB_ANEMOMETER) { add("wind"); add("gust"); return n; }
        if (k == BT_PCB_RAINGAUGE)  { add("rain"); return n; }
        static const char* const X[] = { "volt", "pulses", "pulses_total", "wind", "gust", "dir", "duty", "rpm", "batt_v", "batt_a", "pv_w", "yield_kwh", "soc", "load_a" };
        for (const char* x : X) if (btFieldValid(bidx, x)) add(x);
        return n;
    }
    if (bidx < BS_PROBES) { add("temp"); return n; }
    const int chip = bidx - BS_PROBES;
    if (airThChip(mask) == chip) { add("temp"); add("hum"); }
    if (airPressChip(mask) == chip) add("press");
    if (airLightChip(mask) == chip) add("lux");
    static const char* const X[] = { "sky", "cloud", "co2", "volt", "amps", "watts", "ain1", "ain2", "ain3", "ain4" };
    for (const char* x : X) if (btFieldValid(bidx, x)) add(x);   // the other values of the chip (MLX90614, SCD41, INA, ADS1115)
    return n;
}


const char* svViewLabel(uint8_t view)
{
    static const TextId TEXT[VW_COUNT] = { T_COUNT_, T_set_vw_avg10m, T_set_vw_avg1h, T_set_vw_min_today, T_set_vw_max_today, T_set_vw_min24h, T_set_vw_max24h,
        T_set_vw_trend1h, T_set_vw_trend3h, T_set_vw_gust10m, T_set_vw_total, T_set_vw_delta, T_set_vw_rate, T_set_vw_10m, T_set_vw_1h, T_set_vw_24h,
        T_set_vw_today, T_set_vw_yesterday, T_set_vw_week, T_set_vw_month, T_set_vw_year, T_set_vw_last, T_set_vw_age };
    return view > VW_NONE && view < VW_COUNT ? T(TEXT[view]) : "";
}

void svJsonStr(std::string& out, const char* s)
{
    out += '"';
    for (const char* p = s; *p; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') { out += '\\'; out += (char)c; }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else if (c == '<') out += "\\u003c";
        else out += (char)c;
    }
    out += '"';
}

namespace {
// The formula or note shown under a station value (the plain source values need none): a derived field's formula as it is
// computed (station_derived.h), else a fixed note.
const char* stationNote(const CompStationValue& sv, char* formula, size_t len)
{
    if (dfOfKey(sv.key) >= 0 && dfFormula(dfOfKey(sv.key), formula, len)) return formula;
    static const struct { const char* key; TextId text; } NOTE[] = {
        { "qnh.trend3h", T_set_vals_station_ptend3h }, { "rain.today", T_set_vals_station_rain_day }, { "rain.1h", T_set_vals_station_rain_1h },
        { "rain.24h", T_set_vals_station_rain_24h }, { "rain.rate", T_set_vals_station_rain_rate }, { "wind.avg10m", T_set_vals_station_wind_10m },
        { "wind.gust10m", T_set_vals_station_gust_10m }, { "bft", T_set_vals_station_bft } };
    for (const auto& d : NOTE) if (!strcmp(d.key, sv.key)) return T(d.text);
    return "";
}
}  // namespace

bool svCorrectable(const char* internalId, const char* key, bool station)
{
    if (station) return false;   // the station has no correction: a value is corrected at its sensor (TODO 87; the row links there)
    LogicalSensor e;
    if (!lsGetByInternalId(internalId, e)) return false;
    if (lsIsBoard(e) || netSlotOfId(e.sourceId) >= 0) return true;          // the pool write corrects every value of these
    if (compSlotOfId(e.sourceId) >= 0) return false;                         // computed: its formulas are its own
    for (const char* k : { "temp", "hum", "press", "wind", "gust", "dir", "rain", "uv", "lux", "moist", "leaf", "pm1", "pm25", "pm10", "co2", "dist", "ec", "battv", "supercap", "lightning_km" }) if (!strcmp(key, k)) return true;   // the keys the receiver corrects (not the strike counter)
    return false;
}

void svRenderVals(SvSink& out, const HistCfg& hist, const RecStore* rec)
{
    std::unique_ptr<VrdKeyList> kl(new (std::nothrow) VrdKeyList());
    std::unique_ptr<PhLive> live(new (std::nothrow) PhLive());
    if (!kl) return;
    std::unique_ptr<ViewCfg> vcfg(new (std::nothrow) ViewCfg());
    if (vcfg) vwCfgRead(*vcfg);
    if (live) phLiveInit(*live, nullptr, false);
    const AirMask mask = boardAirMask();
    std::vector<std::string> sens;    // "custom ID" and its label, per sensor index
    std::vector<std::string> sensId;
    std::string kinds;                // the source kind per sensor index: r radio, b board, n network, c computed (the station: none)
    sens.push_back(COMP_STATION_NAME); sensId.push_back(COMP_STATION_NAME); kinds += ' ';
    out.put("<script>var VALS=[");
    bool first = true;
    const char* nowFromStation = nullptr;   // set while the rows of the board anemometer / rain gauge are added
    // one entry: ref, key, sensor index; owner = the pool owner (0 = the station), iid = the internal ID ("" = the station)
    auto add = [&](const char* ref, const char* key, size_t si, uint32_t owner, const char* iid, uint8_t q, const char* note, uint32_t extraFlags) {
        HcInfo info; HcRef r;
        bool ok = false;
        if (hcRefParse(ref, r)) { TablesGuard g; ok = hcResolve(r, info) && info.valid; }
        uint32_t f = 0;
        const int row = ok ? hcFind(hist, ref) : -1;
        int agg = -1;
        unsigned allowed = 0, kb = 0;
        if (ok) {
            q = info.quantity;
            f |= SVF_RECORDABLE;
            if (row >= 0) { f |= SVF_HIST; agg = hist.v[row].agg == HAGG_DEFAULT ? -1 : hist.v[row].agg; if (hist.v[row].band) f |= SVF_BAND_ON; }
            if (hcLocked(ref)) f |= SVF_LOCKED;
            for (uint8_t a = 0; a < HAGG_COUNT; a++) if (hcAggAllowed(info.kind, a)) allowed |= 1u << a;
            if (hcBandAllowed(info.kind, HAGG_MEAN)) f |= SVF_BAND_OK;
            const size_t cost = hcCost(row >= 0 ? hist.v[row] : HistValue(), info);
            kb = (unsigned)((cost + 512) / 1024);
        }
        if (rec && recFind(*rec, ref) >= 0) f |= recLocked(ref) ? (uint32_t)(SVF_REC | SVF_REC_LOCK) : (uint32_t)SVF_REC;
        if (!iid[0]) f |= SVF_STATION;
        else if (vmOut(iid, key)) f |= SVF_OUT;
        f |= extraFlags;
        {   // the kind, the sliding window, and whether the value offers views at all (not a named station view, not a text row)
            uint8_t kd = (uint8_t)(iid[0] ? vmKind(iid, key) : (compStationFind(key) ? compStationFind(key)->kind : 0));
            bool views = true;
            if (!iid[0]) {
                const int row = stKeyIndex(key);
                char base[24];
                views = row >= 0 && stRowView(row, base) == VW_NONE && COMP_STATION[row].type == STY_NUMBER;
            }
            f |= (uint32_t)((kd & 3) << SVF_KIND_SHIFT);
            if (views) { f |= SVF_VIEWS; if (vcfg && vwCfgFind(*vcfg, ref) >= 0) f |= SVF_VWIN; }
        }
        if (!(extraFlags & SVF_COMPUTED) && svCorrectable(iid, key, !iid[0])) f |= SVF_CORR;
        if (!(extraFlags & SVF_COMPUTED) && iid[0]) f |= SVF_QEDIT;
        std::string now;
        const char* stKey = !iid[0] ? key : nowFromStation;   // the station's number (also the board anemometer / rain gauge rows)
        if (stKey) {
            PhValue pv;
            now = live && phStationLookup(stKey, pv, *live) ? svValueText(pv.v, q) : std::string("&ndash;");
        } else now = svValueNow(owner, key, q);
        char srcIid[LS_INTERNAL_ID_LEN + 1], srcKey[VP_KEY_LEN];
        if (!iid[0] && srcStationValueRef(key, srcIid, srcKey)) f |= SVF_SRC;
        std::string t = first ? "[" : ",[";
        first = false;
        svJsonStr(t, ref); t += ','; svJsonStr(t, key); t += ',';
        t += std::to_string((unsigned)si); t += ','; svJsonStr(t, VP_QUANTITIES[q < VQ_COUNT ? q : VQ_NUMBER].key); t += ',';
        t += std::to_string((unsigned)f); t += ','; t += std::to_string(kb); t += ','; svJsonStr(t, now.c_str()); t += ',';
        t += std::to_string(agg); t += ','; t += std::to_string(allowed); t += ','; svJsonStr(t, note); t += ',';
        unsigned ob = 0;   // the outputs that send the value now (bit per OutBit; the decision, else today's output)
        for (int b = 0; b < OB_COUNT; b++) if (vmOutOn(iid[0] ? iid : VM_STATION, key, (OutBit)b)) ob |= 1u << b;
        t += std::to_string(ob);
        if (f & SVF_CORR) {   // "factor|offset" as typed, only while one is set
            float cf, co;
            vmGetCorr(iid[0] ? iid : VM_STATION, key, cf, co);
            t += ",\"";
            if (cf != 1.0f || co != 0.0f) { char b[40]; snprintf(b, sizeof b, "%.6g|%.6g", (double)cf, (double)co); t += b; }
            t += '"';
        }
        if (f & SVF_SRC) { std::string r = std::string("@") + srcIid + "." + srcKey; t += ','; svJsonStr(t, r.c_str()); }
        if (f & SVF_NETIN) { t += ','; t += std::to_string((unsigned)vmKind(iid, key)); t += ','; t += std::to_string((unsigned)vmInUnit(iid, key)); }
        t += ']';
        out.put(t.c_str());
    };
    for (int i = 0; i < COMP_STATION_COUNT; i++) {
        char ref[HIST_REF_LEN];
        snprintf(ref, sizeof ref, "station.%s", COMP_STATION[i].key);
        char formula[FORMULA_MAX_LEN + 1];
        const char* note = stationNote(COMP_STATION[i], formula, sizeof formula);
        add(ref, COMP_STATION[i].key, 0, 0, "", COMP_STATION[i].quantity, note, note == formula ? SVF_FORMULA : 0);
    }
    for (int i = 0; i < LS_MAX; i++) {
        LogicalSensor entry; if (!lsGet(i, entry)) break;   // one copy at a time
        const LogicalSensor& e = entry;
        if (!entryListed(e)) continue;
        const int nk = entryValueKeys(e, mask, *kl);
        if (!nk) continue;
        char cid[BS_ID_MAX + 1];
        entryCustomId(e, cid);
        char name[BS_NAME_MAX + 1] = "";
        if (lsIsBoard(e)) { const int bidx = btIndexOfTableId(e.sourceId); if (bidx >= 0) btGetName(bidx, name, sizeof(name)); }
        else strlcpy(name, e.displayName, sizeof(name));
        std::string id = cid[0] ? cid : e.internalId;
        std::string lab = id;
        if (name[0]) { lab += " \xC2\xB7 "; lab += name; }
        const size_t si = sens.size();
        sens.push_back(lab); sensId.push_back(id);
        const bool computed = compSlotOfId(e.sourceId) >= 0;
        kinds += lsIsBoard(e) ? 'b' : computed ? 'c' : netSlotOfId(e.sourceId) >= 0 ? 'n' : 'r';
        const int ns = netSlotOfId(e.sourceId);
        const bool netIn = ns >= 0 && !netFormatSelfDescribing(gCfg.net[ns].format);   // the sender's own meaning: set here
        const int bidx = lsIsBoard(e) ? btIndexOfTableId(e.sourceId) : -1;
        const int pcb = bidx >= 0 && btIsPcb(bidx) ? btPcbOfIndex(bidx) : -1;
        for (int k = 0; k < nk; k++) {
            char ref[HIST_REF_LEN];
            snprintf(ref, sizeof ref, "@%s.%s", e.internalId, kl->k[k]);
            nowFromStation = pcb == BT_PCB_ANEMOMETER || pcb == BT_PCB_RAINGAUGE ? (!strcmp(kl->k[k], "rain") ? "rain" : kl->k[k]) : nullptr;
            add(ref, kl->k[k], si, e.sourceId, e.internalId, vmQuantity(e.internalId, kl->k[k]), "", computed ? SVF_COMPUTED : netIn ? SVF_NETIN : 0);
        }
    }
    nowFromStation = nullptr;
    out.put("],SENS=[");
    for (size_t i = 0; i < sens.size(); i++) { std::string t = i ? ",[" : "["; svJsonStr(t, sensId[i].c_str()); t += ','; svJsonStr(t, sens[i].c_str()); if (kinds[i] != ' ') { t += ",\""; t += kinds[i]; t += '"'; } t += ']'; out.put(t.c_str()); }
    out.put("],QU={");
    for (int q = 0; q < VQ_COUNT; q++) { std::string t = q ? "," : ""; svJsonStr(t, VP_QUANTITIES[q].key); t += ':'; svJsonStr(t, unitLabelOf(VP_QUANTITIES[q].kind, VP_QUANTITIES[q].unit, gCfg, true)); out.put(t.c_str()); }
    out.put("},QN={");
    for (int q = 0; q < VQ_COUNT; q++) { std::string t = q ? "," : ""; svJsonStr(t, VP_QUANTITIES[q].key); t += ':'; svJsonStr(t, quantityName((uint8_t)q)); out.put(t.c_str()); }
    out.put("},VIEWS=[");
    for (int v = VW_NONE + 1; v < VW_COUNT; v++) {
        const ViewDef& d = viewDef((ViewId)v);
        std::string t = v > 1 ? ",[" : "[";
        svJsonStr(t, d.name); t += ','; t += std::to_string((unsigned)d.kinds); t += ','; t += std::to_string((unsigned)d.backing); t += ',';
        svJsonStr(t, svViewLabel((uint8_t)v)); t += ']';
        out.put(t.c_str());
    }
    out.put("],VSEL={");
    {   // the views selected for outputs (a sensor's values; the station's base rows)
        std::unique_ptr<ViewMetaTable> vm(new (std::nothrow) ViewMetaTable());
        if (vm) vwmSnapshot(*vm);
        bool firstSel = true;
        for (int i = 0; vm && i < vm->n; i++) {
            const ViewMeta& m = vm->e[i];
            std::string t = firstSel ? "" : ",";
            firstSel = false;
            std::string id = std::string(m.internalId) + "_" + m.key + "." + viewName((ViewId)m.view);
            svJsonStr(t, id.c_str()); t += ':'; t += std::to_string((unsigned)m.outMask);
            out.put(t.c_str());
        }
    }
    out.put("};</script>");
}
