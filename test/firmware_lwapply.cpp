// The LoRaWAN payload configuration applied to one uplink's values (src/lw_apply.cpp) with a fake value reader.
#include "lw_apply.h"
#include "out_fields.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

struct Fake { const char* ref; float v; uint8_t q; };
static const Fake FAKE[] = {
    { "station.temp", 20.0f, VQ_TEMPERATURE }, { "@L3F9A2C.temp", 5.0f, VQ_TEMPERATURE }, { "station.wind", 10.0f, VQ_WIND_SPEED },
    { "@L3F9A2C.volt", 12.34f, VQ_VOLTAGE }, { "@L3F9A2C.kwh", 1234.5f, VQ_ENERGY }, { "@L3F9A2C.lux", 99000.0f, VQ_ILLUMINANCE },
    { "@L3F9A2C.nan", NAN, VQ_NUMBER },
};
static bool rd(const char* ref, float& v, void*) { for (const Fake& f : FAKE) if (!strcmp(f.ref, ref)) { v = f.v; return true; } return false; }
static uint8_t qty(const char* ref, void*) { for (const Fake& f : FAKE) if (!strcmp(f.ref, ref)) return f.q; return VQ_NUMBER; }
static float out(uint8_t unit, float m, void*)
{
    switch (unit) {   // imperial output: F, mph
        case BU_TEMP: return m * 1.8f + 32.0f;
        case BU_WIND: return m * 2.23694f;
        default: return m;
    }
}
static const LwSource SRC = { rd, qty, out, nullptr };

static char rows[OF_FIELDS_MAX][VR_TEXT_MAX];
static void defaults() { OutRefs* e = new OutRefs(); for (int i = 0; i < LW_ROWS; i++) ofRefOf(*e, OFT_LORAWAN, i, rows[i], VR_TEXT_MAX); delete e; }
static void setRef(const char* id, const char* ref) { const int i = ofFieldIndex(OFT_LORAWAN, id); assert(i >= 0 && ofRefValid(OFT_LORAWAN, i, ref)); strcpy(rows[i], ref); }

static Measurements meas()
{
    Measurements m;
    m.status = 0x40 | 0x03;
    m.hasDs18b20[0] = m.hasDs18b20[1] = true; m.ds18b20[0] = 50.0f; m.ds18b20[1] = 51.0f;   // no #2
    m.hasWind = true; m.windSpeed = 9.0f; m.windGust = 12.0f; m.windDirDeg = 90;
    return m;
}

int main()
{
    // nothing configured: the values stay as they are, version 4
    {
        defaults();
        BinValues a = binFromMeasurements(meas()), b = a;
        lwApply(b, rows, 0xFF, SRC);
        uint8_t x[BIN_MAX_SIZE], y[BIN_MAX_SIZE];
        const size_t nx = encodeBinaryValues(a, x), ny = encodeBinaryValues(b, y);
        assert(nx == ny && !memcmp(x, y, nx) && b.version == 4);
    }
    // off: the slot is absent, the payload stays version 4
    {
        defaults(); setRef("ds2", "");
        BinValues b = binFromMeasurements(meas());
        lwApply(b, rows, 0, SRC);
        assert(!(b.present & (1ULL << BIN_DS18B20_1)) && (b.present & (1ULL << BIN_DS18B20_0)) && b.version == 4);
    }
    // a remapped slot takes the value in the output unit (F); a slot of an absent group (#2) is switched on with its group
    {
        defaults(); setRef("ds2", "station.temp"); setRef("ds3", "@L3F9A2C.temp");
        BinValues b = binFromMeasurements(meas());
        lwApply(b, rows, 0, SRC);
        assert(b.version == 5);
        assert((b.present & (1ULL << BIN_DS18B20_1)));
        assert(fabs(b.v[BIN_DS18B20_1] - 68.0) < 0.01 && fabs(b.v[BIN_DS18B20_2] - 41.0) < 0.01);
        assert((b.present & (1ULL << BIN_DS18B20_2)) && (b.groupOn & (1u << 12)));   // DS18B20 #2 group
        // dropping the group drops the remapped value with it
        BinValues d = b;
        while (binDropNextGroup(d)) { if (!(d.present & (1ULL << BIN_DS18B20_2))) break; }
        assert(!(d.present & (1ULL << BIN_DS18B20_2)));
        // wind: m/s -> mph
        setRef("gust", "station.wind");
        BinValues w = binFromMeasurements(meas());
        lwApply(w, rows, 0, SRC);
        assert(fabs(w.v[BIN_WIND_GUST] - 22.3694) < 0.01);
    }
    // no value now (unknown / NaN reference): the slot is left out
    {
        defaults(); setRef("ds1", "@L3F9A2C.nan"); setRef("ds2", "@L3F9A2C.unknown");
        BinValues b = binFromMeasurements(meas());
        lwApply(b, rows, 0, SRC);
        assert(!(b.present & (1ULL << BIN_DS18B20_0)) && !(b.present & (1ULL << BIN_DS18B20_1)) && b.version == 5);
    }
    // custom fields: the quantity of the value, the 4-byte bit, a field without a value costs nothing
    {
        defaults(); setRef("c1", "@L3F9A2C.volt"); setRef("c3", "@L3F9A2C.kwh"); setRef("c4", "@L3F9A2C.unknown"); setRef("c5", "@L3F9A2C.lux");
        BinValues b = binFromMeasurements(meas());
        lwApply(b, rows, /* c3 and c5 four bytes, c2 (not configured) too */ 0x02 | 0x04 | 0x10, SRC);
        assert(b.version == 5);
        assert(b.c[0].on && b.c[0].has && b.c[0].code == VQ_VOLTAGE && fabs(b.c[0].v - 12.34) < 1e-5);
        assert(!b.c[1].on);                                           // c2 unset: its wide bit means nothing
        assert(b.c[2].on && b.c[2].has && b.c[2].code == (VQ_ENERGY | 0x80));
        assert(b.c[3].on && !b.c[3].has);                             // configured, no value now
        assert(b.c[4].has && b.c[4].code == (VQ_ILLUMINANCE | 0x80));
        uint8_t o[BIN_MAX_SIZE];
        const size_t n = encodeBinaryValues(b, o);
        assert(n == lwPayloadSize(b) && o[0] == 5);
        // the custom part: mask 0b10101, voltage 2 bytes, energy 4 bytes (1234500), light 4 bytes (99000 lx at 2 lx a step = 49500)
        const size_t tail = 1 + 3 + 5 + 5;
        assert(o[n - tail] == 0x15 && o[n - tail + 1] == VQ_VOLTAGE && o[n - tail + 2] == 0x04 && o[n - tail + 3] == 0xD2);
    }
    puts("lwapply ok");
    return 0;
}
