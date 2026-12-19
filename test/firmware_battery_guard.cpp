// LiPo deep-discharge protection (src/battery_guard.h): when the node goes
// to sleep, and when it starts again.
#include "../src/battery_guard.h"
#include <cassert>

int main()
{
    // three low readings in a row, a good one in between starts the count again
    uint8_t n = 0;
    assert(!batteryGuardLow(n, 3.25f, 330));
    assert(!batteryGuardLow(n, 3.25f, 330));
    assert(!batteryGuardLow(n, 3.31f, 330));   // recovered: count reset
    assert(!batteryGuardLow(n, 3.20f, 330));
    assert(!batteryGuardLow(n, 3.20f, 330));
    assert(batteryGuardLow(n, 3.20f, 330));
    // exactly at the cutoff is not low
    n = 0;
    for (int i = 0; i < 5; i++) assert(!batteryGuardLow(n, 3.30f, 330));
    // no battery (USB powered, reads ~0) never sends the node to sleep
    n = 0;
    for (int i = 0; i < 5; i++) assert(!batteryGuardLow(n, 0.0f, 330));
    for (int i = 0; i < 5; i++) assert(!batteryGuardLow(n, 2.4f, 330));
    // switched off
    n = 0;
    for (int i = 0; i < 5; i++) assert(!batteryGuardLow(n, 3.0f, 0));

    // start again only 0.3 V above the cutoff (an unloaded cell recovers by itself)
    assert(!batteryGuardCanResume(3.35f, 330));
    assert(!batteryGuardCanResume(3.59f, 330));
    assert(batteryGuardCanResume(3.60f, 330));
    assert(batteryGuardCanResume(4.10f, 330));
    // ... but never above 3.87 V (boards read a full cell on USB 3.90-3.98 V)
    assert(!batteryGuardCanResume(3.86f, 360) && batteryGuardCanResume(3.87f, 360));
    assert(!batteryGuardCanResume(3.86f, 375) && batteryGuardCanResume(3.87f, 375));
    assert(!batteryGuardCanResume(3.86f, 380) && batteryGuardCanResume(3.87f, 380));
    assert(batteryGuardCanResume(3.90f, 380));   // a full cell on a board that reads low
    assert(batteryGuardCanResume(3.975f, 380));
    assert(batteryGuardCanResume(0.0f, 330));   // no battery reading: USB powered
    assert(batteryGuardCanResume(3.0f, 0));     // protection switched off meanwhile

    // the setting: 0 = off, else 3.00-3.80 V
    assert(batteryGuardCutoffValid(0));
    assert(batteryGuardCutoffValid(300) && batteryGuardCutoffValid(330) && batteryGuardCutoffValid(380));
    assert(!batteryGuardCutoffValid(299) && !batteryGuardCutoffValid(381) && !batteryGuardCutoffValid(-1));
    return 0;
}
