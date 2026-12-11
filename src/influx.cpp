#include "influx.h"
#include "net_sensor.h"
#include "value_out.h"
#include "value_meta.h"
#include <memory>
#include <new>
#include "globals.h"
#include "config.h"
#include "sensors.h"
#include "sources.h"
#include "station_table.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "value_read.h"
#include "out_names.h"
#include "rf_names.h"
#include "board_io.h"
#include <esp_timer.h>
#include <cmath>
#include <cstdio>

// api_info.cpp (weak); the host test overrides it. 0 = free heap, 1 = min ever.
size_t hostOrDeviceFreeHeap(int what);

namespace {

// A line-protocol field value: integers without a decimal point, otherwise up
// to three decimals. All fields are written as floats (no "i" suffix) so a
// value that is whole in one write and fractional in the next keeps one type.
void num(std::string& out, double v)
{
    char b[32];
    if (v == (double)(long long)v && std::fabs(v) < 1e15) snprintf(b, sizeof b, "%lld", (long long)v);
    else snprintf(b, sizeof b, "%.3f", v);
    out += b;
}

// Escape a tag key / value: space, comma, equals and the backslash itself get a
// backslash (a trailing one would otherwise escape the separator after it);
// control characters are dropped (a newline would end the line).
void escTag(std::string& out, const char* s)
{
    for (; s && *s; s++) {
        const char c = *s;
        if ((unsigned char)c < 0x20 || c == 0x7F) continue;
        if (c == ' ' || c == ',' || c == '=' || c == '\\') out += '\\';
        out += c;
    }
}

// The measurement name: comma and space escaped (an equals sign is allowed there).
std::string escMeasurement(const char* s)
{
    std::string out;
    for (; s && *s; s++) {
        const char c = *s;
        if ((unsigned char)c < 0x20 || c == 0x7F) continue;
        if (c == ' ' || c == ',' || c == '\\') out += '\\';
        out += c;
    }
    return out;
}

// Append ",key=" escaped value, but only when the value is non-empty (Influx
// forbids empty tag values).
void tag(std::string& out, const char* key, const char* val)
{
    if (!val || !val[0]) return;
    out += ','; out += key; out += '='; escTag(out, val);
}

// A field, prefixed with ',' unless it is the first in the line. NaN / Inf are
// left out: writing them as 0 would store a wrong reading.
void field(std::string& out, bool& first, const char* key, double v)
{
    if (std::isnan(v) || std::isinf(v)) return;
    out += first ? ' ' : ',';
    first = false;
    out += key; out += '='; num(out, v);
}

// The field order of the lines is a wire format (a dashboard or a query may rely on it), so it is its own table: the station's rows
// of the main line, and the fixed keys of a ★ / received sensor's _rf line (RFX_*: the two diagnostic fields that are no key).
const int8_t INFLUX_MAIN[] = { SK_TEMP, SK_HUM, SK_PRESS, SK_QNH, SK_WIND, SK_GUST, SK_DIR, SK_RAIN_RATE, SK_RAIN_TOTAL, SK_UV, SK_LUX };
constexpr int8_t RFX_HEAT = -1, RFX_LEAK = -2;
const int8_t INFLUX_RF[] = { VK_TEMP, VK_HUM, VK_WIND, VK_GUST, VK_DIR, VK_RAIN, VK_UV, VK_LUX, VK_PRESS, VK_MOIST, VK_EC, VK_LEAF, VK_DIST,
                             RFX_HEAT, VK_STRIKES, VK_LIGHTNING_KM, VK_PM25, VK_PM10, VK_CO2, RFX_LEAK, VK_BATTV };

// The station row's value for the line, false = the row has none now (the validity rules of the station table: humidity needs the
// temperature source, wind its cycle, rain its source).
bool stInfluxValid(const StationSnap& s, int row, double& v)
{
    switch (row) {
        case SK_TEMP:       v = s.tempC;                     return s.tempValid;
        case SK_HUM:        v = s.humidity;                  return s.tempValid && s.humValid;
        case SK_PRESS:      v = s.pressAbsHpa;               return s.pressValid;
        case SK_QNH:        v = s.pressSeaHpa;               return s.pressValid;
        case SK_WIND:       v = s.base.windSpeedMs;          return s.windOk();
        case SK_GUST:       v = s.base.windGustMs;           return s.windOk();
        case SK_DIR:        v = s.base.windDirDeg;           return s.windOk();
        case SK_RAIN_RATE:  v = s.base.rainRateMmH;          return srcActive(SV_RAIN);
        case SK_RAIN_TOTAL: v = s.rainTotalMm;               return srcActive(SV_RAIN);   // running total since the start (like the _rf lines' counter)
        case SK_UV:         v = s.uvIndex;                   return s.uvIndexValid;
        case SK_LUX:        v = s.lightLux;                  return s.lightValid;
        default:            return false;
    }
}

} // namespace

std::string influxAuthHeader(const char* token)
{
    std::string t = token ? token : "";
    while (!t.empty() && t.front() == ' ') t.erase(0, 1);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    if (t.empty() || t.find(' ') != std::string::npos) return t;
    return "Token " + t;
}

void buildInfluxLineProtocol(std::string& out, int64_t epochSec, int rssiDbm, bool wifiConnected, const char* measurement)
{
    const StationSnap stn = stSnap();
    out.clear();
    out.reserve(2048);
    const std::string meas = escMeasurement(measurement && measurement[0] ? measurement : "weather");
    char ts[24];
    snprintf(ts, sizeof ts, " %lld\n", (long long)epochSec * 1000000000LL);   // nanoseconds

    // ---- main line: measurement + host tag + the selected weather + system values ----
    {
        std::string line = meas;
        tag(line, "host", gCfg.deviceName);
        bool first = true;
        // the station's rows by their Influx names (out_names.h), in the line's own order; selected = today's fields unless an entry decided otherwise
        for (const int8_t row : INFLUX_MAIN) {
            const char* key = COMP_STATION[row].key;
            double v;
            if (stInfluxValid(stn, row, v) && vmOutOn(VM_STATION, key, OB_INFLUX)) field(line, first, onName(OB_INFLUX, OCL_STATION, key), v);
        }
        field(line, first, "uptime", (double)(esp_timer_get_time() / 1000000LL));
        field(line, first, "heap_free", (double)hostOrDeviceFreeHeap(0));
        if (wifiConnected) field(line, first, "rssi", (double)rssiDbm);
        if (!first) { out += line; out += ts; }   // at least one field: skip an empty line
    }

    // ---- one line per sensor with selected values (value_out.h): <meas>_values,sensor=h48innen temp=23.6,hum=33 ----
    {
        OutList list(obMask(OB_INFLUX));
        const OutValue* vals = list.v;
        const int nv = list.n;
        const std::string vMeas = meas + "_values";
        for (int k = 0; k < nv; k++) {
            if (!vals[k].has) continue;
            bool seen = false;                                    // the sensor's line was written with its first value
            for (int j = 0; j < k && !seen; j++) seen = !strcmp(vals[j].internalId, vals[k].internalId) && vals[j].view == vals[k].view && vals[j].has;
            if (seen) continue;
            std::string line = vMeas;
            tag(line, "sensor", vals[k].sensor);
            tag(line, "host", gCfg.deviceName);
            if (vals[k].view != VW_NONE) tag(line, "view", viewName((ViewId)vals[k].view));   // a view's values: one line per (sensor, view)
            bool first = true;
            for (int j = k; j < nv; j++)
                if (vals[j].has && !strcmp(vals[j].internalId, vals[k].internalId) && vals[j].view == vals[k].view) field(line, first, vals[j].key, vals[j].v);
            if (!first) { out += line; out += ts; }
        }
    }

    // ---- one line per wireless sensor ----
    if (!rfTableOn()) return;
    const std::string rfMeas = meas + "_rf";
    rfForEach([&](int, const RfSensorReading& r) {
        if (!rfSensorFresh(r)) return;   // silent: no line (old values would get today's timestamp)
        std::string line = rfMeas;
        // A5c D7: a ★ sensor by its custom ID (stays across a battery change; a new
        // name starts a new series under `name` - group by `sensor`), a
        // received-only one by its radio ID
        const RfLabel l = rfLabelOf(r.id);
        if (!outRxAllows(obMask(OB_INFLUX), l.mine())) return;
        tag(line, "sensor", l.customId);
        tag(line, "radio_id", l.radio);
        tag(line, "host", gCfg.deviceName);
        if (r.model) tag(line, "model", r.model);
        tag(line, "name", l.displayName);   // only if set
        if (r.channel) { char ch[4]; snprintf(ch, sizeof ch, "%u", r.channel); tag(line, "channel", ch); }
        bool first = true;
        field(line, first, "rssi", r.rssi);
        field(line, first, "packets", (double)r.packets);
        field(line, first, "battery_ok", r.batteryOk ? 1 : 0);
        // a ★ sensor's fixed keys by their Influx names, in the line's own order: selected = today's fields unless an entry decided otherwise
        for (const int8_t k : INFLUX_RF) {
            if (k == RFX_HEAT)  { if (r.hasHeatCount) field(line, first, "heat_count", r.heatCount); continue; }   // diagnostics: no entry, always written
            if (k == RFX_LEAK)  { if (r.hasLeak) field(line, first, "leak", r.leak ? 1 : 0); continue; }
            const RfKey& rk = RF_KEYS[k];
            const char* name = onName(OB_INFLUX, OCL_RADIO, rk.key);
            if (!name) continue;
            if (l.mine() && !vmOutOn(l.internalId, rk.key, OB_INFLUX)) continue;
            float v; uint32_t age;
            bool fresh;
            if (k == VK_LIGHTNING_KM) {   // a distance of 0 (none seen) is written, as before: the strike counter's packet says the sensor reports one
                if (!vrdPeek(r.id, RF_KEYS[VK_STRIKES].key, v, fresh)) continue;
                if (!vrdPeek(r.id, rk.key, v, fresh)) v = 0.0f;
                field(line, first, name, (double)v);
                continue;
            }
            // a ★ sensor's value only while fresh (vrdRead), a merely received sensor's last one (as the rfSensors[] list)
            if (l.mine() ? vrdRead(r.id, rk.key, v, age) : vrdPeek(r.id, rk.key, v, fresh)) field(line, first, name, (double)v);
        }
        out += line; out += ts;
    });
}
