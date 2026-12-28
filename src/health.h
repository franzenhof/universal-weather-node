#pragma once
// GET /api/health (docs/api.md#monitoring): one small answer for simple monitors (Uptime Kuma, Home Assistant's HTTP
// check, Nagios, curl in cron) that mostly look at the HTTP status. The rules, pure and host-tested (test/firmware_health.cpp):
//   measurement  DOWN: no measurement cycle for longer than max(10 min, 3 x the cycle)
//   clock        DOWN: no valid time after the first 5 minutes of uptime (HTTPS uploads need it)
//   memory       DOWN: the HTTPS memory gate (tls_gate.h) would refuse a request now; DEGRADED: it would with half the memory
//   outputs      DEGRADED: an enabled output failed HEALTH_OUT_FAILS times in a row (never DOWN: one upload is no reason to page)
//   sensors      DEGRADED: a ★ wireless sensor heard since the start is silent now (counted)
// Overall = the worst check; the web server answers 503 only for DOWN.
#include <ArduinoJson.h>
#include <stddef.h>
#include <stdint.h>
#include "out_status.h"

static_assert(OUT_COUNT <= 32, "HealthInputs::outFailing is a 32-bit mask");

enum HealthState : uint8_t { HS_UP = 0, HS_DEGRADED, HS_DOWN };

constexpr uint32_t HEALTH_MEASURE_MIN_SEC = 600;   // measurement: at least this long without a cycle before DOWN
constexpr uint32_t HEALTH_CLOCK_GRACE_SEC = 300;   // clock: no time yet is fine this long after the start
constexpr uint16_t HEALTH_OUT_FAILS       = 3;     // outputs: failures in a row before one counts as failing

struct HealthInputs {
    uint32_t uptimeSec = 0;
    uint32_t measureAgeSec = 0;   // since the last measurement cycle (since the start while there was none)
    uint32_t cycleSec = 0;        // the measurement cycle
    bool     clockValid = false;
    size_t   heapFree = 0, heapLargest = 0, psramLargest = 0;   // internal RAM free / largest block, PSRAM largest block (0 = none)
    uint32_t outFailing = 0;      // bit (1 << OutId): enabled and failing (healthOutFailing())
    uint16_t sensorsStale = 0;    // ★ wireless sensors heard since the start, silent now
};

struct HealthResult {
    HealthState overall = HS_UP, measurement = HS_UP, clock = HS_UP, memory = HS_UP, outputs = HS_UP, sensors = HS_UP;
};

inline bool healthOutFailing(const OutStatus& s) { return s.fails >= HEALTH_OUT_FAILS; }
HealthResult healthEvaluate(const HealthInputs& in);
const char* healthStateName(HealthState s);   // "UP", "DEGRADED", "DOWN"
// {"apiVersion", "status", "uptimeSec", "version", "checks": {...}} (docs/api/openapi.yaml #/components/schemas/Health)
void healthJson(JsonDocument& doc, const HealthInputs& in, const HealthResult& r, const char* version);
