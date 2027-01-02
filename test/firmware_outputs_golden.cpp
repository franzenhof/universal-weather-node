// Golden output of the free outputs (docs/design/inputs-values-outputs.md, step 4c-2 K10 - K17): for a few fixture configurations every
// message the outputs send - Home Assistant discovery of the node's device (ha_discovery.h), of the ★ wireless sensors (ha_rf.h) and of the
// selected values (value_ha.h), MQTT <prefix>/data, <prefix>/rf/<id>, the one-topic-per-value option, the InfluxDB lines, the Loxone lines,
// /metrics and /api/data - byte for byte. Captured from the code before the outputs were folded onto one path (4c-2/16); the fold must
// leave them identical with the preset. UPDATE_GOLDEN=1 rewrites test/fixtures/outputs_golden/*.txt (a deliberate output change only).
#include "Arduino.h"
#include "globals.h"
#include "ls_host.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "board_table.h"
#include "sources.h"
#include "value_read.h"
#include "value_out.h"
#include "value_meta.h"
#include "view_meta.h"
#include "view_state.h"
#include "value_pool.h"
#include "value_ha.h"
#include "net_sensor.h"
#include "metrics.h"
#include "influx.h"
#include "json_payload.h"
#include "loxone.h"
#include "station_table.h"
#include "out_filter.h"
#include "ha_rf.h"
#include "ha_discovery.h"
#include "ha_entities.h"
#include "ha_announced.h"
#include "ha_groups.h"
#include "alarms.h"
#include "computed.h"
#include "sensors.h"
#include "heltec_board.h"
#include "board_io.h"
#include <DallasTemperature.h>
#if __has_include("generated_version.h")
#include "generated_version.h"
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// what the modules want from the device
bool astroSunNow(double&, int64_t&, int64_t&, int8_t&, int64_t&) { return false; }
void localTimeOf(time_t, struct tm&) {}
bool localTimeNow(struct tm&) { return false; }
bool epochNow(int64_t&) { return false; }
size_t hostOrDeviceFreeHeap(int what) { return what == 1 ? 90000 : 123456; }
static bool hostAstro = false;
bool astroLocation(double& lat, double& lon) { lat = 50.2; lon = 10.1; return hostAstro; }
static uint8_t hostHaSeen = 0;
uint8_t loadHaGroupsSeen() { return hostHaSeen; }
void saveHaGroupsSeen(uint8_t s) { hostHaSeen = s; }
static bool hostSeriesDone = false;
bool haLegacySeriesDone() { return hostSeriesDone; }
void haLegacySeriesMarkDone() { hostSeriesDone = true; }
static std::string hostHaRfIds;
void loadHaRfIds(char* out, size_t len) { snprintf(out, len, "%s", hostHaRfIds.c_str()); }
void saveHaRfIds(const char* ids) { hostHaRfIds = ids; }
static AlarmRule hostRules[ALARM_RULES];
void alarmsSnapshot(AlarmRule* r, AlarmState*) { for (int i = 0; i < ALARM_RULES; i++) r[i] = hostRules[i]; }
const char* alarmSrcKey(uint8_t) { return "temp"; }

// The engine of the views (view_state.cpp) is not part of this program: a view reads a number from the value's name and the view's id.
// Views of "rain_x" (a counter) read like a counter; "last" is an epoch; the 1-h average of "dew_garden" has no value (no window).
bool vwRead(uint32_t owner, const char* key, ViewId view, float& v, uint32_t& atMs)
{
    if (owner != 0xE1000001UL && owner != compSensorId(0)) return false;   // the ★ sensors' hour sums (rf_sensors_data.cpp) stay as in the other fixtures
    if (!strcmp(key, "dew_garden") && view == VW_AVG1H) return false;
    if (view == VW_LAST) v = 1700000000.0f;
    else v = (float)view * 1.25f + (!strcmp(key, "rain_x") ? 100.0f : 0.0f) + (float)(owner & 3);
    atMs = 1000;
    return true;
}

// What the node does with its stored keys (config.cpp on the device): the erase of the old keys is recorded here.

namespace {

const uint32_t WS90 = 0x300000AA, WH31 = 0x300007DD, PLANT = 0x300000EE, NET0 = 0xE1000001UL, ITPLUS = 0x17002A00UL | 0x100;
const uint32_t RX_ONLY = 0x900181A2;

// The messages of one step. Home Assistant reads retained configs in any order: the discovery sections are compared sorted by topic
// (stable: a topic published twice keeps its order), so the order of the code that announces them is free.
std::vector<std::pair<std::string, std::string>> sent;
bool capture(const char* topic, const char* payload, size_t len, bool retain, void*)
{
    sent.emplace_back(std::string(topic) + (retain ? " [r]" : ""), std::string(payload, len));
    return true;
}
std::string take(bool sorted)
{
    if (sorted) std::stable_sort(sent.begin(), sent.end(), [](const std::pair<std::string, std::string>& a, const std::pair<std::string, std::string>& b) { return a.first < b.first; });
    std::string o;
    for (const auto& m : sent) o += m.first + "\n" + m.second + "\n";
    sent.clear();
    return o;
}

void star(uint32_t id, const char* name, const char* cid)
{
    const int e = lsAdd(lsTestTable(), id, name, lsRandom);
    assert(e >= 0 && lsSetCustomId(lsTestTable(), e, cid));
}

std::string iidOf(uint32_t id)
{
    const int i = lsFindBySourceId(lsTestTable(), id);
    assert(i >= 0);
    return lsTestTable().s[i].internalId;
}

void reading(int slot, uint32_t id, const char* model, float rssi, uint32_t packets, bool batt, uint8_t proto, const RfValues& v)
{
    RfSensorReading& r = rfTestEntry(slot);
    r.used = true; r.id = id; r.model = model; r.rssi = rssi; r.packets = packets; r.batteryOk = batt; r.proto = proto;
    unsigned long gap;
    rfStoreValues(r, v, hostNow, gap);
}

void common()
{
    hostNow = 200000;
    gCfg = Config();
    gCfg.rfEn = 1;
    gCfg.deviceName[0] = '\0';
    strcpy(gCfg.deviceName, "garden-node");
    strcpy(gCfg.mqttTopic, "garden");
    vpClearAll();
    rfClearAll();
    lsTestTable() = LogicalSensorTable();
    vmTestTable() = ValueMetaTable();
    vwmReplace(ViewMetaTable());
    for (auto& r : hostRules) r = AlarmRule();
    hostHaRfIds.clear();
    haAnnResetForTest(true);   // a node that has not run this firmware yet: the old keys convert
    gI2c = I2cExtra();
    gBoard = BoardInfo();
    boardThPresent = boardPressPresent = boardLightPresent = false;
    bus1Count = 0;
}

void stationSnap(bool rich)
{
    static_cast<SrcValues&>(stTestSnap()) = SrcValues();
    stTestSnap().tempValid = true;  stTestSnap().tempC = 12.5f;
    stTestSnap().humValid = true;   stTestSnap().humidity = 61.0f;
    stTestSnap().pressValid = stTestSnap().qnhValid = true; stTestSnap().pressAbsHpa = 1013.2f; stTestSnap().pressSeaHpa = 1019.0f;
    if (rich) {
        stTestSnap().lightValid = true; stTestSnap().lightLux = 54000.0f;
        stTestSnap().uvIndexValid = true; stTestSnap().uvIndex = 3.0f;
    }
}

void on_(const char* iid, const char* key, OutBit b, bool v) { assert(vmSetOutBit(vmTestTable(), iid, key, b, v)); }
void on(uint32_t id, const char* key, OutBit b, bool v)
{
    const std::string iid = id ? iidOf(id) : std::string(VM_STATION);
    assert(vmSetOutBit(vmTestTable(), iid.c_str(), key, b, v));
}

// A: metric; board air sensor, sky / CO2 chips, LiPo; ★ WS90, WH31, plant sensor, IT+ thermo-hygro, a network sensor and a computed
// group; a sensor that is only received; generic values selected, some named ones deselected; an alarm rule; astro.
void setupA()
{
    common();
    boardThPresent = boardPressPresent = true;
    gCfg.lipoEn = 1;
    gCfg.updateCheckEn = true;
    hostAstro = true;
    hostHaSeen = HG_TEMP | HG_HUM | HG_WIND | HG_RAIN | HG_UV | HG_LIGHT | HG_PRESS;
    gI2c.skyOk = true; gI2c.skyC = -18.5f; gI2c.cloudPct = 12.0f;
    gI2c.co2Ok = true; gI2c.co2Ppm = 612.0f;
    star(WS90, "Mast", "mast");
    star(WH31, "Keller Nord", "keller");
    star(PLANT, nullptr, "pflanze");
    star(ITPLUS, nullptr, "h48aussen");
    star(NET0, "Wetter extern", "ext");
    star(compSensorId(0), nullptr, "garten");
    btEnsure(lsTestTable(), lsRandom);

    RfValues v;
    v.ok = RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT | RF_VAL_PRESS;
    v.tempC = 4.2f; v.humidity = 81; v.windAvgMs = 3.5f; v.windGustMs = 7.1f; v.windDirDeg = 180; v.rainTotalMm = 12.5f;
    v.uvIndex = 2.5f; v.lightLux = 31000.0f; v.pressureHpa = 1004.5f;
    rfTestEntry(0).hasSupercap = true; rfTestEntry(0).supercapV = 4.1f;   // the decoder's extra, stored with the packet (rfStoreValues publishes it)
    reading(0, WS90, "WS90", -72.0f, 125, true, RF_PROTO_FINEOFFSET, v);
    RfValues w; w.ok = RF_VAL_TEMP | RF_VAL_HUM; w.tempC = 21.3f; w.humidity = 55;
    reading(1, WH31, "WH31", -74.0f, 207, false, RF_PROTO_FINEOFFSET, w);
    rfTestEntry(1).channel = 7;
    RfValues x; x.ok = RF_VAL_TEMP; x.tempC = 17.0f;
    RfSensorReading& p = rfTestEntry(2);
    p.hasMoisture = true; p.moisturePct = 41; p.hasPm25 = true; p.pm25 = 7.5f; p.hasCo2 = true; p.co2Ppm = 640;
    p.hasLightning = true; p.lightningCount = 12; p.lightningKm = 9; p.batteryMv = 2950;
    reading(2, PLANT, "WH51", -80.0f, 9, true, RF_PROTO_FINEOFFSET, x);
    RfValues t; t.ok = RF_VAL_TEMP | RF_VAL_HUM; t.tempC = -2.4f; t.humidity = 88;
    reading(3, ITPLUS, nullptr, -85.0f, 400, true, RF_PROTO_ITPLUS17, t);
    RfValues y; y.ok = RF_VAL_TEMP; y.tempC = -3.5f;
    reading(4, RX_ONLY, "WS90", -90.0f, 3, true, RF_PROTO_FINEOFFSET, y);

    RfValues n; n.ok = RF_VAL_TEMP | RF_VAL_HUM; n.tempC = 11.0f; n.humidity = 70;
    NetExtra extra; extra.n = 1; strcpy(extra.e[0].key, "soil_moisture"); extra.e[0].v = 33.0f;
    assert(netApply(0, NET_MQTT, n, hostNow, nullptr, &extra));
    assert(vpPut(compSensorId(0), "dew_garden", 5.25f, hostNow) >= 0);
    // a board chip's value (the BME280 entry: what boardPublish() puts into the pool)
    uint32_t bmeId = 0;
    for (int i = 0; i < lsTestTable().count(); i++) if (lsIsBoard(lsTestTable().s[i])) { bmeId = lsTestTable().s[i].sourceId; break; }
    assert(bmeId && vpPut(bmeId, "temp", 19.75f, hostNow) >= 0);

    // the selection: generic values on, some named ones off
    for (OutBit b : { OB_MQTT, OB_HA, OB_INFLUX, OB_METRICS, OB_LOXONE }) {
        on(NET0, "soil_moisture", b, true);
        on(compSensorId(0), "dew_garden", b, true);
    }
    on(bmeId, "temp", OB_MQTT, true); on(bmeId, "temp", OB_INFLUX, true);
    on(0, "feels", OB_HA, false);
    on(0, "dew", OB_MQTT, false);
    on(0, "dew", OB_INFLUX, true);
    on(0, "solar", OB_METRICS, true);
    on(WS90, "uv", OB_HA, false);
    on(WS90, "lux", OB_INFLUX, false);
    on(PLANT, "pm25", OB_MQTT, false);
    on(WH31, "hum", OB_METRICS, false);

    AlarmRule& a = hostRules[0];
    a.src = AS_VALUE; a.enabled = 1; strcpy(a.name, "Frost");
    hostRules[2].src = AS_FROST; hostRules[2].enabled = 1;   // no name: the source's key

    stationSnap(true);
    hostNow += 5000;
}

// D: A plus the views selected per output (view_meta.h): sliding views of measurements, a counter's period views, age; one view without
// a number (HA keeps its entity), a view of a computed value, a counter value itself in Home Assistant (total_increasing).
void setupD()
{
    setupA();
    const std::string net = iidOf(NET0), cmp = iidOf(compSensorId(0));
    assert(vmSetKind(vmTestTable(), net.c_str(), "rain_x", VKIND_COUNTER) && vpPut(NET0, "rain_x", 42.5f, hostNow) >= 0);
    on(NET0, "rain_x", OB_HA, true);
    auto sel = [&](const std::string& iid, const char* key, ViewId v, std::initializer_list<OutBit> bits) {
        assert(vwmValid(iid.c_str(), key, v));
        for (OutBit b : bits) assert(vwmSetBit(iid.c_str(), key, v, b, true));
    };
    sel(net, "soil_moisture", VW_AVG1H, { OB_MQTT, OB_HA, OB_INFLUX, OB_METRICS, OB_LOXONE });
    sel(net, "soil_moisture", VW_MAX_TODAY, { OB_MQTT, OB_INFLUX });
    sel(net, "soil_moisture", VW_TREND3H, { OB_HA });
    sel(net, "soil_moisture", VW_AGE, { OB_HA, OB_METRICS });
    sel(net, "rain_x", VW_TODAY, { OB_MQTT, OB_HA, OB_METRICS });
    sel(net, "rain_x", VW_YESTERDAY, { OB_HA });
    sel(net, "rain_x", VW_LAST, { OB_HA, OB_MQTT });
    sel(net, "rain_x", VW_RATE, { OB_HA, OB_INFLUX, OB_LOXONE });
    sel(cmp, "dew_garden", VW_AVG1H, { OB_HA, OB_MQTT });   // no number: announced, not sent
    sel(cmp, "dew_garden", VW_MIN_TODAY, { OB_LOXONE, OB_METRICS });
    assert(!vwmValid(net.c_str(), "soil_moisture", VW_TODAY) && !vwmValid(net.c_str(), "rain_x", VW_MIN24H));   // not offered by the kind
}

// B: imperial, QFF, debug values; the V4 Full I/O block (UV input, 2nd wind, AUX, heater, fan + tacho, Victron), DS18B20 probes,
// an INA power monitor and an analog input; two ★ sensors; the outputs' "received sensors" switch off; an announced list of a
// previous build; the wireless groups not seen yet.
void setupB()
{
    common();
    gCfg.unitSystem = 1;
    gCfg.pressReduction = 1;
    gCfg.debugMode = 1;
    gCfg.lipoEn = 0;
    gCfg.windEn = 1; gCfg.rainEn = 1;
    gBoard.pcb = true; gBoard.pcbLight = false;
    gCfg.wind2Mode = 1; gCfg.heaterMode = 2; gCfg.fanMode = 1; gCfg.tachoEn = 1; gCfg.veDirectEn = 1;
    gIo.wind2Valid = true; gIo.wind2SpeedMs = 2.0f; gIo.wind2GustMs = 4.5f;
    gIo.heaterOn = true; gIo.heaterDuty = 40; gIo.fanOn = true; gIo.fanDuty = 100; gIo.fanRpm = 1234.0f;
    gIo.veValid = true; gIo.ve.battV = 12.8f; gIo.ve.battA = 1.5f; gIo.ve.pvW = 33.0f; gIo.ve.socPct = 87.0f;
    gCfg.outRxMask = 0;
    hostAstro = false;
    hostHaSeen = HG_TEMP;
    hostHaRfIds = "900181A2";
    gI2c.powerOk = true; gI2c.busV = 12.61f; gI2c.currentA = 0.512f; gI2c.powerW = 6.4f;
    strcpy(gCfg.ain[0], "Tank|%|0|0|5|100");
    gI2c.ainOk[0] = true; gI2c.ainV[0] = 2.5f; gI2c.ain[0] = 50.0f;
    bus1Count = 2; bus1Temps[0] = 18.25f; bus1Temps[1] = DEVICE_DISCONNECTED_C;
    star(WH31, nullptr, "keller");
    star(PLANT, "Beet", "beet");
    btEnsure(lsTestTable(), lsRandom);
    RfValues w; w.ok = RF_VAL_TEMP | RF_VAL_HUM; w.tempC = 21.3f; w.humidity = 55;
    reading(0, WH31, "WH31", -74.0f, 207, true, RF_PROTO_FINEOFFSET, w);
    RfValues x; x.ok = RF_VAL_TEMP | RF_VAL_RAIN; x.tempC = 17.0f; x.rainTotalMm = 3.3f;
    RfSensorReading& p = rfTestEntry(1);
    p.hasMoisture = true; p.moisturePct = 41;
    reading(1, PLANT, "WH51", -80.0f, 9, true, RF_PROTO_FINEOFFSET, x);
    RfValues y; y.ok = RF_VAL_TEMP; y.tempC = -3.5f;
    reading(2, RX_ONLY, "WS90", -90.0f, 3, true, RF_PROTO_FINEOFFSET, y);
    on(0, "vpd", OB_INFLUX, true);
    on(WH31, "temp", OB_HA, false);
    stationSnap(false);
    hostNow += 5000;
}

// C: one ★ sensor with every fixed key and the diagnostic fields set (field order and rounding of the rf JSON / InfluxDB _rf line),
// metric and imperial.
void setupC(bool imperial)
{
    common();
    gCfg.unitSystem = imperial ? 1 : 0;
    star(WS90, "Alles", "alles");
    RfValues v;
    v.ok = RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT | RF_VAL_PRESS;
    v.tempC = 4.267f; v.humidity = 81; v.windAvgMs = 3.55f; v.windGustMs = 7.149f; v.windDirDeg = 181.6f; v.rainTotalMm = 12.55f;
    v.uvIndex = 2.55f; v.lightLux = 31000.6f; v.pressureHpa = 1004.56f;
    RfSensorReading& p = rfTestEntry(0);
    p.hasMoisture = true; p.moisturePct = 41; p.moistureAd = 321; p.hasSolar = true; p.solarWm2 = 412.6f;
    p.hasSupercap = true; p.supercapV = 4.14f;
    p.hasLightning = true; p.lightningCount = 12; p.lightningKm = 0;
    p.hasPm25 = p.hasPm10 = p.hasPm1 = p.hasPm4 = true; p.pm25 = 7.55f; p.pm10 = 12.34f; p.pm1 = 3.21f; p.pm4 = 9.87f; p.pm10Estimated = true;
    p.hasCo2 = true; p.co2Ppm = 640; p.extPower = true;
    p.hasLeak = true; p.leak = true; p.leakRaw = 77;
    p.hasLeafWetness = true; p.leafWetnessPct = 33;
    p.hasConductivity = true; p.conductivityUsCm = 812.4f;
    p.hasDistance = true; p.distanceMm = 1234;
    p.hasHeatCount = true; p.heatCount = 300;
    p.batteryMv = 2951;
    reading(0, WS90, "WS90", -72.0f, 125, true, RF_PROTO_FINEOFFSET, v);
    stationSnap(false);
    hostNow += 5000;
}

void section(std::string& o, const char* name) { o += "== "; o += name; o += "\n"; }

std::string render()
{
    std::string o;
    char cid[] = "garden-node", prefix[] = "garden", data[] = "garden/data", avail[] = "garden/status", cmd[] = "garden/cmd";

    hostSeriesDone = false;   // the golden files carry the one-time removals of the old custom series
    section(o, "ha discovery");
    const HaDiscOut ho{ cid, prefix, data, avail, cmd, capture, nullptr };
    haDiscoveryPublish(ho);
    o += take(true);

    section(o, "ha rf");
    haRfConnected();
    const HaRfOut ro{ cid, prefix, avail, capture, nullptr };
    haRfPoll(ro, 10000);
    o += take(true);

    section(o, "ha values");
    vhConnected();
    {
        OutList list(obMask(OB_HA));
        const VhOut vo{ cid, "garden-node", "test-sw", data, avail, capture, nullptr };
        vhPoll(vo, list.v, list.n, 10000);
    }
    o += take(true);

    section(o, "mqtt data");
    {
        JsonDocument doc;
        buildJsonPayload(doc);
        outFilterTelemetry(doc, obMask(OB_MQTT) | obMask(OB_HA));
        outAddValues(doc, obMask(OB_MQTT) | obMask(OB_HA));
        std::string js; serializeJson(doc, js);
        o += js + "\n";
    }

    section(o, "mqtt rf");
    haRfPublishStates(ro);
    o += take(false);

    section(o, "mqtt per value");
    outForEach(OB_MQTT, [&](const OutItem& it) {
        char line[200];
        if (it.station) snprintf(line, sizeof line, "%s/station/%s %g\n", prefix, it.key, (double)it.v);
        else if (it.view != VW_NONE) snprintf(line, sizeof line, viewDef((ViewId)it.view).result == VWR_TIME ? "%s/sensors/%s/%s/%s %.0f\n" : "%s/sensors/%s/%s/%s %g\n", prefix, it.sensor, it.key, viewName((ViewId)it.view), (double)it.v);
        else            snprintf(line, sizeof line, "%s/sensors/%s/%s %g\n", prefix, it.sensor, it.key, (double)it.v);
        o += line;
    });

    section(o, "influx");
    {
        std::string inf; buildInfluxLineProtocol(inf, 1700000000LL, -55, true, "weather");
        o += inf;
    }

    section(o, "loxone");
    {
        JsonDocument doc;
        buildJsonPayload(doc);
        outFilterTelemetry(doc, obMask(OB_LOXONE));
        outAddValues(doc, obMask(OB_LOXONE));
        loxoneLines(doc, "uwn", [](const char* line, size_t len, void* c) { static_cast<std::string*>(c)->append(line, len); *static_cast<std::string*>(c) += "\n"; }, &o);
    }

    section(o, "metrics");
    {
        std::string m; buildMetrics(m, -55, true);
        std::istringstream is(m); std::string line;
        while (std::getline(is, line)) if (line.find("uwn_build_info") == std::string::npos) o += line + "\n";   // the version differs
    }

    section(o, "api data");
    {
        JsonDocument doc; buildJsonPayload(doc);
        std::string js; serializeJson(doc, js);
        o += js + "\n";
    }
    return o;
}

bool check(const char* name, std::string got)
{
    // the firmware version (generated_version.h, written by every build) differs between builds
    const std::string ver = FIRMWARE_VERSION;
    for (size_t at = 0; (at = got.find(ver, at)) != std::string::npos; at++) {
        const char before = at ? got[at - 1] : ' ', after = at + ver.size() < got.size() ? got[at + ver.size()] : ' ';
        if ((before == '"' || before == '\'') && (after == '"' || after == '\'' || after == '\\')) got.replace(at, ver.size(), "<version>");
    }
    const std::string path = std::string("test/fixtures/outputs_golden/") + name + ".txt";
    if (getenv("UPDATE_GOLDEN")) {
        std::ofstream(path) << got;
        printf("fixture written: %s\n", path.c_str());
        return true;
    }
    std::ifstream f(path);
    if (!f) { fprintf(stderr, "%s missing: UPDATE_GOLDEN=1\n", path.c_str()); return false; }
    std::stringstream ss; ss << f.rdbuf();
    if (ss.str() == got) return true;
    const std::string out = std::string("/tmp/outputs_golden_") + name + ".txt";
    std::ofstream(out) << got;
    fprintf(stderr, "output differs from %s (got written to %s)\n", path.c_str(), out.c_str());
    return false;
}

}  // namespace

int main()
{
    bool ok = true;
    setupA();
    ok &= check("a_metric", render());
    setupB();
    ok &= check("b_imperial", render());
    setupC(false);
    ok &= check("c_rf_all", render());
    setupC(true);
    ok &= check("c_rf_all_imperial", render());
    setupB();
    {   // the System values switch (Config::haSystemEn): off = every HA_SYSTEM entity is removed, the others stay announced
        char cid[] = "garden-node", prefix[] = "garden", data[] = "garden/data", avail[] = "garden/status", cmd[] = "garden/cmd";
        const HaDiscOut ho{ cid, prefix, data, avail, cmd, capture, nullptr };
        sent.clear();
        haDiscoveryPublish(ho);
        std::string on = take(true);
        gCfg.haSystemEn = 0;
        haDiscoveryPublish(ho);
        std::string off = take(true);
        for (int i = 0; i < HA_SYSTEM_COUNT; i++) {
            if (HA_SYSTEM[i].cond == HC_ASTRO) continue;   // no location in fixture B: removed either way
            const std::string t = std::string("/") + cid + "/" + haNodeKey(HA_SYSTEM[i]) + "/config [r]\n";
            const size_t a = on.find(t), b = off.find(t);
            assert(a != std::string::npos && b != std::string::npos);
            assert(on.compare(a + t.size(), 1, "\n") != 0);   // on: a config payload (not an empty one)
            assert(off.compare(b + t.size(), 1, "\n") == 0);  // off: the empty retained payload removes it
        }
        assert(off.find("/" + std::string(cid) + "/temp/config [r]\n{") != std::string::npos);   // a value entity is untouched
    }
    {   // a board value's entity follows the selection of the board entry's value (sky: MLX90614 "sky")
        setupA();
        char cid[] = "garden-node", prefix[] = "garden", data[] = "garden/data", avail[] = "garden/status", cmd[] = "garden/cmd";
        const HaDiscOut ho{ cid, prefix, data, avail, cmd, capture, nullptr };
        LogicalSensor mlx;
        assert(btGet(btIndexOfChip(AIR_MLX90614), mlx) && vmOutOn(mlx.internalId, "sky", OB_HA));   // default: today's entity is on
        sent.clear();
        haDiscoveryPublish(ho);
        std::string on = take(true);
        assert(on.find("/garden-node/sky_temperature/config [r]\n{") != std::string::npos);
        on_(mlx.internalId, "sky", OB_HA, false);
        haDiscoveryPublish(ho);
        std::string off = take(true);
        assert(off.find("/garden-node/sky_temperature/config [r]\n\n") != std::string::npos);   // removed
        assert(off.find("/garden-node/cloud_cover/config [r]\n{") != std::string::npos);          // the other value of the chip stays
    }
    {   // haann: the first run after the update (config B's old state: the groups-seen byte and the announced-sensor list of an old build)
        // converts it; nothing the old build had announced is removed, the old keys go only after the first successful save, and what
        // was seen stays seen across a restart
        setupB();
        char cid[] = "garden-node", prefix[] = "garden", data[] = "garden/data", avail[] = "garden/status", cmd[] = "garden/cmd";
        const HaDiscOut ho{ cid, prefix, data, avail, cmd, capture, nullptr };
        const HaRfOut ro{ cid, prefix, avail, capture, nullptr };
        auto run = [&](std::set<std::string>& up, std::set<std::string>& gone) {
            sent.clear();
            haDiscoveryPublish(ho);
            haRfConnected();
            haRfPoll(ro, 10000);
            for (const auto& m : sent) (m.second.empty() ? gone : up).insert(m.first);
            sent.clear();
        };
        std::set<std::string> up1, gone1, up2, gone2;
        run(up1, gone1);
        assert(haAnnCount(HAK_NODE) > 20 && haAnnHasOwner(HAK_RF, iidOf(WH31).c_str()));
        hostHaSeen = 0; hostHaRfIds.clear();                    // the old keys are gone now (cmOldKeysCommit)
        haAnnResetForTest(false);                               // a restart: the stored set is read again
        run(up2, gone2);
        assert(up2 == up1);                                     // the same entities announced, nothing the first run announced is removed
        for (const std::string& t : gone2) assert(gone1.count(t) || !up1.count(t));
        // what was seen stays seen: no group delivers now, the temperature entity of the group seen before the update is still announced
        stTestSnap().tempValid = false; stTestSnap().humValid = false;
        haAnnResetForTest(false);
        std::set<std::string> up3, gone3;
        run(up3, gone3);
        assert(up3.count("homeassistant/sensor/garden-node/temp/config [r]") && !gone3.count("homeassistant/sensor/garden-node/temp/config [r]"));
        // a source set to Off is explicitly unwanted: its entities go and are not seen again until it delivers
        gCfg.stationRef[SV_TEMP][0] = '\0';
        std::set<std::string> up4, gone4;
        run(up4, gone4);
        assert(gone4.count("homeassistant/sensor/garden-node/temp/config [r]") && !up4.count("homeassistant/sensor/garden-node/temp/config [r]"));
        gCfg.stationRef[SV_TEMP][0] = 'a';   // back on ("auto"), but nothing delivers
        haAnnResetForTest(false);
        std::set<std::string> up5, gone5;
        run(up5, gone5);
        assert(!up5.count("homeassistant/sensor/garden-node/temp/config [r]"));
    }
    setupD();   // last: the random internal IDs of the other fixtures stay as they were
    ok &= check("d_views", render());
    {   // (after d_views: its random internal IDs must not shift) the run in steps (the device spreads it over loop passes): the same configs as in one go, at most the budget per pass; the
        // removal of the old custom series goes out once per device (NVS flag), not with every run
        setupB();
        char cid[] = "garden-node", prefix[] = "garden", data[] = "garden/data", avail[] = "garden/status", cmd[] = "garden/cmd";
        const HaDiscOut ho{ cid, prefix, data, avail, cmd, capture, nullptr };
        hostSeriesDone = false;
        sent.clear();
        haDiscoveryPublish(ho);
        const std::string whole = take(true);
        assert(whole.find("/series_32/config") != std::string::npos && hostSeriesDone);
        sent.clear();
        haDiscoveryPublish(ho);
        const std::string again = take(true);
        assert(again.find("/series_") == std::string::npos);        // flag set: never again
        assert(whole.size() > again.size());

        hostSeriesDone = false;
        haDiscoveryStart();
        assert(!hostSeriesDone);
        sent.clear();
        std::string stepped;
        int passes = 0;
        for (;;) {
            const size_t before = sent.size();
            const bool more = haDiscoveryStep(ho, 10);
            assert(sent.size() - before <= 10);
            passes++;
            stepped += take(true);
            if (!more) break;
            assert(!hostSeriesDone);   // set only by the last pass
        }
        assert(passes > 5 && hostSeriesDone);
        assert(!haDiscoveryStep(ho, 10));   // nothing under way any more
        auto lines = [](const std::string& t) { std::multiset<std::string> m; size_t a = 0; while (a < t.size()) { size_t e = t.find('\n', a); if (e == std::string::npos) e = t.size(); m.insert(t.substr(a, e - a)); a = e + 1; } return m; };
        assert(lines(stepped) == lines(whole));   // the same set of messages, in the same order of slots
    }
    {   // the discovery switch (Config::haDiscEn): off = every entity announced (the node's, the ★ sensors', the values') is removed, after
        // that nothing goes out under homeassistant/ at all; on again = announced as before
        setupC(false);
        char cid[] = "garden-node", prefix[] = "garden", data[] = "garden/data", avail[] = "garden/status", cmd[] = "garden/cmd";
        const HaDiscOut ho{ cid, prefix, data, avail, cmd, capture, nullptr };
        const HaRfOut ro{ cid, prefix, avail, capture, nullptr };
        const VhOut vo{ cid, "garden-node", "test-sw", data, avail, capture, nullptr };
        auto run = [&]() {   // what the MQTT loop does for one connection (wifi_mqtt.cpp: haValuesPoll() passes no value while off)
            haRfConnected(); vhConnected();
            haDiscoveryPublish(ho);
            haRfPoll(ro, 10000);
            OutList list(obMask(OB_HA));
            vhPoll(vo, list.v, gCfg.haDiscEn ? list.n : 0, 10000);
            return take(true);
        };
        auto configs = [](const std::string& t, bool empty) {   // config messages with a payload / with an empty one
            int n = 0;
            for (size_t a = 0; (a = t.find("/config [r]\n", a)) != std::string::npos; a++) n += (t.compare(a + 12, 1, "\n") == 0) == empty;
            return n;
        };
        sent.clear();
        const std::string on = run();
        const int nodeOn = haAnnCount(HAK_NODE), rfOn = haAnnCount(HAK_RF), valOn = haAnnCount(HAK_VALUE);
        assert(nodeOn > 20 && rfOn > 0 && configs(on, false) >= nodeOn + rfOn);
        gCfg.haDiscEn = 0;
        const std::string off = run();
        assert(configs(off, false) == 0 && configs(off, true) >= nodeOn + rfOn + valOn);   // only removals, every announced entity among them
        assert(haAnnCount(HAK_NODE) == 0 && haAnnCount(HAK_RF) == 0 && haAnnCount(HAK_VALUE) == 0);
        assert(off.find("homeassistant/sensor/garden-node/temp/config [r]\n\n") != std::string::npos);
        assert(run().find("homeassistant/") == std::string::npos);   // nothing left to remove: an MQTT-only setup sends nothing to HA
        haAnnResetForTest(false);                                      // also not after a restart
        assert(run().find("homeassistant/") == std::string::npos);
        gCfg.haDiscEn = 1;
        const std::string again = run();
        assert(haAnnCount(HAK_NODE) == nodeOn && haAnnCount(HAK_RF) == rfOn && haAnnCount(HAK_VALUE) == valOn);
        assert(configs(again, false) == configs(on, false));
    }
    if (!ok) return 1;
    printf("Firmware output golden fixtures passed.\n");
    return 0;
}
