// Receive phase rotation with scheduled windows (rfSensorsLoop(): rfSchedDuePhase + rfNextPhaseLru).
// Three phases (Bresser, 17.241 kbit/s with Fine Offset, IT+ 9.579 kbit/s), one learned Bresser sensor every 12 s:
// the old rotation (next phase after the scheduled one) never reached the third phase.
#include "config.h"
#include "globals.h"
#include "params.h"
#include "rf_sensors.h"
#include "rf_schedule.h"
#include <cassert>
#include <cstdio>

struct Result { unsigned long rxMs[3]; int visits[3]; unsigned long maxGap9; };   // Bresser, 17.241, 9.579 (no VEVOR in this set)

static Result simulate(bool lru, uint32_t bresserPeriod, uint32_t simMs)
{
    const int set = RF_PROTO_BRESSER | RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9;
    int phase = RF_PROTO_BRESSER;
    uint32_t start = 0, left[RF_PHASE_COUNT] = {}, last9 = 0;
    Result r = {{0, 0, 0}, {0, 0, 0}, 0};
    uint32_t lastB = 0;   // Bresser packets are always heard (its window), so lastMs follows the schedule
    uint32_t nextB = bresserPeriod;
    for (uint32_t t = 0; t < simMs; t += 50) {
        if (t >= nextB) { lastB = t; nextB += bresserPeriod; }
        RfSchedEntry e[1] = { { (uint8_t)RF_PROTO_BRESSER, lastB, bresserPeriod } };
        const int due = rfSchedDuePhase(e, lastB ? 1 : 0, t);
        const bool dwellOver = t - start >= rfPhaseDwellMs(phase, phase == RF_PROTO_ITPLUS17);
        if (due ? due != phase : dwellOver) {
            const int was = phase;
            left[rfPhaseIndex(was)] = t;
            phase = due ? due : lru ? rfNextPhaseLru(set, left, t) : rfNextPhase(set, phase);
            start = t;
            if (phase == RF_PROTO_ITPLUS9) {
                r.visits[2]++;
                if (t - last9 > r.maxGap9) r.maxGap9 = t - last9;
                last9 = t;
            }
            if (phase == RF_PROTO_BRESSER) r.visits[0]++;
            if (phase == RF_PROTO_ITPLUS17) r.visits[1]++;
        }
        for (int i = 0; i < 3; i++) if (phase == (RF_PROTO_BRESSER << i)) r.rxMs[i] += 50;
    }
    if (simMs - last9 > r.maxGap9) r.maxGap9 = simMs - last9;
    return r;
}

int main()
{
    // LRU: least recently left phase, ties in order, only phases of the set, wrap-safe
    const int all = RF_PROTO_BRESSER | RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9;
    uint32_t lv[RF_PHASE_COUNT] = {1000, 2000, 3000, 0};
    assert(rfNextPhaseLru(all, lv, 4000) == RF_PROTO_BRESSER);
    lv[0] = 5000;
    assert(rfNextPhaseLru(all, lv, 6000) == RF_PROTO_ITPLUS17);
    assert(rfNextPhaseLru(RF_PROTO_BRESSER | RF_PROTO_ITPLUS9, lv, 6000) == RF_PROTO_ITPLUS9);
    uint32_t z[RF_PHASE_COUNT] = {};
    assert(rfNextPhaseLru(all, z, 100) == RF_PROTO_BRESSER);                          // tie: order
    assert(rfNextPhaseLru(RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9, z, 100) == RF_PROTO_ITPLUS17);
    uint32_t w[RF_PHASE_COUNT] = {0xFFFFF000u, 0xFFFFF800u, 0xFFFFFC00u, 0};
    assert(rfNextPhaseLru(all, w, 500) == RF_PROTO_BRESSER);                          // across the millis() wrap
    assert(rfNextPhaseLru(0, z, 100) == RF_PROTO_BRESSER);
    // the VEVOR phase takes part like the others (index 3)
    const uint32_t v4[RF_PHASE_COUNT] = {5000, 6000, 7000, 1000};
    assert(rfNextPhaseLru(all | RF_PROTO_VEVOR, v4, 8000) == RF_PROTO_VEVOR);
    assert(rfNextPhaseLru(all, v4, 8000) == RF_PROTO_BRESSER);   // not in the set: never chosen

    // 10 minutes, Bresser sensor every 12 s and 16 s
    for (uint32_t per : { 12000u, 16000u }) {
        const Result o = simulate(false, per, 600000), n = simulate(true, per, 600000);
        printf("phase rotation, Bresser every %u ms, 10 min - old: IT+9 visits %d (rx %lu s), IT+17 %d (rx %lu s); "
               "new: IT+9 visits %d (rx %lu s, longest gap %lu s), IT+17 %d (rx %lu s), Bresser %d (rx %lu s)\n",
               per, o.visits[2], o.rxMs[2] / 1000, o.visits[1], o.rxMs[1] / 1000,
               n.visits[2], n.rxMs[2] / 1000, n.maxGap9 / 1000, n.visits[1], n.rxMs[1] / 1000, n.visits[0], n.rxMs[0] / 1000);
        if (per == 12000) assert(o.visits[2] == 0);                 // the old logic starves the third phase
        for (int i = 0; i < 3; i++) assert(n.rxMs[i] > 0 && n.visits[i] > 0);
        assert(n.maxGap9 <= 60000);                                 // IT+ 9.579 is visited at least once a minute
    }
    return 0;
}
