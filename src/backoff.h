#pragma once
// One retry / due timer for every output that waits before it tries again
// (MQTT reconnect, InfluxDB queue, alarm notifications, LoRaWAN join,
// WeeWX, network sensors), host-tested in test/firmware_backoff.cpp.
//
// fail(now): the next wait is minMs for the first failure, then times factor
// up to maxMs. ok(): back to "due now". retryIn(now, ms): one explicit wait
// (a TLS / memory wait, a poll interval) that does not touch the failure
// steps. All times are millis(); the comparison is wrap-safe.
#include <stdint.h>

struct Backoff {
    uint32_t minMs, maxMs, factor;
    uint32_t nextMs  = 0;       // when due (valid while armed)
    uint32_t delayMs = 0;       // the last failure wait; 0 = no failure in a row
    mutable bool armed = false;   // a wait runs; due() clears it once reached (a stale mark would read as "future" after 24.8 days)

    constexpr Backoff(uint32_t minMs_ = 0, uint32_t maxMs_ = 0, uint32_t factor_ = 2)
        : minMs(minMs_), maxMs(maxMs_), factor(factor_) {}

    // The wait fail() would pick next (the first one: `firstMs`, if given, else minMs).
    uint32_t nextDelayMs(uint32_t firstMs = 0) const
    {
        if (!delayMs) return firstMs ? firstMs : minMs;
        const uint64_t d = (uint64_t)delayMs * factor;
        return d < maxMs ? (uint32_t)d : maxMs;
    }
    // A failure: wait longer. `firstMs` replaces minMs for the first step only (a different first wait per cause).
    void fail(uint32_t now, uint32_t firstMs = 0) { delayMs = nextDelayMs(firstMs); nextMs = now + delayMs; armed = true; }
    // Success: the next try is due at once and the steps start over.
    void ok() { delayMs = 0; armed = false; nextMs = 0; }
    // One explicit wait, the failure steps stay as they are.
    void retryIn(uint32_t now, uint32_t ms) { nextMs = now + ms; armed = true; }
    // Nothing waits any more (the failure steps stay).
    void release() { armed = false; nextMs = 0; }
    bool due(uint32_t now) const
    {
        if (!armed) return true;
        if ((int32_t)(now - nextMs) < 0) return false;
        armed = false;
        return true;
    }
};
