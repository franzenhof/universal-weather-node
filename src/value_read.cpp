#include "value_read.h"
#include "value_meta.h"
#include <Arduino.h>
#include "board_table.h"
#include "computed.h"
#include "globals.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "sources.h"
#include "net_sensor.h"
#include "net_uwn.h"
#include <string.h>

unsigned long valueFreshMs(uint32_t owner)
{
    if (btIsBoardId(owner)) return BT_FRESH_MS;
    if (compSlotOfId(owner) >= 0) {   // a computed value: written every measurement cycle, a missing formula value is "no value" at once
        const unsigned long k = 3UL * (unsigned long)gCfg.measureSec * 1000UL;
        return k > SRC_RF_FRESH_MS ? k : SRC_RF_FRESH_MS;
    }
    const int ns = netSlotOfId(owner);
    if (ns >= 0) return netFreshMs(gCfg.net[ns]);   // a network slot's own window
    unsigned long ms = SRC_RF_FRESH_MS;   // a table sensor: its family's window (read in place: no copy, no allocation)
    rfWith(owner, [&](const RfSensorReading& r) { ms = rfFreshMs(r); });
    return ms;
}

bool netValueMeta(uint32_t owner, const char* key, uint8_t& quantity, uint8_t& kind)
{
    const int ns = netSlotOfId(owner);
    if (ns < 0) return false;
    if (gCfg.net[ns].format == NET_FMT_TTN || gCfg.net[ns].format == NET_FMT_LINK) return netTtnMeta(ns, key, quantity, kind);   // the decoder's fields and the custom fields
    return gCfg.net[ns].format == NET_FMT_UWN && netUwnMeta(key, quantity, kind);
}

void vrdExpire(uint32_t nowMs) { vpExpire(nowMs, valueFreshMs); }

namespace {
// "batt": the receiver's battery flag of a table entry (no measured value, not in the pool): value and the packet's time.
bool battRead(uint32_t owner, float& v, unsigned long& at)
{
    return rfWith(owner, [&](const RfSensorReading& r) { v = r.batteryOk ? 1.0f : 0.0f; at = r.lastMs; });
}

// The owner's pool sample of key: false = no slot / never a number / reset (an expired one is still a sample).
bool sampleOf(uint32_t owner, const char* key, VpSample& s)
{
    const int slot = vpFind(owner, key);
    return slot >= 0 && vpRead(slot, s) && (s.has || s.expired);
}
} // namespace

bool vrdRead(uint32_t owner, const char* key, float& v, uint32_t& ageMs)
{
    if (!owner || !key) return false;
    if (!strcmp(key, "batt")) {
        unsigned long at = 0;
        if (!battRead(owner, v, at)) return false;
        ageMs = (uint32_t)(millis() - at);
        return true;
    }
    VpSample s;
    if (!sampleOf(owner, key, s) || !s.has) return false;
    const uint32_t age = (uint32_t)millis() - s.atMs;
    if (age > valueFreshMs(owner)) return false;
    v = s.v;
    ageMs = age;
    return true;
}

bool vrdPeek(uint32_t owner, const char* key, float& v, bool& fresh)
{
    if (!owner || !key) return false;
    VpSample s;
    if (!sampleOf(owner, key, s)) return false;
    v = s.v;
    fresh = s.has && (uint32_t)millis() - s.atMs <= valueFreshMs(owner);
    return true;
}

bool vrdReceived(uint32_t owner)
{
    if (!owner) return false;
    if (rfIndexOf(owner) >= 0) return true;
    int slots[VP_PER_OWNER];
    const int n = vpOwnerSlots(owner, slots, VP_PER_OWNER);
    if (!n) return false;
    const unsigned long fresh = valueFreshMs(owner);
    const uint32_t now = (uint32_t)millis();
    for (int i = 0; i < n; i++) {
        VpSample s;
        if (vpRead(slots[i], s) && s.has && now - s.atMs <= fresh) return true;
    }
    return false;
}

bool vrdAge(uint32_t owner, const char* key, uint32_t& ageMs)
{
    if (!owner || !key) return false;
    if (!strcmp(key, "batt")) {
        float v;
        unsigned long at = 0;
        if (!battRead(owner, v, at)) return false;
        ageMs = (uint32_t)(millis() - at);
        return true;
    }
    VpSample s;
    if (!sampleOf(owner, key, s) || !s.has) return false;
    ageMs = (uint32_t)millis() - s.atMs;
    return true;
}

int vrdKeys(uint32_t owner, char (*keys)[VP_KEY_LEN], int max)
{
    int n = 0;
    // the fixed keys in table order (not the order the packets brought them); like the other keys: listed while the slot exists,
    // also when it holds "no value" now (vpPutNone) - the list shows it as such instead of dropping the row
    for (int k = 0; k < VK_COUNT && n < max; k++)
        if (vpFind(owner, RF_KEYS[k].key) >= 0) { strncpy(keys[n], RF_KEYS[k].key, VP_KEY_LEN - 1); keys[n][VP_KEY_LEN - 1] = '\0'; n++; }
    int slots[VP_PER_OWNER];
    const int c = vpOwnerSlots(owner, slots, VP_PER_OWNER);
    for (int i = 0; i < c && n < max; i++) {
        char key[VP_KEY_LEN];
        if (!vpKeyOf(slots[i], key) || vrdIsFixedKey(key)) continue;
        memcpy(keys[n++], key, VP_KEY_LEN);
    }
    return n;
}
