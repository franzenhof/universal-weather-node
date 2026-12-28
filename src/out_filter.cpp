#include "out_filter.h"
#include "station_table.h"
#include "value_meta.h"
#include "value_read.h"
#include "value_out.h"
#include "globals.h"
#include <string.h>
#include <string>

namespace {
// At least one of the outputs in bits has the value on.
bool wanted(const ValueMetaTable& t, const char* iid, const char* key, uint16_t bits)
{
    for (int b = 0; b < OB_COUNT; b++)
        if ((bits & (1u << b)) && vmOutOnIn(t, iid, key, (OutBit)b)) return true;
    return false;
}

void removeNamed(JsonDocument& doc, const char* name)
{
    const char* dot = strchr(name, '.');
    if (!dot) { doc.remove(name); return; }
    char parent[24];
    const size_t l = (size_t)(dot - name) < sizeof(parent) ? (size_t)(dot - name) : sizeof(parent) - 1;
    memcpy(parent, name, l); parent[l] = '\0';
    JsonObject p = doc[parent];
    if (p.isNull()) return;
    p.remove(dot + 1);
    if (p.size() == 0) doc.remove(parent);
}

// A unit field that belongs to a group of values: gone with the last of them.
struct UnitGroup { const char* unit; const char* fields[4]; };
const UnitGroup UNITS[] = {
    { "tempUnit",      { "temp", nullptr } },
    { "windUnit",      { "windSpeed", "windGust", "windSpeed10min", "windGust10min" } },
    { "rainUnit",      { "rain", "rainSinceStart", nullptr } },
    { "rainRateUnit",  { "rainRate", nullptr } },
    { "pressureUnit",  { "pressureAbs", "pressureQnh", nullptr } },
    { "uvIndexUnit",   { "uvIndex", nullptr } },
    { "vpdUnit",       { "vpd", nullptr } },
    { "cloudBaseUnit", { "cloudBase", nullptr } },
    { "windRunUnit",   { "windRunToday", nullptr } },
    { "absHumidityUnit", { "absHumidity", nullptr } },
    { "et0RateUnit",   { "et0Rate", nullptr } },
    { "et0Unit",       { "et0Today", nullptr } },
};
}

void outFilterRfObject(JsonObject o, uint16_t bits)
{
    const char* iid = o["internalId"] | "";
    if (!iid[0]) return;
    vmWithTable([&](const ValueMetaTable& t) {
        for (int i = 0; i < VK_COUNT; i++) {
            const char* name = onName(OB_MQTT, OCL_RADIO, RF_KEYS[i].key);
            if (name && !o[name].isNull() && !wanted(t, iid, RF_KEYS[i].key, bits)) o.remove(name);
        }
    });
}

void outFilterTelemetry(JsonDocument& doc, uint16_t bits)
{
    vmWithTable([&](const ValueMetaTable& t) {
        for (int i = 0; i < SK_COUNT; i++) {
            const char* name = onName(OB_MQTT, OCL_STATION, COMP_STATION[i].key);
            if (name && !wanted(t, VM_STATION, COMP_STATION[i].key, bits)) removeNamed(doc, name);
        }
    });
    for (const UnitGroup& g : UNITS) {
        if (doc[g.unit].isNull()) continue;
        bool any = false;
        for (const char* f : g.fields) if (f && !doc[f].isNull()) any = true;
        if (!any) doc.remove(g.unit);
    }
    JsonArray rf = doc["rfSensors"];
    if (!outRxAllows(bits, false)) {   // the sensors that are only received (no internal ID) are not part of these outputs
        for (size_t i = rf.size(); i-- > 0;) if (rf[i]["internalId"].isNull()) rf.remove(i);
        if (rf.size() == 0) doc.remove("rfSensors");
    }
    for (JsonObject o : rf) outFilterRfObject(o, bits);
}

void outAddValues(JsonDocument& doc, uint16_t bits)
{
    OutList list(bits);
    JsonObject values, views;
    for (int k = 0; k < list.n; k++) {
        const OutValue& o = list.v[k];
        if (!o.has) continue;
        // the names are copied into the document (a const char[] would be kept by pointer, and the list is gone afterwards)
        const std::string sensor(o.sensor), key(o.key);
        if (o.view != VW_NONE) {   // views{"<custom ID>":{"<key>":{"<view>":v}}}: no dotted keys, values{} keeps its shape
            if (views.isNull()) views = doc["views"].to<JsonObject>();
            JsonObject s = views[sensor].is<JsonObject>() ? views[sensor].as<JsonObject>() : views[sensor].to<JsonObject>();
            JsonObject kv = s[key].is<JsonObject>() ? s[key].as<JsonObject>() : s[key].to<JsonObject>();
            kv[std::string(viewName((ViewId)o.view))] = outShown(o, gCfg);
            continue;
        }
        if (values.isNull()) values = doc["values"].to<JsonObject>();
        JsonObject s = values[sensor].is<JsonObject>() ? values[sensor].as<JsonObject>() : values[sensor].to<JsonObject>();
        s[key] = outShown(o, gCfg);   // in the device units, like the station fields (4.1.1)
    }
}
