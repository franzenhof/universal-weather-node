#pragma once
// One lock for the ADC reads. The loop task (battery, wind vane, UV / AUX in board_io) and the web task (wind-vane
// calibration sample) both read the ADC in several steps; this keeps one multi-sample read from being interleaved with
// another. Held for the read only, nothing else is taken inside.
#include <mutex>

inline std::mutex& adcMutex() { static std::mutex m; return m; }
struct AdcLock {
    std::lock_guard<std::mutex> g{adcMutex()};
};
