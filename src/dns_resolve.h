#pragma once
// Host name lookup with a time limit of our own. On Arduino-ESP32 3.x every client resolves its host with a blocking
// getaddrinfo() that has no timeout: only lwIP's own retries end it, and no socket exists yet that a deadline could cut
// (http_deadline.h). dnsResolve() asks lwIP asynchronously and waits at most timeoutMs. The answer lands in lwIP's DNS
// cache, so a client that connects by name right after (TLS: certificate name, SNI) finds it there at once. Device only.
#include <IPAddress.h>
#include <stdint.h>

constexpr uint32_t DNS_TIMEOUT_MS = 5000;   // like the connect timeout; a normal answer takes well under 100 ms, lwIP resends after 1 s

// true: out = the IPv4 address (also for an address literal, which needs no lookup). false: not found, no answer within
// timeoutMs, or all lookup slots busy.
bool dnsResolve(const char* host, IPAddress& out, uint32_t timeoutMs = DNS_TIMEOUT_MS);
