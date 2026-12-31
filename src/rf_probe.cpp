#include "rf_probe.h"
#include <FineOffsetDecoder.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {
constexpr int HIST_MIN_DBM = -140;
constexpr int HIST_BINS    = 128;

int coarseOff2(int k) { return (-RF_PROBE_SPAN_KHZ + k * RF_PROBE_COARSE_STEP_KHZ) * 2; }

int planOff2(const RfProbeSensor& s, int i)
{
    if (i < RF_PROBE_COARSE_N) return coarseOff2(i);
    const int k = i - RF_PROBE_COARSE_N;
    return s.peakOff2[k / RF_PROBE_FINE_N] + (k % RF_PROBE_FINE_N - RF_PROBE_FINE_N / 2) * RF_PROBE_FINE_STEP_X2;
}

float mw(int dbm) { return powf(10.0f, (float)dbm / 10.0f); }

// Coarse pass done: the two tones are the OUTERMOST strong samples (within RF_PROBE_PEAK_NEAR_DB of the strongest, at most
// RF_PROBE_PEAK_MAX_KHZ from it, above the noise floor), each moved to the strongest sample within one coarse step. Not
// simply the two strongest: the alternating preamble puts a line on the carrier itself that is as strong as the tones
// (seen on a V4: 868.31 / 868.35 / 868.39 MHz for 868.35 MHz ±40 kHz). Closer than RF_PROBE_PEAK_SEP_KHZ: one peak.
void findCoarsePeaks(RfProbeSensor& s)
{
    const int floorDbm = rfProbeNoiseDbm(s) + RF_PROBE_MIN_PEAK_DB;
    int p1 = -1;
    for (int i = 0; i < RF_PROBE_COARSE_N; i++) {
        const RfProbeSample& a = s.samples[i];
        if (a.flag != RF_PF_SIGNAL || a.rssi < floorDbm) continue;
        if (p1 < 0 || a.rssi > s.samples[p1].rssi) p1 = i;
    }
    s.peaks = 0;
    if (p1 < 0) return;
    auto strong = [&](const RfProbeSample& a) {
        return a.flag == RF_PF_SIGNAL && a.rssi >= floorDbm && a.rssi >= s.samples[p1].rssi - RF_PROBE_PEAK_NEAR_DB &&
               abs(a.off2 - s.samples[p1].off2) <= RF_PROBE_PEAK_MAX_KHZ * 2;
    };
    int lo = p1, hi = p1;
    for (int i = 0; i < RF_PROBE_COARSE_N; i++) {
        if (!strong(s.samples[i])) continue;
        if (s.samples[i].off2 < s.samples[lo].off2) lo = i;
        if (s.samples[i].off2 > s.samples[hi].off2) hi = i;
    }
    auto localMax = [&](int e) {   // the strongest strong sample within one coarse step of an edge
        int best = e;
        for (int i = 0; i < RF_PROBE_COARSE_N; i++)
            if (strong(s.samples[i]) && abs(s.samples[i].off2 - s.samples[e].off2) <= RF_PROBE_COARSE_STEP_KHZ * 2 &&
                s.samples[i].rssi > s.samples[best].rssi) best = i;
        return best;
    };
    if (s.samples[hi].off2 - s.samples[lo].off2 < RF_PROBE_PEAK_SEP_KHZ * 2) { s.peakOff2[s.peaks++] = (int16_t)s.samples[p1].off2; return; }
    lo = localMax(lo); hi = localMax(hi);
    if (s.samples[hi].off2 - s.samples[lo].off2 < RF_PROBE_PEAK_SEP_KHZ * 2) { s.peakOff2[s.peaks++] = (int16_t)s.samples[p1].off2; return; }
    s.peakOff2[s.peaks++] = (int16_t)s.samples[lo].off2;   // low to high
    s.peakOff2[s.peaks++] = (int16_t)s.samples[hi].off2;
}

// Fine pass done: power-weighted centroid of the fine samples within 3 dB of the
// peak's maximum (kHz). A fine pass without a signal sample drops the peak: with valid
// empty samples the coarse hit was noise (V4 2026-12-22, IT+ at -86 dBm: one coarse
// sample at the threshold, 11 empty fine ones); with only invalid ones it is not
// confirmed (forum logs 2026-12-22: a WS90 "result" from two unconfirmed coarse hits,
// shown with peaks of 0 dBm).
void finishPeaks(RfProbeSensor& s)
{
    float cKhz[RF_PROBE_MAX_PEAKS] = {};
    int kept = 0;
    for (int p = 0; p < s.peaks; p++) {
        const RfProbeSample* f = &s.samples[RF_PROBE_COARSE_N + p * RF_PROBE_FINE_N];
        int mx = -1000;
        for (int j = 0; j < RF_PROBE_FINE_N; j++) {
            if (f[j].flag == RF_PF_SIGNAL && f[j].rssi > mx) mx = f[j].rssi;
        }
        if (mx == -1000) continue;
        float sum = 0.0f, wsum = 0.0f;
        for (int j = 0; j < RF_PROBE_FINE_N; j++) {
            if (f[j].flag != RF_PF_SIGNAL || f[j].rssi < mx - RF_PROBE_CENTROID_DB) continue;
            const float w = mw(f[j].rssi);
            sum += w * f[j].off2 / 2.0f;
            wsum += w;
        }
        cKhz[kept] = sum / wsum;
        s.peakRssi[kept++] = (int8_t)mx;
    }
    s.peaks = (uint8_t)kept;
    if (!kept) {
        s.result = RF_PR_NO_PEAKS;
        return;
    }
    if (s.peaks == 2) {
        s.result = RF_PR_TWO_PEAKS;
        s.carrierKhz = (cKhz[0] + cKhz[1]) / 2.0f;
        s.deviationKhz = (cKhz[1] - cKhz[0]) / 2.0f;
    } else {
        s.result = RF_PR_ONE_PEAK;
        s.carrierKhz = cKhz[0];
        s.deviationKhz = 0.0f;
    }
}

void advanceStage(RfProbeSensor& s)
{
    if (s.stage == RF_PS_COARSE) {
        findCoarsePeaks(s);
        if (!s.peaks) { s.stage = RF_PS_FAILED; s.result = RF_PR_NO_PEAKS; return; }
        s.stage = RF_PS_FINE;
        s.planned = (uint8_t)(RF_PROBE_COARSE_N + s.peaks * RF_PROBE_FINE_N);
    } else {
        finishPeaks(s);
        s.stage = s.result == RF_PR_NO_PEAKS ? RF_PS_FAILED : RF_PS_DONE;
    }
}
} // namespace

void rfProbeInit(RfProbeSensor& s, uint32_t id)
{
    s = RfProbeSensor();
    s.id = id;
}

bool rfProbeNextOffset(const RfProbeSensor& s, int16_t& off2)
{
    if (s.stage == RF_PS_DONE || s.stage == RF_PS_FAILED) return false;
    off2 = (int16_t)planOff2(s, s.next);
    return true;
}

bool rfProbeOffsetAt(const RfProbeSensor& s, int ahead, RfProbePos& pos, int16_t& off2)
{
    if (s.stage == RF_PS_DONE || s.stage == RF_PS_FAILED || ahead < 0) return false;
    const int i = s.next + ahead;
    if (i >= s.planned) return false;   // past the stage's plan: the next stage's plan is not known yet
    pos.index = (uint8_t)i;
    pos.stage = s.stage;
    off2 = (int16_t)planOff2(s, i);
    return true;
}

bool rfProbeRecordAt(RfProbeSensor& s, const RfProbePos& pos, uint8_t flag, int rssi, int noise)
{
    if (pos.stage != s.stage || pos.index != s.next) return false;   // an earlier position is measured again: this result is out of place
    rfProbeRecord(s, flag, rssi, noise);
    return true;
}

void rfProbeRecord(RfProbeSensor& s, uint8_t flag, int rssi, int noise)
{
    if (s.stage == RF_PS_DONE || s.stage == RF_PS_FAILED) return;
    if (flag == RF_PF_INVALID && s.retries < RF_PROBE_MAX_RETRIES) { s.retries++; return; }
    RfProbeSample& a = s.samples[s.next];
    a.off2 = (int16_t)planOff2(s, s.next);
    a.rssi = (int8_t)rssi;
    a.noise = (int8_t)noise;
    a.flag = flag;
    s.retries = 0;
    s.next++;
    if (s.next >= s.planned) advanceStage(s);
}

int rfProbeSampleCount(const RfProbeSensor& s) { return s.next; }

int rfProbeNoiseDbm(const RfProbeSensor& s)
{
    int8_t v[RF_PROBE_MAX_SAMPLES];
    int n = 0;
    for (int i = 0; i < s.next; i++) if (s.samples[i].flag != RF_PF_INVALID) v[n++] = s.samples[i].noise;
    if (!n) return 0;
    for (int i = 1; i < n; i++) { const int8_t x = v[i]; int j = i - 1; while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; } v[j + 1] = x; }
    return v[n / 2];
}

uint32_t rfProbeAirtimeUs(size_t frameBytes, uint32_t bitrateBps, uint32_t preambleSyncBits)
{
    return (uint32_t)(((uint64_t)(preambleSyncBits + 8 * frameBytes) * 1000000ULL) / bitrateBps);
}

uint32_t rfProbeItPlusAirtimeUs(bool rate17)
{
    return rfProbeAirtimeUs(RF_PROBE_ITPLUS_FRAME_BYTES, rate17 ? RF_PROBE_ITPLUS17_BPS : RF_PROBE_ITPLUS9_BPS, RF_PROBE_ITPLUS_PREAMBLE_SYNC_BITS);
}

uint32_t rfProbeVevorAirtimeUs()
{
    return rfProbeAirtimeUs(RF_PROBE_VEVOR_FRAME_BYTES, RF_PROBE_VEVOR_BPS, RF_PROBE_VEVOR_PREAMBLE_SYNC_BITS);
}

uint32_t rfProbeBresserAirtimeUs()
{
    return rfProbeAirtimeUs(RF_PROBE_BRESSER_FRAME_BYTES, RF_PROBE_BRESSER_BPS, RF_PROBE_BRESSER_PREAMBLE_SYNC_BITS);
}

size_t rfProbeFrameBytes(uint32_t tableId)
{
    const uint8_t family = (uint8_t)(tableId >> 24);
    if (family == FO_FAMILY_WH25 || family == FO_FAMILY_WH32) return FO_WH25_FRAME_LEN;
    const size_t n = foFrameLength(family);
    return n ? n : 17;
}

// ---- burst detector ----
void RfBurstDetector::begin(uint32_t expectedAirUs)
{
    air_ = expectedAirUs;
    started_ = noiseDone_ = inBurst_ = false;
    secondStartUs_ = 0;
    memset(hist_, 0, sizeof hist_);
    res_ = RfBurstResult();
    if (trace_) memset(trace_, 0x80, traceBins_);   // -128 = no sample
}

void RfBurstDetector::noiseDone()
{
    noiseDone_ = true;
    uint32_t total = 0;
    for (int i = 0; i < HIST_BINS; i++) total += hist_[i];
    uint32_t acc = 0;
    int bin = 0, med = -1;
    for (; bin < HIST_BINS - 1; bin++) {
        acc += hist_[bin];
        if (med < 0 && acc * 2 >= total) med = bin;
        if ((uint64_t)acc * 100 >= (uint64_t)total * 99) break;
    }
    if (med < 0) med = bin;
    noise_ = (float)(HIST_MIN_DBM + med);
    res_.p99 = (float)(HIST_MIN_DBM + bin);
    thr_ = fmaxf(noise_ + RF_PROBE_BURST_DB, res_.p99 + RF_PROBE_P99_DB);
    res_.noise = noise_;
    res_.thr = thr_;
}

void RfBurstDetector::close()
{
    inBurst_ = false;
    const uint32_t len = lastAbove_ - burstStart_ + 50;   // one sample step of the last sample
    if (len > res_.longestUs) res_.longestUs = len;
    if (len < RF_PROBE_SPIKE_US || (uint64_t)len * 100 < (uint64_t)air_ * RF_PROBE_LEN_CAND_PCT) return;   // noise, not a packet
    if (res_.bursts < 255) res_.bursts++;
    if ((uint64_t)len * 100 >= (uint64_t)air_ * RF_PROBE_LEN_MIN_PCT && (uint64_t)len * 100 <= (uint64_t)air_ * RF_PROBE_LEN_MAX_PCT) {
        res_.accepted++;
        if (res_.accepted == 1) {   // the first one is the measurement (a repeat behind it must not move the anchor)
            res_.maxRssi = burstMax_;
            res_.startUs = burstStart_ - t0_;
            res_.lengthUs = len;
        } else if (res_.accepted == 2) {
            secondStartUs_ = burstStart_ - t0_;
        }
    }
}

void RfBurstDetector::feed(uint32_t tUs, float rssi)
{
    if (!started_) { started_ = true; t0_ = tUs; }
    res_.samples++;
    if (trace_ && traceBinUs_) {
        const uint32_t b = (tUs - t0_) / traceBinUs_;
        const int v = rssi < -127 ? -127 : rssi > 127 ? 127 : (int)lroundf(rssi);
        if (b < traceBins_ && v > trace_[b]) trace_[b] = (int8_t)v;
    }
    if (!noiseDone_) {
        if (tUs - t0_ < RF_PROBE_NOISE_MS * 1000UL) {
            int b = (int)lroundf(rssi) - HIST_MIN_DBM;
            if (b < 0) b = 0;
            if (b >= HIST_BINS) b = HIST_BINS - 1;
            hist_[b]++;
            return;
        }
        noiseDone();
    }
    const bool above = rssi >= thr_;
    if (inBurst_ && tUs - lastAbove_ > RF_PROBE_GAP_US) close();
    if (!above) return;
    if (!inBurst_) { inBurst_ = true; burstStart_ = tUs; burstMax_ = rssi; }
    else if (rssi > burstMax_) burstMax_ = rssi;
    lastAbove_ = tUs;
}

RfBurstResult RfBurstDetector::finish()
{
    // Listened = the noise phase ended inside the window, so the rest of it was watched for a burst. A window without
    // samples or shorter than the noise phase says nothing: invalid, never "no energy" (forum logs 2026-12-22: empty
    // windows with noise 0 dBm counted as "no tone here").
    const bool listened = started_ && noiseDone_;
    if (started_ && !noiseDone_) noiseDone();
    if (inBurst_) close();
    // one packet, or a packet and its repeat: exactly two bursts, both of the right length, close together
    const bool repeat = res_.bursts == 2 && res_.accepted == 2 && secondStartUs_ - res_.startUs <= RF_PROBE_REPEAT_MAX_US;
    res_.repeatUs = repeat ? secondStartUs_ - res_.startUs : 0;
    res_.verdict = !listened ? RF_BV_INVALID
                 : res_.bursts == 0 ? RF_BV_NONE : ((res_.bursts == 1 && res_.accepted == 1) || repeat) ? RF_BV_ONE : RF_BV_INVALID;
    return res_;
}

bool rfProbeEmptyConfirmed(uint32_t dueMs, uint32_t arrivalMs, uint32_t periodMs, uint32_t earlyMs, uint32_t lateMs)
{
    if (!periodMs) return false;
    const int32_t gap = (int32_t)(arrivalMs - dueMs);
    if (gap <= 0) return false;
    const uint32_t n = ((uint32_t)gap + periodMs / 2) / periodMs;   // nearest whole number of intervals
    if (n < 1 || n > RF_PROBE_CONFIRM_MAX_N) return false;
    const int32_t dev = gap - (int32_t)(n * periodMs);
    return dev >= -(int32_t)earlyMs && dev <= (int32_t)lateMs;
}
