// /api/health rules (src/health.cpp): each check, the worst-of, and the JSON.
#include "Arduino.h"
#include "health.h"
#include "tls_gate.h"
#include <cassert>
#include <string>

uint32_t tlsClockMs() { return 0; }
void tlsMarkExpired() {}

static HealthInputs good()
{
    HealthInputs in;
    in.uptimeSec = 3600;
    in.measureAgeSec = 20;
    in.cycleSec = 30;
    in.clockValid = true;
    in.heapFree = 110 * 1024;
    in.heapLargest = 64 * 1024;
    in.psramLargest = 1800 * 1024;
    return in;
}

int main()
{
    HealthResult r = healthEvaluate(good());
    assert(r.overall == HS_UP && r.measurement == HS_UP && r.clock == HS_UP && r.memory == HS_UP && r.outputs == HS_UP && r.sensors == HS_UP);

    // measurement: max(10 min, 3 x the cycle)
    HealthInputs in = good();
    in.measureAgeSec = HEALTH_MEASURE_MIN_SEC;
    assert(healthEvaluate(in).measurement == HS_UP);
    in.measureAgeSec = HEALTH_MEASURE_MIN_SEC + 1;
    assert(healthEvaluate(in).measurement == HS_DOWN && healthEvaluate(in).overall == HS_DOWN);
    in.cycleSec = 900;   // a long cycle (low power): 45 min
    in.measureAgeSec = 2700;
    assert(healthEvaluate(in).measurement == HS_UP);
    in.measureAgeSec = 2701;
    assert(healthEvaluate(in).measurement == HS_DOWN);

    // clock: no time is fine for the first 5 minutes
    in = good();
    in.clockValid = false;
    in.uptimeSec = HEALTH_CLOCK_GRACE_SEC;
    assert(healthEvaluate(in).clock == HS_UP);
    in.uptimeSec = HEALTH_CLOCK_GRACE_SEC + 1;
    assert(healthEvaluate(in).clock == HS_DOWN && healthEvaluate(in).overall == HS_DOWN);

    // memory: the HTTPS gate now (DOWN) and with half the memory (DEGRADED); with PSRAM the internal free heap counts
    in = good();
    in.heapFree = TLS_MIN_FREE_PSRAM - 1;
    assert(healthEvaluate(in).memory == HS_DOWN && healthEvaluate(in).overall == HS_DOWN);
    in.heapFree = 2 * TLS_MIN_FREE_PSRAM - 2;
    assert(healthEvaluate(in).memory == HS_DEGRADED && healthEvaluate(in).overall == HS_DEGRADED);
    in.heapFree = 2 * TLS_MIN_FREE_PSRAM;
    assert(healthEvaluate(in).memory == HS_UP);
    in = good();   // without PSRAM: the largest block too
    in.psramLargest = 0;
    in.heapFree = 200 * 1024;
    in.heapLargest = TLS_MIN_LARGEST - 1;
    assert(healthEvaluate(in).memory == HS_DOWN);
    in.heapLargest = 2 * TLS_MIN_LARGEST - 2;
    assert(healthEvaluate(in).memory == HS_DEGRADED);
    in.heapLargest = 2 * TLS_MIN_LARGEST;
    assert(healthEvaluate(in).memory == HS_UP);

    // outputs: failing ones degrade, never DOWN
    OutStatus os;
    for (int i = 0; i < HEALTH_OUT_FAILS - 1; i++) outStatusFail(os, 1000, -1, "refused");
    assert(!healthOutFailing(os));
    outStatusFail(os, 2000, -1, "refused");
    assert(healthOutFailing(os));
    outStatusOk(os, 3000);
    assert(!healthOutFailing(os));
    in = good();
    in.outFailing = (1UL << OUT_MQTT) | (1UL << (OUT_WX_FIRST + 1));
    r = healthEvaluate(in);
    assert(r.outputs == HS_DEGRADED && r.overall == HS_DEGRADED);

    // sensors: a silent ★ sensor degrades
    in.sensorsStale = 2;
    r = healthEvaluate(in);
    assert(r.sensors == HS_DEGRADED && r.overall == HS_DEGRADED);
    // worst of: one DOWN check wins over DEGRADED ones
    in.clockValid = false;
    r = healthEvaluate(in);
    assert(r.overall == HS_DOWN && r.outputs == HS_DEGRADED);

    // JSON
    JsonDocument doc;
    healthJson(doc, in, r, "4.2.4");
    assert(std::string(doc["status"] | "") == "DOWN" && std::string(doc["version"] | "") == "4.2.4");
    assert(doc["uptimeSec"] == 3600 && doc["apiVersion"] == 1);
    assert(std::string(doc["checks"]["clock"]["status"] | "") == "DOWN");
    assert(doc["checks"]["measurement"]["ageSec"] == 20);
    assert(doc["checks"]["memory"]["largestBlock"] == 64 * 1024);
    assert(doc["checks"]["outputs"]["failing"].size() == 2);
    assert(std::string(doc["checks"]["outputs"]["failing"][0] | "") == "mqtt");
    assert(std::string(doc["checks"]["outputs"]["failing"][1] | "") == "wunderground");
    assert(std::string(doc["checks"]["sensors"]["status"] | "") == "DEGRADED" && doc["checks"]["sensors"]["stale"] == 2);
    healthJson(doc, good(), healthEvaluate(good()), "4.2.4");
    assert(std::string(doc["status"] | "") == "UP" && doc["checks"]["outputs"]["failing"].isNull());
    puts("health ok");
    return 0;
}
