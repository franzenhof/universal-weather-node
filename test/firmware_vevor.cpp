// VEVOR 7-in-1 decoder / encoder (lib/VevorSensorReceiver): the example frame published with rtl_433's
// decoder (only the frame, as test data), the checks, value ranges and an encode -> decode round trip.
#include "VevorDecoder.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

static bool near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }

int main()
{
    // the published example: AA header, then the 20 bytes the decoder reads (the rest of the burst is not decoded)
    const uint8_t ex[VEVOR_FRAME_LEN] = { 0xAA, 0x00, 0xF8, 0xF7, 0x9D, 0x02, 0xE3, 0x32, 0x01, 0x0E, 0x03,
                                          0x02, 0x0B, 0x01, 0x38, 0x02, 0x39, 0x7A, 0x86, 0xE0, 0x87 };
    VevorFrame f;
    assert(vevorDecode(ex, sizeof(ex), f) == VEVOR_OK);
    assert(f.id == 0xF8F7 && f.channel == 0 && f.batteryLow);   // 0x9D: bit 7 set (meaning not confirmed)
    assert(near(f.tempC, 23.9f) && f.humidity == 50);
    assert(near(f.windKmh, 13 / 8.333f) && near(f.gustKmh, 2.4f) && f.dirDeg == 266);
    assert(f.rainSteps == 55 && near(f.rainMm, 55 * 0.233f, 0.001f));
    assert(f.uvIndex == 1 && f.lux == 14457 && f.counter == 0x86);

    // checks: header, sum, counter, short
    uint8_t b[VEVOR_FRAME_LEN];
    memcpy(b, ex, sizeof(b)); b[0] = 0x55;  assert(vevorCheck(b, sizeof(b)) == VEVOR_E_HEADER);
    memcpy(b, ex, sizeof(b)); b[7] ^= 1;    assert(vevorCheck(b, sizeof(b)) == VEVOR_E_SUM);
    memcpy(b, ex, sizeof(b)); b[20] ^= 1;   assert(vevorCheck(b, sizeof(b)) == VEVOR_E_COUNTER);
    assert(vevorCheck(ex, VEVOR_FRAME_LEN - 1) == VEVOR_E_SHORT);
    // impossible values with a matching sum: refused
    memcpy(b, ex, sizeof(b)); b[7] = 0;     b[19] = 0; for (int i = 0; i < 19; i++) b[19] = (uint8_t)(b[19] + b[i]);
    assert(vevorDecode(b, sizeof(b), f) == VEVOR_E_RANGE);

    // the encoder reproduces the example frame byte for byte
    VevorFrame e;
    e.id = 0xF8F7; e.batteryLow = true; e.tempC = 23.9f; e.humidity = 50; e.windKmh = 13 / 8.333f; e.gustKmh = 2.4f;
    e.dirDeg = 266; e.rainSteps = 55; e.uvIndex = 1; e.lux = 14457; e.counter = 0x86;
    uint8_t out[VEVOR_FRAME_LEN];
    vevorEncode(e, out);
    assert(!memcmp(out, ex, sizeof(ex)));

    // round trips: negative temperature, calm wind (fields with value bytes 0 are sent as 01), bright light (x10), counter wrap
    struct Case { float t; uint8_t h; float w, g; uint16_t d, rain; uint8_t uv; uint32_t lux; uint8_t cnt; uint8_t ch; };
    const Case cases[] = { { -12.3f, 91, 0, 0, 0, 0, 0, 0, 0xFF, 3 },
                           { 35.0f, 20, 40.0f, 61.6f, 359, 0xFE00, 11, 120000, 0x10, 0 },
                           { 0.0f, 100, 5.5f, 8.0f, 180, 0x0100, 3, 32000, 0x7F, 15 } };
    for (const Case& c : cases) {
        VevorFrame in;
        in.channel = c.ch; in.id = 0x1234; in.tempC = c.t; in.humidity = c.h; in.windKmh = c.w; in.gustKmh = c.g;
        in.dirDeg = c.d; in.rainSteps = c.rain; in.uvIndex = c.uv; in.lux = c.lux; in.counter = c.cnt;
        vevorEncode(in, out);
        for (int i : { 8, 9, 11, 12, 13, 14, 16, 17 }) assert(out[i] != 0);   // "+1" fields never carry 0x00
        VevorFrame o;
        assert(vevorDecode(out, sizeof(out), o) == VEVOR_OK);
        assert(o.channel == c.ch && o.id == 0x1234 && near(o.tempC, c.t, 0.06f) && o.humidity == c.h);
        assert(near(o.windKmh, c.w, 0.07f) && near(o.gustKmh, c.g, 0.41f) && o.dirDeg == c.d && o.rainSteps == c.rain);
        assert(o.uvIndex == c.uv && o.counter == c.cnt);
        assert(c.lux <= 0x7FFF ? o.lux == c.lux : (o.lux / 10 == c.lux / 10));
    }
    printf("vevor: example frame, checks, encoder and round trips ok\n");
    return 0;
}
