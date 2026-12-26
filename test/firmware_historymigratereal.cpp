// The 4.0.x tier of a real node (test/fixtures/hist_before_v4.json: the old /api/history of the test node, with the custom series
// "Innen (BME280)" = btemp) rebuilt as a version 4 blob, run through the whole chain - series -> recorded value (cmSeries),
// board refs from the sensor table (histMigRefsFrom), the tier conversion (histMigrateTier) - and compared column by column:
// every old column must arrive in the right version 5 column with the same values (gaps stay gaps).
#include "config_migrate_history.h"
#include "board_table.h"
#include "history_migrate.h"
#include <ArduinoJson.h>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <fstream>
#include <sstream>
#include <vector>

static uint32_t rndv = 0x100;
static uint32_t rnd() { return rndv += 0x111; }
static bool fakeResolve(const HcRef& r, HcInfo& out)
{
    out = HcInfo(); out.valid = true; out.station = r.station;
    strlcpy(out.key, r.key, sizeof out.key); strlcpy(out.iid, r.iid, sizeof out.iid);
    return true;
}
struct Old {
    uint32_t bucketEndSec;
    int16_t  windSpeedX100, windGustX100;
    uint16_t windDirDeg;
    int16_t  rainRateX100;
    uint16_t rainAmountX100;
    int16_t  tempCx10, tempMinCx10, tempMaxCx10;
    uint16_t pressureQnhX10, pressMinX10, pressMaxX10;
    uint16_t batteryVoltX100, uvVoltsX1000, uvIndexX100;
    int16_t  ds18b20X10[3];
    uint16_t cycles;
    uint8_t  validMask, humidityX2, humMinX2, humMaxX2;
};
struct Col { std::string ref; int part, agg, enc; float step; std::vector<int16_t> v; };
static std::vector<Col> parse(const std::vector<uint8_t>& b, int count)
{
    std::vector<Col> cols;
    assert(b[0] == 'U' && b[3] == 5);
    const int nc = b[12];
    size_t at = 13 + (size_t)count * 6;
    for (int c = 0; c < nc; c++) {
        Col k;
        const int rl = b[at++];
        k.ref.assign((const char*)&b[at], rl); at += rl;
        k.part = b[at++]; k.agg = b[at++]; k.enc = b[at++];
        memcpy(&k.step, &b[at], 4); at += 4;
        for (int i = 0; i < count; i++) { int16_t x; memcpy(&x, &b[at], 2); at += 2; k.v.push_back(x); }
        cols.push_back(k);
    }
    assert(at == b.size());
    return cols;
}
static const Col* find(const std::vector<Col>& cs, const std::string& ref, int part = 0)
{
    for (const Col& c : cs) if (c.ref == ref && c.part == part) return &c;
    return nullptr;
}

int main()
{
    std::ifstream f("test/fixtures/hist_before_v4.json");
    assert(f.good());
    std::stringstream ss; ss << f.rdbuf();
    JsonDocument doc;
    assert(!deserializeJson(doc, ss.str()));
    const int n = (int)doc["ageSec"].size();
    assert(n > 200);
    const double ws = !strcmp(doc["windUnit"] | "", "km/h") ? 3.6 : 1.0;   // the old samples hold m/s

    // the node's table: the board entries, one BME280, the series "Innen (BME280)" = SF_BTEMP
    LogicalSensorTable t;
    btEnsure(t, rnd);
    const AirMask chips = airBit(AIR_BME280);
    SeriesDef defs[SERIES_MAX];
    strcpy(defs[0].name, doc["series"][0]["name"] | "x"); defs[0].field = SF_BTEMP;
    assert(!strcmp(doc["series"][0]["field"] | "", "btemp"));
    std::unique_ptr<HistCfg> h(new HistCfg()); std::unique_ptr<DashCfg> d(new DashCfg());
    HistMigSeries map[HIST_MIG_SERIES_MAX];
    int nMap = 0;
    cmSeries(defs, t, chips, *h, *d, map, nMap, nullptr, 0, fakeResolve);
    assert(nMap == 1 && map[0].key == seriesKey(defs[0]));
    HistMigRefs refs;
    histMigRefsFrom(t, refs);
    assert(refs.battery[0] == '@' && refs.uvinput[0] == '@' && refs.ds[0][0] == '@' && refs.ds[2][0] == '@');

    // the v4 blob from the JSON
    std::vector<Old> old(n);
    memset(old.data(), 0, n * sizeof(Old));
    const uint32_t now = doc["nowEpoch"] | 0;
    auto num = [&](const char* k, int i, double& v) { JsonVariantConst x = doc[k][i]; if (x.isNull()) return false; v = x.as<double>(); return true; };
    for (int i = 0; i < n; i++) {
        Old& o = old[i];
        o.bucketEndSec = now - doc["ageSec"][i].as<uint32_t>();
        double v;
        if (num("temp", i, v)) { o.validMask |= 4; o.tempCx10 = (int16_t)lround(v * 10); double a, b; o.tempMinCx10 = num("tempMin", i, a) ? (int16_t)lround(a * 10) : o.tempCx10; o.tempMaxCx10 = num("tempMax", i, b) ? (int16_t)lround(b * 10) : o.tempCx10; }
        if (num("humidityPct", i, v)) { o.validMask |= 32; o.humidityX2 = (uint8_t)lround(v * 2); double a, b; o.humMinX2 = num("humMin", i, a) ? (uint8_t)lround(a * 2) : o.humidityX2; o.humMaxX2 = num("humMax", i, b) ? (uint8_t)lround(b * 2) : o.humidityX2; }
        if (num("pressureQnh", i, v)) { o.validMask |= 64; o.pressureQnhX10 = (uint16_t)lround(v * 10); double a, b; o.pressMinX10 = num("pressMin", i, a) ? (uint16_t)lround(a * 10) : o.pressureQnhX10; o.pressMaxX10 = num("pressMax", i, b) ? (uint16_t)lround(b * 10) : o.pressureQnhX10; }
        if (num("windSpeed", i, v)) { o.validMask |= 1; o.windSpeedX100 = (int16_t)lround(v / ws * 100); double g = 0, dd = 0; num("windGust", i, g); num("windDirDeg", i, dd); o.windGustX100 = (int16_t)lround(g / ws * 100); o.windDirDeg = (uint16_t)lround(dd); }
        if (num("rainMm", i, v)) { o.validMask |= 2; o.rainAmountX100 = (uint16_t)lround(v * 100); double r = 0; num("rainRate", i, r); o.rainRateX100 = (int16_t)lround(r * 100); }
        if (num("batteryVolt", i, v)) { o.validMask |= 8; o.batteryVoltX100 = (uint16_t)lround(v * 100); }
        if (num("uvSensorVolts", i, v)) { o.validMask |= 128; o.uvVoltsX1000 = (uint16_t)lround(v * 1000); }
        if (num("uvIndex", i, v)) { o.validMask |= 16; o.uvIndexX100 = (uint16_t)lround(v * 100); }
        for (int k = 0; k < 3; k++) { char key[16]; snprintf(key, sizeof key, "ds18b20_%d", k); o.ds18b20X10[k] = num(key, i, v) ? (int16_t)lround(v * 10) : (int16_t)-1270; }
        o.cycles = o.validMask ? 10 : 0;
    }
    std::vector<uint8_t> in(12);
    in[0] = 'U'; in[1] = 'W'; in[2] = 'H'; in[3] = 4;
    const uint16_t count = (uint16_t)n, bucketMin = 5;
    memcpy(&in[4], &count, 2); memcpy(&in[6], &bucketMin, 2);
    const uint32_t saved = now; memcpy(&in[8], &saved, 4);
    in.insert(in.end(), (uint8_t*)old.data(), (uint8_t*)old.data() + n * sizeof(Old));
    in.push_back(1);
    const uint32_t key = seriesKey(defs[0]);
    in.insert(in.end(), (uint8_t*)&key, (uint8_t*)&key + 4);
    std::vector<int16_t> sv(n);
    for (int i = 0; i < n; i++) { JsonVariantConst x = doc["series"][0]["values"][i]; sv[i] = x.isNull() ? INT16_MIN : (int16_t)lround(x.as<double>() * 10); }
    in.insert(in.end(), (uint8_t*)sv.data(), (uint8_t*)sv.data() + n * 2);

    std::vector<uint8_t> out(200000);
    const size_t m = histMigrateTier(in.data(), in.size(), refs, map, nMap, out.data(), out.size());
    assert(m > 13);
    out.resize(m);
    const std::vector<Col> cs = parse(out, n);

    int compared = 0;
    // one value of the JSON against a column (cell * step; gap = null)
    auto check = [&](const char* jsonKey, const std::string& ref, int part, double div) {
        if (doc[jsonKey].isNull()) return;
        const Col* c = find(cs, ref, part);
        assert(c);
        for (int i = 0; i < n; i++) {
            JsonVariantConst x = doc[jsonKey][i];
            if (x.isNull()) { assert(c->v[i] == INT16_MIN); continue; }
            assert(c->v[i] != INT16_MIN);
            assert(fabs(c->v[i] * (double)c->step - x.as<double>() / div) <= c->step * 0.51 + 1e-9);
            compared++;
        }
    };
    check("temp", "station.temp", 0, 1); check("tempMin", "station.temp", 1, 1); check("tempMax", "station.temp", 2, 1);
    check("humidityPct", "station.hum", 0, 1); check("humMin", "station.hum", 1, 1); check("humMax", "station.hum", 2, 1);
    check("pressureQnh", "station.qnh", 0, 1); check("pressMin", "station.qnh", 1, 1); check("pressMax", "station.qnh", 2, 1);
    check("windSpeed", "station.wind", 0, ws); check("windGust", "station.gust", 0, ws); check("windDirDeg", "station.dir", 0, 1);
    check("rainMm", "station.rain", 0, 1); check("rainRate", "station.rain.rate", 0, 1 );
    check("batteryVolt", refs.battery, 0, 1); check("uvSensorVolts", refs.uvinput, 0, 1); check("uvIndex", "station.uv", 0, 1);
    for (int k = 0; k < 3; k++) { char key2[16]; snprintf(key2, sizeof key2, "ds18b20_%d", k); check(key2, refs.ds[k], 0, 1); }
    // the series column lands in the migrated recorded value
    const Col* sc = find(cs, map[0].ref);
    assert(sc && sc->step == map[0].step);
    for (int i = 0; i < n; i++) {
        JsonVariantConst x = doc["series"][0]["values"][i];
        if (x.isNull()) assert(sc->v[i] == INT16_MIN);
        else { assert(sc->v[i] != INT16_MIN); assert(fabs(sc->v[i] * (double)sc->step - x.as<double>()) <= sc->step * 0.51 + 1e-9); compared++; }
    }
    assert(compared > 1000);
    printf("historymigratereal ok (%d values compared)\n", compared);
    return 0;
}
