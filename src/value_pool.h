#pragma once
// Value pool (docs/design/inputs-values-outputs.md, step 1): the named values a
// sensor delivers that have no fixed field in RfSensorReading - a Zigbee plant
// sensor's soil_moisture, a battery voltage, anything a network sensor's JSON
// carries. One slot per (owner, key); owner = the sensor's table ID (a network
// sensor: netSensorId(slot)), key = the value's name inside the sensor in
// lower case ("soil_moisture", a nested JSON path flattened with '_').
// The full name of a value is "<custom ID>.<key>" (value_name.h).
//
// Concurrency (the design's open point, checked 2026-12-06): the only writer of
// values is the loop task (netLoop() -> netApply(); the REST / MQTT receivers
// only fill a mailbox), the settings task may reset an owner. Every writer
// takes one mutex, held for a few memory writes only. Readers (web, uploads,
// outputs, the other core) take no lock at all: every slot is guarded by a
// seqlock - an atomic counter, odd while the slot is written; a reader copies
// the slot and repeats if the counter changed. A reader never blocks and never
// sees a half-written value. Slots never move: reset and re-use go through the
// same seqlock.
// Pure code, host-tested (test/firmware_valuepool.cpp). The slots live in the
// PSRAM when there is one (bigAlloc), else in the internal RAM.
#include <stddef.h>
#include <stdint.h>
#include "placeholders.h"   // PhKind

// Capacity (PSRAM, 44 bytes a slot): every value of every sensor - the ★ radio sensors' fixed fields (up to 16 each,
// typically 2-5), 4 network sensors x up to 128 numbers of their messages, the board entries (about 40) - 1024 slots
// hold 32 ★ sensors with 8 values each, four full network sensors and all the rest.
constexpr int    VP_SLOTS       = 1024;
constexpr int    VP_PER_OWNER   = 128;  // values one sensor may deliver; more are counted, not stored (a network sensor reading another node: ~70)
constexpr int    VP_DROP_OWNERS = 64;   // owners whose refused values are counted
// Sensors that are only received (in the radio table, not ★ - the neighbours' sensors): together at most this many slots, so they
// never crowd out a ★ sensor's, the station's, the board's or a computed value (32 received sensors x 8 values; a received
// sensor's values go with its table entry). Worst case of the rest: 4 full network sensors (512), 32 ★ radio sensors x ~10,
// the board (~40), the computed values (40).
constexpr int    VP_RECEIVED_MAX = 256;
constexpr size_t VP_KEY_LEN     = 24;   // incl. terminator

// What a value can mean (unit, decimals, history scale; the table is in value_pool.cpp). Step 1: only a
// chart picks one (series_def.h, one series field per quantity); the pool itself stores plain numbers.
// The sensor list's per-value metadata (HA device class ...) comes with the outputs that need it.
enum VpQuantity : uint8_t { VQ_NUMBER = 0, VQ_TEMPERATURE, VQ_HUMIDITY, VQ_PRESSURE, VQ_VOLTAGE, VQ_CURRENT,
                            VQ_POWER, VQ_SOIL_MOISTURE, VQ_CO2, VQ_PM, VQ_ILLUMINANCE, VQ_PERCENT,
                            // appended with the computed values (stored indices stay): wind speed (m/s), a length (m),
                            // absolute humidity (g/m3), vapour pressure deficit (kPa)
                            VQ_WIND_SPEED, VQ_DISTANCE, VQ_ABS_HUMIDITY, VQ_VPD,
                            // precipitation depth (mm, in with imperial units), precipitation rate (mm/h, in/h)
                            VQ_PRECIPITATION, VQ_PRECIPITATION_RATE,
                            // the UV index (no unit, one decimal): the radio key `uv`, the UV input's `uv`, station.uv
                            VQ_UV_INDEX,
                            // energy (kWh): a counter reading or a yield, e.g. the Victron yield today
                            VQ_ENERGY,
                            // a temperature difference (K; x 1.8 with imperial units, no offset): station.temp.trend1h, the trend
                            // views of a temperature. Was a plain number, so MQTT / HA sent it unconverted next to degrees F
                            VQ_TEMP_DELTA, VQ_COUNT };
struct VpQuantityInfo {
    const char* key;        // stored form, API
    const char* unit;       // metric unit, "" = none
    float       step;       // series ring resolution (value / step as int16); the history columns use hstep
    float       hstep;      // history column resolution (value / hstep as int16); 0 = float32 (hist_cfg.h, history.h)
    bool        zeroBase;   // a chart of this quantity starts its axis at 0 (illuminance, rain, wind ...)
    uint8_t     decimals;   // shown
    PhKind      kind;       // how a value of this quantity converts with other units: PK_TEMP (°F), PK_PRESS (inHg), PK_SPEED (km/h, mph, kn), else PK_PLAIN
    const char* haClass;    // Home Assistant device_class, nullptr = none
};
extern const VpQuantityInfo VP_QUANTITIES[VQ_COUNT];
int vpQuantityByKey(const char* key);   // -1 = unknown

struct VpSample {
    bool     has = false;     // a value is stored (false: the slot is unused or was reset)
    bool     expired = false; // has was cleared by vpExpire(): v / atMs still hold the last sample (a list shows it as stale)
    float    v = 0.0f;
    uint32_t atMs = 0;        // millis() of the last update
};

// Brings a JSON path / any text into a key: lower case, every character outside
// a-z 0-9 turned into '_', repeated '_' squeezed, cut to VP_KEY_LEN - 1.
// false = nothing usable (empty).
bool vpMakeKey(const char* in, char out[VP_KEY_LEN]);

// Lock-free reads --------------------------------------------------------
int  vpFind(uint32_t owner, const char* key);          // slot, -1 = none. key as stored (vpMakeKey form)
bool vpRead(int slot, VpSample& out);                  // false = slot out of range / unused
// The keys of an owner in the order they arrived: fills slots[], returns the count (<= max).
int  vpOwnerSlots(uint32_t owner, int* slots, int max);
bool vpKeyOf(int slot, char out[VP_KEY_LEN]);          // false = unused
uint32_t vpOwnerOf(int slot);                          // 0 = unused
uint16_t vpDropped(uint32_t owner);                    // values refused because the owner was full / the pool was full

// Writers (loop task / settings task) ---------------------------------------
// Clears `has` of every slot older than freshMs(owner) (value_read.h valueFreshMs): an old value never looks fresh
// after the millis() wrap. The slot and key stay listed; the last sample stays readable as `expired` (vrdPeek()).
void vpExpire(uint32_t nowMs, unsigned long (*freshMs)(uint32_t owner));
// Stores a value (new key: a new slot). Returns the slot, -1 = refused (counted by vpDropped()). received: the owner is a sensor
// that is only received (not ★): a new slot only while all such slots stay within VP_RECEIVED_MAX.
int  vpPut(uint32_t owner, const char* key, float v, uint32_t nowMs, bool received = false);
// A value that has no number now (its formula gave none): the slot and key stay listed, `has` is false, so a reader
// gets nothing instead of the previous number. Creates the slot when the key is new. Returns the slot, -1 = refused.
int  vpPutNone(uint32_t owner, const char* key, uint32_t nowMs, bool received = false);
// Forgets all values of an owner (its settings changed): slots are free again.
void vpResetOwner(uint32_t owner);
// Where the slots live: called once at start, before the first vpPut() (main.cpp: bigAlloc -> PSRAM).
// Default calloc. The block is zeroed here.
void vpSetAllocator(void* (*alloc)(size_t bytes));
// Counts up on every new slot or reset: a cache of name -> slot (value_name.h) is valid while it matches.
uint32_t vpGeneration();
// Hosts only: back to an empty pool.
void vpClearAll();
