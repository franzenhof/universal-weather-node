// Plausibility guard of the weak-check radio frames (src/rf_confirm.h, R-12 c): IT+ and WH25 / WN32 frames are taken only when
// they agree with the previous frame of the same ID.
#include "rf_confirm.h"
#include <cassert>
#include <cstdio>

static RfConfirmValues th(float t, float h) { RfConfirmValues v; v.hasT = true; v.t = t; v.hasH = true; v.h = h; return v; }
static RfConfirmValues t1(float t) { RfConfirmValues v; v.hasT = true; v.t = t; return v; }
static RfConfirmValues p1(float p) { RfConfirmValues v; v.hasP = true; v.p = p; return v; }

int main()
{
    // ---- agreement: every common value within its limit, at least one in common ----
    assert(rfConfirmAgree(th(20.0f, 50.0f), th(22.9f, 64.0f)));
    assert(!rfConfirmAgree(th(20.0f, 50.0f), th(23.5f, 50.0f)));        // temperature jump
    assert(!rfConfirmAgree(th(20.0f, 50.0f), th(20.0f, 70.0f)));        // humidity jump
    assert(rfConfirmAgree(th(20.0f, 50.0f), t1(21.0f)));                // only the temperature in common
    assert(!rfConfirmAgree(t1(20.0f), p1(1000.0f)));                    // nothing in common: no agreement
    assert(rfConfirmAgree(p1(1000.0f), p1(1002.5f)) && !rfConfirmAgree(p1(1000.0f), p1(1004.0f)));   // WN32P with the invalid flag: pressure only
    {
        RfConfirmValues nan = t1(0.0f / 0.0f);
        assert(!rfConfirmAgree(nan, t1(20.0f)) && !rfConfirmAgree(t1(20.0f), nan));   // never agrees with a NaN
    }

    RfConfirm g;
    const uint32_t A = 0x17000108, B = 0x17000008, W = 0x25000050;
    uint32_t now = 1000;
    // ---- a new ID: its first frame is held, the second (agreeing) one is taken; then every agreeing frame ----
    assert(!g.check(A, th(18.0f, 60.0f), now));
    assert(g.check(A, th(18.1f, 60.0f), now += 4000));
    assert(g.check(A, th(18.2f, 61.0f), now += 4000));
    // ---- a phantom with A's ID and random values: held; the next real frame is taken (agrees with the reference) ----
    assert(!g.check(A, th(-31.4f, 7.0f), now += 1000));
    assert(g.check(A, th(18.2f, 61.0f), now += 3000));
    // ---- a real jump (sensor moved from the room to the garden): held once, taken with the next frame ----
    assert(!g.check(A, th(4.0f, 90.0f), now += 4000));
    assert(g.check(A, th(4.1f, 90.0f), now += 4000));
    assert(g.check(A, th(4.2f, 89.0f), now += 4000));            // the new values are the reference now
    assert(!g.check(A, th(18.2f, 61.0f), now += 4000));          // ... and the old ones a jump
    // ---- a phantom between two real frames of a jump: the jump still needs only one more frame than usual ----
    assert(!g.check(A, th(30.0f, 20.0f), now += 4000));          // phantom (A's ref is 4.2 / 89, its candidate 18.2 / 61)
    assert(g.check(A, th(4.3f, 89.0f), now += 4000));            // real: agrees with the reference
    // ---- the reference ages out: after RF_CONFIRM_WINDOW_MS a frame needs a partner again ----
    now += RF_CONFIRM_WINDOW_MS + 1;
    assert(!g.check(A, th(4.3f, 89.0f), now));
    assert(g.check(A, th(4.4f, 89.0f), now += 4000));
    // ---- a stale candidate does not confirm either ----
    assert(!g.check(B, t1(10.0f), now));
    now += RF_CONFIRM_WINDOW_MS + 1;
    assert(!g.check(B, t1(10.0f), now));
    assert(g.check(B, t1(10.0f), now += 1));
    // ---- the WN32 repeat (each packet twice within a second) confirms a new sensor at once ----
    {
        RfConfirmValues v = th(21.0f, 45.0f); v.hasP = true; v.p = 987.6f;
        assert(!g.check(W, v, now) && g.check(W, v, now + 800));
    }
    // ---- IDs are kept apart; the one unused longest makes room when all entries are taken ----
    {
        RfConfirm h;
        uint32_t t = 5000;
        for (uint32_t k = 0; k < (uint32_t)RF_CONFIRM_IDS; k++) { assert(!h.check(0x09000000u + k, t1(10.0f + k), t)); t += 10; }
        for (uint32_t k = 1; k < (uint32_t)RF_CONFIRM_IDS; k++) { assert(h.check(0x09000000u + k, t1(10.0f + k), t)); t += 10; }   // all but ID 0 used again
        assert(!h.check(0x0A000000u, t1(5.0f), t += 10));                      // a new ID: takes ID 0's entry (unused longest)
        assert(h.check(0x09000001u, t1(11.0f), t += 10));                      // the others kept theirs
        assert(!h.check(0x09000000u, t1(10.0f), t += 10));                     // ID 0 starts over (needs a partner); it took ID 2's entry,
        assert(!h.check(0x09000002u, t1(12.0f), t += 10));                     // the one unused longest now (ID 1 was just used)
        assert(h.check(0x0A000000u, t1(5.1f), t += 10));                       // the new ID got its partner
    }
    printf("Firmware rfconfirm regressions passed.\n");
    return 0;
}
