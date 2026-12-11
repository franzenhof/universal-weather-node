// The selection of the telemetry outputs (src/out_filter.cpp, step 4c-2 K12): the preset leaves the document alone, a decision
// takes the named field out, an output keeps what any of its bits wants (MQTT + Home Assistant), the REST document is not touched.
#include "Arduino.h"
#include "ls_host.h"
#include "board_table.h"
#include "value_meta.h"
#include "out_filter.h"
#include "value_pool.h"
#include "globals.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

static std::string show(const JsonDocument& d) { std::string s; serializeJson(d, s); return s; }

static void build(JsonDocument& d, const char* iid)
{
    d.clear();
    d["temp"] = 12.5; d["tempUnit"] = "C"; d["humidityPct"] = 61;
    d["windSpeed"] = 3.5; d["windGust"] = 7.1; d["windDirDeg"] = 180; d["windUnit"] = "m/s";
    d["rain"] = 0; d["rainSinceStart"] = 1.5; d["rainUnit"] = "mm"; d["rainRate"] = 0; d["rainRateUnit"] = "mm/h";
    d["rainYear"] = 400;
    d["warnings"]["frost"] = false; d["warnings"]["fog"] = false; d["warnings"]["sultry"] = false;
    JsonArray rf = d["rfSensors"].to<JsonArray>();
    JsonObject a = rf.add<JsonObject>();
    a["id"] = "300000AA"; a["internalId"] = iid; a["temp"] = 4.2; a["humidityPct"] = 81; a["lightLux"] = 31000; a["rssi"] = -72;
    JsonObject b = rf.add<JsonObject>();   // received only
    b["id"] = "900181A2"; b["temp"] = -3.5; b["lightLux"] = 5;
}

int main()
{
    lsTestTable() = LogicalSensorTable();
    int e = lsAdd(lsTestTable(), 0x300000AA, "Mast", [] { return 0x200001u; });
    assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "mast"));
    const std::string iid = lsTestTable().s[e].internalId;
    vmTestTable() = ValueMetaTable();

    JsonDocument d, ref;
    build(ref, iid.c_str());
    build(d, iid.c_str());
    outFilterTelemetry(d, obMask(OB_MQTT));
    assert(show(d) == show(ref));                                           // the preset: nothing removed
    outFilterTelemetry(d, obMask(OB_LOXONE) | obMask(OB_MQTT) | obMask(OB_HA));
    assert(show(d) == show(ref));

    // MQTT: no temperature, no frost warning, no gust; Home Assistant still wants the temperature
    assert(vmSetOutBit(vmTestTable(), VM_STATION, "temp", OB_MQTT, false) && vmSetOutBit(vmTestTable(), VM_STATION, "warn_frost", OB_MQTT, false));
    assert(vmSetOutBit(vmTestTable(), VM_STATION, "gust", OB_MQTT, false) && vmSetOutBit(vmTestTable(), VM_STATION, "gust", OB_HA, false));
    outFilterTelemetry(d, obMask(OB_MQTT));
    assert(d["temp"].isNull() && d["tempUnit"].isNull() && !d["humidityPct"].isNull() && d["windGust"].isNull() && !d["windSpeed"].isNull() && !d["windUnit"].isNull());
    assert(d["warnings"]["frost"].isNull() && !d["warnings"]["fog"].isNull());
    build(d, iid.c_str());
    outFilterTelemetry(d, obMask(OB_MQTT) | obMask(OB_HA));                 // the Home Assistant entity of the temperature reads this document too
    assert(!d["temp"].isNull() && d["windGust"].isNull());
    // the REST document is built whole and never filtered: the caller simply does not call the filter

    // Loxone has its own selection; a row off everywhere takes its unit with it
    build(d, iid.c_str());
    assert(vmSetOutBit(vmTestTable(), VM_STATION, "rain.delta", OB_LOXONE, false) && vmSetOutBit(vmTestTable(), VM_STATION, "rain", OB_LOXONE, false));
    outFilterTelemetry(d, obMask(OB_LOXONE));
    assert(d["rain"].isNull() && d["rainSinceStart"].isNull() && d["rainUnit"].isNull() && !d["rainRateUnit"].isNull() && !d["temp"].isNull());
    assert(vmSetOutBit(vmTestTable(), VM_STATION, "warn_frost", OB_LOXONE, false) && vmSetOutBit(vmTestTable(), VM_STATION, "warn_fog", OB_LOXONE, false) &&
           vmSetOutBit(vmTestTable(), VM_STATION, "warn_sultry", OB_LOXONE, false));
    build(d, iid.c_str());
    outFilterTelemetry(d, obMask(OB_LOXONE));
    assert(d["warnings"].isNull());                                          // the last of the group removes the object

    // a sensor's fixed keys, by its internal ID; the received-only one is not touched
    build(d, iid.c_str());
    assert(vmSetOutBit(vmTestTable(), iid.c_str(), "lux", OB_MQTT, false) && vmSetOutBit(vmTestTable(), iid.c_str(), "hum", OB_MQTT, false));
    outFilterTelemetry(d, obMask(OB_MQTT));
    JsonArray rf = d["rfSensors"];
    assert(rf[0]["lightLux"].isNull() && rf[0]["humidityPct"].isNull() && !rf[0]["temp"].isNull() && !rf[0]["rssi"].isNull());
    assert(!rf[1]["lightLux"].isNull() && !rf[1]["temp"].isNull());
    // a field not named stays whatever the table says (status rows, ids)
    assert(!rf[0]["id"].isNull());
    // the same on one object (the topic <prefix>/rf/<custom ID>)
    JsonDocument one;
    build(one, iid.c_str());
    JsonObject o = one["rfSensors"][0];
    outFilterRfObject(o, obMask(OB_MQTT));
    assert(o["lightLux"].isNull() && !o["temp"].isNull());
    outFilterRfObject(o, obMask(OB_MQTT) | obMask(OB_HA));                  // HA's light entity wants it, but it is gone already

    // the generic part: what the entries decided ON, per output; a station row is sensor "station"
    vmTestTable() = ValueMetaTable();
    vpClearAll();
    hostNow = 2000;
    vpPut(0x300000AA, "wetness", 31.5f, 1000);
    assert(vmSetOutBit(vmTestTable(), iid.c_str(), "wetness", OB_LOXONE, true) && vmSetOutBit(vmTestTable(), iid.c_str(), "wetness", OB_HA, true));
    JsonDocument g;
    outAddValues(g, obMask(OB_MQTT));
    assert(g["values"].isNull());                                            // MQTT did not select it
    outAddValues(g, obMask(OB_LOXONE));
    assert(g["values"]["mast"]["wetness"] == 31.5f);
    g.clear();
    outAddValues(g, obMask(OB_MQTT) | obMask(OB_HA));                        // Home Assistant's entities read the MQTT document
    assert(g["values"]["mast"]["wetness"] == 31.5f);
    puts("out filter ok");
    return 0;
}
