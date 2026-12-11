// The table-driven binary encoder (src/payload_fields.cpp) against the frozen version-4 encoder (test/payload_v4_oracle.cpp):
// random measurements give the SAME bytes, the same fitted bytes and the same list of dropped groups; the table, the size
// calculation and the v5 custom part are checked against the table's own invariants.
#include "payload_fields.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

namespace oracle {
size_t encodeBinary(const Measurements& m, uint8_t* out);
const char* dropNextGroup(Measurements& m);
size_t encodeBinaryFitted(Measurements m, uint8_t* out, size_t limit, char* dropped, size_t droppedSize);
}

static std::mt19937 rng(12345);
static unsigned rnd(unsigned n) { return (unsigned)(rng() % n); }
static bool coin() { return rng() & 1; }

// a float of every kind that has surprised an encoder: NaN, +-inf, 0, small, ordinary, huge, negative, near the rounding edge
static float rv()
{
    switch (rnd(12)) {
        case 0: return NAN;
        case 1: return coin() ? INFINITY : -INFINITY;
        case 2: return 0.0f;
        case 3: return (float)rnd(100) / 10.0f;
        case 4: return -(float)rnd(5000) / 7.0f;
        case 5: return (float)rnd(2000000) / 3.0f;
        case 6: return 1e9f * (coin() ? 1 : -1);
        case 7: return (float)rnd(1000) + 0.5f;                          // x.5: the rounding edge
        case 8: return (float)(16777216u + rnd(1000000));                // beyond the float integer range
        case 9: return 327.67f + (float)rnd(3) * 0.01f - 0.01f;          // the int16 / uv edge
        default: return (float)rnd(200000) / 100.0f - 500.0f;
    }
}

static Measurements randomMeasurements()
{
    Measurements m;
    m.status = (uint8_t)rnd(256);
    m.hasWind = coin();  m.windDirDeg = (uint16_t)(coin() ? rnd(361) : rnd(65536)); m.windSpeed = rv(); m.windGust = rv();
    m.hasRain = coin();  m.rainRate = rv(); m.rainCycle = rv(); m.rainSinceStart = rv();
    m.hasBattery = coin(); m.batteryV = rv();
    m.hasBme = coin();   m.hasHumidity = coin(); m.hasPressure = coin();
    m.humidityPct = rv(); m.pressureQnh = rv(); m.pressureAbs = rv(); m.bmeTemp = rv();
    for (int i = 0; i < 3; i++) { m.hasDs18b20[i] = coin(); m.ds18b20[i] = rv(); }
    m.hasIoStatus = coin(); m.ioStatus = (uint8_t)rnd(256);
    m.hasAuxAin = coin(); m.auxAinV = rv();
    m.hasAuxPulses = coin(); m.auxPulses = coin() ? rnd(100) : (uint32_t)rng(); m.auxPulsesTotal = coin() ? rnd(100) : (uint32_t)rng();
    m.hasOutputs = coin(); m.heaterDuty = (uint8_t)rnd(256); m.fanDuty = (uint8_t)rnd(256);
    m.hasFanRpm = coin(); m.fanRpm = rv();
    m.hasVe = coin(); m.veBattV = rv(); m.veBattA = rv(); m.vePvV = rv(); m.vePvW = rv(); m.veYieldKwh = rv(); m.veSocPct = rv();
    m.veLoadA = coin() ? NAN : rv(); m.veChargeState = (int)rnd(400) - 50; m.veError = (int)rnd(400) - 50;
    m.hasWind2 = coin(); m.hasWind2Dir = coin(); m.wind2DirDeg = (uint16_t)rnd(65536); m.wind2Speed = rv(); m.wind2Gust = rv();
    m.hasUv = coin(); m.uvSensorVolts = coin() ? rv() : (float)rnd(6000) / 1000.0f; m.uvIndex = rv();
    m.hasSources = coin(); m.sources = (uint16_t)rnd(65536);
    m.hasLight = coin(); m.lightLux = rv();
    m.debug = coin(); m.dbgCycle = (uint8_t)rnd(256); m.dbgSendFail = (uint8_t)rnd(256); m.dbgCpuTemp = rv(); m.dbgHeapKib = rv(); m.dbgUptimeH = rv();
    return m;
}

static void v4SameAsOracle()
{
    for (int i = 0; i < 200000; i++) {
        const Measurements m = randomMeasurements();
        uint8_t a[BIN_MAX_SIZE], b[BIN_MAX_SIZE];
        const size_t na = encodeBinary(m, a), nb = oracle::encodeBinary(m, b);
        if (na != nb || memcmp(a, b, na)) { printf("v4 bytes differ at case %d (%zu vs %zu bytes)\n", i, na, nb); assert(false); }
        assert(a[0] == 4);
        assert(lwPayloadSize(binFromMeasurements(m)) == na);
        // the old drop order, flag by flag, names the same groups
        Measurements m1 = m, m2 = m;
        for (;;) {
            const char* g1 = dropNextGroup(m1);
            Measurements m3 = m2;
            const char* g2 = oracle::dropNextGroup(m3);
            m2 = m3;
            assert((g1 == nullptr) == (g2 == nullptr));
            if (!g1) break;
            assert(!strcmp(g1, g2));
        }
        if (i % 4) continue;
        static const size_t limits[] = { 11, 51, 115, 242 };
        for (size_t lim : limits) {
            char d1[200], d2[200];
            const size_t n1 = encodeBinaryFitted(m, a, lim, d1, sizeof d1), n2 = oracle::encodeBinaryFitted(m, b, lim, d2, sizeof d2);
            if (n1 != n2 || memcmp(a, b, n1) || strcmp(d1, d2)) { printf("fitted differs at case %d limit %zu: [%s] vs [%s]\n", i, lim, d1, d2); assert(false); }
            char s1[24], s2[24];   // a short list buffer ends in "..." the same way
            encodeBinaryFitted(m, a, lim, s1, sizeof s1);
            oracle::encodeBinaryFitted(m, b, lim, s2, sizeof s2);
            assert(!strcmp(s1, s2));
        }
    }
}

static void goldenDocsExample()
{
    // docs/lorawan.md: wind + rain + BME280 + 3 x DS18B20 + LiPo = 34 bytes
    Measurements m;
    m.status = 0x83;
    m.hasWind = true; m.windDirDeg = 247; m.windSpeed = 12.3f; m.windGust = 18.5f;
    m.hasRain = true; m.rainRate = 0; m.rainCycle = 0; m.rainSinceStart = 14.2f;
    m.hasBattery = true; m.batteryV = 3.98f;
    m.hasBme = true; m.humidityPct = 67.5f; m.bmeTemp = 21.3f; m.hasPressure = true; m.pressureQnh = 1013.2f; m.pressureAbs = 952.1f;
    for (int i = 0; i < 3; i++) { m.hasDs18b20[i] = true; m.ds18b20[i] = 18.6f + i; }
    uint8_t out[BIN_MAX_SIZE];
    assert(encodeBinary(m, out) == 34);
    assert(out[0] == 4 && out[1] == 0xFF && out[2] == 0xFF && out[3] == 0x01);   // version, mask: bits 0-14 present
    assert(out[4] == 0 && out[5] == 247 && out[6] == 0x04 && out[7] == 0xCE);   // wind direction 247, speed 1230
}

static void tableInvariants()
{
    uint64_t seen = 0;
    for (int g = 0; g < BIN_GROUP_COUNT; g++) {
        assert(!(seen & BIN_GROUPS[g].bits));   // a bit is in one group only
        seen |= BIN_GROUPS[g].bits;
    }
    int remap = 0;
    for (int i = 0; i < BIN_FIELD_COUNT; i++) {
        const BinFieldInfo& f = BIN_FIELDS[i];
        assert(binFieldSize(i) >= 1);
        if (f.group == BIN_NO_GROUP) { assert(i == BIN_STATUS); assert(!(seen & (1ULL << i))); }
        else assert(BIN_GROUPS[f.group].bits & (1ULL << i));   // the field's group lists the field
        if (f.remap) {
            remap++;
            assert(f.quantities != 0);
            assert(f.width != BW_U8X2);
        } else {
            assert(!f.remap);
        }
        // not remappable <=> no quantity, except slot 40 (energy or number) which is remappable
        assert((f.quantities != 0) == f.remap);
        assert(f.scale > 0 && f.scaleImp > 0);
        // a direction slot is a number of kind direction (VKIND_DIRECTION = 2)
        if (f.kind == VKIND_DIRECTION) assert(f.quantities == (1u << VQ_NUMBER));
    }
    assert(remap == 31);
    assert(seen == ((1ULL << BIN_FIELD_COUNT) - 1) - (1ULL << BIN_STATUS));
    for (int q = 0; q < VQ_COUNT; q++) assert(LW_QUANTITIES[q].exp10 <= 3 && LW_QUANTITIES[q].mul >= 1);
    // the drop order of the table names the same groups as the Measurements order
    Measurements m;
    m.debug = m.hasAuxPulses = m.hasAuxAin = m.hasSources = m.hasLight = m.hasUv = m.hasWind2 = m.hasFanRpm = m.hasOutputs = m.hasIoStatus = true;
    m.hasVe = m.hasBattery = m.hasBme = m.hasPressure = m.hasRain = m.hasWind = true;
    for (int i = 0; i < 3; i++) m.hasDs18b20[i] = true;
    BinValues bv = binFromMeasurements(m);
    for (;;) {
        const char* a = dropNextGroup(m);
        const char* b = binDropNextGroup(bv);
        assert((a == nullptr) == (b == nullptr));
        if (!a) break;
        assert(!strcmp(a, b));
    }
}

static BinValues randomV5()
{
    BinValues bv = binFromMeasurements(randomMeasurements());
    bv.version = 5;
    // remaps: random slots take or lose a value
    for (int k = 0; k < 6; k++) {
        const int bit = (int)rnd(BIN_FIELD_COUNT);
        if (!BIN_FIELDS[bit].remap) continue;
        if (coin()) binPut(bv, bit, rv() == rv() ? 1.0 : (double)rv()); else binClear(bv, bit);
        if (!std::isfinite(bv.v[bit])) bv.v[bit] = 0;
    }
    for (int i = 0; i < LW_CUSTOM_MAX; i++) {
        BinCustom& c = bv.c[i];
        c.on = coin();
        c.has = c.on && coin();
        c.code = (uint8_t)(rnd(VQ_COUNT) | (coin() ? 0x80 : 0));
        c.v = (double)rv();
        if (!std::isfinite(c.v)) c.v = 0;
    }
    return bv;
}

static void v5SizeAndShape()
{
    for (int i = 0; i < 50000; i++) {
        BinValues bv = randomV5();
        uint8_t out[BIN_MAX_SIZE];
        const size_t n = encodeBinaryValues(bv, out);
        assert(n <= BIN_MAX_SIZE);
        assert(n == lwPayloadSize(bv));
        assert(out[0] == 5);
        int present = 0;
        for (int c = 0; c < LW_CUSTOM_MAX; c++) if (bv.c[c].on && bv.c[c].has) present++;
        // the custom part is the tail: mask byte + the fields; none present = nothing
        size_t tail = 0;
        for (int c = 0; c < LW_CUSTOM_MAX; c++) if (bv.c[c].on && bv.c[c].has) tail += binCustomSize(bv.c[c]);
        BinValues plain = bv;
        for (int c = 0; c < LW_CUSTOM_MAX; c++) plain.c[c].has = false;
        assert(n == lwPayloadSize(plain) + (present ? 1 + tail : 0));
        // fitted: ends within the limit or has nothing left to drop but the status
        char dropped[200];
        uint8_t fit[BIN_MAX_SIZE];
        const size_t nf = encodeBinaryFittedValues(bv, fit, 51, dropped, sizeof dropped);
        if (nf > 51) { BinValues x = bv; while (binDropNextGroup(x)) {} assert(lwPayloadSize(x) == nf); }   // nothing left to drop
        // custom fields go right after debug, from the highest down
        BinValues y = bv;
        const char* g;
        bool debugDone = !(y.groupOn & 1u);
        int lastCustom = 9;
        while ((g = binDropNextGroup(y)) != nullptr) {
            if (!strcmp(g, "debug")) { assert(!debugDone); debugDone = true; continue; }
            if (!strncmp(g, "custom ", 7)) { assert(debugDone); const int k = g[7] - '0'; assert(k < lastCustom); lastCustom = k; continue; }
            assert(debugDone);
            for (int c = 0; c < LW_CUSTOM_MAX; c++) assert(!(y.c[c].on && y.c[c].has));   // the fixed groups only after every custom field
        }
    }
}

static void customWire()
{
    // a quantity's two-byte range and rounding, signed / unsigned, four bytes
    assert(lwRaw(VQ_VOLTAGE, 12.34) == 1234);
    assert(lwRaw(VQ_VOLTAGE, -1.5) == -150);
    assert(lwRaw(VQ_VOLTAGE, 1000) == 32767);                       // clamped, not wrapped
    assert(lwRaw(VQ_VOLTAGE, -1000) == -32768);
    assert(lwRaw(VQ_VOLTAGE | 0x80, 1000) == 100000);                // four bytes: the same scale
    assert(lwRaw(VQ_HUMIDITY, -5) == 0);                             // unsigned clamps at 0
    assert(lwRaw(VQ_HUMIDITY, 70000) == 65535);
    assert(lwRaw(VQ_ILLUMINANCE, 100001) == 50001 || lwRaw(VQ_ILLUMINANCE, 100001) == 50000);   // 2 lx steps
    assert(lwRaw(VQ_ILLUMINANCE, 100000) == 50000);
    assert(lwRaw(VQ_ILLUMINANCE, 200000) == 65535);                  // beyond 131 070 lx: clamped
    assert(lwRaw(VQ_ILLUMINANCE | 0x80, 200000) == 100000);
    assert(lwRaw(VQ_ENERGY, 12.3456) == 12346);
    assert(lwRaw(VQ_ENERGY, 100) == 65535);                          // 2 bytes: 0-65.535 kWh
    assert(lwRaw(VQ_ENERGY | 0x80, 100) == 100000);
    assert(lwRaw(VQ_POWER, -250.4) == -250);
    // a custom-only v5 payload
    BinValues bv;
    bv.version = 5;
    binPut(bv, BIN_STATUS, 0);
    bv.c[1].on = bv.c[1].has = true; bv.c[1].code = VQ_VOLTAGE; bv.c[1].v = 12.34;
    bv.c[4].on = bv.c[4].has = true; bv.c[4].code = VQ_ENERGY | 0x80; bv.c[4].v = 1234.5;
    bv.c[6].on = true;   // configured, no value now: costs nothing
    uint8_t out[BIN_MAX_SIZE];
    const size_t n = encodeBinaryValues(bv, out);
    const uint8_t expect[] = { 5, 0x40, 0, /* custom mask */ 0x12, VQ_VOLTAGE, 0x04, 0xD2, VQ_ENERGY | 0x80, 0x00, 0x12, 0xD6, 0x44 };
    assert(n == sizeof expect && !memcmp(out, expect, n));
    // remap-only v5: the v4 bytes with version 5, no custom part
    BinValues r = binFromMeasurements(Measurements());
    uint8_t a[BIN_MAX_SIZE], b[BIN_MAX_SIZE];
    const size_t n4 = encodeBinaryValues(r, a);
    r.version = 5;
    const size_t n5 = encodeBinaryValues(r, b);
    assert(n4 == n5 && b[0] == 5 && !memcmp(a + 1, b + 1, n4 - 1));
    // dropping a custom field when it does not fit
    char dropped[100];
    bv.c[6].has = true; bv.c[6].code = VQ_NUMBER; bv.c[6].v = 1;
    const size_t nf = encodeBinaryFittedValues(bv, out, n, dropped, sizeof dropped);
    assert(nf <= n && !strcmp(dropped, "custom 7"));
    assert(encodeBinaryFittedValues(bv, out, 3, dropped, sizeof dropped) == 3 && !strcmp(dropped, "custom 7, custom 5, custom 2"));
}

int main()
{
    tableInvariants();
    goldenDocsExample();
    customWire();
    v5SizeAndShape();
    v4SameAsOracle();
    puts("payloadfields ok");
    return 0;
}
