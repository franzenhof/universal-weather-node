#include "rf_schedule.h"

namespace {
uint32_t shortestPossibleInterval(uint32_t fixedIntervalMs)
{
    return (uint32_t)((uint64_t)fixedIntervalMs * RF_SCHED_MIN_INTERVAL_NUM / RF_SCHED_MIN_INTERVAL_DEN);
}
// within 10 % of the model's nominal interval
bool nearNominal(uint32_t ms, uint32_t fixedIntervalMs)
{
    const uint32_t d = ms > fixedIntervalMs ? ms - fixedIntervalMs : fixedIntervalMs - ms;
    return (uint64_t)d * 10 <= fixedIntervalMs;
}
} // namespace

uint32_t rfLearnPeriod(uint32_t periodMs, uint32_t fixedIntervalMs, uint32_t gapMs)
{
    if (gapMs < RF_SCHED_MIN_GAP_MS || gapMs > RF_SCHED_MAX_GAP_MS) return periodMs;
    if (periodMs && fixedIntervalMs && !nearNominal(periodMs, fixedIntervalMs)) {
        // the learned period is off the model's interval (V4 2026-12-22, IT+ 17000008: 3.1 s learned, sends every 4.07 s -
        // longer gaps counted as outliers, so it never came back): a gap that fits the model's interval re-anchors it
        uint32_t nf = (gapMs + fixedIntervalMs / 2) / fixedIntervalMs;
        if (!nf) nf = 1;
        if (nearNominal(gapMs / nf, fixedIntervalMs)) return gapMs / nf;
    }
    const uint32_t ref = periodMs ? periodMs : fixedIntervalMs ? fixedIntervalMs : gapMs;
    uint32_t n = (gapMs + ref / 2) / ref;
    if (!n) n = 1;
    const uint32_t c = gapMs / n;
    if (fixedIntervalMs && c < shortestPossibleInterval(fixedIntervalMs)) return periodMs;   // a second transmitter or noise
    if (!periodMs) return c;
    // clearly shorter: the guess was a multiple - but only a single gap shows that. A gap divided by n > 1 that does not
    // fit is an outlier (a packet stored late, then one on time: 6.2 s with a 4.05 s TX29 gave "2 x 3.1 s", and 3.1 s
    // stuck - every later gap is a near multiple of it too)
    // with a model interval only towards it: one packet stamped late gives a short gap (4.07 s - 0.95 s = 3.1 s)
    if ((uint64_t)c * 10 < (uint64_t)periodMs * 9) return n == 1 && (!fixedIntervalMs || nearNominal(c, fixedIntervalMs)) ? c : periodMs;
    if ((uint64_t)c * 10 > (uint64_t)periodMs * 11) return periodMs;          // clearly longer: an outlier
    return (uint32_t)(((uint64_t)periodMs * 3 + c) / 4);                     // refine slowly
}

bool rfGapImpossible(uint32_t gapMs, uint32_t fixedIntervalMs, bool valuesDiffer)
{
    if (!fixedIntervalMs || gapMs >= shortestPossibleInterval(fixedIntervalMs)) return false;
    return gapMs >= RF_SCHED_MIN_GAP_MS || valuesDiffer;
}

int rfSchedDuePhase(const RfSchedEntry* e, int n, uint32_t nowMs)
{
    int best = 0;
    uint32_t bestMissed = 0;
    int32_t  bestIn = 0;
    for (int i = 0; i < n; i++) {
        const RfSchedEntry& s = e[i];
        if (!s.phase || !s.periodMs) continue;
        const uint32_t age = nowMs - s.lastMs;
        // the next expected packet whose window has not ended yet
        uint32_t k = age > RF_SCHED_LATE_MS ? (age - RF_SCHED_LATE_MS + s.periodMs - 1) / s.periodMs : 1;
        if (!k) k = 1;
        if (k > RF_SCHED_MAX_MISSED) continue;                                 // lost: left to the rotation
        const uint32_t due = k * s.periodMs;                                   // relative to lastMs
        if (age + RF_SCHED_EARLY_MS < due) continue;                           // not yet
        // the earliest packet first: once it arrived, that sensor's window
        // closes and the receiver moves on to the next one
        const int32_t in = (int32_t)(due - age);
        if (!best || in < bestIn || (in == bestIn && k > bestMissed)) { best = s.phase; bestIn = in; bestMissed = k; }
    }
    return best;
}

bool rfSchedOnRaster(uint32_t anchorMs, uint32_t periodMs, uint32_t nowMs)
{
    if (!anchorMs || !periodMs) return true;
    const uint32_t gap = nowMs - anchorMs;
    const uint32_t k = (gap + periodMs / 2) / periodMs;
    if (k > RF_SCHED_MAX_MISSED) return true;
    if (!k) return false;
    const uint32_t expect = k * periodMs;
    const uint32_t dev = gap > expect ? gap - expect : expect - gap;
    return dev <= 1000 + (uint64_t)k * periodMs / 50;
}

bool rfReceiverSilentTooLong(uint32_t nowMs, uint32_t lastLifeSignMs)
{
    return nowMs - lastLifeSignMs >= RF_RECEIVE_WATCHDOG_MS;
}

int rfSchedWindows(uint32_t lastMs, uint32_t periodMs, uint32_t nowMs, uint32_t horizonMs, uint32_t coreMs,
                   uint32_t* due, int cap)
{
    if (!periodMs) return 0;
    const uint32_t age = nowMs - lastMs;
    // the next expected packet whose window has not ended yet, as rfSchedDuePhase()
    uint32_t k = age > RF_SCHED_LATE_MS ? (age - RF_SCHED_LATE_MS + periodMs - 1) / periodMs : 1;
    if (!k) k = 1;
    int n = 0;
    for (; k <= RF_SCHED_MAX_MISSED && n < cap; k++) {
        const uint32_t d = lastMs + k * periodMs;
        if ((int32_t)(d - coreMs - nowMs) >= (int32_t)horizonMs) break;   // the window starts before the packet
        if ((int32_t)(d + coreMs - nowMs) <= 0) continue;
        due[n++] = d;
    }
    return n;
}
