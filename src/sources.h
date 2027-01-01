#pragma once
// Value sources: which sensor feeds each measured quantity into every output
// (LoRaWAN, JSON/MQTT, Home Assistant, weather networks, history, display).
//
// The station values (station_ref.h: temperature, humidity, pressure, wind, rain, UV, light) each hold a value
// reference (Config::stationRef[], value_ref.h):
//   auto      pressure / light / wind / rain / UV: board sensor first, then the ★ sensors in ★ order (like a PC boot
//             order): the first one that currently delivers the value is used. Without ★ sensors: the first
//             RF_SOURCE_SLOTS (4) received, in Ecowitt's order. Never a probe or a pool value.
//             Temperature: only ★ radio sensors in ★ order (no board, probe or pool value; sensors with a maker indoor
//             ID, rfIsIndoor(), stay out). Humidity: the humidity of the sensor that delivers the temperature now, if it
//             has one, else no source.
//   @L3F9A2C  one sensor of the table (a ★ / network / computed sensor, a board chip, a probe, a PCB input)
//   @L3F9A2C.temp   one value of a sensor (temperature, humidity, pressure, light only): the sensor's own field when
//             the key is its natural one, else the value pool
//   (empty)   off, not reported at all
// A wireless sensor counts while its last packet carrying the value is at most SRC_RF_FRESH_MS old (Bresser sensors
// send every 12-16 s). The reference is resolved once per change (bind table, below), the live part (Auto's search,
// freshness) on every call.
//
// Wind from a wireless sensor uses the sensor's own mean/gust/direction per
// packet, aggregated per send path like the board's anemometer (interval or
// 10-min window). Rain: the shared running total (sensors.h rainSinceStartMm()) only takes
// increments from the selected source, so switching sources never jumps.
#include <stddef.h>
#include <stdint.h>
#include "board_sensors.h"
#include "lsensors.h"
#include "station_ref.h"
#include "value_pool.h"
#include "wind_window.h"

// SV_PRESS (station pressure) came last so the LoRaWAN source bits 0-9 and the parameters 45-49 keep their meaning: the wire
// formats (payload bits, JSON `sources`, parameters) cover the first SV_WIRE_COUNT station values; the humidity (SV_HUM) has no wire place.
// The 4.0.x number settings, a write-only input now (parameters 45-49, 54, 69, the migration): Wireless n (1-32) = n + 1,
// Off = 34, DS18B20 probe 1-3 = 35-37, 38 = the humidity "same as the temperature".
constexpr int SRC_RF_SLOTS_MAX = 32;                                // Wireless 1..32
enum SrcSel   : uint8_t { SRC_AUTO = 0, SRC_BOARD = 1, SRC_RF1 = 2, SRC_OFF = SRC_RF1 + SRC_RF_SLOTS_MAX };
// Wireless slots Auto looks at (Wireless 1-4) while there is no ★ sensor.
constexpr int RF_SOURCE_SLOTS = 4;
constexpr int SRC_DS1  = SRC_OFF + 1;
constexpr int SRC_SAME = SRC_DS1 + BS_PROBES;
inline bool srcSelValid(long v)     { return v >= 0 && v <= SRC_OFF; }
inline int  srcSelProbe(long sel)   { return sel >= SRC_DS1 && sel < SRC_SAME ? (int)(sel - SRC_DS1) : -1; }
// A number a parameter accepts for a station value: 0-34, the temperature also a probe (35-37), the humidity also 38.
inline bool srcSelValidFor(int g, long v) { return srcSelValid(v) || (g == SV_TEMP && srcSelProbe(v) >= 0) || (g == SV_WIRE_COUNT && v == SRC_SAME); }

constexpr int SRC_NONE     = -2;   // srcResolve(): value not available
constexpr int SRC_IS_BOARD = -1;   // srcResolve(): the board's native path of that group (a chip, a probe, the PCB input); >= 0: radio table (rf_table.h) index
constexpr int SRC_IS_VALUE = -3;   // srcResolve(): a sensor without a packet hook (a single value, a network sensor without a radio entry)
// Every sensor's value is read from the value pool (value_read.h), also when srcResolve() gives a radio table index: the index only
// says that the sensor's packets drive the wind / rain / sunshine (srcRfPacket()); the others are sampled per cycle (srcPoolSample()).
constexpr unsigned long SRC_RF_FRESH_MS = 300000UL;

int  srcResolve(StationValue g);
// Once per base cycle, before the cycle's wind and rain are read: a wind / rain without a packet hook (SRC_IS_VALUE) gives its new
// sample (the value's time stamp moved): wind = speed + gust + direction parts into the wind accumulators, rain = the increase of
// the running counter (a smaller value is a reset; after an outage spread like a radio sensor's) into the rain total. Loop task.
void srcPoolSample();
// Sets the gust (part 0) / direction (part 1) of a wind that is a single value (text as windPartCheck() accepts it); counts gSvGen up.
void svSetWindPart(int part, const char* ref);
// The board has this quantity (a chip found, the anemometer / rain gauge / UV input switched on): the PCB entries of the sensor list show only then.
bool srcBoardHas(StationValue g);
// The board's native values (a chip, a probe, the anemometer, the rain gauge, the UV input) reach the station without the pool: their
// board entry's correction (Values tab) is applied here, the one place a board value is corrected. No entry / no correction: v.
float srcBoardCorr(StationValue sv, const char* key, float v);
float srcBoardFactor(StationValue sv, const char* key);   // a counter's increase (the rain gauge): the factor only
WindStats srcBoardWind(WindStats w);                       // wind and gust of the board anemometer; any other source: unchanged
// The sensor value a station base row takes now (temp hum press wind gust dir uv lux rain.delta): its owner's internal ID and key, the
// row "@<iid>.<key>" of the Values tab where its correction is set. false = not a base row / no source (off, Auto before the first packet).
bool srcStationValueRef(const char* stationKey, char iid[LS_INTERNAL_ID_LEN + 1], char key[VP_KEY_LEN]);
struct RfSensorReading;
int  srcHierarchyRank(const RfSensorReading& r, StationValue g);   // Auto: Ecowitt's sensor order (lower = first)
inline bool srcActive(StationValue g)  { return srcResolve(g) != SRC_NONE; }
// The wind is read from the accumulators (wireless sensor packets, or a pool value's samples) and not from the board's own window.
inline bool srcIsRadio(StationValue g) { const int r = srcResolve(g); return r >= 0 || (g == SV_WIND && r == SRC_IS_VALUE); }


// ---- the references ----
// Sets the reference of a station value (text as svRefCheck() accepts it; not checked here): under the sensor table's
// lock, counts gSvGen up so the bind table is rebuilt. The only way to change Config::stationRef while the tasks run.
extern volatile uint32_t gSvGen;
void svSetRef(int sv /* StationValue */, const char* ref);
// The 4.0.x number of parameters 45-49 / 54 / 69 as a reference (svRefFromOldSel()); false = refused (nothing changes).
// 38 for the humidity takes the temperature's current reference.
bool srcSetOldSel(int sv /* StationValue */, int sel);
// What a station value currently resolves to, for the pages: the entry (internal ID) and the key that feed it, "" = none /
// not an entry (a received sensor that is not in the table).
AirMask srcBoardChips();   // the air chips found at start (a bit per chip)
// The solar radiation (W/m2) of the light source: the station's solar row. The sensor's own W/m2 (a Davis ISS) wins; else its
// illuminance / "lx per W/m2" (Config::sunLuxFactor10, 0 = off), *fromLux = true then (shown as computed). false = none.
bool srcLightSolar(float& wm2, bool* fromLux = nullptr);
// true = station.lux is computed: the light source measures W/m2 (a Davis ISS), its lux is W/m2 x the factor.
bool srcLightLuxFromSolar();
struct SrcPick {
    bool active = false;       // srcResolve() != SRC_NONE
    char internalId[LS_INTERNAL_ID_LEN + 1] = "";
    char key[VP_KEY_LEN] = "";   // the value: the natural key or the single value chosen
    bool isRadioIndex = false; int radioIndex = -1;   // radio table (rf_table.h) index when a table sensor feeds it
};
SrcPick srcPick(int sv /* StationValue */);

// radio table (rf_table.h) index of wireless sensor slot 0..RF_MAX_SENSORS-1 (0-based:
// slot 0 = "Wireless 1", see above), -1 = none
int rfSensorIndexForSlot(int slot);
// The other way round: 0-based slot of radio table entry idx (its position in the
// ID list, else idx), -1 = unused entry / not in the list.
int rfSlotOfIndex(int idx);
// The order the pages list the radio table in (dashboard, status page; TODO 44): the ★ sensors by their number (slot), then the
// others by radio ID - not the reception order. Fills idx with table indices, returns how many (at most max).
int rfShownOrder(int* idx, int max);

// "board", "radio:39582376" or "none" (JSON); short labels for the web pages
const char* svWireKey(StationValue g);   // JSON key: tempHum, wind, rain, uv, light, pressure
void srcDescribe(StationValue g, char* out, int len);   // SV_TEMP: the temperature ("board" also for a DS18B20)
void srcDescribeHum(char* out, int len);             // the humidity source, same texts

// Payload: 2 bits per group (0 none, 1 board, 2 wireless) at bit 2*g
// (pressure: bits 10-11), bit 15 = a wireless sensor in use reports a low battery.
uint16_t srcBits();

// Called by rf_sensors.cpp for every decoded packet of radio table entry idx.
// rainDeltaMm: increase of the sensor's rain total since its previous packet.
// hasLight: the packet carries illuminance (sunshine duration, see derived.h).
// rainGapMs > 0: the previous rain value was that old (sensor not heard for
// longer than SRC_RF_FRESH_MS); the increase is then not counted at once but
// spread over the following packets at its average rate over the outage
// (at most over 1 h), so the rain rate shows no burst and no rain is lost.
void srcRfPacket(int idx, bool hasWind, float rainDeltaMm, bool hasLight = false, unsigned long rainGapMs = 0);

// Snapshot of the non-path values at the end of each base cycle
// (srcUpdateCycle(), after the board averages are final). Wind and rain
// are per path: pathValues() in main.cpp, srcActive(SV_WIND / SV_RAIN).
struct SrcValues {
    bool  tempValid = false, humValid = false;
    float tempC = 0.0f, humidity = 0.0f;
    // UV: the radio-or-board choice is made once, here. uvBoard = the board UV input is the source (its volts are in gIo);
    // uvIndexValid / uvIndex = the UV index of the source (a wireless sensor's, or the board's once calibrated).
    bool  uvBoard = false;
    bool  uvIndexValid = false;
    float uvIndex = 0.0f;
    bool  uvFromRadio() const { return uvIndexValid && !uvBoard; }   // a wireless sensor delivers it (index only, no terminal voltage)
    bool  lightValid = false;
    float lightLux = 0.0f;
    // pressure: BME280 or a wireless sensor's station pressure; QNH with the
    // configured altitude like the BME280 path (seaLevelPressureHpa())
    bool  pressValid = false;
    float pressAbsHpa = 0.0f, pressSeaHpa = 0.0f;
    // the sea-level pressure has a value (station_derived.h: QNH = the qnh field's formula, which may read another input than
    // the station pressure or be an own value; QFF built in from the station pressure)
    bool  qnhValid = false;
    bool  rfBatteryLow = false;     // a wireless sensor in use reports a low battery
};

// The per-cycle snapshot: compute the selected source values into the station table (station_table.h), called
// once per base cycle (after the board averages are final). The table feeds uploads,
// alarms, history, LoRaWAN / MQTT / networks and the API.
void srcUpdateCycle();
// Resolves the station values again into the table (no counters): after the computed values that feed the humidity ran.
void srcRecompute();
// "QNH" or "QFF": how pressSeaHpa is reduced (Config::pressReduction)
const char* srcPressSeaName();
uint32_t srcLastCycleMs();   // millis() of the last srcUpdateCycle(), 0 = none yet (any task; /api/health)
extern volatile uint32_t gSrcCycleCount;   // counts srcUpdateCycle() (the web task pushes new values on a change)

// The same selection, computed on demand and side-effect-free, from the current
// (latest) board and wireless readings. Guaranteed to pick the same source as
// srcUpdateCycle() because they share srcCompute(); use it where the display
// should show the newest value per packet (live), not the cycle snapshot.
void srcCompute(SrcValues& v);   // the shared, pure selection
SrcValues srcLive();             // convenience: srcCompute() into a fresh SrcValues

// Board rain gauge increments (sensors.cpp).
void srcBoardRain(float mm);
// A board light sample (main.cpp, every slow sample): sunshine duration while the board is the light source.
void srcBoardLight(float lux);

// Wireless wind per send path (PATH_* in main.cpp, 0..SRC_PATHS-1).
constexpr int SRC_PATHS = 5;   // base, LoRaWAN, MQTT, Loxone, UWN-Link
WindStats srcRfWind(int path, bool tenMin);
void      srcRfWindReset(int path);

// Parameter ID (params.h) of a group's source setting: 45-49, pressure 54.
int srcParamId(StationValue g);
