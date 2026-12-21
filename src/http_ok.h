#pragma once
// Small HTTP client helpers shared by the outputs (host-testable, no Arduino).
#include <string.h>

// A 2xx reply: the request was accepted.
inline bool httpOk(int code) { return code >= 200 && code < 300; }

// The URL uses TLS: the one place that decides "https" for the TLS gate and the clients.
inline bool urlIsHttps(const char* url) { return url && !strncmp(url, "https://", 8); }
