#include "counter_legacy.h"
#include <Arduino.h>
#include <string.h>

namespace {
void putU32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
uint32_t getU32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
void putF(uint8_t* p, float f) { uint32_t v; memcpy(&v, &f, 4); putU32(p, v); }
float getF(const uint8_t* p) { const uint32_t v = getU32(p); float f; memcpy(&f, &v, 4); return f; }
} // namespace

const SensorTotal* stFind(const SensorTotals& s, const char* internalId)
{
    if (!internalId || !internalId[0]) return nullptr;
    for (const SensorTotal& c : s.t) if (!strcmp(c.internalId, internalId)) return &c;
    return nullptr;
}

SensorTotal* stGet(SensorTotals& s, const char* internalId)
{
    if (const SensorTotal* c = stFind(s, internalId)) return const_cast<SensorTotal*>(c);
    if (!internalId || !internalId[0]) return nullptr;
    for (SensorTotal& c : s.t)
        if (!c.internalId[0]) { c = SensorTotal(); strlcpy(c.internalId, internalId, sizeof(c.internalId)); return &c; }
    return nullptr;
}

// record: id[8] radioId[4] flags[1] rainMm[4] rainRawMm[4] heat[4] heatRaw[1]
size_t stPack(const SensorTotals& s, uint8_t* out, size_t len)
{
    static_assert(LS_INTERNAL_ID_LEN + 1 == 8, "record layout");
    if (len < 6) return 0;
    size_t n = 6;
    uint8_t count = 0;
    for (const SensorTotal& c : s.t) {
        if (!c.internalId[0]) continue;
        if (n + ST_RECORD_BYTES > len) return 0;
        uint8_t* p = out + n;
        memset(p, 0, ST_RECORD_BYTES);
        memcpy(p, c.internalId, strlen(c.internalId));
        putU32(p + 8, c.radioId);
        p[12] = (c.hasRain ? 1 : 0) | (c.rainRawKnown ? 2 : 0) | (c.hasHeat ? 4 : 0) | (c.heatRawKnown ? 8 : 0);
        putF(p + 13, c.rainMm);
        putF(p + 17, c.rainRawMm);
        putU32(p + 21, c.heat);
        p[25] = c.heatRaw;
        n += ST_RECORD_BYTES;
        count++;
    }
    out[0] = 0;   // the version byte: written by the caller (STORED_SENSOR_TOTALS_VERSION)
    out[1] = count;
    putU32(out + 2, s.savedEpoch);
    return n;
}

bool stUnpack(const uint8_t* payload, size_t len, SensorTotals& s)
{
    if (len < 5) return false;
    const uint8_t count = payload[0];
    if (count > LS_MINE_MAX || len != 5 + (size_t)count * ST_RECORD_BYTES) return false;
    SensorTotals r;
    r.savedEpoch = getU32(payload + 1);
    for (int i = 0; i < count; i++) {
        const uint8_t* p = payload + 5 + i * ST_RECORD_BYTES;
        SensorTotal& c = r.t[i];
        memcpy(c.internalId, p, LS_INTERNAL_ID_LEN);
        c.internalId[LS_INTERNAL_ID_LEN] = '\0';
        if (!lsIsInternalId(c.internalId)) return false;
        c.radioId = getU32(p + 8);
        c.hasRain = p[12] & 1; c.rainRawKnown = p[12] & 2; c.hasHeat = p[12] & 4; c.heatRawKnown = p[12] & 8;
        c.rainMm = getF(p + 13);
        c.rainRawMm = getF(p + 17);
        c.heat = getU32(p + 21);
        c.heatRaw = p[25];
    }
    s = r;
    return true;
}

