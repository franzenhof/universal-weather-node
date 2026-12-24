// The radio plan on the device (rf_plan.h, docs/design/radio-plan.md): gathers the uses from their owners on demand.
#include "rf_plan.h"
#include "config.h"
#include "globals.h"
#include "davis_rx.h"
#include "fw_update.h"
#include "ota_upload.h"
#include "rf_probe_run.h"
#include "rf_spectrum.h"
#include "rf_sensors.h"
#include "vs_run.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>

namespace {
volatile bool     probeOn = false;
volatile uint32_t probeFrom = 0, probeTo = 0, probeId = 0;

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
RpUse        snap[RP_SNAPSHOT_MAX];
int          snapN = 0;
uint32_t     snapAt = 0;
bool         snapValid = false;

bool davis() { return rfDavisMode(gCfg.rfEn, gCfg.rfProto); }
} // namespace

int rpCollect(RpUse* out, int cap, uint32_t nowMs, uint32_t horizonMs)
{
    int n = 0;
    if (davis()) return 0;
    // LoRaWAN (fixed): the uplink that follows the 1-Wire conversion right now, or the one at the end of this base cycle
    if (gCfg.loraEn && !davisLoraPaused()) {
        uint32_t from = 0;
        bool use = false;
        if (gLoraUplinkPending) { from = (uint32_t)lastSendMs; use = true; }
        else if (gLoraUplinkNextCycle && gBaseCycleMs) {
            from = (uint32_t)lastSendMs + (uint32_t)gBaseCycleMs;
            // the cycle waits for a probe window of the one sensor probed (main.cpp): its uplink comes after it
            const uint32_t held = rfProbeCycleHeldUntil();
            if (held && (int32_t)(held - from) > 0 && (int32_t)(held - nowMs) > 0) from = held;
            use = true;
        }
        if (use && (int32_t)(from - nowMs) < (int32_t)horizonMs && (int32_t)(from + RP_LORA_HOLD_MS - nowMs) > 0)
            rpAddNearest(out, n, cap, { from, from + RP_LORA_HOLD_MS, RP_LORA, 0 }, nowMs);
    }
    rfSensorsPlanUses(out, n, cap, nowMs, horizonMs);
    vsPlanUses(out, n, cap, nowMs, horizonMs);
    if (probeOn && (int32_t)(probeTo - nowMs) > 0 && (int32_t)(probeFrom - nowMs) < (int32_t)horizonMs)
        rpAddNearest(out, n, cap, { probeFrom, probeTo, RP_PROBE, probeId }, nowMs);
    return n;
}

RpVerdict rpFree(uint8_t user, uint32_t fromMs, uint32_t toMs, uint32_t ownSensorId, bool overRx)
{
    RpVerdict v = { true, 0, 0 };
    if (fwUpdateBusy() && user != RP_RX) v = { false, RP_USER_COUNT, 0 };   // a firmware update owns the radio's time
    else {
        RpUse uses[32];
        const uint32_t now = (uint32_t)millis();
        const int n = rpCollect(uses, 32, now, (uint32_t)(toMs - now) + 1);
        v = rpCheck(uses, n, user, fromMs, toMs, ownSensorId, overRx);
    }
    rpNote(user, v);
    return v;
}

void rpProbeWindow(uint32_t fromMs, uint32_t toMs, uint32_t sensorId)
{
    probeFrom = fromMs; probeTo = toMs; probeId = sensorId;
    probeOn = true;
}

void rpProbeWindowEnd() { probeOn = false; }

RpUser rpExclusiveUser()
{
    if (rfSpectrumActive()) return RP_SCAN;
    if (rfProbeStatusNow().active) return RP_PROBE;
    return RP_USER_COUNT;
}

void rpLoop()
{
    const uint32_t now = (uint32_t)millis();
    // a browser upload whose connection died without UPLOAD_FILE_ABORTED: ota_upload.h lets it expire, the shared state follows
    if (fwUpdateKind() == FWU_WEB_UPLOAD && !otaUploadActive() && now - fwUpdateSinceMs() > 2 * OTA_IDLE_MAX_MS) fwUpdateEnd(FWU_WEB_UPLOAD);
    if (snapValid && (uint32_t)(now - snapAt) < 1000) return;
    RpUse tmp[RP_SNAPSHOT_MAX];
    const bool d = davis();
    const int n = d ? 0 : rpCollect(tmp, RP_SNAPSHOT_MAX, now, RP_SNAPSHOT_MS);
    portENTER_CRITICAL(&mux);
    for (int i = 0; i < n; i++) snap[i] = tmp[i];
    snapN = n; snapAt = now; snapValid = true;
    portEXIT_CRITICAL(&mux);
}

void rpSnapshot(RpUse* out, int& n, uint32_t& atMs)
{
    portENTER_CRITICAL(&mux);
    n = snapN;
    for (int i = 0; i < n; i++) out[i] = snap[i];
    atMs = snapAt;
    portEXIT_CRITICAL(&mux);
}
