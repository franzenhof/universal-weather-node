#pragma once
// Running totals of ★ sensors, kept as a console keeps them: the rain total
// and the LDS01 heater-on count start at the sensor's own counter (or at a
// start value the user types in, e.g. the console's total) and then add the
// increases the sensor reports. They belong to the ★ entry (internal ID), so
// they go on after a battery change (re-bind) and a node restart (NVS
// "lstotal"/"v1", sensor_totals_store.cpp). Rain while the node was down is
// added at the first packet if the sensor's counter went up plausibly.
// Host-tested (test/firmware_sensortotals.cpp); no Arduino / NVS here.
#include <stddef.h>
#include <stdint.h>
#include "lsensors.h"

struct SensorTotal {
    char     internalId[LS_INTERNAL_ID_LEN + 1] = "";   // "" = free entry
    uint32_t radioId      = 0;       // the sensor the raw counters below are from
    bool     hasRain      = false;   // rainMm valid
    bool     rainRawKnown = false;   // rainRawMm valid (a packet seen)
    bool     hasHeat      = false;
    bool     heatRawKnown = false;
    float    rainMm       = 0.0f;    // the running total
    float    rainRawMm    = 0.0f;    // the sensor's own counter in its last packet
    uint32_t heat         = 0;
    uint8_t  heatRaw      = 0;
};

struct SensorTotals {
    SensorTotal t[LS_MAX];
    uint32_t savedEpoch = 0;   // unix s of the last save, 0 = unknown
};

// The entry of a ★ sensor, nullptr = none; stGet creates one (nullptr = full).
SensorTotal* stFind(SensorTotals& s, const char* internalId);
SensorTotal* stGet(SensorTotals& s, const char* internalId);
// Drops the entries of sensors no longer ★; true = something dropped.
bool stPrune(SensorTotals& s, const LogicalSensorTable& t);

// A rain total of the ★ sensor. deltaMm = what the rain filter counted for this
// packet (gain applied); first = the sensor's first rain value since the node
// started (the filter counted nothing): then the rise of its counter since the
// stored one is added if it is at most restartCapMm and from the same radio ID.
void stRain(SensorTotal& c, uint32_t radioId, float rawMm, float deltaMm, bool first, float restartCapMm);
// An LDS01 heater-on count (8-bit counter): its increases up to 50 per packet
// (more = the sensor restarted: not counted, as rfHeatCountStep()).
void stHeat(SensorTotal& c, uint32_t radioId, uint8_t raw);

// The rain counted while the node was down may be up to this: 5 mm, or 2 mm per
// minute since the totals were saved (the rain filter's limits) - minutes < 0 = unknown.
float stRestartCapMm(float minutesSinceSave);

// NVS blob: [version][count][saved epoch u32][count x 26-byte records]
constexpr size_t ST_RECORD_BYTES = 26;
constexpr size_t ST_BLOB_MAX = 6 + LS_MAX * ST_RECORD_BYTES;
size_t stPack(const SensorTotals& s, uint8_t* out, size_t len);
bool   stUnpack(const uint8_t* payload, size_t len, SensorTotals& s);   // payload = after the version byte

// The node's table (sensor_totals.cpp) and its lock (a spin lock: short reads / updates only)
extern SensorTotals gSensorTotals;
void stLock();
void stUnlock();
class StGuard {
public:
    StGuard()  { stLock(); }
    ~StGuard() { stUnlock(); }
};
// Set by every change, cleared by sensorTotalsSave()
extern volatile bool gSensorTotalsDirty;

// Called by the receiving code (rf_sensors_data.cpp / rf_sensors.cpp) for a ★
// sensor; they write the total to shown (the rain total / heater count the
// node reports for this sensor). No-ops for a sensor that is not ★.
struct RfSensorReading;
void sensorTotalsRain(RfSensorReading& r, float deltaMm, bool first);
void sensorTotalsHeat(RfSensorReading& r);
// The settings page: the start value typed in for a ★ sensor; false = not ★ / full
bool sensorTotalsSetRain(const char* internalId, float mm);
bool sensorTotalsSetHeat(const char* internalId, uint32_t n);
// Current values of a ★ sensor for the settings page; false = none yet
bool sensorTotalsGet(const char* internalId, SensorTotal& out);
// Unix seconds now, false = clock not set (weak; the firmware's in sensor_totals_store.cpp)
bool sensorTotalsEpoch(uint32_t& t);

// sensor_totals_store.cpp (ESP only): load at start, save when changed (every 10 min at most; at once for a start value)
void sensorTotalsLoad();
void sensorTotalsSave();
void sensorTotalsPoll();
void sensorTotalsSaveSoon();   // from another task (a start value): the next poll saves
