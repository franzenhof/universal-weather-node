#pragma once
// Overall time limit of one outgoing HTTP request (wx_upload.cpp, httpRequest() and the CWOP session). The sockets' own timeouts
// restart with every byte, so a server that trickles keeps the upload task in one request; this limit counts from the start.
// Pure decision, host-tested (test/firmware_httpdeadline.cpp); the esp_timer that applies it lives in wx_upload.cpp.
#include <stdint.h>

constexpr uint32_t HTTP_DEADLINE_MS = 20000;         // a normal request: to a complete reply; a streamed one: to the start of the reply
constexpr uint32_t HTTP_STREAM_TOTAL_MS = 60000;     // a streamed reply (update check, TTN network sensors): the whole transfer

struct HttpDeadlineStep {
    bool     abort;       // cut the connection now
    uint32_t checkInMs;   // else: look again after this long
};

// elapsedMs: since the request began. started: the reply has started (headers arrived, the stream is being read).
inline HttpDeadlineStep httpDeadlineStep(bool streamed, bool started, uint32_t elapsedMs)
{
    if (!streamed) {
        if (elapsedMs >= HTTP_DEADLINE_MS) return { true, 0 };
        return { false, HTTP_DEADLINE_MS - elapsedMs };
    }
    if (elapsedMs >= HTTP_STREAM_TOTAL_MS) return { true, 0 };
    if (!started) {
        if (elapsedMs >= HTTP_DEADLINE_MS) return { true, 0 };
        return { false, HTTP_DEADLINE_MS - elapsedMs };
    }
    return { false, HTTP_STREAM_TOTAL_MS - elapsedMs };
}
