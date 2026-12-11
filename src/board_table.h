#pragma once
// Board sensors in the sensor list (docs/design/inputs-values-outputs.md, step 2): every DS18B20 probe slot and
// every I2C chip the firmware knows has an entry in the sensor table (lsensors.h) - the board block at the front of the one table, the ★ entries after it:
// internal ID (fixed), custom ID (the prefix of its value names, default "ds1" / "bme280"), display name, and
// a table ID in its own range (E3000001 ..) that keys its values in the value pool (value_pool.h).
// A placeholder / formula name "<custom ID>.<value>" resolves through this table exactly like a ★ sensor's;
// the stored form is "@L3F9A2C.temp", so a rename breaks nothing.
// The entries are fixed (BT_COUNT, created at start); whether the sensor is present decides only whether it
// publishes values. Persisted with the table (NVS blob "lsens", config.cpp), guarded by its lock (TablesGuard).
// Pure code, host-tested (test/firmware_boardtable.cpp); the publishing of the values is board_publish.cpp.
#include "air_chips.h"
#include "board_sensors.h"
#include "lsensors.h"

// The PCB inputs (step 4c-1): the anemometer, the rain gauge and the UV input are entries too, after the chips (stored
// IDs keep their meaning). Wind and rain deliver no pool values (counted by the sensors task, rain is a counter: step 4e);
// they exist so that "the board's wind" can be a station value's source (station_ref.h). The UV input publishes its terminal
// voltage ("volt") and, once calibrated, the index ("uv"); the LiPo input "battery" (listed when it is on) its voltage ("volt"):
// the values the chart history records (step 4f).
// The V4 Full I/O block follows (step 4c-2 C): the AUX input (analog volts, pulses per cycle and total), the 2nd wind sensor, the heater and
// fan outputs (duty, tacho) and the Victron VE.Direct reader; their values travel like every other value (MQTT / HA / InfluxDB / /metrics /
// Loxone by selection). Keys: aux volt pulses pulses_total; wind2 wind gust dir; heater duty; fan duty rpm; victron batt_v batt_a pv_w
// yield_kwh soc load_a.
enum BtPcb : uint8_t { BT_PCB_ANEMOMETER = 0, BT_PCB_RAINGAUGE, BT_PCB_UVINPUT, BT_PCB_BATTERY,
                       BT_PCB_AUX, BT_PCB_WIND2, BT_PCB_HEATER, BT_PCB_FAN, BT_PCB_VICTRON, BT_PCB_COUNT };
constexpr int      BT_COUNT   = BS_PROBES + AIR_CHIP_COUNT + BT_PCB_COUNT;
static_assert(BT_COUNT <= LS_BOARD_MAX, "the board block of the logical sensor table must hold every board entry");

// Entry index: probe slot s -> s, chip i -> BS_PROBES + i. Table ID: LS_BOARD_ID_BASE + index + 1.
inline int      btIndexOfProbe(int s) { return s; }
inline int      btIndexOfChip(int i)  { return BS_PROBES + i; }
inline int      btIndexOfPcb(int k)   { return BS_PROBES + AIR_CHIP_COUNT + k; }
inline bool     btIsProbe(int index)  { return index >= 0 && index < BS_PROBES; }
inline bool     btIsChip(int index)   { return index >= BS_PROBES && index < BS_PROBES + AIR_CHIP_COUNT; }
inline bool     btIsPcb(int index)    { return index >= BS_PROBES + AIR_CHIP_COUNT && index < BT_COUNT; }
inline int      btChipOfIndex(int index) { return btIsChip(index) ? index - BS_PROBES : -1; }
inline int      btPcbOfIndex(int index)  { return btIsPcb(index) ? index - BS_PROBES - AIR_CHIP_COUNT : -1; }
inline uint32_t btTableId(int index)  { return LS_BOARD_ID_BASE | (uint32_t)(index + 1); }
inline int      btIndexOfTableId(uint32_t id)
{
    const uint32_t n = id ^ LS_BOARD_ID_BASE;
    return n >= 1 && n <= (uint32_t)BT_COUNT ? (int)n - 1 : -1;
}
inline bool btIsBoardId(uint32_t id) { return btIndexOfTableId(id) >= 0; }

// How long a published board value counts as current (the publisher writes every measurement cycle).
constexpr unsigned long BT_FRESH_MS = 10UL * 60UL * 1000UL;

// The custom ID an entry starts with / returns to: "ds1".."ds3", the chip name in lower case, "anemometer" / "raingauge" / "uvinput".
void btDefaultId(int index, char* out, size_t len);
// The entry of an index (-1 = none).
int  btFind(const LogicalSensorTable& t, int index);
// Adds the missing entries into the board block (default custom ID, a new internal ID each), for a new / empty / restored table.
void btEnsure(LogicalSensorTable& t, uint32_t (*rnd)());
// For a restored table: adds the board entries `from` has and `dst` lacks (the user's names / custom IDs / flags survive a
// restore of a backup without board entries); entries that do not fit (custom ID taken) are left for btEnsure().
void btCarryOver(LogicalSensorTable& dst, const LogicalSensorTable& from);
// Back to the default custom ID and no name (a forgotten probe slot).
void btReset(LogicalSensorTable& t, int index);
// The entry of an index of the node's table as a copy (false = none; out cleared).
bool btGet(int index, LogicalSensor& out);
// Is the custom ID used by another entry of the node's table (self = the board entry being set, -1 = none)?
bool btIdTaken(const char* customId, int selfIndex);

// The values a board sensor can deliver (the names after the dot): a probe "temp"; a chip "temp" "hum" "press"
// "lux" (air sensor), "sky" "cloud" (MLX90614), "co2" (SCD41), "volt" "amps" "watts" (INA), "ain1".."ain4" (ADS1115);
// the UV input "volt" "uv", the battery input "volt", the other PCB inputs none.
bool btFieldValid(int index, const char* key);

// An entry's current custom ID / display name (the defaults while the table has no entry yet), under the lock.
void btGetId(int index, char* out, size_t len);
void btGetName(int index, char* out, size_t len);
void btSetName(int index, const char* name);
// "" = the default; false = refused (invalid, or used by another board entry: check btIdTaken() first).
bool btSetId(int index, const char* customId);
// Takes over the name / custom ID an older firmware stored for an entry (keys pn pi cn ci): only into an entry that
// still has the default ID / no name; a custom ID another sensor uses is left out. "" = nothing stored.
void btAdoptOld(int index, const char* name, const char* customId);
