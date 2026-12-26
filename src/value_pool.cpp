#include "value_pool.h"
#include <atomic>
#include "seqlock.h"
#include "locks.h"
#include <mutex>
#include <stdlib.h>
#include <string.h>

const VpQuantityInfo VP_QUANTITIES[VQ_COUNT] = {
    //  key               unit    step   hstep  zero   dec kind      HA device_class
    { "number",        "",     0.01f, 0.0f,  false, 2, PK_PLAIN, nullptr },
    { "temperature",   "\xC2\xB0" "C", 0.1f, 0.1f, false, 1, PK_TEMP, "temperature" },
    { "humidity",      "%",    0.1f,  0.1f,  false, 1, PK_PLAIN, "humidity" },
    { "pressure",      "hPa",  0.1f,  0.1f,  false, 1, PK_PRESS, "pressure" },
    { "voltage",       "V",    0.01f, 0.01f, false, 2, PK_PLAIN, "voltage" },
    { "current",       "A",    0.01f, 0.01f, false, 2, PK_PLAIN, "current" },
    { "power",         "W",    0.1f,  0.0f,  false, 1, PK_PLAIN, "power" },
    { "soil_moisture", "%",    0.1f,  0.1f,  false, 1, PK_PLAIN, "moisture" },
    { "co2",           "ppm",  1.0f,  1.0f,  false, 0, PK_PLAIN, "carbon_dioxide" },
    { "pm",            "\xC2\xB5g/m\xC2\xB3", 0.1f, 0.1f, true, 1, PK_PLAIN, "pm25" },
    { "illuminance",   "lx",   10.0f, 10.0f, true,  0, PK_PLAIN, "illuminance" },   // int16 column: 327 klx
    { "percent",       "%",    0.1f,  0.1f,  false, 1, PK_PLAIN, nullptr },
    { "wind_speed",    "m/s",  0.1f,  0.01f, true,  1, PK_SPEED, "wind_speed" },
    { "distance",      "m",    1.0f,  1.0f,  false, 0, PK_PLAIN, "distance" },
    // Home Assistant has no certain device class for g/m3 in every release: none, the unit says it
    { "absolute_humidity", "g/m\xC2\xB3", 0.01f, 0.01f, false, 1, PK_PLAIN, nullptr },
    { "vpd",           "kPa",  0.01f, 0.01f, true,  2, PK_PLAIN, "pressure" },
    // history: 0.01 mm per bucket (327 mm), a 0.254 mm tip is not rounded to 0.3
    { "precipitation", "mm",   0.1f,  0.01f, true,  1, PK_RAIN,  "precipitation" },
    { "precipitation_rate", "mm/h", 0.1f, 0.0f, true, 1, PK_RATE, "precipitation_intensity" },
    { "uv_index",      "",     0.1f,  0.1f,  true,  1, PK_PLAIN, nullptr },   // history: int16 x 0.1, a chart starts at 0
    { "energy",        "kWh",  0.01f, 0.0f,  false, 2, PK_PLAIN, "energy" },   // history: float32 (totals grow beyond an int16 column)
    // the resolution of the plain number it was (a recorded trend column keeps its format); HA has no device class for a difference
    { "temp_delta",    "\xC2\xB0" "C", 0.01f, 0.0f, false, 1, PK_TEMP_DELTA, nullptr },
};

int vpQuantityByKey(const char* key)
{
    if (!key) return -1;
    for (int i = 0; i < VQ_COUNT; i++) if (!strcmp(key, VP_QUANTITIES[i].key)) return i;
    return -1;
}

bool vpMakeKey(const char* in, char out[VP_KEY_LEN])
{
    size_t n = 0;
    out[0] = '\0';
    if (!in) return false;
    for (; *in && n < VP_KEY_LEN - 1; in++) {
        char c = *in;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) c = '_';
        if (c == '_' && (n == 0 || out[n - 1] == '_')) continue;   // no leading / doubled '_'
        out[n++] = c;
    }
    while (n && out[n - 1] == '_') n--;
    out[n] = '\0';
    return n > 0;
}

namespace {
// One slot (SeqBox: written only by the writer mutex holder, read as a copy).
struct SlotData {
    uint32_t owner;           // 0 = free
    uint32_t atMs;
    float    v;
    uint16_t order;           // arrival order inside the owner
    uint8_t  has : 1;
    uint8_t  expired : 1;     // has was cleared by vpExpire(): v / atMs are the last sample (VpSample::expired)
    uint8_t  received : 1;    // written for a sensor that is only received (not ★): counts against VP_RECEIVED_MAX
    char     key[VP_KEY_LEN];
};
typedef SeqBox<SlotData> Slot;

std::mutex               writerMutex;
Slot*                    slots = nullptr;
void* (*allocFn)(size_t) = nullptr;
std::atomic<uint32_t>    generation{1};
std::atomic<uint16_t>    dropped[VP_DROP_OWNERS];   // per owner: a small table, owners are few (see ownerIndex)
uint32_t                 droppedOwner[VP_DROP_OWNERS];
std::atomic<int>         used{0};             // slots 0..used-1 have been handed out (never shrinks)

bool ensure()
{
    if (slots) return true;
    void* p = allocFn ? allocFn(sizeof(Slot) * VP_SLOTS) : calloc(VP_SLOTS, sizeof(Slot));
    if (!p) return false;
    memset(p, 0, sizeof(Slot) * VP_SLOTS);
    slots = static_cast<Slot*>(p);
    return true;
}

// Copy of a slot under the seqlock; false = the writer was busy 8 times in a row (the caller sees "no value" this time).
bool snapshot(const Slot& s, SlotData& out) { return s.read(out); }

void countDropped(uint32_t owner)
{
    for (int i = 0; i < VP_DROP_OWNERS; i++) {
        if (droppedOwner[i] == owner) { if (dropped[i] < 0xFFFF) dropped[i]++; return; }
        if (!droppedOwner[i]) { droppedOwner[i] = owner; dropped[i] = 1; return; }
    }
}

} // namespace

void vpSetAllocator(void* (*alloc)(size_t)) { allocFn = alloc; }
uint32_t vpGeneration() { return generation.load(std::memory_order_acquire); }

void vpClearAll()
{
    LockOrderScope lo(LOCK_LEAF);
    std::lock_guard<std::mutex> g(writerMutex);
    free(slots);
    slots = nullptr;
    used = 0;
    for (int i = 0; i < VP_DROP_OWNERS; i++) { dropped[i] = 0; droppedOwner[i] = 0; }
    generation++;
}

int vpFind(uint32_t owner, const char* key)
{
    if (!slots || !owner || !key) return -1;
    const int n = used.load(std::memory_order_acquire);
    for (int i = 0; i < n; i++) {
        SlotData c;
        if (snapshot(slots[i], c) && c.owner == owner && !strcmp(c.key, key)) return i;
    }
    return -1;
}

bool vpRead(int i, VpSample& out)
{
    out = VpSample();
    if (!slots || i < 0 || i >= used.load(std::memory_order_acquire)) return false;
    SlotData c;
    if (!snapshot(slots[i], c) || !c.owner) return false;
    out.has = c.has != 0;
    out.expired = c.expired != 0;
    out.v = c.v;
    out.atMs = c.atMs;
    return true;
}

int vpOwnerSlots(uint32_t owner, int* list, int max)
{
    int n = 0;
    if (!slots || !owner) return 0;
    uint16_t ord[VP_PER_OWNER];
    const int used_ = used.load(std::memory_order_acquire);
    for (int i = 0; i < used_; i++) {
        SlotData c;
        if (!snapshot(slots[i], c) || c.owner != owner || n >= max || n >= VP_PER_OWNER) continue;
        int k = n++;   // insertion sort by arrival order
        while (k > 0 && ord[k - 1] > c.order) { ord[k] = ord[k - 1]; list[k] = list[k - 1]; k--; }
        ord[k] = c.order;
        list[k] = i;
    }
    return n;
}

bool vpKeyOf(int i, char out[VP_KEY_LEN])
{
    out[0] = '\0';
    if (!slots || i < 0 || i >= used.load(std::memory_order_acquire)) return false;
    SlotData c;
    if (!snapshot(slots[i], c) || !c.owner) return false;
    memcpy(out, c.key, VP_KEY_LEN);
    return true;
}

uint32_t vpOwnerOf(int i)
{
    if (!slots || i < 0 || i >= used.load(std::memory_order_acquire)) return 0;
    SlotData c;
    return snapshot(slots[i], c) ? c.owner : 0;
}

uint16_t vpDropped(uint32_t owner)
{
    for (int i = 0; i < VP_DROP_OWNERS; i++) if (droppedOwner[i] == owner) return dropped[i];
    return 0;
}

namespace {
int putValue(uint32_t owner, const char* key, float v, bool has, uint32_t nowMs, bool received)
{
    if (!owner || !key || !key[0] || strlen(key) >= VP_KEY_LEN) return -1;
    LockOrderScope lo(LOCK_LEAF);
    std::lock_guard<std::mutex> g(writerMutex);
    if (!ensure()) return -1;
    int count = 0, free_ = -1, maxOrder = -1, receivedUsed = 0;
    const int n = used.load(std::memory_order_relaxed);
    for (int i = 0; i < n; i++) {   // writers see the slots directly: only the mutex holders change them
        Slot& s = slots[i];
        const SlotData& d = s.peek();
        if (!d.owner) { if (free_ < 0) free_ = i; continue; }
        receivedUsed += d.received;
        if (d.owner != owner) continue;
        count++;
        if ((int)d.order > maxOrder) maxOrder = d.order;
        if (!strcmp(d.key, key)) {
            Slot::Write w(s);
            w->v = v; w->atMs = nowMs; w->has = has ? 1 : 0; w->expired = 0; w->received = received ? 1 : 0;
            return i;
        }
    }
    if (count >= VP_PER_OWNER) { countDropped(owner); return -1; }
    if (received && receivedUsed >= VP_RECEIVED_MAX) { countDropped(owner); return -1; }   // the rest stays for ★ sensors, station, board, computed
    int i = free_;
    if (i < 0) {
        if (n >= VP_SLOTS) { countDropped(owner); return -1; }
        i = n;
    }
    Slot& s = slots[i];
    {
        Slot::Write w(s);
        w->owner = owner;
        strncpy(w->key, key, VP_KEY_LEN - 1); w->key[VP_KEY_LEN - 1] = '\0';
        w->order = (uint16_t)(maxOrder + 1);
        w->v = v; w->atMs = nowMs; w->has = has ? 1 : 0; w->expired = 0; w->received = received ? 1 : 0;
    }
    if (i == n) used.store(n + 1, std::memory_order_release);   // after the slot is complete
    generation.fetch_add(1, std::memory_order_acq_rel);
    return i;
}
} // namespace

int vpPut(uint32_t owner, const char* key, float v, uint32_t nowMs, bool received) { return putValue(owner, key, v, true, nowMs, received); }
int vpPutNone(uint32_t owner, const char* key, uint32_t nowMs, bool received) { return putValue(owner, key, 0.0f, false, nowMs, received); }

void vpExpire(uint32_t nowMs, unsigned long (*freshMs)(uint32_t owner))
{
    if (!freshMs || !slots) return;
    const int used_ = used.load(std::memory_order_acquire);
    for (int i = 0; i < used_; i++) {
        SlotData c;
        if (!snapshot(slots[i], c) || !c.owner || !c.has) continue;
        if (nowMs - c.atMs <= freshMs(c.owner)) continue;   // the callback runs without the lock: it may read other tables
        LockOrderScope lo(LOCK_LEAF);
        std::lock_guard<std::mutex> g(writerMutex);
        const SlotData& cur = slots[i].peek();
        if (cur.owner != c.owner || cur.atMs != c.atMs || !cur.has) continue;   // written meanwhile: not stale any more
        Slot::Write w(slots[i]);
        w->has = 0;
        w->expired = 1;
    }
}

void vpResetOwner(uint32_t owner)
{
    LockOrderScope lo(LOCK_LEAF);
    std::lock_guard<std::mutex> g(writerMutex);
    if (!slots || !owner) return;
    const int n = used.load(std::memory_order_relaxed);
    for (int i = 0; i < n; i++) {
        if (slots[i].peek().owner != owner) continue;
        Slot::Write w(slots[i]);
        w->owner = 0; w->has = 0; w->expired = 0; w->received = 0; w->key[0] = '\0';
    }
    for (int i = 0; i < VP_DROP_OWNERS; i++) if (droppedOwner[i] == owner) dropped[i] = 0;
    generation.fetch_add(1, std::memory_order_acq_rel);
}
