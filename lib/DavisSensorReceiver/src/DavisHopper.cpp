#include "DavisHopper.h"

// EU 868 MHz channels in hop order. Measured from two EU transmitters with a
// TCXO-referenced SDR (kobuki/VPTools, 2026-10: spacing ~120.2 kHz) ...
static const float EU_MEASURED[5] = { 868.0589f, 868.2993f, 868.5396f, 868.1792f, 868.4196f };
// ... and the original DavisRFM69 table (DeKay, 2014), off by up to 12 kHz.
static const float EU_CLASSIC[5]  = { 868.0667f, 868.2971f, 868.5275f, 868.1819f, 868.4123f };
const DavisBand DAVIS_BAND_EU         = { EU_MEASURED, 5, "EU (measured)", 0 };
const DavisBand DAVIS_BAND_EU_CLASSIC = { EU_CLASSIC, 5, "EU (classic)", 0 };
// US / Canada 902-928 MHz: 51 channels in hop order. The facts of the DavisRFM69
// table (dekay, RFM69 FRF register values, f = FRF x 32 MHz / 2^19), as MHz to
// 0.1 kHz. The transmitters sit below these values: one US ISS was measured
// 25-33 kHz low, temperature dependent (gsa700/davis-rx), a VP2 in the field
// locked at -24 kHz (2026-12, 4.0.12 trace). The table stays as published;
// the band's typical offset of -27 kHz centres the offset scan on that error
// (one dwell of 131 s at -27, then -21, -33, ... up to +-span around it), so a
// typical US ISS is found in the first hop cycle instead of the 9th.
static const float US_TABLE[51] = {
    911.4138f, 902.3819f, 911.9152f, 922.9532f, 914.9266f, 906.3959f,
    925.9646f, 918.4384f, 908.9047f, 920.4454f, 913.4204f, 903.8881f,
    916.9335f, 924.4589f, 910.4099f, 904.8906f, 915.9291f, 921.4484f,
    907.3994f, 926.9677f, 912.9191f, 903.3854f, 917.4344f, 923.4563f,
    909.4069f, 926.4664f, 905.8946f, 914.4243f, 919.4414f, 924.9602f,
    902.8845f, 910.9121f, 921.9497f, 915.4279f, 906.8981f, 917.9357f,
    927.4698f, 920.9471f, 908.4029f, 912.4174f, 918.9401f, 904.3893f,
    923.9572f, 916.4318f, 909.9091f, 919.9436f, 905.3920f, 922.4519f,
    907.9011f, 913.9226f, 925.4624f,
};
const DavisBand DAVIS_BAND_US = { US_TABLE, 51, "US", -27000 };

// Australia 918-926 MHz ("Davis band 2", also Brazil): 51 channels 156.6 kHz apart, in hop order.
// The facts of the kobuki/VPTools table (FRF register values, f = FRF x 32 MHz / 2^19; its MHz
// comments agree to 0.1 kHz; "checked on air on the AU and NZ bands" per its README). Its US
// table sits 26 kHz below the DavisRFM69 US values, close to the measured US transmitters, so
// these values are taken as where the transmitters really are: typical offset 0. The older
// DavisRFM69 AU table (dekay, "courtesy of kriptic") is 2-3 kHz off, within the offset scan.
// Confirmed with an Australian Vantage Pro2 (December 2026).
static const float AU_TABLE[51] = {
    918.0783f, 921.0537f, 924.4989f, 921.9933f, 919.3311f, 925.4385f,
    923.0895f, 920.1141f, 923.7159f, 921.5235f, 918.5481f, 922.6197f,
    924.9687f, 920.5839f, 918.8613f, 922.3065f, 924.0291f, 919.6443f,
    925.7517f, 921.3669f, 918.3915f, 922.7763f, 924.6555f, 920.2707f,
    925.5951f, 919.1745f, 921.8367f, 923.4027f, 925.1253f, 918.2349f,
    920.7405f, 924.1857f, 922.1499f, 919.4877f, 922.9329f, 925.9083f,
    923.8725f, 919.9575f, 921.2103f, 923.2461f, 918.7047f, 924.8121f,
    922.4631f, 920.4273f, 923.5593f, 919.0179f, 924.3423f, 919.8009f,
    921.6801f, 925.2819f, 920.8971f,
};
const DavisBand DAVIS_BAND_AU = { AU_TABLE, 51, "AU", 0 };

const char* davisStateName(DavisHopState s)
{
    switch (s) {
        case DAVIS_ST_TRACK: return "TRACK";
        case DAVIS_ST_LOST:  return "LOST";
        case DAVIS_ST_RAW:   return "RAW";
        default:             return "ACQUIRE";
    }
}

const char* davisPktClassName(DavisPktClass c)
{
    switch (c) {
        case DAVIS_PKT_ACCEPTED:      return "ok";
        case DAVIS_PKT_CRC_FAIL:      return "CRC-FAIL";
        case DAVIS_PKT_OTHER_ID:      return "other-id";
        case DAVIS_PKT_REPEATER:      return "repeater";
        case DAVIS_PKT_BAD_TRAILER:   return "bad-trailer";
        case DAVIS_PKT_OUT_OF_WINDOW: return "out-of-window";
        case DAVIS_PKT_RAW_OK:        return "ok";
        default:                      return "?";
    }
}

float DavisHopper::channelMHz(uint8_t ch) const
{
    const DavisBand* b = cfg_.band ? cfg_.band : &DAVIS_BAND_EU;
    return b->mhz[ch % b->count];
}

float DavisHopper::tuneMHz() const
{
    return channelMHz(ch_) + tuneOffset_ / 1e6f;
}

int32_t DavisHopper::baseOffsetHz() const
{
    return cfg_.offsetHz + (cfg_.band ? cfg_.band->typicalOffsetHz : 0);
}

uint16_t DavisHopper::scanCount() const
{
    if (!cfg_.scanSpanKhz) return 1;
    return (uint16_t)(1 + 2 * ((int32_t)cfg_.scanSpanKhz * 1000 / DAVIS_SCAN_STEP_HZ));
}

int32_t DavisHopper::scanOffset(uint16_t idx) const
{
    if (idx == 0) return scanCenter_;
    int32_t m = (idx + 1) / 2;
    return scanCenter_ + ((idx & 1) ? m : -m) * DAVIS_SCAN_STEP_HZ;
}

int64_t DavisHopper::dwellUs() const
{
    uint32_t t = davisIntervalUs(lockedId_ ? lockedId_ : 8);   // unknown ID: the longest period
    uint8_t n = cfg_.band ? cfg_.band->count : 5;
    return (int64_t)n * t + DAVIS_DWELL_EXTRA_US;
}

void DavisHopper::push(DavisEventKind k, uint8_t a, uint8_t b, int32_t off, int64_t at)
{
    const uint8_t cap = sizeof(ev_) / sizeof(ev_[0]);
    if (evCount_ == cap) { evHead_ = (uint8_t)((evHead_ + 1) % cap); evCount_--; }   // drop the oldest
    DavisEvent& e = ev_[(evHead_ + evCount_) % cap];
    e.kind = k; e.id = lockedId_; e.a = a; e.b = b; e.offsetHz = off; e.atUs = at;
    evCount_++;
}

void DavisHopper::configure(const DavisHopperConfig& c, int64_t nowUs)
{
    cfg_ = c;
    if (!cfg_.band || !cfg_.band->count) cfg_.band = &DAVIS_BAND_EU;
    if (cfg_.txId > 8) cfg_.txId = 0;
    if (!cfg_.lostAfter) cfg_.lostAfter = 1;
    accepted = crcErrors = otherPackets = outOfWindow = misses = trackSlots = resyncs = scanSteps = 0;
    evHead_ = evCount_ = 0;
    lockedId_  = cfg_.txId;
    nominalUs_ = lockedId_ ? davisIntervalUs(lockedId_) : 0.0;
    periodUs_  = nominalUs_;
    learned_   = baseOffsetHz();
    lastOkUs_  = 0;
    probe_     = false;
    slotNo_    = 0;
    probeN_[0] = probeN_[1] = probeOk_[0] = probeOk_[1] = 0;
    missStreak_ = 0;
    nextUs_ = anchorUs_ = 0;
    if (cfg_.raw) {
        state_ = DAVIS_ST_RAW;
        ch_ = (uint8_t)(cfg_.rawChannel % cfg_.band->count);
        tuneOffset_ = baseOffsetHz();
        dwellStartUs_ = nowUs;
        return;
    }
    // a remembered offset only while the user's offset is the one it was learned with: a changed offset wins
    startAcquire(nowUs, 0, cfg_.hasHint && cfg_.hintBaseHz == cfg_.offsetHz ? cfg_.hintHz : baseOffsetHz(), false);
}

void DavisHopper::update(const DavisHopperConfig& c, int64_t nowUs)
{
    const DavisBand* band = c.band && c.band->count ? c.band : &DAVIS_BAND_EU;
    if (band != cfg_.band || c.txId != cfg_.txId || c.raw != cfg_.raw ||
        (c.raw && c.rawChannel != cfg_.rawChannel)) {
        configure(c, nowUs);
        return;
    }
    const int32_t oldBase = cfg_.offsetHz;
    cfg_.guardMs = c.guardMs;  cfg_.windowMs = c.windowMs;
    cfg_.lostAfter = c.lostAfter ? c.lostAfter : 1;
    cfg_.scanSpanKhz = c.scanSpanKhz;
    cfg_.afc = c.afc;
    cfg_.rawChannel = c.rawChannel;
    if (c.offsetHz != oldBase) {   // a new base offset replaces anything learned
        cfg_.offsetHz = c.offsetHz;
        learned_ = scanCenter_ = baseOffsetHz();
        probeN_[0] = probeN_[1] = probeOk_[0] = probeOk_[1] = 0;
    }
    if (!cfg_.afc) probe_ = false;
    switch (state_) {
        case DAVIS_ST_RAW:   tuneOffset_ = baseOffsetHz(); break;
        case DAVIS_ST_TRACK: tuneOffset_ = probe_ ? learned_ + probeSide_ * DAVIS_AFC_PROBE_HZ : learned_; break;
        default:
            if (scanIdx_ >= scanCount()) scanIdx_ = 0;
            tuneOffset_ = scanOffset(scanIdx_);
            break;
    }
}

void DavisHopper::startAcquire(int64_t nowUs, uint8_t parkCh, int32_t center, bool lost)
{
    state_ = lost ? DAVIS_ST_LOST : DAVIS_ST_ACQUIRE;
    ch_ = (uint8_t)(parkCh % cfg_.band->count);
    scanCenter_ = center;
    scanIdx_ = 0;
    tuneOffset_ = scanOffset(0);
    dwellStartUs_ = nowUs;
    dwellExtended_ = false;
    probe_ = false;
    missStreak_ = 0;
}

void DavisHopper::nextSlot(bool afterPacket)
{
    (void)afterPacket;
    ch_ = (uint8_t)((ch_ + 1) % cfg_.band->count);
    k_++;
    nextUs_ = anchorUs_ + (int64_t)(k_ * periodUs_ + 0.5);
    slotNo_++;
    probe_ = cfg_.afc && (slotNo_ % 4) == 0;
    if (probe_) {
        probeSide_ = (int8_t)-probeSide_;
        tuneOffset_ = learned_ + probeSide_ * DAVIS_AFC_PROBE_HZ;
    } else {
        tuneOffset_ = learned_;
    }
}

void DavisHopper::enterTrack(uint8_t rxCh, int64_t rxUs)
{
    state_ = DAVIS_ST_TRACK;
    ch_ = rxCh;
    anchorUs_ = rxUs;
    k_ = 0;
    missStreak_ = 0;
    nextSlot(true);
}

void DavisHopper::afcResult(bool ok)
{
    int i = probeSide_ > 0 ? 0 : 1;
    if (probeN_[i] < 255) probeN_[i]++;
    if (ok && probeOk_[i] < 255) probeOk_[i]++;
    if (probeN_[0] < 4 || probeN_[1] < 4) return;
    int d = (int)probeOk_[0] - (int)probeOk_[1];
    int32_t before = learned_;
    if (d >= 2)  learned_ += DAVIS_AFC_STEP_HZ;
    if (d <= -2) learned_ -= DAVIS_AFC_STEP_HZ;
    const int32_t base = baseOffsetHz();
    if (learned_ > base + DAVIS_AFC_LIMIT_HZ) learned_ = base + DAVIS_AFC_LIMIT_HZ;
    if (learned_ < base - DAVIS_AFC_LIMIT_HZ) learned_ = base - DAVIS_AFC_LIMIT_HZ;
    probeN_[0] = probeN_[1] = probeOk_[0] = probeOk_[1] = 0;
    if (learned_ != before) push(DAVIS_EV_AFC_STEP, ch_, 0, learned_, anchorUs_);
}

DavisEvent DavisHopper::poll(int64_t nowUs)
{
    if (!evCount_) {
        if (state_ == DAVIS_ST_ACQUIRE || state_ == DAVIS_ST_LOST) {
            if (nowUs - dwellStartUs_ >= dwellUs()) {
                scanSteps++;
                if (++scanIdx_ >= scanCount()) {   // a full scan without the transmitter
                    scanIdx_ = 0;
                    ch_ = (uint8_t)((ch_ + 1) % cfg_.band->count);
                    scanCenter_ = baseOffsetHz();   // a remembered / last offset had its chance
                }
                tuneOffset_ = scanOffset(scanIdx_);
                dwellStartUs_ = nowUs;
                dwellExtended_ = false;
                push(DAVIS_EV_SCAN_STEP, ch_, (uint8_t)scanIdx_, tuneOffset_, nowUs);
            }
        } else if (state_ == DAVIS_ST_TRACK) {
            if (nowUs > nextUs_ + (int64_t)cfg_.windowMs * 1000 + DAVIS_LATENCY_US) {
                const uint8_t missedCh = ch_;
                const int64_t at = nextUs_;
                if (probe_) {
                    push(DAVIS_EV_PROBE_MISS, missedCh, missStreak_, tuneOffset_, at);
                    afcResult(false);
                    nextSlot(false);
                } else {
                    misses++;
                    trackSlots++;
                    if (missStreak_ < 255) missStreak_++;
                    push(DAVIS_EV_MISS, missedCh, missStreak_, tuneOffset_, at);
                    if (missStreak_ >= cfg_.lostAfter) {
                        uint8_t park = (uint8_t)((missedCh + 1) % cfg_.band->count);
                        startAcquire(nowUs, park, learned_, true);
                        push(DAVIS_EV_LOST, ch_, 0, tuneOffset_, nowUs);
                    } else {
                        nextSlot(false);
                    }
                }
            }
        }
    }
    if (!evCount_) return DavisEvent();
    DavisEvent e = ev_[evHead_];
    evHead_ = (uint8_t)((evHead_ + 1) % (sizeof(ev_) / sizeof(ev_[0])));
    evCount_--;
    return e;
}

int64_t DavisHopper::nextDeadlineUs() const
{
    if (evCount_) return 0;
    switch (state_) {
        case DAVIS_ST_TRACK: return nextUs_ + (int64_t)cfg_.windowMs * 1000 + DAVIS_LATENCY_US + 1;
        case DAVIS_ST_RAW:   return INT64_MAX;
        default:             return dwellStartUs_ + dwellUs();
    }
}

DavisRxResult DavisHopper::onPacket(const uint8_t air[DAVIS_PACKET_LEN], int64_t rxUs, DavisModel model)
{
    DavisRxResult r;
    r.channel  = ch_;
    r.freqMHz  = tuneMHz();
    r.offsetHz = tuneOffset_;
    r.probe    = state_ == DAVIS_ST_TRACK && probe_;
    davisDecode(air, r.pkt, model);

    if (r.pkt.crc == DAVIS_CRC_FAIL) {
        crcErrors++;
        r.cls = DAVIS_PKT_CRC_FAIL;
        // Something passed the sync word while searching: maybe the
        // transmitter slightly off frequency - stay on this offset once more.
        if ((state_ == DAVIS_ST_ACQUIRE || state_ == DAVIS_ST_LOST) && !dwellExtended_) {
            dwellStartUs_ = rxUs;
            dwellExtended_ = true;
        }
    } else if (state_ == DAVIS_ST_RAW) {
        r.cls = DAVIS_PKT_RAW_OK;
        accepted++;
        lastOkUs_ = rxUs;
    } else if (r.pkt.crc == DAVIS_CRC_REPEATER) {
        r.cls = DAVIS_PKT_REPEATER;
        otherPackets++;
    } else if (davisTrailerZeroBits(r.pkt.bytes) > 2) {
        r.cls = DAVIS_PKT_BAD_TRAILER;
        otherPackets++;
    } else if (lockedId_ && r.pkt.txId != lockedId_) {
        r.cls = DAVIS_PKT_OTHER_ID;
        otherPackets++;
    } else if (state_ == DAVIS_ST_TRACK) {
        int64_t err = rxUs - nextUs_;
        r.hasTiming = true;
        r.timingErrUs = (int32_t)err;
        if (err < -(int64_t)cfg_.guardMs * 1000 || err > (int64_t)cfg_.windowMs * 1000 + DAVIS_LATENCY_US) {
            r.cls = DAVIS_PKT_OUT_OF_WINDOW;
            otherPackets++;
            outOfWindow++;
        } else {
            // PLL: the error over k_ periods corrects the period estimate
            periodUs_ += 0.25 * (double)err / (double)(k_ ? k_ : 1);
            const double lim = nominalUs_ * 200e-6;   // +-200 ppm
            if (periodUs_ > nominalUs_ + lim) periodUs_ = nominalUs_ + lim;
            if (periodUs_ < nominalUs_ - lim) periodUs_ = nominalUs_ - lim;
            if (probe_) afcResult(true);
            else        trackSlots++;
            accepted++;
            missStreak_ = 0;
            lastOkUs_ = rxUs;
            anchorUs_ = rxUs;
            k_ = 0;
            nextSlot(true);
            r.cls = DAVIS_PKT_ACCEPTED;
        }
    } else {   // ACQUIRE / LOST: found it
        lockOn(r.pkt.txId, rxUs);
        r.locked = true;
        r.cls = DAVIS_PKT_ACCEPTED;
    }
    r.state = state_;
    return r;
}

void DavisHopper::lockOn(uint8_t txId, int64_t rxUs)
{
    if (!lockedId_) lockedId_ = txId;
    double nominal = davisIntervalUs(lockedId_);
    if (nominal != nominalUs_ || periodUs_ <= 0.0) { nominalUs_ = nominal; periodUs_ = nominal; }
    if (state_ == DAVIS_ST_LOST) resyncs++;
    learned_ = tuneOffset_;
    accepted++;
    lastOkUs_ = rxUs;
    enterTrack(ch_, rxUs);
}

bool DavisHopper::lockFrom(const DavisPacket& p, uint8_t rxCh, int32_t offsetHz, int64_t rxUs)
{
    if (!searching() || p.crc != DAVIS_CRC_OK || !lockedId_ || p.txId != lockedId_) return false;
    ch_ = (uint8_t)(rxCh % cfg_.band->count);
    tuneOffset_ = offsetHz;
    lockOn(p.txId, rxUs);
    return true;
}
