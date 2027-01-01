#pragma once
// Frequency probe, device side (rf_probe.h for the pure part and the idea).
//
// Started by the user (Log page / POST /api/rf/probe), runs in the loop task
// next to the wireless-sensor receiver: in the predicted packet windows of the
// Fine Offset and IT+ sensors the receiver listens with a 9.7 kHz filter at one probe
// frequency and measures the RSSI of the burst (rfSensorsProbeWindow() in
// rf_sensors.cpp). Of every 3 packets of a probed sensor 2 are probed and 1 is
// received normally, so the schedule (rf_schedule.h) stays locked. Never in
// Davis mode, only in the EU 868 / US 915 band with Fine Offset or IT+ (EU band only) enabled.
//
// Threads: start / stop and the readers come from the web task, the loop
// task does the work; the state (RF_PROBE_MAX_SENSORS x ~420 bytes, PSRAM) is
// guarded by a spinlock.
#include <stddef.h>
#include <stdint.h>
#include "rf_probe.h"
#include "rf_trace.h"   // RfTraceWriter

constexpr uint32_t RF_PROBE_MIN_MIN     = 60;      // duration limits (minutes)
constexpr uint32_t RF_PROBE_MAX_MIN     = 240;
constexpr uint32_t RF_PROBE_DEFAULT_MIN = 180;
constexpr uint32_t RF_PROBE_WINDOW_MS   = 400;     // a probe window: predicted time -400 ms .. +400 ms ...
constexpr uint32_t RF_PROBE_WINDOW_MAX_MS = 500;   // ... wider for fast senders (a quarter of the interval), at most this (±1 s caught both of two IT+ sensors sharing an ID, 2.4 s apart)
inline uint32_t rfProbeHalfWindowMs(uint32_t periodMs)
{
    const uint32_t q = periodMs / 4;
    return q > RF_PROBE_WINDOW_MS ? (q < RF_PROBE_WINDOW_MAX_MS ? q : RF_PROBE_WINDOW_MAX_MS) : RF_PROBE_WINDOW_MS;
}
constexpr uint32_t RF_PROBE_PAUSE_MS    = 200;     // normal reception between two probe windows (one window at a time)

enum RfProbeStart : uint8_t {
    RF_PROBE_STARTED = 0,
    RF_PROBE_E_MINUTES,   // duration outside RF_PROBE_MIN_MIN .. RF_PROBE_MAX_MIN
    RF_PROBE_E_OFF,       // wireless sensors are off
    RF_PROBE_E_DAVIS,     // Davis mode: the Davis receiver owns the radio
    RF_PROBE_E_BAND,      // not the EU 868 / US 915 band
    RF_PROBE_E_PROTO,     // neither Fine Offset nor IT+ (EU band) is in the protocol set
    RF_PROBE_E_MEMORY,
    RF_PROBE_E_SPECTRUM,  // the spectrum (band overview) runs: both need the radio
    RF_PROBE_E_IQ,        // a raw I/Q capture waits or records
    RF_PROBE_E_UPLOAD,    // a firmware update runs
};
// The sensor's type could be probed in this band (Fine Offset; IT+ in the EU band) and its interval is learned. Web task
// (sensor select) and loop task; the hidden / "Only my sensors" check is done in the loop task only (its lists).
struct RfSensorReading;
bool rfProbeSensorFits(const RfSensorReading& r, int bandNow);
// Diagnosis: the RSSI course of the last probe window (highest value per RF_PROBE_TRACE_BIN_US from its first sample).
constexpr uint16_t RF_PROBE_TRACE_BIN_US = 250;
constexpr uint16_t RF_PROBE_TRACE_BINS   = 8400;   // 2.1 s: the widest window (±1 s) plus set-up
struct RfProbeTraceMeta {
    bool     valid = false;
    uint32_t id = 0;
    float    mhz = 0.0f, noise = 0.0f, thr = 0.0f, p99 = 0.0f;
    uint8_t  flag = 0, bursts = 0, accepted = 0;
    uint32_t samples = 0, airUs = 0, startUs = 0, lengthUs = 0;
    int32_t  dueUs = 0;   // the predicted packet time, from the first sample
};
// Copies the last window's course into bins[RF_PROBE_TRACE_BINS] (web task); false = none yet.
bool rfProbeTraceCopy(RfProbeTraceMeta& meta, int8_t* bins);
// Start (web task). id 0 = every sensor.
RfProbeStart rfProbeStart(uint32_t durationMin, uint32_t id);
void rfProbeStop();
void rfProbeLoop();   // loop task, from rfSensorsLoop()
// Loop task: true while one sensor is probed and its next window begins within holdMs (or is open) - the measuring
// cycle waits for it (main.cpp, at most RF_PROBE_CYCLE_WAIT_MS), so the cycle does not make the window come too late.
bool rfProbeHoldsCycle(uint32_t nowMs, uint32_t holdMs);
// The end (millis()) of the window the measuring cycle waits for, 0 = none: the radio plan moves the LoRaWAN uplink
// of the waiting cycle behind it (it would otherwise hold the window back).
uint32_t rfProbeCycleHeldUntil();

struct RfProbeStatus {
    bool     active = false;     // running
    bool     haveData = false;   // a run (running or finished) is in memory
    uint32_t remainingSec = 0;
    int      band = 0;           // RF_BAND_*
    float    centerMhz = 0.0f;   // offsets are relative to this
    int      sensors = 0;
    uint32_t filterId = 0;       // 0 = none
    char     stopReason[40] = "";
};
RfProbeStatus rfProbeStatusNow();
// What the run found out about sensor i besides its spectrum (the log says the same): probed with the LNA bypassed
// (dBm values about 23 dB lower); its windows saw far too long signals (tooLongStrong: the sensor is received so strongly
// that it is heard beside its frequency, else probably another transmitter).
struct RfProbeHints { bool lnaBypassed = false, tooLong = false, tooLongStrong = false; };
RfProbeHints rfProbeHints(int i);
// Copy of sensor i (0 .. status.sensors-1) and its model name (static string or nullptr).
bool rfProbeSensorCopy(int i, RfProbeSensor& out, const char** model);

const char* rfProbeStateName(const RfProbeSensor& s);       // "coarse pass", "fine pass", "done", "no clean peaks", ...
// The result line of a sensor ("carrier 868.352 MHz, deviation +-38 kHz ...") or "" while it is still running.
void rfProbeResultText(const RfProbeSensor& s, float centerMhz, char* out, size_t len);
// The text file: header, per sensor the spectrum lines and the result.
void rfProbeWriteFile(RfTraceWriter w, void* ctx, const char* hostname);
