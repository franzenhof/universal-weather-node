#pragma once
// Frequency probe (TODO 76): where does a real Fine Offset (Ecowitt) or IT+ (LaCrosse / TFA) sensor
// transmit, and with which FSK deviation? The SX1262 reports no frequency
// error in FSK mode, so the probe builds a narrow-band RSSI spectrum over many
// packets: a 2-FSK signal puts its energy on two tones, carrier +- deviation.
// Per probed packet the radio listens at ONE offset (9.7 kHz filter) and the
// strongest RSSI of the burst is one point of the spectrum. The middle of the
// two peaks is the carrier, half their distance the deviation.
//
// Pure logic, host-tested (test/firmware_rfprobe.cpp): the step plan per
// sensor, the burst detector for the RSSI series of one packet window, the
// peak finding. The radio side is rf_probe_run.cpp.
#include <stddef.h>
#include <stdint.h>

// ---- step plan ----
// Offsets are relative to the band's Fine Offset receive frequency
// (rfBandFoFreqMhz(): EU 868.35 -> 868.10 .. 868.60 MHz), stored in units of
// 0.5 kHz (int16) so 2.5 kHz steps stay integers.
constexpr int RF_PROBE_SPAN_KHZ        = 250;                 // +-
constexpr int RF_PROBE_COARSE_STEP_KHZ = 10;
constexpr int RF_PROBE_COARSE_N        = 2 * RF_PROBE_SPAN_KHZ / RF_PROBE_COARSE_STEP_KHZ + 1;   // 51, low to high
constexpr int RF_PROBE_FINE_HALF_KHZ_X2 = 25;                 // +-12.5 kHz around a coarse peak (units of 0.5 kHz)
constexpr int RF_PROBE_FINE_STEP_X2    = 5;                   // 2.5 kHz
constexpr int RF_PROBE_FINE_N          = 2 * RF_PROBE_FINE_HALF_KHZ_X2 / RF_PROBE_FINE_STEP_X2 + 1;   // 11 per peak
constexpr int RF_PROBE_MAX_PEAKS       = 2;
constexpr int RF_PROBE_MAX_SAMPLES     = RF_PROBE_COARSE_N + RF_PROBE_MAX_PEAKS * RF_PROBE_FINE_N;   // 73
constexpr int RF_PROBE_MAX_SENSORS     = 16;
constexpr int RF_PROBE_MAX_RETRIES     = 2;                   // an invalid sample is measured again this often
constexpr int RF_PROBE_MIN_PEAK_DB     = 6;                   // a peak is at least this far above the noise
constexpr int RF_PROBE_PEAK_SEP_KHZ    = 20;                  // the two tones are at least this far apart
constexpr int RF_PROBE_PEAK_NEAR_DB    = 8;                   // a coarse sample this close to the strongest counts as strong
constexpr int RF_PROBE_PEAK_MAX_KHZ    = 200;                 // ... and at most this far
constexpr int RF_PROBE_CENTROID_DB     = 3;                   // fine samples within this of the peak's maximum are averaged

enum RfProbeStage : uint8_t { RF_PS_COARSE = 0, RF_PS_FINE, RF_PS_DONE, RF_PS_FAILED };
enum RfProbeResult : uint8_t { RF_PR_NONE = 0, RF_PR_TWO_PEAKS, RF_PR_ONE_PEAK, RF_PR_NO_PEAKS };
enum RfProbeFlag : uint8_t {
    RF_PF_INVALID = 0,    // two bursts, wrong length ...: no information
    RF_PF_SIGNAL,         // one burst of the right length: rssi = its maximum
    RF_PF_NO_ENERGY,      // no burst: rssi = noise (we are off both tones; valid data)
};

struct RfProbeSample {
    int16_t off2 = 0;     // offset in units of 0.5 kHz
    int8_t  rssi = 0;     // dBm
    int8_t  noise = 0;    // dBm
    uint8_t flag = RF_PF_INVALID;
};

// One sensor: samples sit in plan order (coarse 0..50, then the fine offsets of
// peak 1 and peak 2), `next` is the one to measure. Fixed size, no heap.
struct RfProbeSensor {
    uint32_t      id = 0;
    uint8_t       stage = RF_PS_COARSE;
    uint8_t       result = RF_PR_NONE;
    uint8_t       next = 0;          // plan index of the next measurement
    uint8_t       planned = RF_PROBE_COARSE_N;   // plan length of the stage (fine: 11 per peak)
    uint8_t       retries = 0;       // of the current offset
    uint8_t       peaks = 0;         // coarse peaks found (0..2), fine pass runs around them
    int16_t       peakOff2[RF_PROBE_MAX_PEAKS] = {};   // coarse peak offsets (fine plan centres)
    float         centerMhz = 0.0f;  // the probe's centre for this sensor (rfProbeCenterMhz(): its family's receive frequency)
    // result (offsets in kHz relative to centerMhz)
    float         carrierKhz = 0.0f;
    float         deviationKhz = 0.0f;       // two peaks only
    int8_t        peakRssi[RF_PROBE_MAX_PEAKS] = {};   // low / high frequency peak
    RfProbeSample samples[RF_PROBE_MAX_SAMPLES];
};

void rfProbeInit(RfProbeSensor& s, uint32_t id);
// Offset (units of 0.5 kHz) to measure next; false when the sensor is DONE / FAILED.
bool rfProbeNextOffset(const RfProbeSensor& s, int16_t& off2);
// The measurement at the current offset. An invalid one is repeated (up to
// RF_PROBE_MAX_RETRIES), then kept as invalid. Advances the stage after the
// coarse pass (peaks, fine plan) and after the fine pass (result).
void rfProbeRecord(RfProbeSensor& s, uint8_t flag, int rssi, int noise);
// Up to two windows are measured before their results are recorded (empty ones wait for the next normal packet). Each
// knows the plan position it measured; a result is only recorded at that position: when an earlier one is measured again
// (invalid, retried) the later result is dropped instead of landing on the wrong offset.
struct RfProbePos {
    uint8_t index = 0;   // plan position (s.next when measured + the windows still open before it)
    uint8_t stage = 0;
};
// The offset `ahead` positions after the next one (0 = rfProbeNextOffset); false past the stage's plan or when finished.
bool rfProbeOffsetAt(const RfProbeSensor& s, int ahead, RfProbePos& pos, int16_t& off2);
// rfProbeRecord() if pos is the next position of the same stage; false = dropped (out of place).
bool rfProbeRecordAt(RfProbeSensor& s, const RfProbePos& pos, uint8_t flag, int rssi, int noise);
// An empty probe window ("no energy") only says "no tone at this offset" if the sensor really sent in it. The next packet
// received normally decides: it must lie on the probed packet's send raster - dueMs + n x periodMs, 1 <= n <=
// RF_PROBE_CONFIRM_MAX_N, landing in the span the window really covered: from earlyMs before to lateMs after the predicted
// time (a window started late covers less than its planned half width before it). Then the probed packet was inside the window and the
// empty result counts. Otherwise (the sensor sent early / late, skipped, a second transmitter on the ID) the window is
// invalid and measured again. IT+ packets are only ~5 ms long, so a false "no tone" was the common case there (TODO 85).
constexpr uint32_t RF_PROBE_CONFIRM_MAX_N = 3;
bool rfProbeEmptyConfirmed(uint32_t dueMs, uint32_t arrivalMs, uint32_t periodMs, uint32_t earlyMs, uint32_t lateMs);

// Samples taken so far (plan positions passed).
int rfProbeSampleCount(const RfProbeSensor& s);
// Median of the noise levels of the valid samples (dBm); 0 without any.
int rfProbeNoiseDbm(const RfProbeSensor& s);

// ---- burst detector ----
constexpr uint32_t RF_PROBE_NOISE_MS  = 40;     // noise level = median of the first 40 ms
constexpr uint32_t RF_PROBE_SETUP_MS  = 30;     // the radio set up for a window (FSK, 9.7 kHz filter, receive)
// A window is only opened while the noise phase still ends before the predicted packet: one started later (it waited
// for another radio user, the loop task was busy) could not tell noise from the packet, and counted as invalid
// (forum log 2026-12-23: every window of a WH31 invalid). It is left out; the packet is received normally.
inline bool rfProbeStartsInTime(uint32_t nowMs, uint32_t dueMs)
{
    return (int32_t)(dueMs - nowMs) >= (int32_t)(RF_PROBE_NOISE_MS + RF_PROBE_SETUP_MS);
}
// The measuring cycle (sensors, outputs, a LoRaWAN uplink with its receive windows) keeps the loop task up to
// holdMs: with one sensor probed it waits while a window [startMs, endMs) begins within holdMs or is open.
inline bool rfProbeWindowNear(uint32_t nowMs, uint32_t startMs, uint32_t endMs, uint32_t holdMs)
{
    return (int32_t)(endMs - nowMs) > 0 && (int32_t)(startMs - nowMs) < (int32_t)holdMs;
}
constexpr uint32_t RF_PROBE_CYCLE_WAIT_MS = 6000;   // the longest a measuring cycle waits (a window + RP_LORA_HOLD_MS)
constexpr int      RF_PROBE_BURST_DB  = 8;      // threshold above the noise median ...
constexpr int      RF_PROBE_P99_DB    = 3;      // ... and at least this far above the noise's 99th percentile (the 9.7 kHz RSSI jitters)
constexpr int      RF_PROBE_LEN_CAND_PCT = 30;  // shorter runs above the threshold are ignored (noise, not a packet)
constexpr uint32_t RF_PROBE_GAP_US    = 1200;   // gaps up to this stay inside a burst: parked on one tone, a run of the other tone is a gap (00 02 00 = 14 bits = 0.8 ms in a WH31 tail)
constexpr uint32_t RF_PROBE_SPIKE_US  = 150;    // shorter runs are noise spikes, not bursts
constexpr int      RF_PROBE_LEN_MIN_PCT = 60;   // accepted burst length: 0.6 .. 2.2 x the expected airtime (the frame alone;
constexpr int      RF_PROBE_LEN_MAX_PCT = 220;  // a WH31 sends 7 more bytes after it, and the 9.7 kHz filter stretches the end)
constexpr uint32_t RF_PROBE_BITRATE_BPS = 17241;
// Many Fine Offset sensors send each packet twice, the repeat shortly after the first (a user's WH31 / WH52, forum PN
// 2026-12-27: every window held two packets of the right length and was thrown away; its trace shows the repeat of a
// WH31 starting 44 ms after the packet). Two bursts of the right length whose starts lie at most this far apart count as
// one packet and its repeat; the first one is the measurement.
constexpr uint32_t RF_PROBE_REPEAT_MAX_US = 100000;
// A window whose only bursts are far longer than the packet (none of the right length): with a sensor received very
// strongly this is its transmitter switching on, heard far beside its frequency (user trace 2026-12-23: a WH31 next to the
// node, 53 ms at -220 kHz where the packet takes 7 ms, in every window). After RF_PROBE_LONG_HITS such windows the log says
// once what to do: place the sensor a few metres away (received at RF_PROBE_STRONG_DBM or stronger), else another
// transmitter covers the packet.
constexpr int      RF_PROBE_LONG_PCT   = 400;   // "far longer": more than 4 x the airtime
constexpr uint8_t  RF_PROBE_LONG_HITS  = 3;
constexpr int      RF_PROBE_STRONG_DBM = -50;
inline bool rfProbeBurstTooLong(uint8_t accepted, uint32_t longestUs, uint32_t airUs)
{
    return accepted == 0 && airUs && (uint64_t)longestUs * 100 > (uint64_t)airUs * RF_PROBE_LONG_PCT;
}
// A sensor received at RF_PROBE_BYPASS_DBM or stronger (its normal packets) is probed with the LNA bypassed (V4.3,
// femRxBypass): ~23 dB less gain brings a -27 dBm WH31 DNT / WN32P (forum PN 2026-12-27, transmitters that are simply
// that strong) to where the probe works. Decided once per sensor and run, so all its windows compare alike.
constexpr int RF_PROBE_BYPASS_DBM = -45;
inline bool rfProbeWantsBypass(int sensorDbm) { return sensorDbm && sensorDbm >= RF_PROBE_BYPASS_DBM; }
constexpr uint32_t RF_PROBE_PREAMBLE_SYNC_BITS = 48 + 16;

// IT+ (LaCrosse / TFA): 5 frame bytes (ITPLUS_FRAME_LEN, asserted in rf_probe_run.cpp), preamble assumed 32 bits
// (the originals' preamble is not measured; the 0.6 .. 1.6 length tolerance covers it), sync 16 bits.
constexpr size_t   RF_PROBE_ITPLUS_FRAME_BYTES = 5;
constexpr uint32_t RF_PROBE_ITPLUS_PREAMBLE_SYNC_BITS = 32 + 16;
constexpr uint32_t RF_PROBE_ITPLUS17_BPS = 17241;   // TX29
constexpr uint32_t RF_PROBE_ITPLUS9_BPS  = 9579;    // TX35
// Bresser (5/6/7-in-1 and the others): 8.21 kbit/s, preamble AA x5 + sync 2D D4; the frame lengths differ by sensor
// (about 18-26 bytes; the library reads 27, MSG_BUF_SIZE, asserted in rf_probe_run.cpp), 24 assumed: 0.6 .. 2.2 x covers all
constexpr size_t   RF_PROBE_BRESSER_FRAME_BYTES = 24;
constexpr float    RF_PROBE_BRESSER_MHZ = 868.3f;   // the library's receive frequency (WeatherSensor::startReceive)
constexpr uint32_t RF_PROBE_BRESSER_PREAMBLE_SYNC_BITS = 40 + 16;
constexpr uint32_t RF_PROBE_BRESSER_BPS = 8210;
// VEVOR 7-in-1: 21 frame bytes (VEVOR_FRAME_LEN, asserted in rf_probe_run.cpp) at 11.26 kBd, preamble AA AA AA + sync CA CA 54;
// the burst holds the frame twice (the repeat is taken like a Fine Offset one, RF_PROBE_REPEAT_MAX_US)
constexpr size_t   RF_PROBE_VEVOR_FRAME_BYTES = 21;
constexpr uint32_t RF_PROBE_VEVOR_PREAMBLE_SYNC_BITS = 24 + 24;
constexpr uint32_t RF_PROBE_VEVOR_BPS = 11260;

// Airtime of a frame of this many bytes after the sync word (preamble + sync
// bits + 8 per byte at the given bit rate; default: Fine Offset, 48 + 16 bits
// at 17.241 kbit/s), in us.
uint32_t rfProbeAirtimeUs(size_t frameBytes, uint32_t bitrateBps = RF_PROBE_BITRATE_BPS, uint32_t preambleSyncBits = RF_PROBE_PREAMBLE_SYNC_BITS);
// The same for an IT+ frame (rate17: 17.241 kbit/s, else 9.579 kbit/s).
uint32_t rfProbeItPlusAirtimeUs(bool rate17);
// The same for a VEVOR frame, and for a Bresser frame.
uint32_t rfProbeVevorAirtimeUs();
uint32_t rfProbeBresserAirtimeUs();
// Frame bytes of the family in a table ID's top byte (unknown family: 17, the WH65 length).
size_t rfProbeFrameBytes(uint32_t tableId);

enum RfBurstVerdict : uint8_t {
    RF_BV_ONE = 0,    // exactly one burst of the right length
    RF_BV_NONE,       // no burst at all
    RF_BV_INVALID,    // several bursts, or only ones of the wrong length
};

struct RfBurstResult {
    RfBurstVerdict verdict = RF_BV_NONE;
    uint8_t  bursts = 0;       // bursts seen (saturates at 255)
    uint8_t  accepted = 0;     // ... of the right length
    float    maxRssi = 0.0f;   // of the accepted burst
    float    noise = 0.0f;     // dBm
    uint32_t startUs = 0;      // of the accepted burst
    uint32_t lengthUs = 0;
    float    p99 = 0.0f;       // noise 99th percentile, dBm
    float    thr = 0.0f;       // threshold used, dBm
    uint32_t samples = 0;      // RSSI samples in the window (sample rate check)
    uint32_t longestUs = 0;    // longest run above the threshold (also the ignored ones)
    uint32_t repeatUs = 0;     // RF_BV_ONE from a packet and its repeat: start of the repeat after the start of the packet, else 0
};

// Streaming: fed with (time in us, RSSI in dBm) at about 20 kHz, keeps no samples.
class RfBurstDetector {
public:
    void begin(uint32_t expectedAirUs);
    void feed(uint32_t tUs, float rssi);
    RfBurstResult finish();     // closes an open burst
    uint32_t firstUs() const { return t0_; }   // time of the first sample (the burst start is relative to it)
    // Diagnosis (optional): the highest RSSI per binUs from the first sample on, into trace[0..bins) (set to -128 by begin()).
    void setTrace(int8_t* trace, uint16_t bins, uint16_t binUs) { trace_ = trace; traceBins_ = bins; traceBinUs_ = binUs; }
private:
    void close();
    void noiseDone();
    uint32_t air_ = 0;
    bool     started_ = false, noiseDone_ = false, inBurst_ = false;
    uint32_t t0_ = 0, burstStart_ = 0, lastAbove_ = 0;
    float    burstMax_ = 0.0f, noise_ = 0.0f, thr_ = 0.0f;
    uint32_t secondStartUs_ = 0;   // start of the second accepted burst (relative to t0_)
    uint16_t hist_[128];        // 1 dB bins, -140 dBm (bin 0) .. -13 dBm
    RfBurstResult res_;
    int8_t*  trace_ = nullptr;
    uint16_t traceBins_ = 0, traceBinUs_ = 250;
};
