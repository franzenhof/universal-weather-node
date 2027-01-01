#pragma once
// Raw I/Q capture (TODO 106): the pure part, host-tested (test/firmware_rfiq.cpp); the device part is rf_iq_run.cpp.
//
// The SX1262 can put the 1-bit signs of its I and Q samples on its pins (undocumented register 0x0587, found by
// sx1262-re, Copyright (c) 2026 Jefferson Pimenta, MIT; the 2-pin sampling and the BUSY-level vote by SX1262-LS,
// Copyright (c) 2026 SAMS0N1TE, MIT - no code of theirs is used, only these facts): in FSK receive, a low nibble of 4 in
// 0x0587 turns BUSY into a 16 MHz clock, and MISO then carries the sign of I while BUSY is high and the sign of Q while it
// is low. A new I/Q pair comes every 16 clocks at the 467 kHz filter (1 MS/s) and every 64 clocks at 117.3 kHz (250 kS/s).
// While it is on, SPI cannot be read and BUSY cannot be polled: the register is written back blindly.
//
// The node samples MISO and BUSY together with its free SPI block in dual-line read mode (two bits per SPI clock, 5 or
// 10 MHz from the 80 MHz APB clock, not locked to the radio's clock). Each pin sample votes for I (BUSY high) or Q (BUSY
// low); the votes of one sign period decide its signs. One line of the dual read is BUSY, the other MISO: which is which,
// and the order of the pin samples inside a byte, are found from the data (the 16 MHz BUSY clock sampled at 5 or 10 MHz
// repeats exactly every 5 pin samples: 3.2 / 1.6 clocks per sample; MISO follows the signal and does not).
//
// The result is packed like sx1262-re's stream: 2 bits per complex sample (bit 0 = I, bit 1 = Q; 1 = +1, 0 = -1), four
// samples per byte, the first in the low bits. The file (GET /api/rf/iq/file) is a 64-byte header (RfIqHeader) + those bytes.
#include <stddef.h>
#include <stdint.h>

enum RfIqFilter : uint8_t { RF_IQ_NARROW = 0, RF_IQ_WIDE = 1 };

// What a filter means for the capture.
struct RfIqMode {
    float    bwKhz;            // the FSK receive filter (RadioLib beginFSK)
    uint32_t sampleRate;       // complex samples per second after the vote
    uint32_t spiHz;            // pin sample rate = the SPI clock (each clock reads MISO and BUSY once)
    uint8_t  pinsPerSample;    // pin samples per complex sample (spiHz / sampleRate), even
};
RfIqMode rfIqMode(RfIqFilter f);

constexpr uint32_t RF_IQ_MIN_SEC = 1, RF_IQ_MAX_SEC = 30, RF_IQ_DEFAULT_SEC = 5;
constexpr uint32_t RF_IQ_WAIT_MIN_SEC = 5, RF_IQ_WAIT_MAX_SEC = 600, RF_IQ_WAIT_DEFAULT_SEC = 120;
constexpr uint32_t RF_IQ_HEADER_BYTES = 80;

// Bytes of packed samples for `seconds` at a mode.
inline uint32_t rfIqBytes(const RfIqMode& m, uint32_t seconds) { return (uint32_t)(((uint64_t)m.sampleRate * seconds + 3) / 4); }

// ---- pin samples -> signs ----

// The layout of the dual-line bytes (4 pin samples each, one bit pair per sample): bit 0 of the layout = which bit of a
// pair is BUSY (0 = the lower, 1 = the upper), bit 1 = the order (0 = the first sample in the top pair, bits 7-6;
// 1 = in the bottom pair, bits 1-0). Found from the first `n` bytes: the layout whose BUSY line best repeats with a period
// of 5 samples and toggles. -1 = none looks like the clock (the radio did not switch: a level that never changes).
int rfIqFindLayout(const uint8_t* pins, size_t n);
// pin sample k (0..3) of a byte in a layout: MISO and BUSY
inline void rfIqPin(uint8_t b, int k, int layout, uint8_t& miso, uint8_t& busy)
{
    const int shift = (layout & 2) ? 2 * k : 6 - 2 * k;
    const uint8_t pair = (uint8_t)((b >> shift) & 3);
    busy = (layout & 1) ? (uint8_t)(pair >> 1) : (uint8_t)(pair & 1);
    miso = (layout & 1) ? (uint8_t)(pair & 1) : (uint8_t)(pair >> 1);
}

// Turns pin samples into packed complex samples. Keeps its state between calls (a sign period may span two buffers).
//
// The pin sampler's clock (the node's crystal) and the radio's (its TCXO) differ by some ppm, so the sign periods slide
// through the pin samples (20 ppm at 5 MHz: 100 pin samples a second, 5 periods). The voter works in nibbles (2 pin
// samples) and keeps the window of one period aligned: a window inside one period has no contradicting votes (I and Q
// are constant there), one across a boundary has some. align() picks the best start on a first block; after that, every
// RF_IQ_TRACK_WINDOWS windows the window one nibble earlier / later is taken if its votes contradict clearly less.
constexpr int RF_IQ_MAX_WIN = 16;
static_assert(RF_IQ_MAX_WIN + 2 <= 32, "RfIqVoter::RING");          // nibbles per window at most (narrow 10, wide 5)
constexpr int RF_IQ_TRACK_WINDOWS = 32;   // compared windows per tracking decision
constexpr int RF_IQ_TRACK_EVERY = 4;      // every 4th window is compared (speed); a power of two
static_assert((RF_IQ_TRACK_EVERY & (RF_IQ_TRACK_EVERY - 1)) == 0, "power of two");
struct RfIqVoter {
    uint8_t  layout = 0;        // from rfIqFindLayout
    uint8_t  win = 10;          // nibbles per complex sample (pin samples / 2)
    uint8_t  left = 0;          // nibbles until the next window is complete (counted down; a tracking step makes it win -/+ 1)
    uint32_t t = 0;             // nibbles seen
    // Running sums of the vote counts (ih | il << 8 | qh << 16 | ql << 24, wrapping), one per byte: a window's counts
    // are the difference of two sums (each field stays below 256 over a window, so no field borrows from the next). A
    // window may start or end in the middle of a byte: the byte's first nibble is added from a table (the byte ring).
    static constexpr uint32_t RING = 32;   // bytes; > (RF_IQ_MAX_WIN + 3) / 2 + 1, a power of two
    uint32_t sums[RING] = {};   // sums[k & (RING - 1)] = counts of bytes 0 .. k - 1
    uint8_t  bytes_[RING] = {};
    uint32_t lut32[16] = {};    // nibble -> packed counts
    uint32_t lutByte[256] = {}; // byte -> packed counts of both nibbles
    uint32_t lutFirst[256] = {};// byte -> packed counts of its first nibble (in the layout's order)
    uint32_t mEarly = 0, mCur = 0, mLate = 0;   // contradicting votes summed over the windows since the last decision
    uint16_t windows = 0;       // windows since the last tracking decision (up to RF_IQ_TRACK_WINDOWS * RF_IQ_TRACK_EVERY)
    uint32_t shifts = 0;        // tracking steps taken (diagnosis)
    uint8_t  lastI = 1, lastQ = 1;   // a tie keeps the previous sign
    uint8_t  lut[16] = {};      // nibble -> counts in this layout
    // output
    uint8_t* out = nullptr;
    uint32_t cap = 0;           // complex samples that fit
    uint32_t n = 0;             // complex samples written
    // clear = false: buf is already zeroed (on the device before the DMA starts: clearing it here would leave a gap)
    void start(uint8_t* buf, uint32_t capSamples, uint8_t lay, uint8_t pinsPerSample, bool clear = true);
    // the best window start on a block (called before feeding it: at the start and after every sampler gap, on the
    // block's first bytes; the block is fed afterwards as usual)
    void align(const uint8_t* pins, size_t bytes);
    bool full() const { return n >= cap; }
    void feed(const uint8_t* pins, size_t bytes);   // stops at cap
    // `count` complex samples the sampler missed (the gap between two SPI transfers): the last signs repeated, so the
    // time base stays right (counted in the header as `filled`); the window phase is lost with the gap: realigned by
    // the tracking
    void fill(uint32_t count);
    void put(uint8_t i, uint8_t q);
    // The output bytes are written whole (the byte being filled is kept in `pend`), so out need not be zeroed.
    uint8_t  pend = 0;
    // Continue at sample position newN of out (the gated capture moves the pre-roll down; out[newN / 4] must hold the
    // samples before newN in that byte).
    void moveTo(uint32_t newN);
};
// Vote counts of a nibble (2 pin samples) in a layout, packed: bits 0-1 I high, 2-3 I low, 4-5 Q high, 6-7 Q low.
uint8_t rfIqNibbleCounts(uint8_t nib, int layout);

// Complex samples lost in a gap: from the time between the end of one transfer and the start of the next (us).
uint32_t rfIqGapSamples(uint32_t gapUs, uint32_t sampleRate);

// ---- trigger ----

enum RfIqTrigger : uint8_t { RF_IQ_TRIG_NOW = 0, RF_IQ_TRIG_SIGNAL = 1 };

// Signal detection on the recorded signs (the RSSI cannot be read while the I/Q output is on, and it also rose for
// strong transmitters outside the channel in the bench test). Within the channel a transmission turns the (I, Q) signs
// steadily (a tone, or FSK between two tones); the receiver noise does not. Measure: the magnitude of the
// autocorrelation at lag 2, R = |mean of x[n] * conj(x[n - 2])|, over a block of 0.256 ms (the signs as +-1 +-1j; with
// 1-bit values the product is one of 1, j, -1, -j, so it is counted from tables). Bench test at 1 MS/s: noise median
// 0.09, the IT+ frames 0.41-0.47; threshold 0.30 and 4 blocks (1 ms) in a row found every frame and no noise event.
constexpr uint32_t RF_IQ_DET_BLOCK_US = 256;
constexpr float    RF_IQ_DET_DEFAULT = 0.30f, RF_IQ_DET_MIN = 0.10f, RF_IQ_DET_MAX = 0.90f;
constexpr uint8_t  RF_IQ_DET_ON_BLOCKS = 4;    // blocks in a row at or above the threshold: a signal starts
constexpr uint8_t  RF_IQ_DET_OFF_BLOCKS = 4;   // blocks in a row below: it ended
constexpr uint32_t RF_IQ_PRE_MAX_MS = 50, RF_IQ_POST_MAX_MS = 500, RF_IQ_PRE_DEFAULT_MS = 5, RF_IQ_POST_DEFAULT_MS = 20;
constexpr uint16_t RF_IQ_MAX_SEGMENTS = 500;
// samples per detector block (a multiple of 4: whole bytes)
inline uint32_t rfIqDetBlock(uint32_t sampleRate) { return (uint32_t)((uint64_t)sampleRate * RF_IQ_DET_BLOCK_US / 1000000) & ~3u; }
struct RfIqDetector {
    // per byte: the contributions (re + 2) | (im + 2) << 16 of its two inner pairs (samples 0-2, 1-3), and of the two
    // pairs across from the previous byte (its samples 2, 3 to this byte's 0, 1; index prev >> 4 | (this & 15) << 4)
    uint32_t inner[256], cross[256];
    RfIqDetector();
    // R of the 4 * n samples of bytes (prev = the byte before them), 0..1
    float score(const uint8_t* bytes, size_t n, uint8_t prev) const;
};
// Start / end of a signal from the blocks' scores (hysteresis as above).
struct RfIqGate {
    bool    active = false;
    uint8_t run = 0;   // blocks in a row on the other side of the threshold
    // true when the state changed with this block: a start (the signal began RF_IQ_DET_ON_BLOCKS - 1 blocks before this
    // one) or an end (the last signal block was RF_IQ_DET_OFF_BLOCKS blocks before the next one)
    bool step(bool above);
};
// A kept part of a gated capture.
struct RfIqSegment {
    uint32_t dataStart;     // first sample in the file's samples
    uint32_t length;        // samples
    uint32_t streamStart;   // samples since the start of the capture (time = streamStart / sampleRate)
};
constexpr uint32_t RF_IQ_SEGMENT_BYTES = 12;
void rfIqPackSegment(const RfIqSegment& g, uint8_t out[RF_IQ_SEGMENT_BYTES]);

// The signal trigger's bookkeeping on the recorded samples (positions in samples of the voter's output; where a part
// starts or ends, whole bytes). Idle: the voter writes on behind the kept parts; when that area grows, its tail (the
// pre-roll and the blocks the gate is still counting) is moved down to the end of the kept parts. A signal: the part
// starts the pre-roll before it, ends the post-roll after it (a new signal within the post-roll extends it). The kept
// parts lie one after the other from the start of the output.
struct RfIqParts {
    RfIqDetector det;   // 2 KB of tables
    RfIqGate     gate;
    uint32_t block = 0, pre = 0, post = 0;   // samples
    uint32_t kept = 0;        // end of the kept parts
    uint32_t detPos = 0;      // next block to score
    uint32_t partStart = 0;   // the open part (signal on, or in its post-roll)
    uint32_t endAt = 0;       // post-roll: the part ends here (0 = the signal is still on)
    bool     open = false;
    int64_t  streamOffset = 0;   // position since the start of the capture = output position + streamOffset
    uint16_t threshold = 0;      // x 1000
    uint16_t count = 0;
    RfIqSegment* seg = nullptr;  // room for RF_IQ_MAX_SEGMENTS
    void begin(uint32_t sampleRate, uint16_t thresholdX1000, uint16_t preMs, uint16_t postMs, RfIqSegment* table);
    // After each feed of v (writing to out): scores the new blocks, opens / closes parts, moves the idle area down.
    // false = stop (the segment table is full).
    bool step(RfIqVoter& v, uint8_t* out);
    // Ends the open part at end (the capture stops).
    void close(uint32_t end);
private:
    void shiftDown(RfIqVoter& v, uint8_t* out, uint32_t from);
};

// ---- file header ----

struct RfIqHeader {
    uint32_t centreHz = 0;
    uint32_t sampleRate = 0;
    uint32_t bwHz = 0;
    uint32_t samples = 0;          // complex samples in the file
    uint32_t filled = 0;           // of them, repeated to fill sampler gaps
    uint32_t gaps = 0;             // sampler gaps
    uint32_t unixTime = 0;         // start of the recording (0 = clock not set)
    uint16_t segments = 0;         // signal trigger: the segment table after the header (RfIqSegment), else 0
    uint16_t threshold = 0;        // signal trigger: detector threshold x 1000
    uint8_t  trigger = RF_IQ_TRIG_NOW;
    uint8_t  filter = RF_IQ_NARROW;
    uint8_t  muxOld = 0, muxNew = 0;   // register 0x0587 before / during
    uint8_t  layout = 0;           // rfIqFindLayout
    char     firmware[20] = {};
    uint16_t preMs = 0, postMs = 0;   // signal trigger: kept before / after each signal
    uint32_t streamSamples = 0;    // signal trigger: samples the capture ran for (kept or not)
};
// The file: this header, segments * RF_IQ_SEGMENT_BYTES of segment table, the packed samples.
// Writes the RF_IQ_HEADER_BYTES header (little-endian, magic "UWNIQ", format 1, its own length in byte 43) into out.
void rfIqPackHeader(const RfIqHeader& h, uint8_t out[RF_IQ_HEADER_BYTES]);
bool rfIqUnpackHeader(const uint8_t in[RF_IQ_HEADER_BYTES], RfIqHeader& h);

// ---- the download as a SigMF archive (converted while sending, no extra memory) ----
// A SigMF archive is a tar file holding <name>.sigmf-meta (JSON) and <name>.sigmf-data; the data here is ci8
// (I, Q as int8, +-127 for the signs): 8 bytes per 4 samples, 8 times the packed recording.
constexpr size_t RF_IQ_TAR_BLOCK = 512;
inline uint32_t rfIqTarPadded(uint32_t n) { return (n + RF_IQ_TAR_BLOCK - 1) / RF_IQ_TAR_BLOCK * RF_IQ_TAR_BLOCK; }
// The ustar header of one file (name at most 99 characters).
void rfIqTarHeader(uint8_t out[RF_IQ_TAR_BLOCK], const char* name, uint32_t size, uint32_t mtime);
// The .sigmf-meta JSON (one capture per segment, or one for the whole recording); returns its length (0 when it does
// not fit: RF_IQ_SIGMF_META_FIXED + segments * RF_IQ_SIGMF_META_PER_SEGMENT always does).
constexpr size_t RF_IQ_SIGMF_META_FIXED = 768, RF_IQ_SIGMF_META_PER_SEGMENT = 160;
size_t rfIqSigmfMeta(char* out, size_t max, const RfIqHeader& h, const RfIqSegment* seg);
// count samples from sample number first of the packed data (data = the signs without the file header) as ci8.
void rfIqToCi8(const uint8_t* data, uint32_t first, uint32_t count, int8_t* out);
// Bytes of the whole archive: meta header + meta + data header + data + the two end blocks.
inline uint32_t rfIqSigmfArchiveBytes(uint32_t metaLen, uint32_t samples)
{
    return RF_IQ_TAR_BLOCK + rfIqTarPadded(metaLen) + RF_IQ_TAR_BLOCK + rfIqTarPadded(samples * 2) + 2 * RF_IQ_TAR_BLOCK;
}

// The value for the I/Q output: 0xE4 as SX1262-LS writes it (bench test 2027-01-01: the reset value on the V4 is 0x5F, and
// keeping its bit 4 (0xD4) gave the signs on MISO but no clock on BUSY). The old value is written back afterwards.
inline uint8_t rfIqMuxValue(uint8_t /*old*/) { return 0xE4; }
