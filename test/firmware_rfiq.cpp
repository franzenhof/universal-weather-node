// Raw I/Q capture (src/rf_iq.cpp, TODO 106): the pin-sample layout search, the BUSY-level vote with its window tracking
// (simulated pin streams: a 16 MHz clock sampled at 5 / 10 MHz, the two clocks some ppm apart, random signs), the gap fill,
// the RSSI trigger, the file header and the register value.
#include "rf_iq.h"
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
uint32_t lcg = 12345;
uint32_t rnd() { lcg = lcg * 1103515245u + 12345u; return lcg >> 16; }

struct Sim {
    std::vector<uint8_t> pins;        // packed in `layout`
    std::vector<uint8_t> si, sq;      // the signs per sign period
};

// n pin samples at fsHz; the radio's 16 MHz clock `ppm` faster, starting at `phase` clocks; `flipPct` % of the MISO pin
// samples flipped (noise on the line / a sample taken on an edge)
Sim simulate(int layout, uint32_t fsHz, int clocksPerSample, double ppm, double phase, size_t n, int flipPct)
{
    Sim s;
    const double clocksPerPin = 16e6 / fsHz * (1.0 + ppm * 1e-6);
    const size_t periods = (size_t)(n * clocksPerPin / clocksPerSample) + 2;
    for (size_t p = 0; p < periods; p++) { s.si.push_back(rnd() & 1); s.sq.push_back(rnd() & 1); }
    s.pins.assign((n + 3) / 4, 0);
    for (size_t j = 0; j < n; j++) {
        const double c = j * clocksPerPin + phase;
        const uint8_t busy = c - floor(c) < 0.5 ? 1 : 0;
        const size_t p = (size_t)(c / clocksPerSample);
        uint8_t miso = busy ? s.si[p] : s.sq[p];
        if (flipPct && (int)(rnd() % 100) < flipPct) miso ^= 1;
        const uint8_t pair = (layout & 1) ? (uint8_t)(busy << 1 | miso) : (uint8_t)(miso << 1 | busy);
        const int k = (int)(j % 4);
        const int shift = (layout & 2) ? 2 * k : 6 - 2 * k;
        s.pins[j / 4] |= (uint8_t)(pair << shift);
    }
    return s;
}

uint8_t outI(const uint8_t* o, uint32_t k) { return (o[k >> 2] >> ((k & 3) * 2)) & 1; }
uint8_t outQ(const uint8_t* o, uint32_t k) { return (o[k >> 2] >> ((k & 3) * 2 + 1)) & 1; }

// errors in blocks of 1000 output samples, each block at its best offset against the true periods (the two clocks' ppm
// make the output drift by a period now and then: the file's time base is the nominal rate, as documented)
double errorRate(const Sim& s, const uint8_t* o, uint32_t n)
{
    uint32_t errs = 0, total = 0;
    long base = 0;   // running offset: output k ~ period k + base
    for (uint32_t b0 = 0; b0 + 1000 <= n; b0 += 1000) {
        uint32_t best = UINT32_MAX;
        long bestOff = base;
        for (long d = -6; d <= 6; d++) {
            uint32_t e = 0;
            for (uint32_t k = b0; k < b0 + 1000; k++) {
                const long p = (long)k + base + d;
                if (p < 0 || (size_t)p >= s.si.size()) { e += 2; continue; }
                e += (outI(o, k) != s.si[(size_t)p]) + (outQ(o, k) != s.sq[(size_t)p]);
            }
            if (e < best) { best = e; bestOff = base + d; }
        }
        base = bestOff;
        errs += best;
        total += 2000;
    }
    return total ? (double)errs / total : 1.0;
}

double runVote(int layout, RfIqFilter f, double ppm, double phase, int flipPct, size_t pinSamples, uint32_t* shiftsOut = nullptr)
{
    const RfIqMode m = rfIqMode(f);
    const int cps = f == RF_IQ_WIDE ? 16 : 64;
    Sim s = simulate(layout, m.spiHz, cps, ppm, phase, pinSamples, flipPct);
    const int found = rfIqFindLayout(s.pins.data(), s.pins.size());
    assert(found == layout);
    const uint32_t cap = (uint32_t)(pinSamples / m.pinsPerSample) + 8;
    std::vector<uint8_t> out((cap + 3) / 4);
    RfIqVoter v;
    v.start(out.data(), cap, (uint8_t)found, m.pinsPerSample);
    // fed in 4 KB blocks, as the SPI transfers come; the first aligned
    size_t at = 0;
    bool first = true;
    while (at < s.pins.size()) {
        const size_t len = s.pins.size() - at < 4096 ? s.pins.size() - at : 4096;
        if (first) { v.align(s.pins.data() + at, len < 256 ? len : 256); first = false; }
        v.feed(s.pins.data() + at, len);
        at += len;
    }
    if (shiftsOut) *shiftsOut = v.shifts;
    return errorRate(s, out.data(), v.n);
}
}

int main()
{
    // ---- modes ----
    const RfIqMode nm = rfIqMode(RF_IQ_NARROW), wm = rfIqMode(RF_IQ_WIDE);
    assert(nm.sampleRate == 250000 && nm.spiHz == 5000000 && nm.pinsPerSample == 20);
    assert(wm.sampleRate == 1000000 && wm.spiHz == 10000000 && wm.pinsPerSample == 10);
    assert(nm.spiHz == nm.sampleRate * nm.pinsPerSample && wm.spiHz == wm.sampleRate * wm.pinsPerSample);
    assert(rfIqBytes(nm, 1) == 62500 && rfIqBytes(wm, 4) == 1000000);
    assert(80000000 % nm.spiHz == 0 && 80000000 % wm.spiHz == 0);   // whole APB dividers: the SPI clock is exact

    // ---- register 0x0587: I/Q on, DIO2 / DIO3 kept ----
    assert(rfIqMuxValue(0x5F) == 0xE4 && rfIqMuxValue(0x00) == 0xE4);

    // ---- layout search ----
    for (int layout = 0; layout < 4; layout++) {
        Sim s = simulate(layout, 5000000, 64, 12.0, 0.3, 8192, 0);
        assert(rfIqFindLayout(s.pins.data(), s.pins.size()) == layout);
        Sim w = simulate(layout, 10000000, 16, -8.0, 0.7, 8192, 0);
        assert(rfIqFindLayout(w.pins.data(), w.pins.size()) == layout);
    }
    {   // the radio did not switch: BUSY low, MISO constant / MISO random - no clock
        std::vector<uint8_t> flat(2048, 0x00), ones(2048, 0xFF), noise(2048);
        for (auto& b : noise) b = (uint8_t)rnd();
        assert(rfIqFindLayout(flat.data(), flat.size()) == -1);
        assert(rfIqFindLayout(ones.data(), ones.size()) == -1);
        assert(rfIqFindLayout(noise.data(), noise.size()) == -1);
        assert(rfIqFindLayout(flat.data(), 8) == -1);   // too short to say
    }

    // ---- vote: clean, with clock drift, with noise ----
    for (int layout = 0; layout < 4; layout++) {
        const double e = runVote(layout, RF_IQ_NARROW, 0.0, 0.25, 0, 200000);
        assert(e < 0.002);
    }
    for (double ppm : { -60.0, -20.0, 20.0, 60.0 }) {
        uint32_t shifts = 0;
        const double en = runVote(0, RF_IQ_NARROW, ppm, 0.6, 0, 4000000, &shifts);
        std::printf("narrow %+.0f ppm: error %.4f, %u tracking steps\n", ppm, en, (unsigned)shifts);
        assert(en < 0.01);
        assert(shifts > 0);   // the window followed the drift
        const double ew = runVote(1, RF_IQ_WIDE, ppm, 0.1, 0, 4000000);
        std::printf("wide   %+.0f ppm: error %.4f\n", ppm, ew);
        assert(ew < 0.02);
    }
    {   // 5 % of the MISO samples wrong: the majority still decides
        const double e = runVote(2, RF_IQ_NARROW, 30.0, 0.4, 5, 1000000);
        std::printf("narrow, 5 %% flipped: error %.4f\n", e);
        assert(e < 0.01);
    }

    // ---- gaps ----
    assert(rfIqGapSamples(0, 250000) == 0);
    assert(rfIqGapSamples(20, 250000) == 5 && rfIqGapSamples(2, 250000) == 1 && rfIqGapSamples(1, 250000) == 0);
    assert(rfIqGapSamples(15, 1000000) == 15);
    {
        uint8_t buf[4] = {};
        RfIqVoter v;
        v.start(buf, 16, 0, 20);
        v.put(1, 0);
        v.fill(3);                       // the last signs repeated
        assert(v.n == 4 && buf[0] == 0x55);   // I=1, Q=0 four times: 01 01 01 01
        v.fill(100);
        assert(v.n == 16 && v.full());   // stops at the capacity
        v.put(0, 0);
        assert(v.n == 16);
    }

    // ---- voter: whole bytes, moveTo ----
    {
        uint8_t buf[4];
        std::memset(buf, 0xFF, sizeof buf);   // not zeroed: the voter writes whole bytes
        RfIqVoter v;
        v.start(buf, 16, 0, 20, false);
        v.put(1, 0); v.put(0, 1); v.put(1, 1); v.put(0, 0); v.put(1, 0);
        assert(buf[0] == (0x1 | 0x2 << 2 | 0x3 << 4) && buf[1] == 0x1);
        v.moveTo(2);   // on behind sample 1 (the byte keeps samples 0, 1)
        v.put(0, 0);
        assert(v.n == 3 && buf[0] == (0x1 | 0x2 << 2));
        v.moveTo(0);
        v.put(1, 1);
        assert(buf[0] == 0x3);
    }

    // ---- signal detector ----
    {
        static RfIqDetector d;
        // reference: |mean of x[n] * conj(x[n - 2])| over the bytes' samples, the first two paired with prev's last two
        auto ref = [](const uint8_t* b, size_t n, uint8_t prev) {
            std::vector<int> q;
            static const int QU[4] = { 2, 3, 1, 0 };
            q.push_back(QU[(prev >> 4) & 3]); q.push_back(QU[(prev >> 6) & 3]);
            for (size_t i = 0; i < n; i++) for (int k = 0; k < 4; k++) q.push_back(QU[(b[i] >> (2 * k)) & 3]);
            double re = 0, im = 0;
            for (size_t i = 2; i < q.size(); i++) {
                const int t = (q[i] - q[i - 2]) & 3;
                re += t == 0 ? 1 : t == 2 ? -1 : 0;
                im += t == 1 ? 1 : t == 3 ? -1 : 0;
            }
            return std::sqrt(re * re + im * im) / (double)(q.size() - 2);
        };
        uint8_t b[64];
        uint32_t seed = 12345;
        for (int round = 0; round < 50; round++) {
            for (auto& x : b) { seed = seed * 1103515245u + 12345u; x = (uint8_t)(seed >> 16); }
            const uint8_t prev = (uint8_t)(seed >> 8);
            assert(std::fabs(d.score(b, sizeof b, prev) - ref(b, sizeof b, prev)) < 1e-5);
        }
        // a tone a quarter turn per sample: every lag-2 product is -1, R = 1
        for (size_t i = 0; i < sizeof b; i++) b[i] = 0x3 | 0x2 << 2 | 0x0 << 4 | 0x1 << 6;   // (+,+) (-,+) (-,-) (+,-)
        assert(std::fabs(d.score(b, sizeof b, b[0]) - 1.0f) < 1e-6);
        // random signs (noise): small
        double sum = 0;
        for (int round = 0; round < 200; round++) {
            for (auto& x : b) { seed = seed * 1103515245u + 12345u; x = (uint8_t)(seed >> 16); }
            sum += d.score(b, sizeof b, 0);
        }
        assert(sum / 200 < 0.15);
        assert(d.score(b, 0, 0) == 0.0f);
        assert(rfIqDetBlock(1000000) == 256 && rfIqDetBlock(250000) == 64);
    }
    // ---- gate ----
    {
        RfIqGate g;
        for (int i = 0; i < RF_IQ_DET_ON_BLOCKS - 1; i++) assert(!g.step(true));
        assert(!g.step(false));   // broken run: no start
        for (int i = 0; i < RF_IQ_DET_ON_BLOCKS - 1; i++) assert(!g.step(true));
        assert(g.step(true) && g.active);
        for (int i = 0; i < RF_IQ_DET_OFF_BLOCKS - 1; i++) assert(!g.step(false));
        assert(!g.step(true) && g.active);   // a short dip: still on
        for (int i = 0; i < RF_IQ_DET_OFF_BLOCKS - 1; i++) assert(!g.step(false));
        assert(g.step(false) && !g.active);
    }
    // ---- kept parts (signal trigger) ----
    {
        // a stream at 250 kS/s (block 64 samples): noise, then tones at known places; fed in pieces like the DMA does
        const uint32_t rate = 250000, total = 250000;   // 1 s
        std::vector<uint8_t> stream(total);
        uint32_t seed = 777;
        struct Burst { uint32_t from, len; } bursts[] = { { 20000, 2000 }, { 23000, 500 }, { 100000, 1500 }, { 240000, 20000 } };
        for (uint32_t i = 0; i < total; i++) {
            seed = seed * 1103515245u + 12345u;
            stream[i] = (uint8_t)((seed >> 16) & 3);
            for (const auto& bu : bursts)
                if (i >= bu.from && i < bu.from + bu.len) { static const uint8_t TONE[4] = { 3, 2, 0, 1 }; stream[i] = TONE[i & 3]; }
        }
        const uint32_t cap = 16000;   // samples of memory: far less than the stream
        std::vector<uint8_t> out(cap / 4);
        static RfIqSegment segs[RF_IQ_MAX_SEGMENTS];
        static RfIqParts parts;
        parts.begin(rate, 300, 4, 8, segs);   // pre 4 ms = 1000 samples, post 8 ms = 2000
        RfIqVoter v;
        v.start(out.data(), cap, 0, 20, false);
        bool stop = false;
        uint32_t fed = 0;
        while (fed < total && !stop) {
            const uint32_t n = total - fed < 409 ? total - fed : 409;
            for (uint32_t i = 0; i < n && !v.full(); i++) v.put(stream[fed + i] & 1, (stream[fed + i] >> 1) & 1);
            fed += n;
            if (!parts.step(v, out.data())) stop = true;
            if (v.full() && parts.open) { parts.close(v.n); stop = true; }
            else if (v.full()) stop = true;
        }
        if (parts.open) parts.close(v.n);
        // bursts 1 and 2 are closer than the post-roll: one part; burst 3 its own; burst 4 runs into the full memory
        assert(parts.count == 3);
        assert(segs[0].dataStart == 0 && segs[1].dataStart == segs[0].length && segs[2].dataStart == segs[1].dataStart + segs[1].length);
        assert(parts.kept == segs[2].dataStart + segs[2].length && parts.kept <= cap);
        // starts: the pre-roll before the signal (within a block + the ON count), ends: the post-roll after it
        auto near = [](uint32_t a, uint32_t b, uint32_t tol) { return (a > b ? a - b : b - a) <= tol; };
        assert(near(segs[0].streamStart, 20000 - 1000, 64));
        assert(near(segs[0].streamStart + segs[0].length, 23500 + 2000, 64 * 2));
        assert(near(segs[1].streamStart, 100000 - 1000, 64));
        assert(near(segs[1].streamStart + segs[1].length, 101500 + 2000, 64 * 2));
        assert(near(segs[2].streamStart, 240000 - 1000, 64));
        // the kept samples are the stream's: checked sample by sample
        for (uint16_t k = 0; k < parts.count; k++)
            for (uint32_t i = 0; i < segs[k].length; i++) {
                const uint32_t d = segs[k].dataStart + i, t = segs[k].streamStart + i;
                assert(((out[d / 4] >> (2 * (d & 3))) & 3) == stream[t]);
            }
        uint8_t e[RF_IQ_SEGMENT_BYTES];
        rfIqPackSegment(segs[1], e);
        assert(e[0] == (uint8_t)segs[1].dataStart && e[4] == (uint8_t)segs[1].length && e[8] == (uint8_t)segs[1].streamStart);

        // only noise: no part
        parts.begin(rate, 300, 4, 8, segs);
        v.start(out.data(), cap, 0, 20, false);
        for (uint32_t i = 0; i < 200000; i++) {
            seed = seed * 1103515245u + 12345u;
            v.put((seed >> 16) & 1, (seed >> 17) & 1);
            if ((i & 511) == 511) assert(parts.step(v, out.data()) && !v.full());
        }
        assert(parts.count == 0 && parts.streamOffset > 180000);
    }

    // ---- header ----
    {
        RfIqHeader h;
        h.centreHz = 868300000; h.sampleRate = 250000; h.bwHz = 117300; h.samples = 1250000; h.filled = 321; h.gaps = 300;
        h.unixTime = 1798810800; h.segments = 17; h.threshold = 300; h.trigger = RF_IQ_TRIG_SIGNAL; h.filter = RF_IQ_NARROW;
        h.muxOld = 0xE0; h.muxNew = 0xE4; h.layout = 2; h.preMs = 5; h.postMs = 450; h.streamSamples = 30000000;
        std::memcpy(h.firmware, "4.2.6-beta.7-123456", 19);   // the field full: all 19 characters kept
        uint8_t b[RF_IQ_HEADER_BYTES];
        rfIqPackHeader(h, b);
        assert(!std::memcmp(b, "UWNIQ", 5) && b[5] == 1 && b[43] == RF_IQ_HEADER_BYTES);
        assert(b[8] == (uint8_t)868300000 && b[11] == (uint8_t)(868300000 >> 24));   // little-endian
        RfIqHeader r;
        assert(rfIqUnpackHeader(b, r));
        assert(r.centreHz == h.centreHz && r.sampleRate == h.sampleRate && r.bwHz == h.bwHz && r.samples == h.samples);
        assert(r.filled == 321 && r.gaps == 300 && r.unixTime == h.unixTime && r.segments == 17 && r.threshold == 300);
        assert(r.preMs == 5 && r.postMs == 450 && r.streamSamples == 30000000);
        assert(r.trigger == RF_IQ_TRIG_SIGNAL && r.filter == RF_IQ_NARROW && r.muxOld == 0xE0 && r.muxNew == 0xE4 && r.layout == 2);
        assert(!std::strcmp(r.firmware, "4.2.6-beta.7-123456"));
        b[43] = 64;   // another header length
        assert(!rfIqUnpackHeader(b, r));
        b[43] = RF_IQ_HEADER_BYTES;
        b[0] = 'X';
        assert(!rfIqUnpackHeader(b, r));
    }
    // ---- SigMF archive ----
    {
        uint8_t hdr[RF_IQ_TAR_BLOCK];
        rfIqTarHeader(hdr, "uwn-iq.sigmf-data", 2500000, 1798810800);
        assert(!std::strcmp((const char*)hdr, "uwn-iq.sigmf-data") && !std::memcmp(hdr + 257, "ustar", 6) && hdr[156] == '0');
        assert(std::strtoul((const char*)hdr + 124, nullptr, 8) == 2500000u);
        assert(std::strtoul((const char*)hdr + 136, nullptr, 8) == 1798810800u);
        unsigned sum = 0;   // the checksum counts its own field as spaces
        for (size_t i = 0; i < RF_IQ_TAR_BLOCK; i++) sum += (i >= 148 && i < 156) ? ' ' : hdr[i];
        assert(std::strtoul((const char*)hdr + 148, nullptr, 8) == sum);

        RfIqHeader h;
        h.centreHz = 868300000; h.sampleRate = 250000; h.bwHz = 117300; h.unixTime = 1798810800; h.trigger = RF_IQ_TRIG_NOW;
        std::strcpy(h.firmware, "4.2.6\"x");
        char meta[RF_IQ_SIGMF_META_FIXED + 3 * RF_IQ_SIGMF_META_PER_SEGMENT];
        const size_t n = rfIqSigmfMeta(meta, RF_IQ_SIGMF_META_FIXED, h, nullptr);
        assert(n > 0 && n == std::strlen(meta));
        assert(std::strstr(meta, "\"core:datatype\":\"ci8\"") && std::strstr(meta, "\"core:sample_rate\":250000,"));
        assert(std::strstr(meta, "\"core:frequency\":868300000,") && std::strstr(meta, "2027-01-01T") && std::strstr(meta, "4.2.6x"));
        h.unixTime = 0;
        assert(std::strstr(meta, "continuous") && !std::strstr(meta, "uwn:offset_s") && !std::strstr(meta, "core:extensions"));
        // signal parts: one capture each, at its place in the data, with its own time
        h.unixTime = 1798810800; h.trigger = RF_IQ_TRIG_SIGNAL; h.segments = 3; h.threshold = 300; h.preMs = 5; h.postMs = 20; h.samples = 9000;
        const RfIqSegment sg[3] = { { 0, 3000, 1000 }, { 3000, 3000, 250000 }, { 6000, 3000, 4294967000u } };
        const size_t n3 = rfIqSigmfMeta(meta, sizeof meta, h, sg);
        assert(n3 > 0 && n3 == std::strlen(meta));
        assert(std::strstr(meta, "{\"core:sample_start\":3000,") && std::strstr(meta, "{\"core:sample_start\":6000,"));
        assert(std::strstr(meta, "2027-01-01T") && std::strstr(meta, ".004000Z") && std::strstr(meta, "\"uwn:offset_s\":1.000000"));
        assert(std::strstr(meta, "threshold 0.30") && std::strstr(meta, "3 parts") && std::strstr(meta, "\"core:extensions\":[{\"name\":\"uwn\""));
        h.unixTime = 0;
        assert(rfIqSigmfMeta(meta, sizeof meta, h, sg) && !std::strstr(meta, "datetime"));
        assert(!rfIqSigmfMeta(meta, 40, h, sg));   // too small: 0

        const uint8_t packed[2] = { 0xE4, 0x1B };   // samples 0-3: (-,-) (+,-) (-,+) (+,+); 4-7: the reverse
        int8_t ci8[16];
        rfIqToCi8(packed, 0, 8, ci8);
        const int8_t want[16] = { -127, -127, 127, -127, -127, 127, 127, 127, 127, 127, -127, 127, 127, -127, -127, -127 };
        assert(!std::memcmp(ci8, want, sizeof want));
        rfIqToCi8(packed, 3, 2, ci8);   // from the middle of a byte
        assert(!std::memcmp(ci8, want + 6, 4));
        assert(rfIqSigmfArchiveBytes(300, 1000) == 512 + 512 + 512 + 2048 + 1024);
    }
    std::printf("rfiq ok\n");
    return 0;
}
