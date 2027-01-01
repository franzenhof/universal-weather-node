#pragma once
// Spectrum (band overview, TODO 78): sweeps the band around the Fine Offset receive frequency point by point and shows
// the strongest level per point as a line chart and a waterfall (web page /spectrum). A level = the narrow FSK receiver
// at that point, the maximum of getRSSI(false) over a short dwell. Inside a chunk the receiver is retuned while it receives
// (the frequency word written to 0x088B-0x088E, rfSpecFrfWord(); sx1262-re by Jefferson Pimenta, MIT, found it); on the test node
// 0.6 ms per point against 6.4 ms for standby / setFrequency / startReceive, levels the same. (Semtech's hardware spectral scan was tried and gives no
// usable picture on a 10 kHz grid; it was dropped.) The values are relative (the chip's RSSI, not a calibrated measurement).
//
// This header: the pure, host-tested part (test/firmware_rfspectrum.cpp) - sweep plan, the ring of
// sweeps - and the device side's interface (rf_spectrum_run.cpp). The radio is shared through the radio plan
// (rf_plan.h, RP_SCAN: the lowest rank, it waits for everything else).
#include <stddef.h>
#include <stdint.h>
#include <string.h>

constexpr uint32_t RF_SPEC_MIN_MIN     = 1;      // duration limits (minutes)
constexpr uint32_t RF_SPEC_MAX_MIN     = 30;
constexpr uint32_t RF_SPEC_DEFAULT_MIN = 5;
constexpr int      RF_SPEC_RING        = 200;    // sweeps kept (the page keeps what it fetched)
constexpr int      RF_SPEC_MAX_POINTS  = 401;    // US band, 5 kHz steps: 914.0 .. 916.0 MHz
constexpr int8_t   RF_SPEC_NONE        = -128;   // no value

// The sweep: from startKhz in steps of stepKhz, count points; bwKhz = the receive filter for that step.
struct RfSpecPlan {
    uint32_t startKhz = 0;
    uint16_t stepKhz = 0;
    int      count = 0;      // 0 = no plan (band or step not supported)
    float    bwKhz = 0.0f;
};
// EU 868: the Fine Offset centre +/- 300 kHz (868.0 .. 868.6); US 915: 914.0 .. 916.0; steps 5 / 10 / 25 kHz. Other bands: count 0.
RfSpecPlan rfSpecPlan(int band, int stepKhz);
inline uint32_t rfSpecPointKhz(const RfSpecPlan& p, int i) { return p.startKhz + (uint32_t)i * p.stepKhz; }
// The SX126x frequency word for kHz (Hz x 2^25 / 32 MHz, rounded), as SetRfFrequency takes it and 0x088B-0x088E hold it.
inline uint32_t rfSpecFrfWord(uint32_t khz) { return (uint32_t)(((uint64_t)khz * 1000ULL * (1ULL << 25) + 16000000ULL) / 32000000ULL); }

// A ring of sweeps (int8 dBm per point), the newest overwrites the oldest. No locking (the device side does that); the memory
// is given from outside (PSRAM): rows = cap * points int8, ms = cap uint32.
struct RfSpecRing {
    int8_t*  rows = nullptr;
    uint32_t* ms = nullptr;      // sweep end, millis()
    int      cap = 0, points = 0;
    uint32_t total = 0;          // sweeps pushed since reset; sweep number n (0-based) is in slot n % cap
    void     use(int8_t* r, uint32_t* t, int capacity) { rows = r; ms = t; cap = capacity; points = 0; total = 0; }
    void     reset(int pointCount) { points = pointCount; total = 0; }
    uint32_t first() const { return total > (uint32_t)cap ? total - (uint32_t)cap : 0; }   // oldest sweep still held
    void     push(const int8_t* row, uint32_t t)
    {
        if (!rows || !points) return;
        const int slot = (int)(total % (uint32_t)cap);
        memcpy(rows + (size_t)slot * points, row, (size_t)points);
        ms[slot] = t;
        total++;
    }
    // Sweep n (first() <= n < total) -> out (points entries) and its time; false = gone or not there yet.
    bool     get(uint32_t n, int8_t* out, uint32_t* t) const
    {
        if (!rows || n < first() || n >= total) return false;
        const int slot = (int)(n % (uint32_t)cap);
        memcpy(out, rows + (size_t)slot * points, (size_t)points);
        if (t) *t = ms[slot];
        return true;
    }
};

// ---- device side (rf_spectrum_run.cpp, ARDUINO only) ----
#ifdef ARDUINO
enum RfSpecStart : uint8_t {
    RF_SPEC_STARTED = 0,
    RF_SPEC_E_RUNNING,    // a session is already running
    RF_SPEC_E_MINUTES,    // duration outside RF_SPEC_MIN_MIN .. RF_SPEC_MAX_MIN
    RF_SPEC_E_STEP,
    RF_SPEC_E_DAVIS,      // Davis mode: the Davis receiver owns the radio
    RF_SPEC_E_BAND,       // not the EU 868 / US 915 band
    RF_SPEC_E_PROBE,      // the frequency probe runs
    RF_SPEC_E_IQ,         // a raw I/Q capture waits or records
    RF_SPEC_E_UPLOAD,     // a firmware upload runs
    RF_SPEC_E_MEMORY,
};
// Why a session ended (RfSpecStatus::stop); the page shows a text of its language for each.
enum RfSpecStop : uint8_t {
    RF_SPEC_STOP_NONE = 0,
    RF_SPEC_STOP_USER,
    RF_SPEC_STOP_TIME,
    RF_SPEC_STOP_SETTINGS,   // Davis mode switched on, band changed, ...
    RF_SPEC_STOP_RADIO,      // the receive set-up failed (detail = RadioLib code)
};

// Start (web task); the loop task does the work. Not in Davis mode, not while the frequency probe or a firmware upload runs.
RfSpecStart rfSpectrumStart(uint32_t stepKhz, uint32_t minutes);
void rfSpectrumStop();
void rfSpectrumLoop();     // loop task, from rfSensorsLoop()
bool rfSpectrumActive();   // a session is running (the probe refuses to start meanwhile)

struct RfSpecStatus {
    bool     active = false;
    bool     haveData = false;       // a session (running or finished) is in memory
    int      band = 0;               // RF_BAND_*
    uint32_t startKhz = 0;
    uint16_t stepKhz = 0;
    int      points = 0;
    uint32_t remainingSec = 0;
    uint32_t sweepMs = 0;            // the last sweep: from its first point to its last
    uint8_t  stop = RF_SPEC_STOP_NONE;
    int16_t  detail = 0;
    uint32_t session = 0;            // counts the sessions started since the boot (0 = none yet)
    uint32_t total = 0;              // sweeps taken since the start
    uint32_t first = 0;              // oldest sweep still in the ring
};
RfSpecStatus rfSpectrumStatus();
// Up to maxRows sweeps with number >= since (the oldest still held first) -> rows (maxRows * RF_SPEC_MAX_POINTS int8, row n at
// n * points), tMs (ms since the start, per row) and points; returns how many, nextSeq = the number to ask for next. Stops at the
// end of a session (a new one started meanwhile).
int rfSpectrumRows(uint32_t since, int maxRows, int8_t* rows, uint32_t* tMs, int& points, uint32_t& nextSeq);
#endif
