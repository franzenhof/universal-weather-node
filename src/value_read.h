#pragma once
// One definition of "the values of a sensor" (docs/design/inputs-values-outputs.md, step 4c-1): a sensor's value is
// read by (owner, key) - the owner is the sensor's table ID (radio ID, network / computed ID, board entry ID),
// the key the value's name inside the sensor ("temp", "soil_moisture"). The value pool is the only place measured values
// live: a radio sensor's decoded fields (temp hum press wind gust dir rain uv lux moist ... solar) are published to the pool
// when a packet is stored (rfStoreValues(), every sensor in the radio table, ★ or only received), under these keys - the
// keys of the placeholders ({garten.temp}) and formulas. The radio table (rf_table.h) is the receiver's state only (ID,
// RSSI, packets, battery flag, protocol, family); the one value read from it is "batt" (the battery flag).
// Station resolution, the Values table, the placeholders and the outputs all read through here.
// Host-tested (test/firmware_valueread.cpp).
#include <stddef.h>
#include <stdint.h>
#include "value_pool.h"

// The fixed keys of a wireless sensor's reading, in table order (the value table lists them first). One spelling
// for the pool, the placeholders (ph_live.cpp) and this reader.
enum VrdKey : uint8_t { VK_TEMP = 0, VK_HUM, VK_PRESS, VK_WIND, VK_GUST, VK_DIR, VK_RAIN, VK_UV, VK_LUX,
                        VK_MOIST, VK_LEAF, VK_PM1, VK_PM25, VK_PM10, VK_CO2, VK_DIST,
                        // appended with the history (4f): lightning strikes (a counter, 8 bit: wraps at 256), distance of the
                        // storm front in km (0 = none detected is not published), soil conductivity, battery voltage, supercap
                        VK_STRIKES, VK_LIGHTNING_KM, VK_EC, VK_BATTV, VK_SUPERCAP,
                        // solar radiation in W/m2 (Davis): the station's solar row reads it from the light source; PM4 (WH41 / WH0290 / WH43)
                        VK_SOLAR, VK_PM4,
                        // the leak state of a leak sensor (WH55, Bresser): 1 = water detected, 0 = dry; no correction
                        VK_LEAK, VK_COUNT };
// ONE table of the radio fixed keys (everything about a key in one row; adding a key touches one row): the key, what it
// measures (VpQuantity), what it is for the history (ValueKind), the decimals a placeholder prints (-1 = the placeholder's
// default of its kind) and the counter wrap (0 = none: a smaller value is a reset). The values are in the pool.
// "batt" is a placeholder field too, but no measured value (vrdRead() reads the receiver's battery flag as 1 / 0): not in the table.
struct RfKey {
    const char* key;
    uint8_t     quantity, kind;
    int8_t      phDecimals;
    uint16_t    wrap;
};
extern const RfKey RF_KEYS[VK_COUNT];
const RfKey* rfKey(const char* key);   // nullptr = not a fixed key
// The placeholder fields of a wireless sensor in the order the lists show them: the fixed keys and "batt" after "lux".
constexpr int PH_RF_FIELD_COUNT = VK_COUNT + 1;
const char* phRfField(int i);
// A key of the fixed fields ("batt" is a placeholder field too, but no measured value: not in the list above,
// vrdRead() reads it as 1 / 0).
bool vrdIsFixedKey(const char* key);   // rfKey(key) != nullptr
// What a fixed field measures: temp -> temperature, hum -> humidity, press -> pressure, lux -> illuminance,
// moist -> soil moisture, pm1 / pm25 / pm10 -> PM, co2 -> CO2, wind / gust -> wind speed, everything else (and every unknown key) a number.
uint8_t vrdFixedQuantity(const char* key);
// What a fixed field is for the history (value_meta.h ValueKind): dir -> direction (vector mean), wind / gust -> wind speed,
// rain / strikes -> counter (sum of the increases), everything else a measurement. Unknown keys: a measurement.
uint8_t vrdFixedKind(const char* key);
// The modulus a counter wraps at (strikes: 8 bit = 256), 0 = none (a smaller value is a reset).
uint32_t vrdFixedWrap(const char* key);

// The current value of (owner, key): ageMs = since it was received. false = no value now (never received,
// stale, unknown owner / key).
bool vrdRead(uint32_t owner, const char* key, float& v, uint32_t& ageMs);
// The last sample of (owner, key) also when it is stale (a list of a sensor's values that marks stale ones, like the radio
// sensor rows): fresh = within valueFreshMs(owner). false = never received / no number now / reset.
bool vrdPeek(uint32_t owner, const char* key, float& v, bool& fresh);
// The owner delivers now: an entry in the radio table (the receiver has it), or any of its pool values is fresh (a network
// sensor whose values arrive by REST / MQTT has no radio entry).
bool vrdReceived(uint32_t owner);
// The age of the last sample of (owner, key) - stale or not (the ".age" view: it shows exactly when a value went stale). false = no
// sample at all (never received, or the pool's once-a-minute expiry cleared it).
bool vrdAge(uint32_t owner, const char* key, uint32_t& ageMs);
// The built-in meaning of a value of a network sensor that reads another node ("Universal Weather Node", net_uwn.h): its quantity
// and kind; false = any other owner / format, or a plain number.
bool netValueMeta(uint32_t owner, const char* key, uint8_t& quantity, uint8_t& kind);
// The keys the owner has a slot for (present, not necessarily fresh, maybe "no value" now): the fixed keys first (in table
// order), then the pool's other keys in arrival order. Returns the count (<= max).
int  vrdKeys(uint32_t owner, char (*keys)[VP_KEY_LEN], int max);
// How long a value of this owner counts as current - the one freshness rule: a board entry BT_FRESH_MS, a computed group
// max(3 x measure interval, SRC_RF_FRESH_MS), a network slot its own window (netFreshMs()), a table sensor its family's
// window (rfFreshMs()), anything else SRC_RF_FRESH_MS.
unsigned long valueFreshMs(uint32_t owner);
// Loop task, once a minute: clears the pool values older than their window (vpExpire), the pool's counterpart of
// staleMask - a value from 49.7 days ago never looks fresh again after the millis() wrap.
void vrdExpire(uint32_t nowMs);
// (The publishing of the decoded fields into the pool is in rf_sensors_data.cpp rfStoreValues(): the one place readings are stored.)
