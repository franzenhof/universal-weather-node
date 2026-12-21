#pragma once
// The pure part of the restart request (system_restart.h): the one pending request,
// its reason, when it is due and what it waits for. No hardware, host-tested
// (test/firmware_restart.cpp); restart_request.cpp holds it under a mutex.
#include <stdint.h>
#include <string.h>

// A deadline "delayMs from now"; 0 is never returned, so 0 can mean "none" where a caller wants that.
inline uint32_t uwnDeadline(uint32_t nowMs, uint32_t delayMs)
{
    const uint32_t at = nowMs + delayMs;
    return at ? at : 1;
}
// The deadline has passed (wrap-safe for spans under ~24 days).
inline bool uwnDue(uint32_t nowMs, uint32_t atMs) { return (int32_t)(nowMs - atMs) >= 0; }

// How long a due restart waits for an open settings / data write before it goes anyway (the Wi-Fi change
// test is waited for as long as it runs: it ends by itself, ~1 min).
static const uint32_t RESTART_WRITE_WAIT_MS = 5000;

struct RestartRequestState {
    bool     pending = false;
    bool     keepLoraSession = true;
    uint32_t dueMs = 0;
    bool     waiting = false;       // due, held back by a write or the Wi-Fi test
    uint32_t waitSinceMs = 0;
    char     reason[48] = "";
};

// The latest request wins: its reason, its due time, its LoRa choice (never a reason of an earlier request).
inline void restartStateSet(RestartRequestState& s, const char* reason, uint32_t nowMs, uint32_t delayMs, bool keepLoraSession)
{
    s.pending = true;
    s.keepLoraSession = keepLoraSession;
    s.dueMs = nowMs + delayMs;
    s.waiting = false;
    strncpy(s.reason, reason ? reason : "", sizeof(s.reason) - 1);
    s.reason[sizeof(s.reason) - 1] = '\0';
}

enum RestartStep : uint8_t {
    RESTART_IDLE,          // nothing pending, or not due yet
    RESTART_HOLD,          // due, waiting for a write / the Wi-Fi test
    RESTART_GO,            // restart now
    RESTART_GO_GAVE_UP,    // restart now although a write is still open (waited RESTART_WRITE_WAIT_MS): log it
};

// One look from the loop. writesOpen: a StorageWrite is open; wifiBusy: a Wi-Fi change is requested / tested.
inline RestartStep restartStateStep(RestartRequestState& s, uint32_t nowMs, bool writesOpen, bool wifiBusy)
{
    if (!s.pending || !uwnDue(nowMs, s.dueMs)) return RESTART_IDLE;
    if (wifiBusy) { s.waiting = false; return RESTART_HOLD; }   // as long as the test runs; the write wait starts after it
    if (!writesOpen) return RESTART_GO;
    if (!s.waiting) { s.waiting = true; s.waitSinceMs = nowMs; return RESTART_HOLD; }
    return (nowMs - s.waitSinceMs) >= RESTART_WRITE_WAIT_MS ? RESTART_GO_GAVE_UP : RESTART_HOLD;
}
