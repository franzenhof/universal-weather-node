#include "sensor_totals.h"
#include "rf_sensors.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <string.h>

SensorTotals gSensorTotals;
volatile bool gSensorTotalsDirty = false;

namespace {
portMUX_TYPE totalsMux = portMUX_INITIALIZER_UNLOCKED;
constexpr uint8_t ST_HEAT_MAX_STEP = 50;   // = rfHeatCountStep()

void putU32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
uint32_t getU32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
void putF(uint8_t* p, float f) { uint32_t v; memcpy(&v, &f, 4); putU32(p, v); }
float getF(const uint8_t* p) { const uint32_t v = getU32(p); float f; memcpy(&f, &v, 4); return f; }
} // namespace

void stLock()   { portENTER_CRITICAL(&totalsMux); }
void stUnlock() { portEXIT_CRITICAL(&totalsMux); }

SensorTotal* stFind(SensorTotals& s, const char* internalId)
{
    if (!internalId || !internalId[0]) return nullptr;
    for (SensorTotal& c : s.t) if (!strcmp(c.internalId, internalId)) return &c;
    return nullptr;
}

SensorTotal* stGet(SensorTotals& s, const char* internalId)
{
    if (SensorTotal* c = stFind(s, internalId)) return c;
    if (!internalId || !internalId[0]) return nullptr;
    for (SensorTotal& c : s.t)
        if (!c.internalId[0]) { c = SensorTotal(); strlcpy(c.internalId, internalId, sizeof(c.internalId)); return &c; }
    return nullptr;
}

bool stPrune(SensorTotals& s, const LogicalSensorTable& t)
{
    bool dropped = false;
    for (SensorTotal& c : s.t)
        if (c.internalId[0] && lsFindByInternalId(t, c.internalId) < 0) { c = SensorTotal(); dropped = true; }
    return dropped;
}

void stRain(SensorTotal& c, uint32_t radioId, float rawMm, float deltaMm, bool first, float restartCapMm)
{
    const bool sameSensor = c.rainRawKnown && c.radioId == radioId;
    if (!c.hasRain) { c.rainMm = rawMm; c.hasRain = true; }   // the start: the sensor's own counter
    else if (!first) c.rainMm += deltaMm;
    else if (sameSensor && rawMm > c.rainRawMm && rawMm - c.rainRawMm <= restartCapMm) c.rainMm += rawMm - c.rainRawMm;
    c.radioId = radioId;
    c.rainRawMm = rawMm;
    c.rainRawKnown = true;
}

void stHeat(SensorTotal& c, uint32_t radioId, uint8_t raw)
{
    const bool sameSensor = c.heatRawKnown && c.radioId == radioId;
    if (!c.hasHeat) { c.heat = raw; c.hasHeat = true; }
    else if (sameSensor) {
        const uint8_t d = (uint8_t)(raw - c.heatRaw);   // 8-bit wrap
        if (d <= ST_HEAT_MAX_STEP) c.heat += d;
    }
    c.radioId = radioId;
    c.heatRaw = raw;
    c.heatRawKnown = true;
}

float stRestartCapMm(float minutesSinceSave)
{
    const float scaled = 2.0f * minutesSinceSave;
    return scaled > 5.0f ? scaled : 5.0f;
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
    if (count > LS_MAX || len != 5 + (size_t)count * ST_RECORD_BYTES) return false;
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

__attribute__((weak)) bool sensorTotalsEpoch(uint32_t& t)
{
    t = 0;
    return false;
}

namespace {
// The ★ entry of a radio ID, "" = not ★ (logical sensor table under its own lock)
bool internalIdOf(uint32_t radioId, char out[LS_INTERNAL_ID_LEN + 1])
{
    LsGuard g;
    const int ls = lsFindByRadioId(gLogicalSensors, radioId);
    if (ls < 0) return false;
    memcpy(out, gLogicalSensors.s[ls].internalId, LS_INTERNAL_ID_LEN + 1);
    return true;
}
} // namespace

void sensorTotalsRain(RfSensorReading& r, float deltaMm, bool first)
{
    char iid[LS_INTERNAL_ID_LEN + 1];
    if (!internalIdOf(r.id, iid)) { r.hasRainNode = false; return; }
    float cap = stRestartCapMm(-1.0f);
    uint32_t now;
    if (first && gSensorTotals.savedEpoch && sensorTotalsEpoch(now) && now > gSensorTotals.savedEpoch)
        cap = stRestartCapMm((now - gSensorTotals.savedEpoch) / 60.0f);
    StGuard g;
    SensorTotal* c = stGet(gSensorTotals, iid);
    if (!c) return;
    const float before = c->rainMm;
    stRain(*c, r.id, r.rainTotalMm, deltaMm, first, cap);
    r.hasRainNode = true;
    r.rainNodeMm = c->rainMm;
    if (c->rainMm != before || first) gSensorTotalsDirty = true;
}

void sensorTotalsHeat(RfSensorReading& r)
{
    if (!r.hasHeatCount) return;
    char iid[LS_INTERNAL_ID_LEN + 1];
    if (!internalIdOf(r.id, iid)) return;
    StGuard g;
    SensorTotal* c = stGet(gSensorTotals, iid);
    if (!c) return;
    const uint32_t before = c->heat;
    const bool wasKnown = c->heatRawKnown;
    stHeat(*c, r.id, r.heatRaw);
    r.heatCount = c->heat;
    if (c->heat != before || !wasKnown) gSensorTotalsDirty = true;
}

bool sensorTotalsSetRain(const char* internalId, float mm)
{
    StGuard g;
    SensorTotal* c = stGet(gSensorTotals, internalId);
    if (!c) return false;
    c->rainMm = mm;
    c->hasRain = true;
    gSensorTotalsDirty = true;
    return true;
}

bool sensorTotalsSetHeat(const char* internalId, uint32_t n)
{
    StGuard g;
    SensorTotal* c = stGet(gSensorTotals, internalId);
    if (!c) return false;
    c->heat = n;
    c->hasHeat = true;
    gSensorTotalsDirty = true;
    return true;
}

bool sensorTotalsGet(const char* internalId, SensorTotal& out)
{
    StGuard g;
    const SensorTotal* c = stFind(gSensorTotals, internalId);
    if (!c) return false;
    out = *c;
    return true;
}
