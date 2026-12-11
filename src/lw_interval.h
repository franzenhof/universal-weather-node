#pragma once
// The LoRaWAN uplink interval the network allows (Settings -> LoRaWAN, "LoRaWAN network", Config::lwNet). The configured interval
// is a wish: before each uplink the node waits at least as long as the chosen network's airtime limit asks at the airtime of the
// uplink, instead of letting RadioLib refuse the uplink.
//   the region's duty cycle (RadioLib's band table, dutyCycle in ms of airtime per hour: EU868 36 000 = 1 %, US915 / AU915 0 = none):
//                    at least airtime x 3 600 000 / dutyCycle between uplinks (RadioLib's own check, timeUntilUplink(), stays on)
//   TTN (fair use):  30 s airtime a day -> at least airtime x 86400 / 30 = airtime x 2880, and the region's duty cycle as well
//   own network:     the region's duty cycle only (none on US915 / AU915: no stretching)
// The airtime is RadioLib's getLastToA() of the previous uplink: the real size (FOpts included) at the data rate the node really
// used. The calculator of the settings page (include/lw_calc_ui.h) computes the same limits from the Semtech formula for the
// configured payload. A data rate changed by ADR counts from the uplink after it; RadioLib's timeUntilUplink() covers the one
// uplink in between (lwDutyWaiting). Pure (test/firmware_lwinterval.cpp).
#include <stdint.h>

enum LwNet : uint8_t { LWNET_TTN = 0, LWNET_OWN = 1 };
constexpr uint32_t LW_TTN_AIRTIME_MS_PER_DAY = 30000;          // TTN fair use policy
constexpr uint32_t LW_DUTY_1PCT_MS_PER_HOUR = 36000;           // RadioLib's dutyCycle of a 1 % band (EU868 ...)

// Shortest interval (ms) between uplinks of toaMs airtime for the network; dutyMsPerHour = the band's duty cycle (0 = none);
// 0 = no limit / no airtime known yet (before the first uplink).
inline uint32_t lwMinIntervalMs(uint32_t toaMs, int net, uint32_t dutyMsPerHour)
{
    if (!toaMs) return 0;
    const uint64_t duty = dutyMsPerHour ? (uint64_t)toaMs * 3600000ULL / dutyMsPerHour : 0;
    const uint64_t ttn = net == LWNET_OWN ? 0 : (uint64_t)toaMs * 86400000ULL / LW_TTN_AIRTIME_MS_PER_DAY;
    const uint64_t ms = duty > ttn ? duty : ttn;
    return ms > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : (uint32_t)ms;
}

// The interval the node uses: the configured one, stretched to the network's minimum (plus the scheduler's slack, so a stretched
// interval is never undercut by a base cycle that ends a little early).
inline uint32_t lwEffectiveIntervalMs(uint32_t cfgMs, uint32_t toaMs, int net, uint32_t dutyMsPerHour, uint32_t slackMs)
{
    const uint32_t m = lwMinIntervalMs(toaMs, net, dutyMsPerHour);
    if (!m) return cfgMs;
    const uint32_t need = m > 0xFFFFFFFFUL - slackMs ? 0xFFFFFFFFUL : m + slackMs;
    return need > cfgMs ? need : cfgMs;
}

// RadioLib's timeUntilUplink() says the duty cycle does not allow an uplink yet. It compares absolute millis() values: after the
// 49.7-day wrap it returns a huge number, which is no reason to wait (sendLoRa() skips the check once then).
inline bool lwDutyWaiting(uint32_t untilUplinkMs) { return untilUplinkMs > 0 && untilUplinkMs < 0x80000000UL; }
