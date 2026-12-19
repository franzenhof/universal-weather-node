#pragma once
// LiPo deep-discharge protection: the Heltec has none of its own (it only
// charges). With the LiPo measurement on and a cutoff set, three low readings
// in a row put the node into deep sleep - Wi-Fi, radio, display off. It wakes
// every BATTERY_GUARD_WAKE_S, measures, and starts normally only once the
// battery is BATTERY_GUARD_RESUME_CV above the cutoff, but at most
// BATTERY_GUARD_RESUME_MAX_CV (a full cell reads 3.90-3.98 V depending on the board; charged by USB or
// solar; an unloaded cell recovers by 0.1-0.2 V by itself). The PRG button
// wakes it at once and starts it normally.
#include <stdint.h>

constexpr int      BATTERY_GUARD_DEFAULT_CV = 330;   // 3.30 V
constexpr int      BATTERY_GUARD_MIN_CV     = 300;   // range of the setting (0 = off)
constexpr int      BATTERY_GUARD_MAX_CV     = 380;
constexpr int      BATTERY_GUARD_RESUME_CV  = 30;    // + 0.30 V to start again
constexpr int      BATTERY_GUARD_RESUME_MAX_CV = 387; // ... but never above 3.87 V (boards read a full cell on USB 3.90-3.98 V)
constexpr uint8_t  BATTERY_GUARD_LOW_COUNT  = 3;     // low readings in a row
constexpr uint32_t BATTERY_GUARD_WAKE_S     = 600;
constexpr float    BATTERY_GUARD_PRESENT_V  = 2.5f;  // below: no battery (USB powered), = BATTERY_PRESENT_V

inline bool batteryGuardCutoffValid(int cv) { return cv == 0 || (cv >= BATTERY_GUARD_MIN_CV && cv <= BATTERY_GUARD_MAX_CV); }

// One reading of the measurement cycle; true = go to sleep now.
// `lowCount` is the caller's counter of low readings in a row.
inline bool batteryGuardLow(uint8_t& lowCount, float volt, int cutoffCv)
{
    if (cutoffCv <= 0 || volt < BATTERY_GUARD_PRESENT_V || volt * 100.0f >= (float)cutoffCv) { lowCount = 0; return false; }
    if (lowCount < BATTERY_GUARD_LOW_COUNT) lowCount++;
    return lowCount >= BATTERY_GUARD_LOW_COUNT;
}

// At a timer wake-up: start normally (true) or sleep on.
inline bool batteryGuardCanResume(float volt, int cutoffCv)
{
    int resume = cutoffCv + BATTERY_GUARD_RESUME_CV;
    if (resume > BATTERY_GUARD_RESUME_MAX_CV) resume = BATTERY_GUARD_RESUME_MAX_CV;
    return cutoffCv <= 0 || volt < BATTERY_GUARD_PRESENT_V || volt * 100.0f >= (float)resume;
}

// ---- device (battery_guard.cpp) ----
// First thing in setup(): woken by the guard's timer and still low -> back to
// sleep before anything is powered.
void batteryGuardBoot();
// After every measurement cycle with the LiPo measurement on.
void batteryGuardCycle(float volt);
