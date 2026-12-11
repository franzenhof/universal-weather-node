#pragma once
// Which output carries which value, and under which name (docs/design/inputs-values-outputs.md, step 4c-2 K8 / K9 / K11). Pure
// tables, host-tested (test/firmware_outnames.cpp); the names are the ones today's outputs use, so the preset (today's output)
// keeps every topic, entity key, field and line.
//  - OutBit: the free outputs. A value is selected for an output when its entry says so (value_meta.h), else when this table
//    has a name for it in that output (mdOutDefault(): "today's output is the preset").
//  - The class of an owner: the station's rows (owner "station"), the fixed keys of a table sensor (value_read.h RF_KEYS), a
//    board entry's values, and everything else (computed, network, pool values): nothing named, nothing sent by default.
#include <stdint.h>

enum OutBit : uint8_t { OB_MQTT = 0, OB_HA, OB_INFLUX, OB_METRICS, OB_LOXONE, OB_COUNT };
constexpr uint16_t OB_ALL    = (uint16_t)((1u << OB_COUNT) - 1);
// What the old `out` flag fed: MQTT data, Home Assistant, InfluxDB, /metrics (not Loxone: it never got the values).
constexpr uint16_t OB_LEGACY = (uint16_t)((1u << OB_MQTT) | (1u << OB_HA) | (1u << OB_INFLUX) | (1u << OB_METRICS));
constexpr uint16_t obMask(OutBit b) { return (uint16_t)(1u << b); }
extern const char* const OUT_BIT_KEYS[OB_COUNT];   // "mqtt", "ha", "influx", "metrics", "loxone" (forms, API)
int obByKey(const char* key);                      // -1 = unknown

enum OutClass : uint8_t { OCL_STATION = 0, OCL_RADIO, OCL_BOARD, OCL_OTHER };

// The wire name of (class, key) in output b: MQTT / Loxone = the telemetry field (station: "windSpeed"; radio: the rfSensors[]
// field), HA = the entity key (the unique ID's suffix), InfluxDB = the field name of the main / _rf line, /metrics = the
// metric's value label (station and radio keys). nullptr = no name: the value is not part of that output's fixed part.
const char* onName(OutBit b, OutClass c, const char* key);

// Is the value of (class, key) in today's output b? = onName() != nullptr. One function for the Default mapping button and
// for the effective-bit rule of value_meta.h.
bool mdOutDefault(OutBit b, OutClass c, const char* key);

// A board entry's values by the entry (board_table.h index) and the key: today's Home Assistant entity of the node's device
// (sky, CO2, power, the analog inputs, the probes, the LiPo / UV / AUX / 2nd wind / heater / fan / Victron values of the I/O block).
// The bare key is ambiguous ("volt", "duty", "temp" exist on several entries), the entry is not. Only the Home Assistant output has
// names for board values; every other output and every other board value is generic. nullptr = no name.
const char* onBoardName(OutBit b, int btIndex, const char* key);
// The reverse for the node's entities: the board entries (up to two: INA219 / INA226 deliver the same values) and the key an
// entity key (Home Assistant) stands for; 0 = the entity is no board value.
int onBoardOfHa(const char* haKey, int btIndex[2], const char** key);

// The reverse of the Home Assistant names: the station row / the radio fixed key an entity key stands for ("rain_today" -> row
// rain_day, "light" -> radio key lux); -1 / nullptr = the entity is no value of the table (system, board, status, alarm entities).
int         onStationRowOfHa(const char* haKey);   // StationKey
const char* onRadioKeyOfHa(const char* haKey);

// A form field of the output selection: "ob_<output>_<owner>_<key>" (output = OUT_BIT_KEYS, owner = the 7 characters of an
// internal ID or "station", key = the value's key) with the value "1" / "0" -> the three parts. false = not such a field.
#include <string>
bool obParseField(const char* name, int& bit, std::string& owner, std::string& key);
