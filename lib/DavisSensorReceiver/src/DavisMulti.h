#pragma once
// Several Davis transmitters with one radio - like the console. A pure state
// machine on top of DavisHopper (host-testable), one hopper per transmitter ID.
//
// Every transmitter hops through the same channel table on its own timing
// ((40 + ID) / 16 s) and from its own position, so each hopper predicts its
// transmitter independently. A packet takes ~10 ms of 2.6 s: the radio
// belongs to whichever tracked transmitter's receive window is open (from
// DAVIS_TUNE_LEAD_US before it), and in between to the search for the ones
// not found yet (the first searching hopper parks the radio; a valid packet
// of any other searching ID heard there locks that one too). Two windows that
// overlap (IDs 1 and 2 drift through each other every ~107 s): the transmitter
// with more misses in a row wins, the other one misses that slot.
//
// With one ID (or "first heard") it is exactly one DavisHopper: same
// behaviour as before.
#include "DavisHopper.h"

constexpr int     DAVIS_MAX_TX       = 8;
constexpr int64_t DAVIS_TUNE_LEAD_US = 3000;   // the radio moves to a window this long before it opens

class DavisMulti {
public:
    // ids: transmitter IDs 1-8, the first is the primary one (its offset is remembered);
    // n = 0: one hopper with base.txId (0 = the first transmitter heard). Raw capture: one hopper.
    void configure(const DavisHopperConfig& base, const uint8_t* ids, int n, int64_t nowUs);
    // Live change: a different ID list or band / raw mode restarts all; the rest applies at once.
    void update(const DavisHopperConfig& base, const uint8_t* ids, int n, int64_t nowUs);

    // A packet received while tuned to tuneMHz(). hopperIdx = the hopper that took it.
    DavisRxResult onPacket(const uint8_t air[DAVIS_PACKET_LEN], int64_t rxUs, DavisModel model, int& hopperIdx);
    // Events of all hoppers (DavisEvent::id names the transmitter); call until DAVIS_EV_NONE.
    // Then decides who gets the radio now.
    DavisEvent poll(int64_t nowUs);

    int      count() const { return n_; }
    int      onAir() const { return air_; }
    DavisHopper&       hopper(int i) { return h_[i]; }
    const DavisHopper& hopper(int i) const { return h_[i]; }
    float    tuneMHz() const { return h_[air_].tuneMHz(); }
    int64_t  nextDeadlineUs(int64_t nowUs) const;
    // The next expected packet of any tracked transmitter (INT64_MAX: none tracked) - a gap
    // for something else on the radio must end before it.
    int64_t  nextExpectedUs() const;

private:
    void arbitrate(int64_t nowUs);
    bool sameIds(const DavisHopperConfig& base, const uint8_t* ids, int n) const;
    DavisHopperConfig cfgFor(const DavisHopperConfig& base, int i) const;

    DavisHopper h_[DAVIS_MAX_TX];
    uint8_t  ids_[DAVIS_MAX_TX] = {};
    int      n_ = 1;
    int      air_ = 0;
    int      pollNext_ = 0;
};
