#include "DavisMulti.h"

DavisHopperConfig DavisMulti::cfgFor(const DavisHopperConfig& base, int i) const
{
    DavisHopperConfig c = base;
    if (ids_[0]) c.txId = ids_[i];
    return c;
}

bool DavisMulti::sameIds(const DavisHopperConfig& base, const uint8_t* ids, int n) const
{
    const bool multi = n > 1 && !base.raw;
    const int count = multi ? n : 1;
    if (count != n_) return false;
    if (!multi) return true;   // one hopper: its own update() handles an ID change
    for (int i = 0; i < n; i++) if (ids[i] != ids_[i]) return false;
    return true;
}

void DavisMulti::configure(const DavisHopperConfig& base, const uint8_t* ids, int n, int64_t nowUs)
{
    if (n > DAVIS_MAX_TX) n = DAVIS_MAX_TX;
    if (n > 1 && !base.raw) {
        n_ = n;
        for (int i = 0; i < n; i++) ids_[i] = ids[i];
    } else {
        n_ = 1;
        ids_[0] = 0;   // the base configuration as it is
    }
    for (int i = 0; i < n_; i++) h_[i].configure(cfgFor(base, i), nowUs);
    air_ = 0;
    pollNext_ = 0;
}

void DavisMulti::update(const DavisHopperConfig& base, const uint8_t* ids, int n, int64_t nowUs)
{
    if (n > DAVIS_MAX_TX) n = DAVIS_MAX_TX;
    if (!sameIds(base, ids, n)) { configure(base, ids, n, nowUs); return; }
    for (int i = 0; i < n_; i++) h_[i].update(cfgFor(base, i), nowUs);
}

DavisRxResult DavisMulti::onPacket(const uint8_t air[DAVIS_PACKET_LEN], int64_t rxUs, DavisModel model, int& hopperIdx)
{
    hopperIdx = air_;
    DavisHopper& x = h_[air_];
    if (n_ == 1) return x.onPacket(air, rxUs, model);
    DavisPacket p;
    davisDecode(air, p, model);
    if (p.crc == DAVIS_CRC_OK && davisTrailerZeroBits(p.bytes) <= 2 && p.txId != x.lockedId()) {
        for (int j = 0; j < n_; j++) {
            if (j == air_ || h_[j].lockedId() != p.txId) continue;
            if (h_[j].searching()) {   // heard while listening for another one: lock it here
                DavisRxResult r;
                r.pkt = p;
                r.channel = x.channel();
                r.freqMHz = x.tuneMHz();
                r.offsetHz = x.tuneOffsetHz();
                h_[j].lockFrom(p, x.channel(), x.tuneOffsetHz(), rxUs);
                r.cls = DAVIS_PKT_ACCEPTED;
                r.locked = true;
                r.state = h_[j].state();
                hopperIdx = j;
                return r;
            }
            if (h_[j].state() == DAVIS_ST_TRACK && h_[j].channel() == x.channel()) {   // on its own channel: its window decides
                hopperIdx = j;
                return h_[j].onPacket(air, rxUs, model);
            }
            break;
        }
    }
    return x.onPacket(air, rxUs, model);
}

DavisEvent DavisMulti::poll(int64_t nowUs)
{
    for (int k = 0; k < n_; k++) {
        const int i = (pollNext_ + k) % n_;
        DavisEvent e = h_[i].poll(nowUs);
        if (e.kind != DAVIS_EV_NONE) {
            pollNext_ = i;   // drain this one first
            if (!e.id) e.id = ids_[i];
            return e;
        }
    }
    arbitrate(nowUs);
    return DavisEvent();
}

void DavisMulti::arbitrate(int64_t nowUs)
{
    if (n_ == 1) { air_ = 0; return; }
    int best = -1;
    for (int i = 0; i < n_; i++) {   // an open window first
        const DavisHopper& h = h_[i];
        if (h.state() != DAVIS_ST_TRACK) continue;
        if (nowUs < h.windowStartUs() - DAVIS_TUNE_LEAD_US || nowUs > h.windowEndUs()) continue;
        if (best < 0 || h.missStreak() > h_[best].missStreak() ||
            (h.missStreak() == h_[best].missStreak() && h.nextExpectedUs() < h_[best].nextExpectedUs()))
            best = i;
    }
    if (best >= 0) { air_ = best; return; }
    for (int i = 0; i < n_; i++)     // then the search
        if (h_[i].searching()) { air_ = i; return; }
    for (int i = 0; i < n_; i++)     // all tracked: wait on the next window's channel
        if (best < 0 || h_[i].windowStartUs() < h_[best].windowStartUs()) best = i;
    air_ = best;
}

int64_t DavisMulti::nextDeadlineUs(int64_t nowUs) const
{
    int64_t d = INT64_MAX;
    for (int i = 0; i < n_; i++) {
        const int64_t t = h_[i].nextDeadlineUs();
        if (t < d) d = t;
        if (n_ > 1 && h_[i].state() == DAVIS_ST_TRACK) {   // move the radio there in time
            const int64_t s = h_[i].windowStartUs() - DAVIS_TUNE_LEAD_US;
            if (s > nowUs && s < d) d = s;
        }
    }
    return d;
}

int64_t DavisMulti::nextExpectedUs() const
{
    int64_t t = INT64_MAX;
    for (int i = 0; i < n_; i++)
        if (h_[i].state() == DAVIS_ST_TRACK && h_[i].nextExpectedUs() < t) t = h_[i].nextExpectedUs();
    return t;
}
