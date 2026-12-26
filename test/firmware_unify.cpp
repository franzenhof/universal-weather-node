// Output identity of step U (docs/design/inputs-values-outputs.md, "Step U design"): the same state must print the same
// bytes through every output after each commit of the unify step. The fixtures in test/fixtures/unify/ were captured
// before the first commit; a deliberate output change of the design (visible changes) updates them with the commit that
// causes it. UPDATE_UNIFY_FIXTURES=1 rewrites them. Everything the test sets up goes through setup() - the one place
// that follows the tables' API when it changes.
#include "Arduino.h"
#include "globals.h"
#include "ls_host.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "rf_fsk17.h"
#include "board_table.h"
#include "sources.h"
#include "value_read.h"
#include "value_out.h"
#include "value_meta.h"
#include "value_pool.h"
#include "net_sensor.h"
#include "metrics.h"
#include "influx.h"
#include "json_payload.h"
#include "ph_live.h"
#include "placeholders.h"
#include "astro.h"
#include "time_sync.h"
#include "station_table.h"
#include "out_filter.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// the generic part of the outputs in `bits`, selected values without a number included (outForEach, value_out.h)
static int collectOut(OutValue* out, int max, uint16_t bits)
{
    int n = 0;
    outForEach(bits, (uint8_t)OW_NO_NUMBER, [&](const OutValue& i) { if (n < max) out[n++] = i; });
    return n;
}

// what ph_live.cpp wants from the device
bool astroSunNow(double&, int64_t&, int64_t&, int8_t&, int64_t&) { return false; }
void localTimeOf(time_t, struct tm&) {}
bool localTimeNow(struct tm&) { return false; }
bool epochNow(int64_t&) { return false; }
size_t hostOrDeviceFreeHeap(int what) { return what == 1 ? 90000 : 123456; }

static const uint32_t WS90 = 0x300000AA, WH31 = 0x300007DD, PLANT = 0x300000EE, NET0 = 0xE1000001UL;

static void setup()
{
    hostNow = 200000;
    gCfg.rfEn = 1;
    vpClearAll();
    rfClearAll();
    lsTestTable() = LogicalSensorTable();
    vmTestTable() = ValueMetaTable();
    int e = lsAdd(lsTestTable(), WS90, "Mast", lsRandom); assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "mast"));
    e = lsAdd(lsTestTable(), WH31, "Keller Nord", lsRandom); assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "keller"));
    e = lsAdd(lsTestTable(), PLANT, nullptr, lsRandom); assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "pflanze"));
    e = lsAdd(lsTestTable(), NET0, "Wetter extern", lsRandom); assert(e >= 0 && lsSetCustomId(lsTestTable(), e, "ext"));
    btEnsure(lsTestTable(), lsRandom);

    RfSensorReading& a = rfTestEntry(0);
    a.used = true; a.id = WS90; a.model = "WS90"; a.rssi = -72.0f; a.packets = 125; a.batteryOk = true; a.proto = RF_PROTO_FINEOFFSET;
    RfValues v;
    v.ok = RF_VAL_TEMP | RF_VAL_HUM | RF_VAL_WIND | RF_VAL_RAIN | RF_VAL_UV | RF_VAL_LIGHT | RF_VAL_PRESS;
    v.tempC = 4.2f; v.humidity = 81; v.windAvgMs = 3.5f; v.windGustMs = 7.1f; v.windDirDeg = 180; v.rainTotalMm = 12.5f;
    v.uvIndex = 2.5f; v.lightLux = 31000.0f; v.pressureHpa = 1004.5f;
    unsigned long gap;
    rfStoreValues(a, v, hostNow, gap);

    RfSensorReading& b = rfTestEntry(1);
    b.used = true; b.id = WH31; b.model = "WH31"; b.channel = 7; b.rssi = -74.0f; b.packets = 207; b.batteryOk = false; b.proto = RF_PROTO_FINEOFFSET;
    RfValues w; w.ok = RF_VAL_TEMP | RF_VAL_HUM; w.tempC = 21.3f; w.humidity = 55;
    rfStoreValues(b, w, hostNow, gap);

    RfSensorReading& p = rfTestEntry(2);
    p.used = true; p.id = PLANT; p.model = "WH51"; p.rssi = -80.0f; p.packets = 9; p.batteryOk = true; p.proto = RF_PROTO_FINEOFFSET;
    RfValues x; x.ok = RF_VAL_TEMP; x.tempC = 17.0f;
    p.hasMoisture = true; p.moisturePct = 41; p.hasPm25 = true; p.pm25 = 7.5f; p.hasCo2 = true; p.co2Ppm = 640;
    p.hasLightning = true; p.lightningCount = 12; p.lightningKm = 9; p.batteryMv = 2950;
    rfStoreValues(p, x, hostNow, gap);

    RfSensorReading& c = rfTestEntry(3);   // received only, not in the table
    c.used = true; c.id = 0x900181A2; c.model = "WS90"; c.rssi = -90.0f; c.packets = 3; c.batteryOk = true; c.proto = RF_PROTO_FINEOFFSET;
    RfValues y; y.ok = RF_VAL_TEMP; y.tempC = -3.5f;
    rfStoreValues(c, y, hostNow, gap);

    RfValues n; n.ok = RF_VAL_TEMP | RF_VAL_HUM; n.tempC = 11.0f; n.humidity = 70;
    NetExtra extra; extra.n = 1; strcpy(extra.e[0].key, "soil_moisture"); extra.e[0].v = 33.0f;
    assert(netApply(0, NET_MQTT, n, hostNow, nullptr, &extra));

    // the free outputs (MQTT / HA / Influx / metrics) send the values with the out flag
    static const struct { uint32_t id; const char* keys; } outs[] = {
        { WS90, "temp hum press wind gust dir rain uv lux" }, { WH31, "temp hum" },
        { PLANT, "moist pm25 co2 strikes lightning_km battv" }, { NET0, "temp hum soil_moisture" } };
    for (const auto& o : outs) {
        const int ie = lsFindBySourceId(lsTestTable(), o.id);
        std::istringstream ks(o.keys); std::string k;
        while (ks >> k) assert(vmSet(vmTestTable(), lsTestTable().s[ie].internalId, k.c_str(), vmQuantity(lsTestTable().s[ie].internalId, k.c_str()), true));
    }

    static_cast<SrcValues&>(stTestSnap()) = SrcValues();
    stTestSnap().tempValid = true;  stTestSnap().tempC = 12.5f;
    stTestSnap().humValid = true;   stTestSnap().humidity = 61.0f;
    stTestSnap().pressValid = stTestSnap().qnhValid = true; stTestSnap().pressAbsHpa = 1013.2f; stTestSnap().pressSeaHpa = 1019.0f;
    stTestSnap().lightValid = true; stTestSnap().lightLux = 54000.0f;
    stTestSnap().uvIndexValid = true;    stTestSnap().uvIndex = 3.0f;
    hostNow += 5000;
}

static std::string trimNum(float f) { char b[40]; snprintf(b, sizeof b, "%.4f", f); return b; }

static std::string render()
{
    std::string o;
    o += "== metrics\n";
    std::string m; buildMetrics(m, -55, true);
    // the uptime / version lines depend on the run / the commit
    std::istringstream is(m); std::string line;
    while (std::getline(is, line)) if (line.find("uwn_uptime") == std::string::npos && line.find("uwn_build_info") == std::string::npos) o += line + "\n";   // the run / the version differ
    o += "== influx\n";
    std::string inf; buildInfluxLineProtocol(inf, 1700000000LL, -55, true, "weather");
    o += inf;
    o += "== json\n";
    JsonDocument doc; buildJsonPayload(doc);
    if (!doc["rfSensors"].isNull()) { doc.remove("uptimeS"); }
    std::string js; serializeJson(doc, js);
    o += js + "\n";
    o += "== voCollect\n";
    OutValue out[96];
    const int cnt = collectOut(out, 96, OB_LEGACY);
    for (int i = 0; i < cnt; i++) {
        char b[160]; snprintf(b, sizeof b, "%s.%s q=%d has=%d v=%s age=%u\n", out[i].sensor, out[i].key, out[i].quantity, out[i].has, trimNum(out[i].v).c_str(), (unsigned)out[i].ageMs);
        o += b;
    }
    o += "== vrdRead\n";
    const uint32_t owners[] = { WS90, WH31, PLANT, NET0, 0x900181A2 };
    for (uint32_t ow : owners) {
        char keys[VP_PER_OWNER + 24][VP_KEY_LEN];
        int kn = vrdKeys(ow, keys, VP_PER_OWNER + 24);
        for (int i = 0; i < kn; i++) {
            float v; uint32_t age;
            const bool ok = vrdRead(ow, keys[i], v, age);
            char b[160]; snprintf(b, sizeof b, "%08X.%s ok=%d v=%s age=%u\n", (unsigned)ow, keys[i], ok, ok ? trimNum(v).c_str() : "-", ok ? (unsigned)age : 0u);
            o += b;
        }
    }
    o += "== placeholders\n";
    PhLive l; phLiveInit(l, nullptr, false);
    const char* tpls[] = {
        "{temp} {temp:f} {hum} {press} {qnh:inhg} {wind} {wind:mph} {gust:kn} {dir} {rain_day} {rain_rate} {uv} {lux}",
        "{mast.temp} {mast.hum:2} {mast.wind:kmh} {mast.gust} {mast.dir} {mast.rain} {mast.uv} {mast.lux} {mast.press}",
        "{keller.temp} {keller.temp:f} {keller.hum} {pflanze.moist} {pflanze.pm25} {pflanze.co2} {pflanze.strikes} {pflanze.battv}",
        "{ext.temp} {ext.hum} {ext.soil_moisture} {ext.nope}",
        "{keller.temp} {mast.temp} {keller.hum} {station.temp} {station.dew}",   // were rf300007DD_temp, rf1_temp, rf2_hum (older spellings: names.h)
    };
    for (const char* t : tpls) {
        char buf[400];
        phRender(t, buf, sizeof buf, PE_NONE, phLiveLookup, &l);
        o += buf; o += "\n";
    }
    return o;
}

// The preset (today's output) is the selection of every free output: MQTT data, the sensor topics and Loxone are the unfiltered document.
static bool presetKeepsTheDocument()
{
    JsonDocument a, b;
    buildJsonPayload(a);
    std::string whole; serializeJson(a, whole);
    const uint16_t sets[] = { obMask(OB_MQTT), (uint16_t)(obMask(OB_MQTT) | obMask(OB_HA)), obMask(OB_LOXONE) };
    for (uint16_t bits : sets) {
        buildJsonPayload(b);
        outFilterTelemetry(b, bits);
        std::string got; serializeJson(b, got);
        if (got != whole) { fprintf(stderr, "the preset changed the document for bits %u:\n%s\n%s\n", bits, whole.c_str(), got.c_str()); return false; }
    }
    return true;
}

int main()
{
    setup();
    if (!presetKeepsTheDocument()) return 1;
    {   // station humidity has its own source: present without a temperature (it was tied to tempValid)
        SrcValues keep = stTestSnap();
        stTestSnap().tempValid = false;
        PhLive l; phLiveInit(l, nullptr, false);
        PhValue v;
        assert(phStationLookup("hum", v, l) && v.v == 61.0f);
        assert(!phStationLookup("temp", v, l));
        static_cast<SrcValues&>(stTestSnap()) = keep;
    }
    const std::string got = render();
    const char* path = "test/fixtures/unify/outputs.txt";
    if (getenv("UPDATE_UNIFY_FIXTURES")) {
        std::ofstream(path) << got;
        printf("fixture written: %s\n", path);
        return 0;
    }
    std::ifstream f(path);
    assert(f && "test/fixtures/unify/outputs.txt missing: UPDATE_UNIFY_FIXTURES=1");
    std::stringstream ss; ss << f.rdbuf();
    if (ss.str() != got) {
        std::ofstream("/tmp/unify_outputs_got.txt") << got;
        fprintf(stderr, "output differs from test/fixtures/unify/outputs.txt (got written to /tmp/unify_outputs_got.txt)\n");
        return 1;
    }
    printf("Firmware unify regressions passed.\n");
    return 0;
}
