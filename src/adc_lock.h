#pragma once
// One lock for the ADC reads. The loop task (battery, wind vane, UV / AUX in board_io) and the web task (wind-vane
// calibration sample in the portal) both read the ADC in several steps; this keeps one multi-sample read from being
// interleaved with another. A leaf lock (locks.h): held for the read only, nothing else is taken inside.
#include "locks.h"
#include <mutex>

inline std::mutex& adcMutex() { static std::mutex m; return m; }
class AdcLock : public LeafLock {
public:
    AdcLock() : LeafLock(adcMutex()) {}
};
