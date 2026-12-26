#pragma once
// Plausibility guard for the radio frames with a weak check: IT+ (CRC-8, a 6-bit ID) and WH25 / WN32 / WN32P (an 8-bit sum,
// an 8-bit ID, no family byte). Noise passes such a check now and then and yields a frame with a random ID and random values;
// with so few IDs it may carry the ID of a ★ sensor, whose values would then jump for one packet (the minimum signal is the
// only other filter). The frames of these sensors are therefore taken only when they agree with the previous frame of the
// same ID: within RF_CONFIRM_WINDOW_MS and RF_CONFIRM_MAX_DT_C / _DH / _DP on every value both frames carry (at least one).
//
// Why this and not a jump filter on the stored values: the stored values are corrected (value_meta.h), the frames are not,
// and a jump filter alone would let a phantom with a new ID into the table. Here every ID keeps two raw value sets: the last
// frame that was taken ("ref") and the last one that was not ("cand"). A frame is taken if it agrees with ref (normal
// operation) or with cand (a real jump - sensor moved, new battery - is taken with its second frame; a new ID is listed
// with its second frame, often the repeat the sensors send right after the first). A phantom ends up as cand and is
// replaced by the next frame, so a ★ sensor loses no real frame to it. Costs one frame of delay for a new sensor; nothing
// for a running one. Bresser (16-bit digest) and the other Fine Offset sensors (CRC-8 + sum) do not need it.
// Header-only, host-tested (test/firmware_rfconfirm.cpp). The loop task owns one (rf_sensors.cpp, in the PSRAM: ~0.8 KB).
#include <stdint.h>
#include <math.h>

constexpr uint32_t RF_CONFIRM_WINDOW_MS = 10UL * 60UL * 1000UL;   // a reference older than this is not one (phase rotation gaps)
constexpr float    RF_CONFIRM_MAX_DT_C  = 3.0f;                   // temperature, between two frames of one sensor
constexpr float    RF_CONFIRM_MAX_DH    = 15.0f;                  // humidity, % RH
constexpr float    RF_CONFIRM_MAX_DP    = 3.0f;                   // pressure, hPa
constexpr int      RF_CONFIRM_IDS       = 16;                     // IDs remembered; the one unused longest makes room

struct RfConfirmValues {
    bool  hasT = false, hasH = false, hasP = false;
    float t = 0.0f, h = 0.0f, p = 0.0f;
};

// Do two frames agree? Every value both carry within its limit, and at least one value in common.
inline bool rfConfirmAgree(const RfConfirmValues& a, const RfConfirmValues& b)
{
    int common = 0;
    if (a.hasT && b.hasT) { if (!(fabsf(a.t - b.t) <= RF_CONFIRM_MAX_DT_C)) return false; common++; }
    if (a.hasH && b.hasH) { if (!(fabsf(a.h - b.h) <= RF_CONFIRM_MAX_DH)) return false; common++; }
    if (a.hasP && b.hasP) { if (!(fabsf(a.p - b.p) <= RF_CONFIRM_MAX_DP)) return false; common++; }
    return common > 0;
}

class RfConfirm {
public:
    // A frame of id with values v at nowMs (millis()): true = take it, false = hold it (it becomes the candidate).
    bool check(uint32_t id, const RfConfirmValues& v, uint32_t nowMs)
    {
        Entry& e = entryFor(id, nowMs);
        e.usedMs = nowMs;
        const bool refOk  = e.hasRef  && nowMs - e.refMs  <= RF_CONFIRM_WINDOW_MS && rfConfirmAgree(e.ref, v);
        const bool candOk = e.hasCand && nowMs - e.candMs <= RF_CONFIRM_WINDOW_MS && rfConfirmAgree(e.cand, v);
        if (refOk || candOk) {
            e.ref = v; e.refMs = nowMs; e.hasRef = true;
            e.hasCand = false;
            return true;
        }
        e.cand = v; e.candMs = nowMs; e.hasCand = true;
        return false;
    }
    void clear() { for (Entry& e : e_) e = Entry(); }

private:
    struct Entry {
        uint32_t id = 0, usedMs = 0, refMs = 0, candMs = 0;
        bool hasRef = false, hasCand = false;
        RfConfirmValues ref, cand;
    };
    Entry e_[RF_CONFIRM_IDS];
    // the entry of id; a new one takes a free entry, else the one unused longest (its ID then needs two frames again)
    Entry& entryFor(uint32_t id, uint32_t nowMs)
    {
        Entry* pick = nullptr;
        for (Entry& e : e_) {
            if (e.id == id) return e;
            if (!e.id) { if (!pick || pick->id) pick = &e; continue; }
            if (!pick || (pick->id && nowMs - e.usedMs > nowMs - pick->usedMs)) pick = &e;
        }
        *pick = Entry();
        pick->id = id;
        return *pick;
    }
};
