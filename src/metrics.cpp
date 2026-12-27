#include "metrics.h"
#include "globals.h"
#include "config.h"
#include "sensors.h"
#include "sources.h"
#include "station_table.h"
#include "text_escape.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "rf_names.h"
#include "board_io.h"
#include "net_sensor.h"
#include "value_out.h"
#include "value_meta.h"
#include "value_read.h"
#include "out_names.h"
#include "computed.h"
#include "lsensors.h"
#include "psram_alloc.h"
#include <map>
#include <vector>
#include <string.h>
#if __has_include("generated_version.h")
#include "generated_version.h"
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif
#include <memory>
#include <new>
#include <esp_timer.h>
#include <cmath>
#include <cstdio>

// api_info.cpp (weak); the host test overrides it. 0 = free, 1 = min ever.
size_t hostOrDeviceFreeHeap(int what);

namespace {

// Prometheus sample value: NaN / Inf become "NaN" (a valid Prometheus value).
void num(std::string& out, double v) { numberAppend(out, v, "NaN"); }

// Escape a label value (backslash, double quote, newline).
template <class Str>
void esc(Str& out, const char* s)
{
    for (; s && *s; s++) {
        const char c = *s;
        if (c == '\\' || c == '"') { out += '\\'; out += c; }
        else if (c == '\n')        { out += "\\n"; }
        else                         out += c;
    }
}

// A single global gauge (HELP + TYPE + one sample).
void gauge(std::string& out, const char* name, const char* help, double v)
{
    out += "# HELP "; out += name; out += ' '; out += help; out += '\n';
    out += "# TYPE "; out += name; out += " gauge\n";
    out += name; out += ' '; num(out, v); out += '\n';
}

// {sensor="garten",radio_id="900181A2",model="WS90",name="Garten",channel="3"}
// for a wireless sensor (the copy r of its table entry). sensor = the custom ID of a ★ sensor (A5c D7: stays across
// a battery change), else the radio ID; name "" when none is set.
std::string rfLabels(const RfSensorReading& r)
{
    const RfLabel lb = rfLabelOf(r.id);   // copied under the logical sensor table's lock
    std::string l = "{sensor=\"";
    esc(l, lb.customId);   l += '"';
    l += ",radio_id=\""; l += lb.radio; l += '"';
    l += ",model=\""; esc(l, r.model ? r.model : ""); l += '"';
    l += ",name=\"";  esc(l, lb.displayName);                l += '"';
    if (r.channel) { l += ",channel=\""; l += std::to_string(r.channel); l += '"'; }
    l += '}';
    return l;
}

// ---- the values: one metric family per quantity (and unit), labels sensor / value / source ----
// uwn_<quantity>_<unit>{sensor="garten",value="temp",source="radio"} (counters: ..._total). Collected first, written family by
// family so that every family has exactly one HELP / TYPE header.
// The collection (64 sensors: hundreds of small strings) lives in PSRAM (psram_alloc.h), not in the internal RAM TLS and Wi-Fi need.
struct Sample { PsramString labels; double v; };
struct Family { PsramString name, help; bool counter; std::vector<Sample, PsramAlloc<Sample>> samples; };

const char* unitWord(const char* unit)
{
    static const struct { const char* unit; const char* word; } W[] = {
        { "\xC2\xB0" "C", "celsius" }, { "%", "percent" }, { "hPa", "hpa" }, { "V", "volts" }, { "A", "amperes" }, { "W", "watts" },
        { "ppm", "ppm" }, { "\xC2\xB5g/m\xC2\xB3", "ugm3" }, { "lx", "lux" }, { "m/s", "mps" }, { "m", "meters" },
        { "g/m\xC2\xB3", "gm3" }, { "kPa", "kpa" }, { "mm", "mm" }, { "mm/h", "mm_per_hour" } };
    for (const auto& w : W) if (!strcmp(unit, w.unit)) return w.word;
    return "";
}

class Values {
public:
    void add(uint8_t quantity, bool counter, const char* sensor, const char* key, const char* source, double v, const char* view = nullptr)
    {
        if (quantity >= VQ_COUNT) quantity = VQ_NUMBER;
        const VpQuantityInfo& qi = VP_QUANTITIES[quantity];
        const char* uw = unitWord(qi.unit);
        PsramString name = "uwn_";
        name += qi.key;
        if (uw[0] && strcmp(uw, qi.key)) { name += '_'; name += uw; }
        if (counter) name += "_total";
        auto it = idx_.find(name);
        if (it == idx_.end()) {
            Family f;
            f.name = name; f.counter = counter;
            f.help = "Values of the quantity ";
            f.help += qi.key;
            if (qi.unit[0]) { f.help += " ("; f.help += qi.unit; f.help += ')'; }
            f.help += ", by sensor and value.";
            fam_.push_back(f);
            it = idx_.emplace(name, fam_.size() - 1).first;
        }
        PsramString l = "{sensor=\"";
        esc(l, sensor); l += "\",value=\""; esc(l, key); l += "\",source=\""; l += source; l += '"';
        if (view && view[0]) { l += ",view=\""; esc(l, view); l += '"'; }   // a selected view of the value (view_meta.h): a gauge of the result's quantity
        l += '}';
        fam_[it->second].samples.push_back({ l, v });
    }
    void write(std::string& out) const
    {
        for (const Family& f : fam_) {
            out += "# HELP "; out.append(f.name.data(), f.name.size()); out += ' '; out.append(f.help.data(), f.help.size()); out += '\n';
            out += "# TYPE "; out.append(f.name.data(), f.name.size()); out += f.counter ? " counter\n" : " gauge\n";
            for (const Sample& s : f.samples) { out.append(f.name.data(), f.name.size()); out.append(s.labels.data(), s.labels.size()); out += ' '; num(out, s.v); out += '\n'; }
        }
    }
private:
    std::vector<Family, PsramAlloc<Family>> fam_;
    std::map<PsramString, size_t, std::less<PsramString>, PsramAlloc<std::pair<const PsramString, size_t>>> idx_;
};

// The kind of source of a table sensor: its table ID decides (network 0xE1.., computed 0xE2.., board entries, else radio).
const char* sourceOfId(uint32_t id, bool board)
{
    if (board) return "board";
    if ((id & 0xFF000000UL) == 0xE1000000UL) return "network";
    if ((id & 0xFF000000UL) == 0xE2000000UL) return "computed";
    return "radio";
}

// One metric family across all tracked wireless sensors (status values: not selectable): HELP / TYPE once, then a sample for every
// used sensor (a copy of its entry, rf_table.h) for which have(r) is true (value val(r)). The family is omitted entirely when no
// sensor has it.
template <class Have, class Val>
void rfMetric(std::string& out, const char* name, const char* help, const char* type, Have have, Val val)
{
    bool header = false;
    rfForEach([&](int, const RfSensorReading& r) {
        if (!have(r) || !outRxAllows(obMask(OB_METRICS), rfLabelOf(r.id).mine())) return;
        if (!header) {
            out += "# HELP "; out += name; out += ' '; out += help; out += '\n';
            out += "# TYPE "; out += name; out += ' '; out += type; out += '\n';
            header = true;
        }
        out += name; out += rfLabels(r); out += ' '; num(out, val(r)); out += '\n';
    });
}

} // namespace

void buildMetrics(std::string& out, int wifiRssiDbm, bool wifiConnected)
{
    const StationSnap stn = stSnap();
    out.clear();
    out.reserve(4096);

    // ---- system ----
    gauge(out, "uwn_up", "1 while the node is serving metrics.", 1);
    out += "# HELP uwn_build_info The firmware version (value 1).\n# TYPE uwn_build_info gauge\nuwn_build_info{version=\"";
    esc(out, FIRMWARE_VERSION); out += "\"} 1\n";
    gauge(out, "uwn_uptime_seconds", "Uptime in seconds.", (double)(esp_timer_get_time() / 1000000LL));
    gauge(out, "uwn_heap_free_bytes", "Free internal heap, bytes.", (double)hostOrDeviceFreeHeap(0));
    gauge(out, "uwn_heap_min_bytes", "Lowest free internal heap seen, bytes.", (double)hostOrDeviceFreeHeap(1));
    if (wifiConnected) gauge(out, "uwn_wifi_rssi_dbm", "Wi-Fi signal strength, dBm.", (double)wifiRssiDbm);

    Values values;
    // ---- the station's rows (out_names.h: today's gauges are the preset; any other row the entries decided on) ----
    for (int i = 0; i < SK_COUNT; i++) {
        const CompStationValue& row = COMP_STATION[i];
        if (row.type == STY_TEXT || row.type == STY_TIME) continue;
        if (!vmOutOn(VM_STATION, row.key, OB_METRICS)) continue;
        float v;
        if (!stationRowNumber(stn, i, v)) continue;
        char base[24];
        const ViewId view = stRowView(i, base);   // value="rain",view="today": a named row is a view of its base row
        values.add(row.quantity, false, COMP_STATION_NAME, base, "station", v, view != VW_NONE ? viewName(view) : nullptr);
    }
    // ---- per wireless sensor ----
    if (rfTableOn()) {
        rfForEach([&](int, const RfSensorReading& r) {
            if (!rfSensorFresh(r)) return;
            const RfLabel lb = rfLabelOf(r.id);
            // a ★ sensor's value is read through the one reader (vrdRead: the entry's own freshness per key); only a sensor that is merely received
            // (the Received sensors switch) is read from its copy here
            if (!outRxAllows(obMask(OB_METRICS), lb.mine())) return;
            const char* src = sourceOfId(r.id, false);
            for (int k = 0; k < VK_COUNT; k++) {
                const RfKey& rk = RF_KEYS[k];
                if (!onName(OB_METRICS, OCL_RADIO, rk.key)) continue;   // not a metric of today's output
                double v;
                float f; uint32_t age;
                bool fresh;
                if (lb.mine()) {
                    if (!vmOutOn(lb.internalId, rk.key, OB_METRICS) || !vrdRead(r.id, rk.key, f, age)) continue;
                    v = (double)f;
                } else {
                    if (!vrdPeek(r.id, rk.key, f, fresh)) continue;   // a merely received sensor's last value (as the rfSensors[] list)
                    v = (double)f;
                }
                const uint8_t q = lb.mine() ? vmQuantity(lb.internalId, rk.key) : rk.quantity;
                values.add(q, rk.kind == VKIND_COUNTER, lb.customId, rk.key, src, v);
            }
        });
    }
    // ---- the values the entries decided on that today's output has no name for (generic part) ----
    {
        OutList list(obMask(OB_METRICS));
        for (int k = 0; k < list.n; k++) {
            const OutValue& o = list.v[k];
            if (!o.has) continue;
            const OutClass cl = vmClassOf(o.internalId, o.key);
            if (o.view == VW_NONE && onName(OB_METRICS, cl, o.key)) continue;   // a named value: written above
            if (o.station && o.view == VW_NONE && compStationFind(o.key)) continue;   // a station row: written by the station loop above
            bool board = false; uint32_t id = 0;
            if (!o.station) { LogicalSensor ls; if (lsGetByInternalId(o.internalId, ls)) { board = lsIsBoard(ls); id = ls.sourceId; } }
            values.add(o.quantity, false, o.sensor, o.key, o.station ? "station" : sourceOfId(id, board), o.v, o.view != VW_NONE ? viewName((ViewId)o.view) : nullptr);
        }
    }
    values.write(out);

    // ---- per wireless sensor: status (labels sensor, radio_id, model, name, channel) ----
    if (!rfTableOn()) return;
    rfMetric(out, "uwn_rf_up", "1 while the wireless sensor is received, 0 when it is silent (no packet within its freshness window).", "gauge",
             [](const RfSensorReading&){ return true; }, [](const RfSensorReading& r){ return rfSensorFresh(r) ? 1.0 : 0.0; });
    rfMetric(out, "uwn_rf_age_seconds", "Seconds since the last packet of the wireless sensor.", "gauge",
             [](const RfSensorReading&){ return true; }, [](const RfSensorReading& r){ return (double)rfAgeSec(r, millis()); });
    rfMetric(out, "uwn_rf_rssi_dbm", "Last signal strength per wireless sensor, dBm.", "gauge",
             [](const RfSensorReading&){ return true; }, [](const RfSensorReading& r){ return (double)r.rssi; });
    rfMetric(out, "uwn_rf_packets_total", "Packets received per wireless sensor since start.", "counter",
             [](const RfSensorReading&){ return true; }, [](const RfSensorReading& r){ return (double)r.packets; });
    rfMetric(out, "uwn_rf_battery_ok", "1 if the wireless sensor battery is ok, 0 if low.", "gauge",
             [](const RfSensorReading&){ return true; }, [](const RfSensorReading& r){ return r.batteryOk ? 1.0 : 0.0; });
    rfMetric(out, "uwn_rf_battery_level", "Battery level 0-5 (bars) of wireless sensors that report one (WH55, air quality sensors).", "gauge",
             [](const RfSensorReading& r){ return r.batteryLevel != 0xFF; }, [](const RfSensorReading& r){ return (double)r.batteryLevel; });
    rfMetric(out, "uwn_rf_heat_count", "Heater-on count per wireless sensor (LDS01, 8-bit, wraps).", "gauge",
             [](const RfSensorReading& r){ return r.hasHeatCount && rfSensorFresh(r); }, [](const RfSensorReading& r){ return (double)r.heatCount; });
    rfMetric(out, "uwn_rf_leak", "1 if the leak sensor detects water, else 0.", "gauge",
             [](const RfSensorReading& r){ return r.hasLeak && rfSensorFresh(r); }, [](const RfSensorReading& r){ return r.leak ? 1.0 : 0.0; });
}
