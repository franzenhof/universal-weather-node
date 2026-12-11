// The history tier blob of 4.0.x (version 4) as a version 5 blob (src/history_migrate.cpp), the series mapping blob and the hook.
#include "history_migrate.h"
#include "storage_layout.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

struct Old {   // the 4.0.x sample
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
    assert(b[0] == 'U' && b[3] == 5 && b.size() > 13);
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
static const Col* find(const std::vector<Col>& cs, const char* ref, int part = 0)
{
    for (const Col& c : cs) if (c.ref == ref && c.part == part) return &c;
    return nullptr;
}

int main()
{
    Old s[3];
    memset(s, 0, sizeof s);
    s[0].bucketEndSec = 1000; s[0].cycles = 5;
    s[0].validMask = 4 | 32 | 64 | 1 | 2 | 8 | 16 | 128;
    s[0].tempCx10 = 215; s[0].tempMinCx10 = 200; s[0].tempMaxCx10 = 230;
    s[0].humidityX2 = 101; s[0].humMinX2 = 90; s[0].humMaxX2 = 110;
    s[0].pressureQnhX10 = 10132; s[0].pressMinX10 = 10120; s[0].pressMaxX10 = 10140;
    s[0].windSpeedX100 = 345; s[0].windGustX100 = 800; s[0].windDirDeg = 270;
    s[0].rainRateX100 = 120; s[0].rainAmountX100 = 33;
    s[0].batteryVoltX100 = 392; s[0].uvVoltsX1000 = 1234; s[0].uvIndexX100 = 250;
    s[0].ds18b20X10[0] = 150; s[0].ds18b20X10[1] = -1270; s[0].ds18b20X10[2] = 170;
    s[1].bucketEndSec = 1300; s[1].cycles = 0;               // a gap
    s[2].bucketEndSec = 1600; s[2].cycles = 5; s[2].validMask = 4; s[2].tempCx10 = 100; s[2].tempMinCx10 = 90; s[2].tempMaxCx10 = 110;
    s[2].validMask |= 16; s[2].uvIndexX100 = 0xFFFF;         // uncalibrated UV

    std::vector<uint8_t> in(12);
    in[0] = 'U'; in[1] = 'W'; in[2] = 'H'; in[3] = 4;
    const uint16_t count = 3, bucketMin = 5;
    memcpy(&in[4], &count, 2); memcpy(&in[6], &bucketMin, 2);
    const uint32_t saved = 2000; memcpy(&in[8], &saved, 4);
    in.insert(in.end(), (uint8_t*)s, (uint8_t*)s + sizeof s);
    in.push_back(2);   // two series
    const uint32_t keys[2] = { 0xAAAA0001u, 0xBBBB0002u };
    const int16_t sv[2][3] = { { 300, INT16_MIN, 310 }, { 7, 8, 9 } };
    for (int k = 0; k < 2; k++) {
        in.insert(in.end(), (uint8_t*)&keys[k], (uint8_t*)&keys[k] + 4);
        in.insert(in.end(), (uint8_t*)sv[k], (uint8_t*)sv[k] + 6);
    }

    HistMigRefs refs;
    strcpy(refs.battery, "@BAT00000.volt"); strcpy(refs.uvinput, "@UVI00000.volt"); strcpy(refs.ds[0], "@DS100000.temp"); strcpy(refs.ds[2], "@DS300000.temp");
    HistMigSeries ser[1];
    ser[0].key = keys[0]; strcpy(ser[0].ref, "@L510F65.moist"); ser[0].step = 0.1f; ser[0].agg = HAGG_MEAN;   // the second series is unmapped: dropped

    std::vector<uint8_t> out(20000);
    const size_t n = histMigrateTier(in.data(), in.size(), refs, ser, 1, out.data(), out.size());
    assert(n > 13);
    out.resize(n);
    assert(!memcmp(&out[4], &in[4], 8));   // count, bucket, saved epoch
    // the spine
    uint32_t e; uint16_t cy;
    memcpy(&e, &out[13 + 6], 4); memcpy(&cy, &out[13 + 6 + 4], 2);
    assert(e == 1300 && cy == 0);
    const std::vector<Col> cs = parse(out, 3);
    const Col* c;
    assert((c = find(cs, "station.temp", 0)) && c->v[0] == 215 && c->v[1] == INT16_MIN && c->v[2] == 100 && c->step == 0.1f);
    assert((c = find(cs, "station.temp", 1)) && c->v[0] == 200 && (c = find(cs, "station.temp", 2)) && c->v[0] == 230);
    assert((c = find(cs, "station.hum", 0)) && c->v[0] == 101 && c->step == 0.5f && c->v[2] == INT16_MIN);
    assert((c = find(cs, "station.qnh", 2)) && c->v[0] == 10140);
    assert((c = find(cs, "station.wind")) && c->v[0] == 345 && c->step == 0.01f && c->agg == HAGG_MEAN);
    assert((c = find(cs, "station.gust")) && c->v[0] == 800 && c->agg == HAGG_MAX);
    assert((c = find(cs, "station.dir")) && c->v[0] == 270 && c->agg == HAGG_COUNT && c->step == 1.0f);   // the vector mean
    assert((c = find(cs, "station.rain")) && c->v[0] == 33 && c->agg == HAGG_SUM);
    assert((c = find(cs, "station.rain.rate")) && c->v[0] == 120);
    assert((c = find(cs, "@BAT00000.volt")) && c->v[0] == 392 && c->step == 0.01f);
    assert((c = find(cs, "@UVI00000.volt")) && c->v[0] == 1234 && c->step == 0.001f);
    assert((c = find(cs, "station.uv")) && c->v[0] == 250 && c->v[2] == INT16_MIN);   // 0xFFFF = uncalibrated: a gap
    assert((c = find(cs, "@DS100000.temp")) && c->v[0] == 150 && (c = find(cs, "@DS300000.temp")) && c->v[0] == 170);
    assert(!find(cs, "@DS200000.temp"));   // no ref: dropped
    assert((c = find(cs, "@L510F65.moist")) && c->v[0] == 300 && c->v[1] == INT16_MIN && c->v[2] == 310);
    for (const Col& k : cs) assert(k.ref.find("BBBB") == std::string::npos && k.enc == 0);

    // a damaged / foreign blob
    std::vector<uint8_t> bad = in;
    bad.pop_back();
    assert(histMigrateTier(bad.data(), bad.size(), refs, ser, 1, out.data(), out.size()) == 0);
    bad = in; bad[3] = 5;
    assert(histMigrateTier(bad.data(), bad.size(), refs, ser, 1, out.data(), out.size()) == 0);
    assert(histMigrateTier(in.data(), in.size(), refs, ser, 1, out.data(), 100) == 0);   // too small

    // the hook (no context on the host: the station's values only)
    std::vector<uint8_t> o2(20000);
    const size_t m = storageMigrateBlob(SF_HISTORY_TIER, 4, in.data(), in.size(), o2.data(), o2.size());
    assert(m > 13 && o2[3] == 5);
    o2.resize(m);
    const std::vector<Col> c2 = parse(o2, 3);
    assert(find(c2, "station.temp") && !find(c2, "@BAT00000.volt") && !find(c2, "@L510F65.moist"));
    assert(storageMigrateBlob(SF_HISTORY_TIER, 3, in.data(), in.size(), o2.data(), o2.size()) == 0);   // before 4.0.0: dropped

    // the series mapping blob
    HistMigSeries two[2];
    two[0] = ser[0]; two[1].key = 7; strcpy(two[1].ref, "@LABCDEF.temp"); two[1].step = 0.1f; two[1].agg = HAGG_MAX;
    uint8_t pk[HIST_MIG_BLOB_MAX];
    const size_t pn = histMigPack(two, 2, pk, sizeof pk);
    assert(pn > 2);
    HistMigSeries back[HIST_MIG_SERIES_MAX];
    assert(histMigUnpack(pk, pn, back, HIST_MIG_SERIES_MAX) == 2);
    assert(back[0].key == keys[0] && !strcmp(back[1].ref, "@LABCDEF.temp") && back[1].agg == HAGG_MAX);
    assert(histMigUnpack(pk, pn - 1, back, HIST_MIG_SERIES_MAX) == -1);
    pk[0] = 9;
    assert(histMigUnpack(pk, pn, back, HIST_MIG_SERIES_MAX) == -1);
    printf("historymigrate ok\n");
    return 0;
}
