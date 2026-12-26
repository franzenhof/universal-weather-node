// The radio plan (src/rf_plan.cpp): ranks, overlap, the own-sensor exception, millis() wrap, the nearest-N list, the wait counters.
#include "rf_plan.h"
#include <cassert>
#include <cstdio>

static RpUse U(uint8_t user, uint32_t from, uint32_t to, uint32_t id = 0) { return { from, to, user, id }; }

int main()
{
    // empty plan: free for everyone
    for (uint8_t u = 0; u < RP_USER_COUNT; u++) assert(rpCheck(nullptr, 0, u, 100, 200).free);

    // overlap: half-open, touching is free
    {
        const RpUse lora[] = { U(RP_LORA, 1000, 2000) };
        assert(!rpCheck(lora, 1, RP_VS, 500, 1001).free);
        assert(!rpCheck(lora, 1, RP_VS, 1999, 3000).free);
        assert(!rpCheck(lora, 1, RP_VS, 1200, 1300).free);               // inside
        assert(!rpCheck(lora, 1, RP_VS, 0, 5000).free);                  // around
        assert(rpCheck(lora, 1, RP_VS, 500, 1000).free);                 // touching at the start
        assert(rpCheck(lora, 1, RP_VS, 2000, 3000).free);               // touching at the end
        assert(rpCheck(lora, 1, RP_VS, 0, 500).free && rpCheck(lora, 1, RP_VS, 2500, 3000).free);
    }

    // the ranks
    {
        const RpUse lora = U(RP_LORA, 1000, 2000), rx = U(RP_RX, 1000, 2000, 0x30), vs = U(RP_VS, 1000, 2000, 2), pr = U(RP_PROBE, 1000, 2000, 0x30);
        for (uint8_t u = RP_RX; u < RP_USER_COUNT; u++) assert(!rpCheck(&lora, 1, u, 1500, 1600).free);   // LoRaWAN blocks all others
        assert(rpCheck(&lora, 1, RP_LORA, 1500, 1600).free);
        assert(rpCheck(&rx, 1, RP_RX, 1500, 1600).free);                                                  // same rank
        assert(!rpCheck(&rx, 1, RP_VS, 1500, 1600).free && !rpCheck(&rx, 1, RP_PROBE, 1500, 1600).free);
        assert(rpCheck(&rx, 1, RP_LORA, 1500, 1600).free);
        assert(rpCheck(&vs, 1, RP_VS, 1500, 1600).free);
        assert(!rpCheck(&vs, 1, RP_PROBE, 1500, 1600).free);
        assert(rpCheck(&vs, 1, RP_RX, 1500, 1600).free && rpCheck(&vs, 1, RP_LORA, 1500, 1600).free);
        assert(rpCheck(&pr, 1, RP_PROBE, 1500, 1600).free);
        for (uint8_t u = 0; u < RP_PROBE; u++) assert(rpCheck(&pr, 1, u, 1500, 1600).free);               // the probe blocks nobody
        // the spectrum sweep (RP_SCAN) is the lowest rank: blocked by every other user, blocks nobody
        const RpUse sc = U(RP_SCAN, 1000, 2000);
        for (uint8_t u = 0; u < RP_SCAN; u++) assert(!rpCheck(&lora, 1, RP_SCAN, 1500, 1600).free && rpCheck(&sc, 1, u, 1500, 1600).free);
        assert(!rpCheck(&rx, 1, RP_SCAN, 1500, 1600).free && !rpCheck(&vs, 1, RP_SCAN, 1500, 1600).free && !rpCheck(&pr, 1, RP_SCAN, 1500, 1600).free);
        assert(!rpCheck(&pr, 1, RP_SCAN, 1500, 1600, 0x30).free);                                         // the own-sensor exception is for the probe only
        assert(rpCheck(&sc, 1, RP_SCAN, 1500, 1600).free);                                                // same rank
    }

    // the verdict names the first blocker
    {
        const RpUse list[] = { U(RP_PROBE, 1000, 2000, 9), U(RP_VS, 1000, 2000, 2), U(RP_RX, 1000, 2000, 0x1234), U(RP_RX, 1000, 2000, 0x5678) };
        const RpVerdict v = rpCheck(list, 4, RP_PROBE, 1500, 1600);
        assert(!v.free && v.byUser == RP_VS && v.bySensorId == 2);
        const RpVerdict w = rpCheck(list + 2, 2, RP_VS, 1500, 1600);
        assert(!w.free && w.byUser == RP_RX && w.bySensorId == 0x1234);
    }

    // the probe's own sensor does not block it, another one does; the exception is for RP_RX only
    {
        const RpUse list[] = { U(RP_RX, 1000, 2000, 0x30), U(RP_RX, 5000, 6000, 0x31), U(RP_VS, 1000, 2000, 0x30) };
        assert(rpCheck(list, 1, RP_PROBE, 1500, 1600, 0x30).free);
        assert(!rpCheck(list, 1, RP_PROBE, 1500, 1600, 0x31).free);
        assert(!rpCheck(list, 1, RP_PROBE, 1500, 1600).free);
        assert(!rpCheck(list + 1, 1, RP_PROBE, 5500, 5600, 0x30).free);
        assert(!rpCheck(list, 3, RP_PROBE, 1500, 1600, 0x30).free);       // the virtual sensor with the same number still blocks
    }

    // overRx: the single-sensor probe goes before every received packet (also a UWN-Link window), nothing else changes
    {
        const RpUse rx = U(RP_RX, 1000, 2000, 0x31), lora = U(RP_LORA, 1000, 2000), vs = U(RP_VS, 1000, 2000, 2);
        assert(!rpCheck(&rx, 1, RP_PROBE, 1500, 1600, 0x30).free);
        assert(rpCheck(&rx, 1, RP_PROBE, 1500, 1600, 0x30, true).free);
        assert(rpCheck(&rx, 1, RP_PROBE, 1500, 1600, 0, true).free);
        assert(!rpCheck(&lora, 1, RP_PROBE, 1500, 1600, 0x30, true).free);   // LoRaWAN still first
        assert(!rpCheck(&vs, 1, RP_PROBE, 1500, 1600, 0x30, true).free);     // and the virtual sensors
        const RpUse both[] = { rx, vs };
        const RpVerdict v = rpCheck(both, 2, RP_PROBE, 1500, 1600, 0x30, true);
        assert(!v.free && v.byUser == RP_VS);
    }

    // millis() wrap
    {
        const uint32_t base = 0xFFFFFF00u;
        const RpUse w[] = { U(RP_LORA, base + 100, base + 400) };        // from 0xFFFFFF64 across the wrap to 0x00000090
        assert(!rpCheck(w, 1, RP_VS, base + 300, base + 500).free);       // query across the wrap
        assert(!rpCheck(w, 1, RP_VS, 0x10, 0x20).free);                   // after the wrap
        assert(rpCheck(w, 1, RP_VS, base + 400, base + 600).free);        // touching
        assert(rpCheck(w, 1, RP_VS, base, base + 100).free);
        assert(rpCheck(w, 1, RP_VS, 0x100, 0x200).free);
    }

    // the nearest N, sorted by start (also across the wrap)
    {
        const uint32_t now = 0xFFFFFFF0u;
        RpUse l[3];
        int n = 0;
        rpAddNearest(l, n, 3, U(RP_RX, now + 500, now + 600, 1), now);
        rpAddNearest(l, n, 3, U(RP_RX, now + 100, now + 200, 2), now);
        rpAddNearest(l, n, 3, U(RP_RX, now + 900, now + 950, 3), now);
        assert(n == 3 && l[0].sensorId == 2 && l[1].sensorId == 1 && l[2].sensorId == 3);
        rpAddNearest(l, n, 3, U(RP_RX, now + 2000, now + 2100, 4), now);   // later than all: dropped
        assert(n == 3 && l[2].sensorId == 3);
        rpAddNearest(l, n, 3, U(RP_RX, now + 300, now + 350, 5), now);     // earlier: the latest drops out
        assert(n == 3 && l[0].sensorId == 2 && l[1].sensorId == 5 && l[2].sensorId == 1);
        RpUse s[3] = { U(RP_RX, now + 30, now + 40, 1), U(RP_RX, now + 10, now + 20, 2), U(RP_RX, now + 20, now + 25, 3) };
        rpSortByStart(s, 3, now);
        assert(s[0].sensorId == 2 && s[1].sensorId == 3 && s[2].sensorId == 1);
    }

    // waits: one per episode, to the first blocker
    {
        rpWaitsReset();
        const RpVerdict freeV = { true, 0, 0 }, byRx = { false, RP_RX, 7 }, byLora = { false, RP_LORA, 0 }, byOther = { false, RP_USER_COUNT, 0 };
        rpNote(RP_PROBE, byRx); rpNote(RP_PROBE, byLora); rpNote(RP_PROBE, byRx);   // one episode
        assert(rpWaitsOf(RP_PROBE).waits == 1 && rpWaitsOf(RP_PROBE).by[RP_RX] == 1 && rpWaitsOf(RP_PROBE).by[RP_LORA] == 0);
        rpNote(RP_PROBE, freeV);
        rpNote(RP_PROBE, byLora);                                                     // the next one
        assert(rpWaitsOf(RP_PROBE).waits == 2 && rpWaitsOf(RP_PROBE).by[RP_LORA] == 1);
        rpNote(RP_VS, byOther);
        assert(rpWaitsOf(RP_VS).waits == 1 && rpWaitsOf(RP_VS).by[RP_RX] == 0 && rpWaitsOf(RP_VS).by[RP_LORA] == 0);
        assert(rpWaitsOf(RP_RX).waits == 0 && rpWaitsOf(RP_USER_COUNT).waits == 0);
    }

    // one start lock for the probe and the spectrum (rpMayStartExclusive)
    assert(rpMayStartExclusive(RP_PROBE, RP_USER_COUNT, false));
    assert(rpMayStartExclusive(RP_SCAN, RP_USER_COUNT, false));
    assert(!rpMayStartExclusive(RP_PROBE, RP_PROBE, false) && !rpMayStartExclusive(RP_SCAN, RP_PROBE, false));   // one runs: the other is refused
    assert(!rpMayStartExclusive(RP_PROBE, RP_SCAN, false) && !rpMayStartExclusive(RP_SCAN, RP_SCAN, false));
    assert(!rpMayStartExclusive(RP_PROBE, RP_USER_COUNT, true));    // both requested in one pass: the spectrum wins ...
    assert(rpMayStartExclusive(RP_SCAN, RP_USER_COUNT, true));      // ... and the probe request is dropped

    puts("rfplan ok");
    return 0;
}
