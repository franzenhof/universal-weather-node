#include "VevorDecoder.h"

namespace {
uint8_t sum8(const uint8_t* b, size_t n)
{
    uint8_t s = 0;
    for (size_t i = 0; i < n; i++) s = (uint8_t)(s + b[i]);
    return s;
}
// a field byte as sent (+1) -> its value, and back (a value byte above 0xFE cannot be sent)
inline uint8_t unoff(uint8_t x) { return (uint8_t)(x - 1); }
inline uint8_t off(uint8_t v)   { return (uint8_t)((v > 0xFE ? 0xFE : v) + 1); }
// a 16-bit field value -> two bytes of at most 0xFE each, clamped
inline void put16(uint8_t* p, uint32_t v)
{
    uint32_t hi = v >> 8, lo = v & 0xFF;
    if (hi > 0xFE) { hi = 0xFE; lo = 0xFE; }
    if (lo > 0xFE) lo = 0xFE;
    p[0] = off((uint8_t)hi);
    p[1] = off((uint8_t)lo);
}
inline uint32_t clampU(float v, uint32_t max) { return v <= 0 ? 0 : v >= (float)max ? max : (uint32_t)(v + 0.5f); }
}

const char* vevorCheckName(VevorCheck c)
{
    switch (c) {
        case VEVOR_OK:        return "sum ok, counter ok";
        case VEVOR_E_SHORT:   return "frame too short";
        case VEVOR_E_HEADER:  return "no AA header";
        case VEVOR_E_SUM:     return "sum wrong";
        case VEVOR_E_COUNTER: return "counter check wrong";
        case VEVOR_E_RANGE:   return "sum ok, values impossible";
    }
    return "?";
}

VevorCheck vevorCheck(const uint8_t* b, size_t len)
{
    if (len < VEVOR_FRAME_LEN) return VEVOR_E_SHORT;
    if (b[0] != VEVOR_HEADER) return VEVOR_E_HEADER;
    if (sum8(b, 19) != b[19]) return VEVOR_E_SUM;
    if ((uint8_t)(b[18] + 1) != b[20]) return VEVOR_E_COUNTER;
    return VEVOR_OK;
}

VevorCheck vevorDecode(const uint8_t* b, size_t len, VevorFrame& f)
{
    const VevorCheck c = vevorCheck(b, len);
    if (c != VEVOR_OK) return c;
    VevorFrame o;
    o.channel    = b[1] & 0x0F;
    o.id         = (uint16_t)(b[2] << 8 | b[3]);
    o.batteryLow = b[4] & 0x80;
    o.tempC      = ((int)((b[5] & 0x0F) << 8 | b[6]) - 500) / 10.0f;
    o.humidity   = b[7];
    o.windKmh    = (float)(unoff(b[8]) << 8 | unoff(b[9])) / 8.333f;
    o.gustKmh    = b[10] / 1.25f;
    o.dirDeg     = (uint16_t)((unoff(b[11]) & 0x0F) << 8 | unoff(b[12]));
    o.rainSteps  = (uint16_t)(unoff(b[13]) << 8 | unoff(b[14]));
    o.rainMm     = o.rainSteps * VEVOR_RAIN_MM_PER_STEP;
    const int uv = (b[15] & 0x1F) - 1;
    o.uvIndex    = uv < 0 ? 0 : (uint8_t)uv;
    const uint16_t light = (uint16_t)(unoff(b[16]) << 8 | unoff(b[17]));
    o.lux        = (uint32_t)(light & 0x7FFF) * ((light & 0x8000) ? 10u : 1u);
    o.counter    = b[18];
    if (!o.humidity || o.humidity > 100 || o.dirDeg > 359 || o.tempC < -40.0f || o.tempC > 80.0f) return VEVOR_E_RANGE;
    f = o;
    return VEVOR_OK;
}

void vevorEncode(const VevorFrame& f, uint8_t* out)
{
    out[0]  = VEVOR_HEADER;
    out[1]  = f.channel & 0x0F;
    out[2]  = (uint8_t)(f.id >> 8);
    out[3]  = (uint8_t)f.id;
    out[4]  = f.batteryLow ? 0x9D : 0x1D;   // the other bits as in the published example frame
    const uint32_t t = clampU(f.tempC * 10.0f + 500.0f, 0x0FFF);
    out[5]  = (uint8_t)(t >> 8);
    out[6]  = (uint8_t)t;
    out[7]  = f.humidity;
    put16(out + 8, clampU(f.windKmh * 8.333f, 0xFEFE));
    out[10] = (uint8_t)clampU(f.gustKmh * 1.25f, 0xFF);
    const uint32_t d = f.dirDeg > 359 ? 359 : f.dirDeg;
    out[11] = off((uint8_t)(d >> 8));
    out[12] = off((uint8_t)d);
    put16(out + 13, f.rainSteps);
    out[15] = (uint8_t)((f.uvIndex > 30 ? 30 : f.uvIndex) + 1);
    uint32_t light = f.lux <= 0x7FFF ? f.lux : (0x8000u | (f.lux / 10 > 0x7EFE ? 0x7EFE : f.lux / 10));
    put16(out + 16, light);
    out[18] = f.counter;
    out[19] = sum8(out, 19);
    out[20] = (uint8_t)(f.counter + 1);
}
