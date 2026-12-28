#include "health.h"
#include "api_info.h"   // API_VERSION
#include "tls_gate.h"

HealthResult healthEvaluate(const HealthInputs& in)
{
    HealthResult r;
    const uint32_t cycles3 = 3 * in.cycleSec;
    r.measurement = in.measureAgeSec > (cycles3 > HEALTH_MEASURE_MIN_SEC ? cycles3 : HEALTH_MEASURE_MIN_SEC) ? HS_DOWN : HS_UP;
    r.clock = !in.clockValid && in.uptimeSec > HEALTH_CLOCK_GRACE_SEC ? HS_DOWN : HS_UP;
    if (tlsDecide(in.heapFree, in.heapLargest, in.psramLargest, false) != TLS_GO) r.memory = HS_DOWN;
    else if (tlsDecide(in.heapFree / 2, in.heapLargest / 2, in.psramLargest / 2, false) != TLS_GO) r.memory = HS_DEGRADED;
    r.outputs = in.outFailing ? HS_DEGRADED : HS_UP;
    r.sensors = in.sensorsStale ? HS_DEGRADED : HS_UP;
    for (HealthState s : { r.measurement, r.clock, r.memory, r.outputs, r.sensors })
        if (s > r.overall) r.overall = s;
    return r;
}

const char* healthStateName(HealthState s) { return s == HS_DOWN ? "DOWN" : s == HS_DEGRADED ? "DEGRADED" : "UP"; }

void healthJson(JsonDocument& doc, const HealthInputs& in, const HealthResult& r, const char* version)
{
    doc.clear();
    doc["apiVersion"] = API_VERSION;
    doc["status"] = healthStateName(r.overall);
    doc["uptimeSec"] = in.uptimeSec;
    doc["version"] = version;
    JsonObject c = doc["checks"].to<JsonObject>();
    JsonObject m = c["measurement"].to<JsonObject>();
    m["status"] = healthStateName(r.measurement);
    m["ageSec"] = in.measureAgeSec;
    c["clock"]["status"] = healthStateName(r.clock);
    JsonObject mem = c["memory"].to<JsonObject>();
    mem["status"] = healthStateName(r.memory);
    mem["heapFree"] = (unsigned long)in.heapFree;
    mem["largestBlock"] = (unsigned long)in.heapLargest;
    JsonObject o = c["outputs"].to<JsonObject>();
    o["status"] = healthStateName(r.outputs);
    if (in.outFailing) {
        JsonArray f = o["failing"].to<JsonArray>();
        for (uint8_t i = 0; i < OUT_COUNT; i++) if (in.outFailing & (1UL << i)) f.add(outStatusKey(i));
    }
    JsonObject s = c["sensors"].to<JsonObject>();
    s["status"] = healthStateName(r.sensors);
    s["stale"] = in.sensorsStale;
}
