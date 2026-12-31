// Frequency probe (src/rf_probe.cpp): step plan, peak finding on synthetic
// two-tone spectra, burst detector on synthetic RSSI series.
#include "rf_probe.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
const float BASE_MHZ = 868.3f;

// Receiver response of a 9.7 kHz filter to a 2-FSK signal: a tone at tone kHz
// seen at offset off kHz is attenuated roughly parabolically in dB.
float spectrum(float offKhz, const float* tones, int nTones, float peakDbm, float noiseDbm)
{
    float best = noiseDbm;
    for (int i = 0; i < nTones; i++) {
        const float d = (offKhz - tones[i]) / 9.0f;
        const float v = peakDbm - 14.0f * d * d;
        if (v > best) best = v;
    }
    return best;
}

// Runs a full probe of one sensor; invalidEvery > 0: every n-th measurement is "two bursts".
void runProbe(RfProbeSensor& s, const float* tones, int nTones, float peakDbm, int invalidEvery, int& measurements)
{
    rfProbeInit(s, 0x300002E9);
    measurements = 0;
    srand(7);
    int16_t off2;
    while (rfProbeNextOffset(s, off2)) {
        measurements++;
        assert(measurements < 400);
        const float off = off2 / 2.0f;
        const int noise = -112 + (rand() % 3) - 1;
        if (invalidEvery && measurements % invalidEvery == 0) { rfProbeRecord(s, RF_PF_INVALID, 0, noise); continue; }
        const float v = spectrum(off, tones, nTones, peakDbm, (float)noise) + ((rand() % 3) - 1) * 0.7f;
        if (v <= noise + 1) rfProbeRecord(s, RF_PF_NO_ENERGY, noise, noise);
        else rfProbeRecord(s, RF_PF_SIGNAL, (int)lroundf(v), noise);
    }
}

// RSSI series at 20 kHz: noise around -112, bursts [from, to) us at level dBm
struct Burst { uint32_t from, to; float dbm; };
RfBurstResult series(const Burst* b, int n, uint32_t totalUs, uint32_t airUs)
{
    RfBurstDetector d;
    d.begin(airUs);
    srand(3);
    for (uint32_t t = 1000; t < totalUs; t += 50) {
        float r = -112.0f + (rand() % 5 - 2) * 0.8f;
        for (int i = 0; i < n; i++) if (t >= b[i].from && t < b[i].to) r = b[i].dbm + (rand() % 3 - 1);
        d.feed(t, r);
    }
    return d.finish();
}
}

int main()
{
    // a burst far longer than the packet and none of the right length (a sensor right next to the node)
    assert(rfProbeBurstTooLong(0, 53600, 6960));                     // the user trace: 53.6 ms for a 7 ms WH31 packet
    assert(!rfProbeBurstTooLong(1, 53600, 6960));                    // one of the right length was there too
    assert(!rfProbeBurstTooLong(0, 6960 * RF_PROBE_LONG_PCT / 100, 6960));   // up to 4 x: not "far longer"
    assert(rfProbeWantsBypass(-27) && rfProbeWantsBypass(RF_PROBE_BYPASS_DBM));   // the forum's WH31 DNT; the limit itself
    assert(!rfProbeWantsBypass(-72) && !rfProbeWantsBypass(RF_PROBE_BYPASS_DBM - 1) && !rfProbeWantsBypass(0));   // weak; 0 = not received
    assert(!rfProbeBurstTooLong(0, 3000, 6960));                     // too short: noise, another verdict
    assert(!rfProbeBurstTooLong(0, 53600, 0));
    // ---- plan ----
    {
        RfProbeSensor s;
        rfProbeInit(s, 1);
        int16_t o;
        assert(rfProbeNextOffset(s, o) && o == -500);   // -250 kHz in units of 0.5 kHz
        for (int i = 0; i < RF_PROBE_COARSE_N - 1; i++) rfProbeRecord(s, RF_PF_NO_ENERGY, -112, -112);
        assert(rfProbeNextOffset(s, o) && o == 500);    // +250 kHz: the last one is still open
        rfProbeRecord(s, RF_PF_NO_ENERGY, -112, -112);
        assert(s.stage == RF_PS_FAILED && s.result == RF_PR_NO_PEAKS);   // no sample above the noise
        assert(!rfProbeNextOffset(s, o));
        static_assert(RF_PROBE_COARSE_N == 51 && RF_PROBE_FINE_N == 11 && RF_PROBE_MAX_SAMPLES == 73, "plan size");
    }
    // retries: an invalid sample is measured again twice, then kept
    {
        RfProbeSensor s;
        rfProbeInit(s, 1);
        rfProbeRecord(s, RF_PF_INVALID, 0, -112);
        rfProbeRecord(s, RF_PF_INVALID, 0, -112);
        assert(rfProbeSampleCount(s) == 0 && s.retries == 2);
        rfProbeRecord(s, RF_PF_INVALID, 0, -112);
        assert(rfProbeSampleCount(s) == 1 && s.samples[0].flag == RF_PF_INVALID && s.retries == 0);
    }
    // ---- two tones 868.35 +- 40 kHz = offsets +10 and +90 kHz ----
    {
        const float tones[] = { 10.0f, 90.0f };
        for (int inv = 0; inv <= 9; inv += 9) {
            RfProbeSensor s;
            int n;
            runProbe(s, tones, 2, -70.0f, inv, n);
            assert(s.stage == RF_PS_DONE && s.result == RF_PR_TWO_PEAKS);
            const float carrierMhz = BASE_MHZ + s.carrierKhz / 1000.0f;
            std::printf("two tones: carrier %.4f MHz deviation %.2f kHz, %d measurements\n", carrierMhz, s.deviationKhz, n);
            assert(std::fabs((carrierMhz - 868.35f) * 1000.0f) <= 3.0f);
            assert(std::fabs(s.deviationKhz - 40.0f) <= 5.0f);
            assert(s.peakRssi[0] >= -72 && s.peakRssi[1] >= -72);
        }
        // a line on the carrier as strong as the tones (alternating preamble, seen on a V4: 868.31 / 868.35 / 868.39):
        // the tones are the outer peaks, not the two strongest
        {
            const float t3l[] = { 10.0f, 50.0f, 90.0f };
            RfProbeSensor s;
            int n;
            runProbe(s, t3l, 3, -70.0f, 0, n);
            assert(s.stage == RF_PS_DONE && s.result == RF_PR_TWO_PEAKS);
            const float carrierMhz = BASE_MHZ + s.carrierKhz / 1000.0f;
            assert(std::fabs((carrierMhz - 868.35f) * 1000.0f) <= 3.0f && std::fabs(s.deviationKhz - 40.0f) <= 5.0f);
        }
        // tones off the 10 kHz grid
        const float t2[] = { 11.0f, 91.0f };
        RfProbeSensor s;
        int n;
        runProbe(s, t2, 2, -65.0f, 0, n);
        assert(s.result == RF_PR_TWO_PEAKS);
        assert(std::fabs(s.carrierKhz - 51.0f) <= 3.0f);
        assert(std::fabs(s.deviationKhz - 40.0f) <= 5.0f);
        const float t3[] = { 17.0f, 85.0f };   // another sensor: 868.351 +- 34 kHz
        runProbe(s, t3, 2, -65.0f, 0, n);
        assert(s.result == RF_PR_TWO_PEAKS);
        assert(std::fabs(s.carrierKhz - 51.0f) <= 3.0f);
        assert(std::fabs(s.deviationKhz - 34.0f) <= 5.0f);
    }
    // ---- one tone: carrier only ----
    {
        const float tone[] = { 50.0f };
        RfProbeSensor s;
        int n;
        runProbe(s, tone, 1, -75.0f, 0, n);
        assert(s.stage == RF_PS_DONE && s.result == RF_PR_ONE_PEAK);
        assert(std::fabs(s.carrierKhz - 50.0f) <= 3.0f && s.deviationKhz == 0.0f);
    }
    // ---- one coarse hit at the threshold, the fine pass around it empty: no peak (V4 2026-12-22) ----
    {
        RfProbeSensor s;
        rfProbeInit(s, 0x17000008);
        for (int i = 0; i < RF_PROBE_COARSE_N; i++)
            rfProbeRecord(s, i == 39 ? RF_PF_SIGNAL : RF_PF_NO_ENERGY, i == 39 ? -79 : -94, -94);
        assert(s.stage == RF_PS_FINE && s.peaks == 1);
        for (int j = 0; j < RF_PROBE_FINE_N; j++) rfProbeRecord(s, RF_PF_NO_ENERGY, -95, -95);
        assert(s.stage == RF_PS_FAILED && s.result == RF_PR_NO_PEAKS && s.peaks == 0);
    }
    // ---- the same with a fine pass that stayed invalid: not confirmed, no peak (forum logs 2026-12-22) ----
    {
        RfProbeSensor s;
        rfProbeInit(s, 0x17000008);
        for (int i = 0; i < RF_PROBE_COARSE_N; i++)
            rfProbeRecord(s, i == 39 ? RF_PF_SIGNAL : RF_PF_NO_ENERGY, i == 39 ? -79 : -94, -94);
        for (int j = 0; j < RF_PROBE_FINE_N * (RF_PROBE_MAX_RETRIES + 1); j++) rfProbeRecord(s, RF_PF_INVALID, 0, -95);
        assert(s.stage == RF_PS_FAILED && s.result == RF_PR_NO_PEAKS && s.peaks == 0);
    }
    // ---- no signal at all ----
    {
        RfProbeSensor s;
        int n;
        runProbe(s, nullptr, 0, -70.0f, 0, n);
        assert(s.stage == RF_PS_FAILED && s.result == RF_PR_NO_PEAKS && n == RF_PROBE_COARSE_N);
    }
    // ---- airtime ----
    {
        // frame of 10 bytes after the sync: (64 + 80) bits / 17.241 kbit/s = 8.35 ms
        assert(rfProbeAirtimeUs(10) > 8300 && rfProbeAirtimeUs(10) < 8400);
        assert(rfProbeFrameBytes(0xEE000000u) == 17);   // unknown family
        // IT+: (32 + 16 + 40) bits: TX29 at 17.241 kbit/s = 5.10 ms, TX35 at 9.579 kbit/s = 9.19 ms
        assert(rfProbeItPlusAirtimeUs(true) > 5050 && rfProbeItPlusAirtimeUs(true) < 5150);
        assert(rfProbeItPlusAirtimeUs(false) > 9150 && rfProbeItPlusAirtimeUs(false) < 9250);
        assert(rfProbeVevorAirtimeUs() > 19100 && rfProbeVevorAirtimeUs() < 19300);   // (48 + 168 bits) / 11.26 kBd
        // Bresser: (56 + 192 bits) / 8.21 kbit/s; its shortest (18 bytes) and longest (26 bytes) frames lie inside 0.6 .. 2.2 x
        const uint32_t br = rfProbeBresserAirtimeUs();
        assert(br > 30100 && br < 30300);
        assert(rfProbeAirtimeUs(18, 8210, 56) * 100 >= br * RF_PROBE_LEN_MIN_PCT && rfProbeAirtimeUs(26, 8210, 56) * 100 <= br * RF_PROBE_LEN_MAX_PCT);
        assert(rfProbeAirtimeUs(10, 17241, 64) == rfProbeAirtimeUs(10));
    }
    // ---- burst detector ----
    const uint32_t air = 10400;
    {   // one burst of 10 ms at -70 dBm, in a 800 ms window
        const Burst b[] = { { 300000, 310000, -70.0f } };
        const RfBurstResult r = series(b, 1, 800000, air);
        assert(r.verdict == RF_BV_ONE && r.bursts == 1 && r.accepted == 1);
        assert(r.maxRssi >= -71.5f && r.maxRssi <= -68.5f);
        assert(r.lengthUs >= 9900 && r.lengthUs <= 10100);
        assert(r.startUs >= 298000 && r.startUs <= 302000);
        assert(r.noise >= -114.0f && r.noise <= -110.0f);
    }
    {   // a burst with gaps of 250 us and 900 us (bit runs on the other tone, e.g. 00 02 00) stays one burst
        const Burst b[] = { { 300000, 303000, -72.0f }, { 303250, 306000, -72.0f }, { 306900, 310000, -70.0f } };
        const RfBurstResult r = series(b, 3, 800000, air);
        assert(r.verdict == RF_BV_ONE && r.bursts == 1);
    }
    {   // a gap of 2 ms splits it: two bursts, both too short -> invalid
        const Burst b[] = { { 300000, 304000, -72.0f }, { 306000, 310000, -72.0f } };
        const RfBurstResult r = series(b, 2, 800000, air);
        assert(r.verdict == RF_BV_INVALID && r.bursts == 2 && r.accepted == 0);
    }
    {   // two packets 150 ms apart: too far for a repeat (another sensor in the window)
        const Burst b[] = { { 300000, 310000, -70.0f }, { 450000, 460000, -70.0f } };
        assert(series(b, 2, 800000, air).verdict == RF_BV_INVALID);
    }
    {   // two packets far apart (300 ms: another sensor in the window, not a repeat)
        const Burst b[] = { { 200000, 210000, -70.0f }, { 500000, 510000, -70.0f } };
        const RfBurstResult r = series(b, 2, 800000, air);
        assert(r.verdict == RF_BV_INVALID && r.accepted == 2 && r.repeatUs == 0);
    }
    {   // a packet and its repeat as in the user's trace (WH31, forum PN 2026-12-27): the repeat starts 44 ms later
        const Burst b[] = { { 366800, 375500, -66.0f }, { 410800, 419300, -67.0f } };
        const RfBurstResult r = series(b, 2, 800000, 6960);
        assert(r.verdict == RF_BV_ONE && r.repeatUs >= 42000 && r.repeatUs <= 46000);
        assert(r.startUs >= 365000 && r.startUs <= 368500);
    }
    {   // a packet and its repeat 80 ms later: one packet, measured on the first burst
        const Burst b[] = { { 300000, 310400, -66.0f }, { 380000, 390400, -70.0f } };
        const RfBurstResult r = series(b, 2, 800000, air);
        assert(r.verdict == RF_BV_ONE && r.bursts == 2 && r.accepted == 2);
        assert(r.startUs >= 298000 && r.startUs <= 302000 && r.maxRssi >= -67.5f && r.maxRssi <= -64.5f);
        assert(r.repeatUs >= 78000 && r.repeatUs <= 82000);
    }
    {   // a packet, its repeat and a third burst: invalid (which one is ours is not clear)
        const Burst b[] = { { 300000, 310400, -66.0f }, { 380000, 390400, -70.0f }, { 600000, 610400, -70.0f } };
        assert(series(b, 3, 800000, air).verdict == RF_BV_INVALID);
    }
    {   // wrong length: 30 ms (another transmitter / interference)
        const Burst b[] = { { 300000, 330000, -70.0f } };
        const RfBurstResult r = series(b, 1, 800000, air);
        assert(r.verdict == RF_BV_INVALID && r.bursts == 1 && r.accepted == 0);
    }
    {   // 3 ms (below 30 % of the airtime): noise, ignored
        const Burst b[] = { { 300000, 303000, -70.0f } };
        const RfBurstResult r = series(b, 1, 800000, air);
        assert(r.verdict == RF_BV_NONE && r.longestUs >= 2900);
    }
    {   // jittery noise like the 9.7 kHz filter on a V4 (spikes up to 12 dB over the median): no bursts,
        // and a real packet in it is still found
        auto jitter = [&](const Burst* b, int n) {
            RfBurstDetector d;
            d.begin(air);
            srand(7);
            for (uint32_t t = 1000; t < 800000; t += 50) {
                float r = -112.0f + (rand() % 7 - 3);
                if (rand() % 100 == 0) r += 6 + rand() % 7;   // 1 % spikes
                for (int i = 0; i < n; i++) if (t >= b[i].from && t < b[i].to) r = b[i].dbm + (rand() % 3 - 1);
                d.feed(t, r);
            }
            return d.finish();
        };
        RfBurstResult r = jitter(nullptr, 0);
        assert(r.verdict == RF_BV_NONE && r.thr >= r.p99 + RF_PROBE_P99_DB && r.samples > 15000);
        const Burst b[] = { { 300000, 310000, -80.0f } };
        r = jitter(b, 1);
        assert(r.verdict == RF_BV_ONE && r.maxRssi >= -81.5f);
    }
    {   // no burst: noise only, level reported
        const RfBurstResult r = series(nullptr, 0, 800000, air);
        assert(r.verdict == RF_BV_NONE && r.bursts == 0);
        assert(r.noise >= -114.0f && r.noise <= -110.0f);
    }
    {   // a burst 6 dB over the noise is below the threshold (8 dB): not seen
        const Burst b[] = { { 300000, 310000, -106.0f } };
        assert(series(b, 1, 800000, air).verdict == RF_BV_NONE);
    }
    {   // short spikes are not bursts
        const Burst b[] = { { 300000, 300100, -70.0f } };
        assert(series(b, 1, 800000, air).verdict == RF_BV_NONE);
    }
    {   // a window shorter than the noise phase: not listened - invalid, never "no energy"
        const Burst b[] = { { 10000, 20000, -70.0f } };
        assert(series(b, 1, 30000, air).verdict == RF_BV_INVALID);
        assert(series(nullptr, 0, 30000, air).verdict == RF_BV_INVALID);
    }
    {   // no sample at all (the window started after its end)
        RfBurstDetector d;
        d.begin(air);
        const RfBurstResult r = d.finish();
        assert(r.verdict == RF_BV_INVALID && r.samples == 0);
    }
    {   // diagnosis trace: highest RSSI per bin from the first sample, -128 where no sample fell
        int8_t tr[100];
        RfBurstDetector d;
        d.setTrace(tr, 100, 1000);
        d.begin(air);
        d.feed(5000, -100.0f); d.feed(5400, -60.4f); d.feed(5900, -90.0f); d.feed(7100, -200.0f);
        assert(tr[0] == -60);                     // 5000 / 5400 / 5900 us: bin 0 (from the first sample), the highest wins
        assert(tr[1] == -128);                    // no sample
        assert(tr[2] == -127);                    // 7100 us, clamped
        d.feed(6000, -70.0f);
        assert(tr[1] == -70);
        d.begin(air);
        assert(tr[0] == -128);                    // begin() clears
    }
    std::printf("rfprobe ok\n");
    // ---- empty window confirmed by the next packet on the send raster (TODO 85) ----
    {
        const uint32_t due = 100000, P = 4050, half = 500;
        assert(rfProbeEmptyConfirmed(due, due + P, P, half, half));            // next packet right on the raster
        assert(rfProbeEmptyConfirmed(due, due + P + 450, P, half, half));      // late, still inside what the window covered
        assert(rfProbeEmptyConfirmed(due, due + 2 * P - 300, P, half, half));  // one normal packet lost in between
        assert(rfProbeEmptyConfirmed(due, due + 3 * P, P, half, half));
        assert(!rfProbeEmptyConfirmed(due, due + 4 * P, P, half, half));       // too far ahead: the interval's error adds up
        assert(!rfProbeEmptyConfirmed(due, due + P + 900, P, half, half));     // the sensor sent outside the window
        assert(!rfProbeEmptyConfirmed(due, due + 2400, P, half, half));        // a second transmitter on the ID (offset 2.4 s)
        assert(!rfProbeEmptyConfirmed(due, due, P, half, half));               // no later packet
        assert(!rfProbeEmptyConfirmed(due, due + P, 0, half, half));           // no interval
        // a window that started 300 ms late covered only 200 ms before the predicted time
        assert(rfProbeEmptyConfirmed(due, due + P - 150, P, 200, half));
        assert(!rfProbeEmptyConfirmed(due, due + P - 350, P, 200, half));
        // millis() wrap
        assert(rfProbeEmptyConfirmed(0xFFFFF000u, 0xFFFFF000u + P, P, half, half));
    }
    // ---- two windows open at once: each result lands on the position it measured ----
    {
        static RfProbeSensor s;
        rfProbeInit(s, 0x300001DA);
        RfProbePos p0, p1;
        int16_t o0 = 0, o1 = 0;
        assert(rfProbeOffsetAt(s, 0, p0, o0) && rfProbeOffsetAt(s, 1, p1, o1));
        int16_t n0 = 0;
        assert(rfProbeNextOffset(s, n0) && n0 == o0 && o1 > o0 && p1.index == p0.index + 1);
        assert(rfProbeRecordAt(s, p0, RF_PF_NO_ENERGY, -105, -105) && rfProbeRecordAt(s, p1, RF_PF_NO_ENERGY, -104, -104));
        assert(rfProbeSampleCount(s) == 2 && s.samples[0].off2 == o0 && s.samples[1].off2 == o1);
        // the first of two is invalid (measured again): the second is dropped, not written to the first one's offset
        RfProbePos q0, q1;
        int16_t r0 = 0, r1 = 0;
        assert(rfProbeOffsetAt(s, 0, q0, r0) && rfProbeOffsetAt(s, 1, q1, r1));
        assert(rfProbeRecordAt(s, q0, RF_PF_INVALID, 0, -105));   // a retry: kept open, nothing written
        assert(!rfProbeRecordAt(s, q1, RF_PF_NO_ENERGY, -104, -104));
        assert(rfProbeSampleCount(s) == 2);
        int16_t again = 0;
        assert(rfProbeNextOffset(s, again) && again == r0);
        // past the stage's plan nothing is measured ahead
        while (rfProbeSampleCount(s) < RF_PROBE_COARSE_N - 1) rfProbeRecord(s, RF_PF_NO_ENERGY, -105, -105);
        RfProbePos last, beyond;
        int16_t ol = 0, ob = 0;
        assert(rfProbeOffsetAt(s, 0, last, ol) && !rfProbeOffsetAt(s, 1, beyond, ob));
        // a result from the other stage is out of place too
        RfProbePos other = last;
        other.stage = RF_PS_FINE;
        assert(!rfProbeRecordAt(s, other, RF_PF_NO_ENERGY, -105, -105));
    }
    // ---- a window only opens while the noise phase ends before the predicted packet ----
    {
        const uint32_t due = 50000, lead = RF_PROBE_NOISE_MS + RF_PROBE_SETUP_MS;
        assert(rfProbeStartsInTime(due - 400, due));          // the planned start
        assert(rfProbeStartsInTime(due - lead, due));
        assert(!rfProbeStartsInTime(due - lead + 1, due));    // the noise phase would run into the packet
        assert(!rfProbeStartsInTime(due + 100, due));         // after the packet
        assert(rfProbeStartsInTime(0xFFFFFF00u, 0xFFFFFF00u + 400));   // millis() wrap
    }
    // ---- the measuring cycle waits for a window that opens within its hold time or is open ----
    {
        const uint32_t ws = 60000, we = 60800, hold = 4000;
        assert(rfProbeWindowNear(ws - 3999, ws, we, hold));    // opens within the hold
        assert(!rfProbeWindowNear(ws - 4000, ws, we, hold));   // the cycle ends before
        assert(rfProbeWindowNear(ws + 100, ws, we, hold));     // open
        assert(!rfProbeWindowNear(we, ws, we, hold));          // over
        assert(rfProbeWindowNear(0xFFFFF000u, 0xFFFFF000u + 1000, 0xFFFFF000u + 1800, hold));   // millis() wrap
    }
    return 0;
}
