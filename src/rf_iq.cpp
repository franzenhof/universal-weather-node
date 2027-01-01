// Raw I/Q capture, the pure part (rf_iq.h).
// The voter runs in real time on the device (4 KB of pin samples per 3.3 ms at 5 MHz): optimised for speed, not size.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif
#include "rf_iq.h"
#if defined(ESP_PLATFORM)
#include <esp_attr.h>
#define RF_IQ_HOT IRAM_ATTR   // the voter runs from internal RAM: no flash-cache misses in the real-time loop
#else
#define RF_IQ_HOT
#endif
#include <stdint.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

RfIqMode rfIqMode(RfIqFilter f)
{
    // the pin sample rate gives 20 (narrow) / 10 (wide) pin samples per sign period: about 12 / 6 votes for the
    // component whose BUSY half takes more of them, 8 / 4 for the other
    if (f == RF_IQ_WIDE) return { 467.0f, 1000000, 10000000, 10 };
    return { 117.3f, 250000, 5000000, 20 };
}

int rfIqFindLayout(const uint8_t* pins, size_t n)
{
    if (n > 2048) n = 2048;
    const size_t samples = n * 4;
    if (samples < 64) return -1;
    int best = -1;
    uint32_t bestSame = 0;
    for (int layout = 0; layout < 4; layout++) {
        uint32_t same = 0, toggles = 0;
        auto busyAt = [&](size_t j) {
            uint8_t m, b;
            rfIqPin(pins[j / 4], (int)(j % 4), layout, m, b);
            return b;
        };
        for (size_t j = 0; j + 5 < samples; j++) {
            const uint8_t b = busyAt(j);
            if (b == busyAt(j + 5)) same++;
            if (b != busyAt(j + 1)) toggles++;
        }
        const size_t cmp = samples - 5;
        // the clock: at least 95 % equal 5 samples apart and toggling at least every 5th sample
        if (same * 100 < cmp * 95 || toggles * 5 < cmp) continue;
        if (best < 0 || same > bestSame) { best = layout; bestSame = same; }
    }
    return best;
}

uint8_t rfIqNibbleCounts(uint8_t nib, int layout)
{
    int ih = 0, il = 0, qh = 0, ql = 0;
    for (int k = 0; k < 2; k++) {
        uint8_t m, bz;
        // the nibble put in the top half of a byte: pin samples 0-1 in layout order 0, 2-3 in order 1
        rfIqPin((uint8_t)(nib << 4), (layout & 2) ? k + 2 : k, layout, m, bz);
        if (bz) (m ? ih : il)++;
        else    (m ? qh : ql)++;
    }
    return (uint8_t)(ih | il << 2 | qh << 4 | ql << 6);
}

namespace {
// contradicting votes and the signs of one window from its summed counts (RfIqVoter::sums)
struct WinVotes { uint32_t contra; int8_t i, q; };
inline uint32_t contraOf(uint32_t d)
{
    const uint32_t ih = d & 255, il = (d >> 8) & 255, qh = (d >> 16) & 255, ql = d >> 24;
    return (ih < il ? ih : il) + (qh < ql ? qh : ql);
}
inline WinVotes windowVotes(uint32_t d)
{
    const int ih = (int)(d & 255), il = (int)((d >> 8) & 255), qh = (int)((d >> 16) & 255), ql = (int)(d >> 24);
    WinVotes w;
    w.contra = (uint32_t)((ih < il ? ih : il) + (qh < ql ? qh : ql));
    w.i = (int8_t)(ih > il ? 1 : ih < il ? 0 : -1);
    w.q = (int8_t)(qh > ql ? 1 : qh < ql ? 0 : -1);
    return w;
}
}

void RfIqVoter::start(uint8_t* buf, uint32_t capSamples, uint8_t lay, uint8_t pinsPerSample, bool clear)
{
    out = buf;
    cap = capSamples;
    n = 0;
    layout = lay;
    win = (uint8_t)(pinsPerSample / 2 < 1 ? 1 : pinsPerSample / 2 > RF_IQ_MAX_WIN ? RF_IQ_MAX_WIN : pinsPerSample / 2);
    left = (uint8_t)(win + 1);
    t = 0;
    memset(sums, 0, sizeof sums);
    memset(bytes_, 0, sizeof bytes_);
    mEarly = mCur = mLate = 0;
    windows = 0;
    shifts = 0;
    lastI = lastQ = 1;
    for (int v = 0; v < 16; v++) {
        lut[v] = rfIqNibbleCounts((uint8_t)v, layout);
        const uint8_t c = lut[v];
        lut32[v] = (uint32_t)(c & 3) | (uint32_t)((c >> 2) & 3) << 8 | (uint32_t)((c >> 4) & 3) << 16 | (uint32_t)(c >> 6) << 24;
    }
    const bool lowFirst = (layout & 2) != 0;
    for (int b = 0; b < 256; b++) {
        const uint8_t first = (uint8_t)(lowFirst ? (b & 15) : (b >> 4)), second = (uint8_t)(lowFirst ? (b >> 4) : (b & 15));
        lutFirst[b] = lut32[first];
        lutByte[b] = lut32[first] + lut32[second];
    }
    pend = 0;
    if (out && clear) memset(out, 0, (cap + 3) / 4);
}

void RfIqVoter::align(const uint8_t* pins, size_t bytes)
{
    // all window starts over the block: the one with the fewest contradicting votes (running sums as in nibble())
    constexpr size_t MAXN = 512;
    uint32_t pre[MAXN + 1];
    const bool lowFirst = (layout & 2) != 0;
    size_t nn = 0;
    pre[0] = 0;
    for (size_t x = 0; x < bytes && nn + 2 <= MAXN; x++) {
        const uint8_t b = pins[x];
        pre[nn + 1] = pre[nn] + lut32[lowFirst ? (b & 15) : (b >> 4)]; nn++;
        pre[nn + 1] = pre[nn] + lut32[lowFirst ? (b >> 4) : (b & 15)]; nn++;
    }
    uint32_t best = UINT32_MAX;
    uint8_t bestOff = 0;
    for (int o = 0; o < win; o++) {
        uint32_t contra = 0;
        for (size_t w0 = (size_t)o; w0 + win <= nn; w0 += win) contra += contraOf(pre[w0 + win] - pre[w0]);
        if (contra < best) { best = contra; bestOff = (uint8_t)o; }
    }
    // the first window starts bestOff nibbles into the block; it is complete when the nibble after it comes
    left = (uint8_t)(bestOff + win + 1);
}

void RfIqVoter::put(uint8_t i, uint8_t q)
{
    if (n >= cap) return;
    const uint8_t v = (uint8_t)(((q << 1) | i) << ((n & 3) * 2));
    pend = (n & 3) ? (uint8_t)(pend | v) : v;
    out[n >> 2] = pend;
    n++;
    lastI = i;
    lastQ = q;
}

RF_IQ_HOT void RfIqVoter::feed(const uint8_t* pins, size_t bytes)
{
    // Byte by byte: one table read and one add per byte, the window arithmetic only where a window ends (every win
    // nibbles). The state lives in locals: the writes through out (uint8_t*) may alias every member, and this loop runs
    // 2.5 million times a second at the wide filter.
    //
    // Nibble j's prefix S(j) (counts of nibbles 0 .. j - 1) = sums[j / 2] + (j odd ? lutFirst[byte j / 2] : 0).
    // A window ends when the countdown `left` reaches 0 at a nibble; e is that (newest) nibble; the window voted is the win
    // nibbles before it (S(e) - S(e - win)), the tracking compares the windows one nibble earlier and later.
    const uint32_t m = RING - 1, w = win;
    uint32_t t_ = t, left_ = left, n_ = n, windows_ = windows;
    uint32_t mC = mCur, mE = mEarly, mL = mLate, shifts_ = shifts;
    uint8_t li = lastI, lq = lastQ, pd = pend;
    uint8_t* const o = out;
    const uint32_t cap_ = cap;
    uint32_t* const sm = sums;
    uint8_t* const by = bytes_;
    const uint32_t* const lb = lutByte;
    const uint32_t* const lf = lutFirst;
    uint32_t B = t_ >> 1;   // bytes seen (t is even between calls)
    auto S = [&](uint32_t j) -> uint32_t { const uint32_t k = j >> 1; return sm[k & m] + ((j & 1) ? lf[by[k & m]] : 0u); };
    for (size_t x = 0; x < bytes && n_ < cap_; x++) {
        const uint8_t b = pins[x];
        by[B & m] = b;
        sm[(B + 1) & m] = sm[B & m] + lb[b];
        B++;
        if (left_ > 2) { left_ -= 2; continue; }
        // a window ends at nibble 2 (B - 1) + left_ - 1 of this byte (left_ is 1 or 2)
        const uint32_t used = left_;
        const uint32_t tEv = 2 * (B - 1) + used;   // nibbles seen at the event
        left_ = w;
        if (tEv >= w + 2) {
            const uint32_t e = tEv - 1;
            const WinVotes cur = windowVotes(S(e) - S(e - w));
            const uint8_t i = cur.i < 0 ? li : (uint8_t)cur.i, q = cur.q < 0 ? lq : (uint8_t)cur.q;
            const uint8_t bits = (uint8_t)(((q << 1) | i) << ((n_ & 3) * 2));
            pd = (n_ & 3) ? (uint8_t)(pd | bits) : bits;
            o[n_ >> 2] = pd;
            n_++;
            li = i; lq = q;
            // the neighbours only every RF_IQ_TRACK_EVERY-th window (the costly part; the drift is far slower than that)
            if ((++windows_ & (RF_IQ_TRACK_EVERY - 1)) == 0) {
                mC += cur.contra;
                mE += contraOf(S(e - 1) - S(e - 1 - w));
                mL += contraOf(S(e + 1) - S(e + 1 - w));
            }
            if (windows_ >= (uint32_t)(RF_IQ_TRACK_WINDOWS * RF_IQ_TRACK_EVERY)) {
                if (mE + 4 <= mC && mE * 4 <= mC * 3 && mE <= mL) { left_ = w - 1; shifts_++; }
                else if (mL + 4 <= mC && mL * 4 <= mC * 3) { left_ = w + 1; shifts_++; }
                mE = mC = mL = 0;
                windows_ = 0;
            }
        }
        left_ -= 2 - used;   // the nibbles of this byte after the event (win - 1 >= 2, so no second event in one byte)
    }
    t = 2 * B; left = (uint8_t)left_; n = n_; windows = (uint16_t)windows_;
    mCur = mC; mEarly = mE; mLate = mL; shifts = shifts_; lastI = li; lastQ = lq; pend = pd;
}

void RfIqVoter::moveTo(uint32_t newN)
{
    n = newN;
    pend = (n & 3) ? (uint8_t)(out[n >> 2] & ((1u << (2 * (n & 3))) - 1)) : 0;
}

void RfIqVoter::fill(uint32_t count)
{
    while (count-- && n < cap) put(lastI, lastQ);
}

uint32_t rfIqGapSamples(uint32_t gapUs, uint32_t sampleRate)
{
    return (uint32_t)(((uint64_t)gapUs * sampleRate + 500000) / 1000000);
}

// quadrant of a sample (bit 0 I, bit 1 Q, 1 = +): (+,+) 0, (-,+) 1, (-,-) 2, (+,-) 3; x[n] * conj(x[n - 2]) turns by
// (q[n] - q[n - 2]) quarter turns: 0 -> +1, 1 -> +j, 2 -> -1, 3 -> -j
namespace {
constexpr uint8_t QUAD[4] = { 2, 3, 1, 0 };
inline uint32_t pairTerm(uint8_t a, uint8_t b)   // b two samples after a; (re + 2) | (im + 2) << 16 bias added by the caller
{
    switch ((QUAD[b] - QUAD[a]) & 3) {
        case 0:  return 1;
        case 1:  return 1u << 16;
        case 2:  return (uint32_t)-1;
        default: return (uint32_t)-(int32_t)(1u << 16);
    }
}
}

RfIqDetector::RfIqDetector()
{
    for (int b = 0; b < 256; b++) {
        const uint8_t s0 = b & 3, s1 = (b >> 2) & 3, s2 = (b >> 4) & 3, s3 = (b >> 6) & 3;
        inner[b] = 2u + (2u << 16) + pairTerm(s0, s2) + pairTerm(s1, s3);
        // index: the previous byte's samples 2, 3 in bits 0-3, this byte's samples 0, 1 in bits 4-7
        const uint8_t p2 = b & 3, p3 = (b >> 2) & 3, c0 = (b >> 4) & 3, c1 = (b >> 6) & 3;
        cross[b] = 2u + (2u << 16) + pairTerm(p2, c0) + pairTerm(p3, c1);
    }
}

float RfIqDetector::score(const uint8_t* bytes, size_t n, uint8_t prev) const
{
    if (!n) return 0.0f;
    uint32_t acc = 0;   // fields stay below 65536 for n < 16384
    for (size_t i = 0; i < n; i++) {
        const uint8_t b = bytes[i];
        acc += inner[b] + cross[(uint8_t)((prev >> 4) | (b << 4))];
        prev = b;
    }
    const int32_t re = (int32_t)(acc & 0xFFFF) - (int32_t)(4 * n), im = (int32_t)(acc >> 16) - (int32_t)(4 * n);
    const float pairs = (float)(4 * n);
    return sqrtf((float)re * re + (float)im * im) / pairs;
}

bool RfIqGate::step(bool above)
{
    if (above != active) {
        if (++run >= (active ? RF_IQ_DET_OFF_BLOCKS : RF_IQ_DET_ON_BLOCKS)) { active = !active; run = 0; return true; }
    } else run = 0;
    return false;
}

void RfIqParts::begin(uint32_t sampleRate, uint16_t thresholdX1000, uint16_t preMs, uint16_t postMs, RfIqSegment* table)
{
    block = rfIqDetBlock(sampleRate);
    pre = (uint32_t)((uint64_t)sampleRate * preMs / 1000) & ~3u;
    post = (uint32_t)(((uint64_t)sampleRate * postMs / 1000 + 3) & ~3u);
    kept = detPos = partStart = endAt = 0;
    open = false;
    streamOffset = 0;
    threshold = thresholdX1000;
    count = 0;
    seg = table;
    gate = RfIqGate();
}

void RfIqParts::close(uint32_t end)
{
    end &= ~3u;
    if (open && end > partStart && count < RF_IQ_MAX_SEGMENTS) {
        seg[count++] = { partStart, end - partStart, (uint32_t)((int64_t)partStart + streamOffset) };
        kept = end;
    }
    open = false;
    endAt = 0;
}

void RfIqParts::shiftDown(RfIqVoter& v, uint8_t* out, uint32_t from)
{
    const uint32_t shift = from - kept;
    memmove(out + kept / 4, out + from / 4, (v.n - from + 3) / 4);
    v.moveTo(v.n - shift);
    detPos -= shift;
    streamOffset += shift;
}

bool RfIqParts::step(RfIqVoter& v, uint8_t* out)
{
    const float thr = threshold / 1000.0f;
    while (detPos + block <= v.n) {
        const uint32_t b0 = detPos / 4;
        const float r = det.score(out + b0, block / 4, b0 ? out[b0 - 1] : 0);
        if (gate.step(r >= thr)) {
            if (gate.active) {
                const uint32_t sig = detPos - (RF_IQ_DET_ON_BLOCKS - 1) * block;   // the first block of the run
                if (open) endAt = 0;   // within the post-roll: the part goes on
                else {
                    // the kept parts stay one after the other: what lies between their end and the pre-roll goes
                    const uint32_t from = sig > kept + pre ? (sig - pre) & ~3u : kept;
                    if (from > kept) shiftDown(v, out, from);
                    partStart = kept;
                    open = true;
                    endAt = 0;
                }
            } else if (open) {
                endAt = detPos - (RF_IQ_DET_OFF_BLOCKS - 1) * block + post;   // the signal's last block ended at detPos - (OFF - 1) * block
            }
        }
        detPos += block;
    }
    if (open && endAt && v.n >= endAt) close(endAt);
    if (count >= RF_IQ_MAX_SEGMENTS) return false;
    if (!open) {
        // keep the pre-roll and the blocks the gate may still count into a start; move the rest of the idle area away
        const uint32_t hold = pre + RF_IQ_DET_ON_BLOCKS * block;
        const uint32_t keepFrom = detPos > hold ? (detPos - hold) & ~3u : 0;
        const uint32_t room = v.cap - kept;
        if (keepFrom > kept && (keepFrom - kept >= room / 2 || v.full())) shiftDown(v, out, keepFrom);
    }
    return true;
}

namespace {
void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
void put16(uint8_t* p, int16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)((uint16_t)v >> 8); }
uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
int16_t get16(const uint8_t* p) { return (int16_t)(uint16_t)(p[0] | p[1] << 8); }
constexpr uint8_t RF_IQ_FORMAT = 1;
}

void rfIqPackHeader(const RfIqHeader& h, uint8_t out[RF_IQ_HEADER_BYTES])
{
    memset(out, 0, RF_IQ_HEADER_BYTES);
    memcpy(out, "UWNIQ", 5);
    out[5] = RF_IQ_FORMAT;
    out[6] = h.filter;
    out[7] = h.trigger;
    put32(out + 8, h.centreHz);
    put32(out + 12, h.sampleRate);
    put32(out + 16, h.bwHz);
    put32(out + 20, h.samples);
    put32(out + 24, h.filled);
    put32(out + 28, h.gaps);
    put32(out + 32, h.unixTime);
    put16(out + 36, (int16_t)h.segments);
    put16(out + 38, (int16_t)h.threshold);
    out[40] = h.muxOld;
    out[41] = h.muxNew;
    out[42] = h.layout;
    out[43] = (uint8_t)RF_IQ_HEADER_BYTES;
    memcpy(out + 44, h.firmware, strnlen(h.firmware, 19));   // at most 19 characters, the rest stays 0
    put32(out + 64, h.streamSamples);
    put16(out + 68, (int16_t)h.preMs);
    put16(out + 70, (int16_t)h.postMs);
}

void rfIqPackSegment(const RfIqSegment& g, uint8_t out[RF_IQ_SEGMENT_BYTES])
{
    put32(out, g.dataStart);
    put32(out + 4, g.length);
    put32(out + 8, g.streamStart);
}

bool rfIqUnpackHeader(const uint8_t in[RF_IQ_HEADER_BYTES], RfIqHeader& h)
{
    if (memcmp(in, "UWNIQ", 5) || in[5] != RF_IQ_FORMAT) return false;
    h.filter = in[6];
    h.trigger = in[7];
    h.centreHz = get32(in + 8);
    h.sampleRate = get32(in + 12);
    h.bwHz = get32(in + 16);
    h.samples = get32(in + 20);
    h.filled = get32(in + 24);
    h.gaps = get32(in + 28);
    h.unixTime = get32(in + 32);
    if (in[43] != RF_IQ_HEADER_BYTES) return false;
    h.segments = (uint16_t)get16(in + 36);
    h.threshold = (uint16_t)get16(in + 38);
    h.muxOld = in[40];
    h.muxNew = in[41];
    h.layout = in[42];
    memcpy(h.firmware, in + 44, 19);
    h.firmware[19] = 0;
    h.streamSamples = get32(in + 64);
    h.preMs = (uint16_t)get16(in + 68);
    h.postMs = (uint16_t)get16(in + 70);
    return true;
}

void rfIqTarHeader(uint8_t out[RF_IQ_TAR_BLOCK], const char* name, uint32_t size, uint32_t mtime)
{
    memset(out, 0, RF_IQ_TAR_BLOCK);
    strncpy(reinterpret_cast<char*>(out), name, 99);
    memcpy(out + 100, "0000644", 8);
    memcpy(out + 108, "0000000", 8);
    memcpy(out + 116, "0000000", 8);
    snprintf(reinterpret_cast<char*>(out + 124), 12, "%011lo", (unsigned long)size);
    snprintf(reinterpret_cast<char*>(out + 136), 12, "%011lo", (unsigned long)mtime);
    out[156] = '0';
    memcpy(out + 257, "ustar", 6);
    memcpy(out + 263, "00", 2);
    memset(out + 148, ' ', 8);
    unsigned sum = 0;
    for (size_t i = 0; i < RF_IQ_TAR_BLOCK; i++) sum += out[i];
    snprintf(reinterpret_cast<char*>(out + 148), 8, "%06o", sum);
    out[155] = ' ';
}

namespace {
void appendf(char* out, size_t max, size_t& len, const char* fmt, ...) __attribute__((format(printf, 4, 5)));
void appendf(char* out, size_t max, size_t& len, const char* fmt, ...)
{
    if (len >= max) return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(out + len, max - len, fmt, ap);
    va_end(ap);
    len = n < 0 ? max : len + (size_t)n;
}
}

size_t rfIqSigmfMeta(char* out, size_t max, const RfIqHeader& h, const RfIqSegment* seg)
{
    char fw[sizeof h.firmware];
    size_t k = 0;
    for (size_t i = 0; h.firmware[i] && i + 1 < sizeof fw; i++)
        if (h.firmware[i] != '"' && h.firmware[i] != '\\' && (uint8_t)h.firmware[i] >= 0x20) fw[k++] = h.firmware[i];
    fw[k] = 0;
    size_t len = 0;
#define add(...) appendf(out, max, len, __VA_ARGS__)
    char how[96];
    if (h.trigger == RF_IQ_TRIG_SIGNAL)
        snprintf(how, sizeof how, "signal parts only (threshold %.2f, %u ms before, %u ms after; %u parts)", h.threshold / 1000.0,
                 (unsigned)h.preMs, (unsigned)h.postMs, (unsigned)h.segments);
    else snprintf(how, sizeof how, "continuous");
    add("{\"global\":{\"core:datatype\":\"ci8\",\"core:sample_rate\":%lu,\"core:version\":\"1.0.0\","
        "\"core:recorder\":\"Universal Weather Node %s\",\"core:hw\":\"Heltec WiFi LoRa 32 V4 (SX1262)\","
        "\"core:description\":\"SX1262 raw I/Q signs (1 bit I, 1 bit Q), filter %.1f kHz, %s, %lu samples filled in %lu sampler gaps\"",
        (unsigned long)h.sampleRate, fw, (double)h.bwHz / 1000.0, how, (unsigned long)h.filled, (unsigned long)h.gaps);
    const uint16_t n = h.trigger == RF_IQ_TRIG_SIGNAL ? h.segments : 0;
    // uwn:offset_s = the part's start in seconds since the start of the capture (also without a clock)
    if (n) add("%s", ",\"core:extensions\":[{\"name\":\"uwn\",\"version\":\"1.0.0\",\"optional\":true}]");
    add("%s", "},\"captures\":[");
    for (uint16_t i = 0; i < (n ? n : 1); i++) {
        const uint32_t dataStart = n ? seg[i].dataStart : 0, streamStart = n ? seg[i].streamStart : 0;
        add("%s{\"core:sample_start\":%lu,\"core:frequency\":%lu", i ? "," : "", (unsigned long)dataStart, (unsigned long)h.centreHz);
        if (h.unixTime && h.sampleRate) {
            const uint64_t us = (uint64_t)streamStart * 1000000u / h.sampleRate;
            const time_t t = (time_t)h.unixTime + (time_t)(us / 1000000u);
            struct tm tm;
            gmtime_r(&t, &tm);
            char when[32];
            strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", &tm);
            add(",\"core:datetime\":\"%s.%06luZ\"", when, (unsigned long)(us % 1000000u));
        }
        if (n) add(",\"uwn:offset_s\":%.6f", h.sampleRate ? (double)streamStart / h.sampleRate : 0.0);
        add("%s", "}");
    }
    add("],\"annotations\":[]}\n");
#undef add
    return len < max ? len : 0;
}

void rfIqToCi8(const uint8_t* data, uint32_t first, uint32_t count, int8_t* out)
{
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t n = first + i;
        const uint8_t v = (data[n >> 2] >> ((n & 3) * 2)) & 3;
        out[2 * i]     = (v & 1) ? 127 : -127;
        out[2 * i + 1] = (v & 2) ? 127 : -127;
    }
}
