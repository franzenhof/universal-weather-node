#pragma once
// Lightning between the measurement cycles. A lightning sensor (WH57) transmits right after it detects a strike (it restarts
// its 79-s interval), with its running count: the count rises within seconds of the strike, while the outputs follow the
// measurement cycle (30 s) or their own interval. strikeWatchTick() (main loop) checks the ★ lightning sensors once a second;
// a count that changed sends at once: the sensor's MQTT topic <prefix>/rf/<ID> (Home Assistant), a WeeWX loop packet, and
// an alarm evaluation.
#include <stdint.h>

// Pure: one count per sensor. update() = true when the sensor's count differs from the one of its previous call; the first
// call of a sensor only learns it (a restart or a new sensor is no strike). Up to N sensors; a further one replaces the oldest.
class StrikeRise {
public:
    static constexpr int N = 4;
    bool update(uint32_t id, float count)
    {
        for (int i = 0; i < N; i++)
            if (id_[i] == id) { const bool changed = count != count_[i]; count_[i] = count; return changed; }
        id_[next_] = id; count_[next_] = count;
        next_ = (uint8_t)((next_ + 1) % N);
        return false;
    }

private:
    uint32_t id_[N] = {};
    float    count_[N] = {};
    uint8_t  next_ = 0;
};

void strikeWatchTick();
