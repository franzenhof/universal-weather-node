// The LoRaWAN uplink interval stretched to the network's airtime limit (src/lw_interval.h).
#include "lw_interval.h"
#include <cassert>
#include <cstdio>

int main()
{
    const uint32_t EU = LW_DUTY_1PCT_MS_PER_HOUR, US = 0;   // RadioLib's dutyCycle: EU868 1 %, US915 / AU915 none
    // TTN: 30 s a day -> airtime x 2880; own network: the region's duty cycle, 1 % -> airtime x 100
    assert(lwMinIntervalMs(2630, LWNET_TTN, EU) == 2630u * 2880u);    // SF12, 44 bytes: 7574 s
    assert(lwMinIntervalMs(2630, LWNET_OWN, EU) == 263000u);
    assert(lwMinIntervalMs(72, LWNET_TTN, EU) == 207360u);            // SF7, 20 bytes: 207 s
    assert(lwMinIntervalMs(0, LWNET_TTN, EU) == 0 && lwMinIntervalMs(0, LWNET_OWN, EU) == 0);   // before the first uplink
    // a region without a duty cycle (US915, AU915): own network no limit at all, TTN only its fair use
    assert(lwMinIntervalMs(2630, LWNET_OWN, US) == 0);
    assert(lwMinIntervalMs(72, LWNET_TTN, US) == 207360u);
    assert(lwEffectiveIntervalMs(30000, 1810, LWNET_OWN, US, 2000) == 30000);
    // a stricter band (0.1 % = 3600 ms an hour): airtime x 1000, also above TTN's fair use for TTN
    assert(lwMinIntervalMs(100, LWNET_OWN, 3600) == 100000u);
    assert(lwMinIntervalMs(100, LWNET_TTN, 3600) == 288000u);
    assert(lwMinIntervalMs(100, LWNET_TTN, 1000) == 360000u);
    // the configured interval is kept while it is long enough, else stretched (+ the slack)
    assert(lwEffectiveIntervalMs(300000, 72, LWNET_TTN, EU, 2000) == 300000);
    assert(lwEffectiveIntervalMs(60000, 72, LWNET_TTN, EU, 2000) == 207360u + 2000u);
    assert(lwEffectiveIntervalMs(60000, 72, LWNET_OWN, EU, 2000) == 60000);
    assert(lwEffectiveIntervalMs(60000, 1810, LWNET_OWN, EU, 2000) == 181000u + 2000u);
    assert(lwEffectiveIntervalMs(60000, 0, LWNET_TTN, EU, 2000) == 60000);
    // a huge airtime saturates instead of wrapping
    assert(lwMinIntervalMs(0xFFFFFFF0UL, LWNET_TTN, EU) == 0xFFFFFFFFUL);
    assert(lwEffectiveIntervalMs(5000, 0xFFFFFFF0UL, LWNET_TTN, EU, 2000) == 0xFFFFFFFFUL);
    // an unknown network value counts as TTN (the stricter limit)
    assert(lwMinIntervalMs(100, 7, EU) == 288000u);
    // RadioLib's wait: 0 = may send; a value from before the millis() wrap is no wait
    assert(!lwDutyWaiting(0) && lwDutyWaiting(1) && lwDutyWaiting(150000) && !lwDutyWaiting(0xFFFF0000UL));
    std::puts("lw interval ok");
    return 0;
}
