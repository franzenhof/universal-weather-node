#include "rf_probe_run.h"
#include "rf_band.h"
#include "rf_sensors.h"
#include "rf_table.h"
#include "rf_schedule.h"
#include "rf_plan.h"
#include "rf_spectrum.h"
#include "rf_iq_run.h"
#include "config.h"
#include <VevorDecoder.h>
#include <WeatherSensor.h>
#include "fw_update.h"
#include "heltec_board.h"
#include "globals.h"
#include "psram.h"
#include "serial_log.h"
#include "time_sync.h"
#include <Arduino.h>
#include <FineOffsetDecoder.h>
#include <ItPlusDecoder.h>
#include <freertos/FreeRTOS.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#if defined(__has_include)
#if __has_include("generated_version.h")
#include "generated_version.h"
#endif
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

static_assert(RF_PROBE_VEVOR_FRAME_BYTES == VEVOR_FRAME_LEN && RF_PROBE_VEVOR_BPS == (uint32_t)(VEVOR_BITRATE_KBPS * 1000 + 0.5f), "the probe's VEVOR airtime uses the decoder's frame");
static_assert(RF_PROBE_BRESSER_FRAME_BYTES <= MSG_BUF_SIZE, "the probe's Bresser frame is at most what the library reads");
static_assert(RF_PROBE_ITPLUS_FRAME_BYTES == ITPLUS_FRAME_LEN, "the probe's IT+ airtime assumes the decoder's frame length");

namespace {
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
RfProbeSensor* sens = nullptr;        // RF_PROBE_MAX_SENSORS entries, PSRAM, allocated once by rfProbeStart()
const char*    models[RF_PROBE_MAX_SENSORS];
int            count = 0;
bool           haveData = false;
bool           active = false;
bool           startRequested = false, stopRequested = false;
uint32_t       durationMs = 0, startMs = 0, filterId = 0;
uint32_t       nextWs = 0, nextWe = 0;   // loop task: the next window still to open (one sensor probed), nextWe 0 = none
uint32_t       heldWe = 0;               // the window the measuring cycle was last held for (logged once)
volatile uint32_t heldUntil = 0;         // end of the window the measuring cycle waits for now, 0 = none (radio plan)
int64_t        startEpoch = 0;
int            band = RF_BAND_EU868;
char           stopReason[40] = "";

constexpr int      PROBE_TURNS = 3;          // of 3 consecutive packets: 2 probed, 1 received normally (which confirms the empty ones)

// Loop task only: scheduling state per sensor (not shown).
struct Rt {
    uint32_t lastSched = 0;      // r.schedMs when last looked at
    uint32_t anchorMs = 0;       // end of the last burst seen in a probe window (0 = none): prediction base, newer than schedMs
    uint32_t lastWindowEnd = 0;
    uint32_t normalDue = 0;      // predicted time of the normal turn being waited for (0 = none)
    uint8_t  probedRun = 0;      // probed windows since the last normally received packet
    uint8_t  missedNormal = 0;   // normal turns without a packet
    uint8_t  proto = 0;          // RF_PROTO_* of the sensor (airtime)
    uint32_t windowDue = 0;      // predicted packet time of the window being measured (diagnosis)
    bool     paused = false;     // not received normally: probing waits until it is again
    uint32_t lateDue = 0;        // predicted packet whose window was left out (logged once)
    uint32_t measuredDue = 0;    // predicted packet of the last window measured
    uint32_t blockedDue = 0;     // predicted packet whose window waited for another radio user
    // Windows measured but not recorded yet, oldest first: an empty one waits for the next normal packet to confirm the
    // sensor sent in it (rfProbeEmptyConfirmed); a window after it waits behind it, so the results land in plan order.
    struct Pend {
        RfProbePos pos;
        bool       empty = false;      // "no energy": needs the confirmation
        uint8_t    flag = 0;           // otherwise the window's result
        int16_t    rssi = 0, noise = 0;
        uint32_t   due = 0, early = 0, late = 0, period = 0;
    };
    Pend     pend[PROBE_TURNS - 1];
    uint8_t  npend = 0;
    uint16_t emptyConfirmed = 0, emptyRejected = 0;   // diagnosis (debug log)
    uint8_t  longHits = 0;       // invalid windows with only far too long bursts (rfProbeBurstTooLong)
    bool     longWarned = false; // ... logged once per run
    bool     longStrong = false; // ... and the sensor was received very strongly (else: probably another transmitter)
    int8_t   bypass = -1;        // LNA bypassed for this sensor's windows (rfProbeWantsBypass): -1 not decided yet, 0 / 1
};
Rt rt[RF_PROBE_MAX_SENSORS];
uint32_t lastScanMs = 0;
uint32_t lastWindowEndMs = 0;    // end of the last probe window of any sensor (0 = none)

constexpr uint32_t SCAN_MS = 5000;           // new sensors are looked for this often
constexpr uint32_t PAUSE_AFTER_MISSED = 3;

// The probe's centre for a sensor: its family's receive frequency (VEVOR EU 868.15 MHz, Bresser 868.3 MHz as the
// library receives it, Fine Offset / IT+ 868.35 MHz), +-250 kHz around it
float centerFor(uint8_t proto)
{
    if (proto == RF_PROTO_VEVOR) return rfBandVevorFreqMhz(band);
    if (proto == RF_PROTO_BRESSER) return RF_PROBE_BRESSER_MHZ;
    return rfBandFoFreqMhz(band);
}

void dbg(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void dbg(const char* fmt, ...)
{
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    dbgSerial.printf("RF probe: %s\n", b);
}

void resultLog(const RfProbeSensor& s)
{
    char line[160];
    rfProbeResultText(s, s.centerMhz, line, sizeof line);
    dbg("ID %08lX %s", (unsigned long)s.id, line);
}

bool isItPlus(uint8_t proto) { return proto == RF_PROTO_ITPLUS17 || proto == RF_PROTO_ITPLUS9; }

int8_t*      traceBuf = nullptr;   // diagnosis: RSSI course of the last window (PSRAM, RF_PROBE_TRACE_BINS)
RfProbeTraceMeta traceMeta;

bool eligible(const RfSensorReading& r) { return rfProbeSensorFits(r, band) && rfSensorsProbeIdAllowed(r.id) && (!filterId || r.id == filterId); }

// Called under no lock, loop task: add sensors learned later while there is room.
void scan()
{
    rfForEach([&](int, const RfSensorReading& r) {
        if (count >= RF_PROBE_MAX_SENSORS) return false;
        if (!eligible(r)) return true;
        for (int i = 0; i < count; i++) if (sens[i].id == r.id) return true;
        portENTER_CRITICAL(&mux);
        rfProbeInit(sens[count], r.id);
        sens[count].centerMhz = centerFor(r.proto);
        models[count] = r.model ? r.model : rfProtoName(r.proto);   // IT+ has no model name: "IT+ 17.241 kbit/s" as in the sensor table
        rt[count] = Rt();
        rt[count].proto = r.proto;
        count++;
        portEXIT_CRITICAL(&mux);
        return true;
    });
}

void finishRun(const char* reason)
{
    portENTER_CRITICAL(&mux);
    active = false;
    strlcpy(stopReason, reason, sizeof stopReason);
    portEXIT_CRITICAL(&mux);
    dbg("%s", reason);
}

bool allDone()
{
    for (int i = 0; i < count; i++) if (sens[i].stage == RF_PS_COARSE || sens[i].stage == RF_PS_FINE) return false;
    return count > 0;
}

void measure(int i, uint32_t windowEnd, uint32_t periodMs)
{
    RfProbeSensor& s = sens[i];
    Rt& t = rt[i];
    int16_t off2 = 0;
    RfProbePos pos;
    if (!rfProbeOffsetAt(s, t.npend, pos, off2)) return;
    const float mhz = s.centerMhz + off2 / 2000.0f;
    RfBurstDetector det;
    if (!traceBuf) traceBuf = static_cast<int8_t*>(bigAlloc(RF_PROBE_TRACE_BINS));
    if (traceBuf) det.setTrace(traceBuf, RF_PROBE_TRACE_BINS, RF_PROBE_TRACE_BIN_US);
    const uint8_t pr = rt[i].proto;
    const uint32_t airUs = pr == RF_PROTO_ITPLUS17 ? rfProbeItPlusAirtimeUs(true) : pr == RF_PROTO_ITPLUS9 ? rfProbeItPlusAirtimeUs(false)
                         : pr == RF_PROTO_VEVOR ? rfProbeVevorAirtimeUs() : pr == RF_PROTO_BRESSER ? rfProbeBresserAirtimeUs()
                         : rfProbeAirtimeUs(rfProbeFrameBytes(s.id));
    det.begin(airUs);
    if (t.bypass < 0) {   // once per sensor and run, before its first window: all its windows compare alike
        RfSensorReading r;
        const int dbm = rfReadById(s.id, r) ? (int)lroundf(r.rssi) : 0;
        t.bypass = rfProbeWantsBypass(dbm) && gBoard.fem == FEM_KCT8103L;
        if (rfProbeWantsBypass(dbm))
            dbg(t.bypass ? "ID %08lX: received at %d dBm - probed with the LNA bypassed (about 23 dB less gain; its dBm values are that much lower)"
                         : "ID %08lX: received at %d dBm - very strong, but this V4 (GC1109 front end) cannot bypass its LNA",
                (unsigned long)s.id, dbm);
    }
    const uint32_t m0 = (uint32_t)millis(), u0 = (uint32_t)micros();
    rfSensorsProbeWindow(mhz, windowEnd, det, t.bypass == 1);
    const RfBurstResult res = det.finish();
    const bool wasOpen = s.stage == RF_PS_COARSE || s.stage == RF_PS_FINE;
    const int noise = (int)lroundf(res.noise);
    char what[192];
    uint8_t flag = RF_PF_INVALID;
    int rssi = 0;
    if (res.verdict == RF_BV_ONE) {
        flag = RF_PF_SIGNAL;
        rssi = (int)lroundf(res.maxRssi);
        char rep[32] = "";
        if (res.repeatUs) snprintf(rep, sizeof rep, ", repeat after %.0f ms", res.repeatUs / 1000.0f);
        snprintf(what, sizeof what, "max %d dBm (noise %d / p99 %d, thr %d, burst %.1f ms%s, %lu samples)", rssi, noise, (int)res.p99, (int)res.thr,
                 res.lengthUs / 1000.0f, rep, (unsigned long)res.samples);
        rt[i].anchorMs = m0 + (det.firstUs() - u0 + res.startUs + res.lengthUs) / 1000;   // where the sensor really sent: the next prediction starts here
    } else if (res.verdict == RF_BV_NONE) {
        flag = RF_PF_NO_ENERGY;
        rssi = noise;
        snprintf(what, sizeof what, "no energy (noise %d / p99 %d, thr %d, longest run %.1f ms, %lu samples)", noise, (int)res.p99, (int)res.thr,
                 res.longestUs / 1000.0f, (unsigned long)res.samples);
    } else {
        snprintf(what, sizeof what, "invalid (%u burst%s, %u of the right length; noise %d / p99 %d, thr %d, longest %.1f ms, %lu samples)",
                 (unsigned)res.bursts, res.bursts == 1 ? "" : "s", (unsigned)res.accepted, noise, (int)res.p99, (int)res.thr,
                 res.longestUs / 1000.0f, (unsigned long)res.samples);
    }
    if (flag == RF_PF_INVALID && rfProbeBurstTooLong(res.accepted, res.longestUs, airUs) && !t.longWarned &&
        ++t.longHits >= RF_PROBE_LONG_HITS) {
        t.longWarned = true;
        RfSensorReading r;
        const int sensorDbm = rfReadById(s.id, r) ? (int)lroundf(r.rssi) : 0;
        t.longStrong = sensorDbm && sensorDbm >= RF_PROBE_STRONG_DBM;
        if (t.longStrong)
            dbg("ID %08lX: the windows see a signal of %.0f ms where the packet takes %.0f ms - the sensor is received very strongly "
                "(%d dBm) and heard far beside its frequency; place it a few metres away from the node and start the probe again",
                (unsigned long)s.id, res.longestUs / 1000.0f, airUs / 1000.0f, sensorDbm);
        else
            dbg("ID %08lX: the windows see a signal of %.0f ms where the packet takes %.0f ms - probably another transmitter "
                "sending at the same time; these windows are measured again",
                (unsigned long)s.id, res.longestUs / 1000.0f, airUs / 1000.0f);
    }
    // an empty window is only recorded once the next normal packet shows the sensor sent in it (see resolvePending);
    // any window after an open one waits behind it
    const int32_t lead = (int32_t)(t.windowDue - m0);   // how long before the predicted packet the window started
    const bool defer = flag == RF_PF_NO_ENERGY || t.npend > 0;
    if (defer && t.npend < PROBE_TURNS - 1) {
        Rt::Pend& p = t.pend[t.npend++];
        p.pos = pos;
        p.empty = flag == RF_PF_NO_ENERGY;
        p.flag = flag;
        p.rssi = (int16_t)rssi;
        p.noise = (int16_t)noise;
        p.due = t.windowDue;
        // the span really listened to: from the window's start (m0, maybe later than planned) to its end
        const int32_t late = (int32_t)(windowEnd - t.windowDue);
        p.early = lead > 0 ? (uint32_t)lead : 0;
        p.late = late > 0 ? (uint32_t)late : 0;
        p.period = periodMs;
    }
    portENTER_CRITICAL(&mux);
    if (!defer) rfProbeRecordAt(s, pos, flag, rssi, noise);
    if (traceBuf) {   // diagnosis: this window's RSSI course (GET /api/rf/probe?trace=1)
        traceMeta.id = s.id; traceMeta.mhz = mhz; traceMeta.flag = flag;
        traceMeta.noise = res.noise; traceMeta.thr = res.thr; traceMeta.p99 = res.p99;
        traceMeta.samples = res.samples; traceMeta.airUs = airUs;
        traceMeta.dueUs = (int32_t)((rt[i].windowDue - m0) * 1000UL) - (int32_t)(det.firstUs() - u0);   // predicted packet, from the first sample
        traceMeta.startUs = res.startUs; traceMeta.lengthUs = res.lengthUs; traceMeta.bursts = res.bursts; traceMeta.accepted = res.accepted;
        traceMeta.valid = true;
    }
    portEXIT_CRITICAL(&mux);
    dbg("ID %08lX %.3f MHz %s, started %ld ms before the packet%s", (unsigned long)s.id, mhz, what, (long)lead,
        defer ? " - waits for the next packet" : "");
    if (wasOpen && (s.stage == RF_PS_DONE || s.stage == RF_PS_FAILED)) resultLog(s);
    else if (wasOpen && s.stage == RF_PS_FINE && s.next == RF_PROBE_COARSE_N)
        dbg("ID %08lX coarse pass done, %u peak%s", (unsigned long)s.id, (unsigned)s.peaks, s.peaks == 1 ? "" : "s");
}

// The windows of sensor i waiting for the next packet received normally at arrivalMs, oldest first: an empty one is
// confirmed (recorded as "no energy") when that packet lies on its send raster, else recorded invalid (measured again);
// the others keep their result. A result whose position is no longer next (an earlier one is measured again) is
// dropped. arrivalMs 0 = no packet came (paused).
void resolvePending(int i, uint32_t arrivalMs)
{
    Rt& t = rt[i];
    const uint8_t n = t.npend;
    t.npend = 0;
    for (uint8_t q = 0; q < n; q++) {
        const Rt::Pend& p = t.pend[q];
        const bool ok = !p.empty || (arrivalMs && rfProbeEmptyConfirmed(p.due, arrivalMs, p.period, p.early, p.late));
        const uint8_t flag = p.empty ? (ok ? RF_PF_NO_ENERGY : RF_PF_INVALID) : p.flag;
        portENTER_CRITICAL(&mux);
        RfProbeSensor& s = sens[i];
        const bool wasOpen = s.stage == RF_PS_COARSE || s.stage == RF_PS_FINE;
        const bool kept = rfProbeRecordAt(s, p.pos, flag, p.empty ? p.noise : p.rssi, p.noise);
        portEXIT_CRITICAL(&mux);
        if (p.empty) { if (ok) t.emptyConfirmed++; else t.emptyRejected++; }
        if (p.empty)
            dbg("ID %08lX empty window %s (next packet %ld ms after the predicted one)%s", (unsigned long)s.id,
                ok ? "confirmed" : "not confirmed, measured again", arrivalMs ? (long)(int32_t)(arrivalMs - p.due) : -1L,
                kept ? "" : " - dropped, an earlier offset is measured again");
        else if (!kept)
            dbg("ID %08lX window dropped, an earlier offset is measured again", (unsigned long)s.id);
        if (wasOpen && (s.stage == RF_PS_DONE || s.stage == RF_PS_FAILED)) resultLog(s);
        else if (wasOpen && s.stage == RF_PS_FINE && s.next == RF_PROBE_COARSE_N)
            dbg("ID %08lX coarse pass done, %u peak%s", (unsigned long)s.id, (unsigned)s.peaks, s.peaks == 1 ? "" : "s");
    }
}

// Why a window was left out: the radio plan held it back, or the loop task came too late - within RP_LORA_HOLD_MS after
// the measuring cycle started (sensors, outputs, a LoRaWAN uplink with its receive windows: it keeps the loop task), or
// with other work.
const char* lateReason(const Rt& t, uint32_t ws, uint32_t due)
{
    if (t.blockedDue == due) return "waited for another radio user";
    const uint32_t now = (uint32_t)millis(), cyc = (uint32_t)lastSendMs;
    if ((int32_t)(now - cyc) >= 0 && (int32_t)(cyc + RP_LORA_HOLD_MS - ws) > 0)
        return gCfg.loraEn ? "the measuring cycle / LoRaWAN uplink kept the node busy" : "the measuring cycle kept the node busy";
    return "the node was busy elsewhere";
}

// The time (millis()) a sensor's next packet is expected at, from the newer of
// the last normally received packet and the last burst seen; false = not predicted.
bool predictedDue(const RfSensorReading& r, const Rt& t, uint32_t now, uint32_t& due, uint32_t& k)
{
    uint32_t base = r.schedMs;
    if (t.anchorMs && (int32_t)(t.anchorMs - base) > 0) base = t.anchorMs;
    const uint32_t age = now - base;
    k = age > RF_SCHED_LATE_MS ? (age - RF_SCHED_LATE_MS + r.periodMs - 1) / r.periodMs : 1;
    if (!k) k = 1;
    if (k > RF_SCHED_MAX_MISSED) return false;
    due = base + k * r.periodMs;
    return true;
}
} // namespace

// Fine Offset and VEVOR anywhere the probe runs; IT+ (both bit rates) and Bresser in the EU band only.
bool rfProbeSensorFits(const RfSensorReading& r, int bandNow)
{
    // no ID-list check here: the web task calls this too, and the hidden / "mine" lists belong to the loop task
    // (rejected sensors are not in the table anyway; eligible() checks again in the loop task)
    const bool eu = bandNow == RF_BAND_EU868;
    return (r.proto == RF_PROTO_FINEOFFSET || r.proto == RF_PROTO_VEVOR || ((isItPlus(r.proto) || r.proto == RF_PROTO_BRESSER) && eu)) && r.periodMs;
}

RfProbeStart rfProbeStart(uint32_t durationMin, uint32_t id)
{
    if (durationMin < RF_PROBE_MIN_MIN || durationMin > RF_PROBE_MAX_MIN) return RF_PROBE_E_MINUTES;
    if (!gCfg.rfEn) return RF_PROBE_E_OFF;
    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) return RF_PROBE_E_DAVIS;
    if (gCfg.rfBand != RF_BAND_EU868 && !rfBandUs(gCfg.rfBand)) return RF_PROBE_E_BAND;
    const int probeable = RF_PROTO_FINEOFFSET | RF_PROTO_VEVOR | (gCfg.rfBand == RF_BAND_EU868 ? RF_PROTO_ITPLUS17 | RF_PROTO_ITPLUS9 | RF_PROTO_BRESSER : 0);
    if (!(rfProtoSetFor(rfBandProto(gCfg.rfBand, gCfg.rfProto)) & rfBandProtos(gCfg.rfBand) & probeable)) return RF_PROBE_E_PROTO;
    if (rfIqActive()) return RF_PROBE_E_IQ;
    if (rpExclusiveUser() == RP_SCAN) return RF_PROBE_E_SPECTRUM;
    if (fwUpdateBusy()) return RF_PROBE_E_UPLOAD;
    if (!sens) {
        sens = static_cast<RfProbeSensor*>(bigAlloc(sizeof(RfProbeSensor) * RF_PROBE_MAX_SENSORS));
        if (!sens) return RF_PROBE_E_MEMORY;
    }
    portENTER_CRITICAL(&mux);
    startRequested = true;
    stopRequested = false;
    durationMs = durationMin * 60000UL;
    filterId = id;
    portEXIT_CRITICAL(&mux);
    return RF_PROBE_STARTED;
}

void rfProbeStop()
{
    portENTER_CRITICAL(&mux);
    stopRequested = true;
    startRequested = false;
    portEXIT_CRITICAL(&mux);
}

void rfProbeLoop()
{
    const uint32_t now = (uint32_t)millis();
    bool doStart, doStop;
    portENTER_CRITICAL(&mux);
    doStart = startRequested; startRequested = false;
    doStop = stopRequested;  stopRequested = false;
    portEXIT_CRITICAL(&mux);
    nextWe = 0;
    // one start lock for probe and spectrum (rpMayStartExclusive): a request that lost the race is dropped
    if (doStart && sens && rpMayStartExclusive(RP_PROBE, rpExclusiveUser(), rfSpectrumActive())) {
        portENTER_CRITICAL(&mux);
        count = 0;
        haveData = true;
        active = true;
        stopReason[0] = '\0';
        startMs = now;
        band = gCfg.rfBand;
        int64_t e = 0;
        startEpoch = epochNow(e) ? e : 0;
        portEXIT_CRITICAL(&mux);
        lastScanMs = now - SCAN_MS;
        lastWindowEndMs = 0;
        dbg("started, %u min%s", (unsigned)(durationMs / 60000UL), filterId ? " (one sensor)" : "");
        return;
    }
    if (!active) return;
    if (doStop) { finishRun("stopped by the user"); return; }
    if ((uint32_t)(now - startMs) >= durationMs) { finishRun("time is up"); return; }
    if (!rfSensorsProbePossible()) {
        if (rfDavisMode(gCfg.rfEn, gCfg.rfProto) || !gCfg.rfEn || gCfg.rfBand != band) finishRun("reception settings changed");
        return;   // otherwise: receiver restarting, try again next loop
    }
    if ((uint32_t)(now - lastScanMs) >= SCAN_MS) { lastScanMs = now; scan(); }
    if (allDone()) { finishRun("every sensor is done"); return; }

    // The probe window that is due first (a window that was started late is shorter).
    int pick = -1;
    uint32_t pickEnd = 0;
    for (int i = 0; i < count; i++) {
        RfProbeSensor& s = sens[i];
        if (s.stage != RF_PS_COARSE && s.stage != RF_PS_FINE) continue;
        RfSensorReading r;
        if (!rfReadById(s.id, r) || !r.periodMs) continue;
        Rt& t = rt[i];
        if (r.schedMs != t.lastSched) {   // a packet arrived normally
            t.lastSched = (uint32_t)r.schedMs;
            // right after a probe window it is the sensor's repeat of that transmission, not the normal turn
            const bool repeat = t.lastWindowEnd && (int32_t)((uint32_t)r.schedMs - t.lastWindowEnd) < (int32_t)RF_SCHED_MIN_GAP_MS;
            if (!repeat) {
                resolvePending(i, (uint32_t)r.schedMs);
                if (t.probedRun >= PROBE_TURNS - 1) t.probedRun = 0;
                t.missedNormal = 0;
                t.paused = false;
                t.normalDue = 0;
                if (t.anchorMs && (int32_t)(t.anchorMs - (uint32_t)r.schedMs) < 0) t.anchorMs = 0;
            }
        }
        if (t.normalDue && (int32_t)(now - t.normalDue) > (int32_t)RF_SCHED_LATE_MS) {   // the normal turn passed without a packet
            t.normalDue = 0;
            if (++t.missedNormal >= PAUSE_AFTER_MISSED && !t.paused) { t.paused = true; resolvePending(i, 0); dbg("ID %08lX not received normally, probing paused", (unsigned long)s.id); }
        }
        if (t.paused) continue;
        uint32_t due, k;
        if (!predictedDue(r, t, now, due, k)) continue;
        if (t.probedRun >= PROBE_TURNS - 1) {   // normal turn: only watched
            if (!t.normalDue) t.normalDue = due;
            continue;
        }
        // the packet right after a real arrival (received normally or a burst found in a window), and for Fine Offset the
        // one after an empty window still waiting (its normal turn then confirms both): further ahead the interval's error
        // adds up. IT+ only one at a time: an ID shared by two neighbours' sensors, ~5 ms packets, irregular senders.
        const uint8_t maxOpen = isItPlus(t.proto) ? 1 : PROBE_TURNS - 1;
        if (t.npend >= maxOpen) continue;
        if (k > 1u + t.npend) continue;
        {   // at the end of a pass the next pass's plan is not known yet: its windows wait for the open ones
            RfProbePos pp;
            int16_t o;
            if (!rfProbeOffsetAt(s, t.npend, pp, o)) continue;
        }
        const uint32_t half = rfProbeHalfWindowMs(r.periodMs);
        const uint32_t ws = due - half, we = due + half;
        if (filterId && t.measuredDue != due && rfProbeStartsInTime(now, due) && (!nextWe || (int32_t)(ws - nextWs) < 0)) {
            nextWs = ws;
            nextWe = we;
        }
        if ((int32_t)(now - ws) < 0) continue;
        // too late for this packet (the loop came late, or the window waited for another radio user): left out, the
        // packet is received normally; logged once per packet, so a busy node shows up in the log
        if ((int32_t)(now - we) >= 0 || !rfProbeStartsInTime(now, due)) {
            if (t.lateDue != due && t.measuredDue != due) {
                t.lateDue = due;
                dbg("ID %08lX window left out: %ld ms before the packet, %lu needed (%s)", (unsigned long)s.id,
                    (long)(int32_t)(due - now), (unsigned long)(RF_PROBE_NOISE_MS + RF_PROBE_SETUP_MS), lateReason(t, ws, due));
            }
            continue;
        }
        if (pick < 0 || (int32_t)(we - pickEnd) < 0) { pick = i; pickEnd = we; t.windowDue = due; }
    }
    if (pick < 0) return;
    if (lastWindowEndMs && (uint32_t)(now - lastWindowEndMs) < RF_PROBE_PAUSE_MS) return;   // the normal receiver runs between two windows
    // the radio plan (rf_plan.h): a LoRaWAN uplink, another sensor's packet (not when only one sensor is probed), a
    // virtual-sensor frame or a firmware upload in the window leaves it out; tried again while the window lasts. The probed sensor's own packet is what it listens for.
    if (!rpFree(RP_PROBE, now, pickEnd, sens[pick].id, filterId != 0).free) {   // one sensor: before the others' packets
        rt[pick].blockedDue = rt[pick].windowDue;
        return;
    }
    {
        RfSensorReading pr;
        const uint32_t period = rfReadById(sens[pick].id, pr) ? pr.periodMs : 0;
        measure(pick, pickEnd, period);
    }
    rt[pick].measuredDue = rt[pick].windowDue;
    rt[pick].probedRun++;
    rt[pick].lastWindowEnd = (uint32_t)millis();
    lastWindowEndMs = rt[pick].lastWindowEnd ? rt[pick].lastWindowEnd : 1;
}

bool rfProbeHoldsCycle(uint32_t nowMs, uint32_t holdMs)
{
    if (!active || !filterId || !nextWe || !rfProbeWindowNear(nowMs, nextWs, nextWe, holdMs)) { heldUntil = 0; return false; }
    heldUntil = nextWe;
    if (heldWe != nextWe) {
        heldWe = nextWe;
        dbg("measuring cycle waits for the window (opens in %ld ms)", (long)(int32_t)(nextWs - nowMs));
    }
    return true;
}

uint32_t rfProbeCycleHeldUntil() { return heldUntil; }

bool rfProbeTraceCopy(RfProbeTraceMeta& meta, int8_t* bins)
{
    if (!traceBuf) return false;
    portENTER_CRITICAL(&mux);
    meta = traceMeta;
    if (meta.valid) memcpy(bins, traceBuf, RF_PROBE_TRACE_BINS);
    portEXIT_CRITICAL(&mux);
    return meta.valid;
}

RfProbeStatus rfProbeStatusNow()
{
    RfProbeStatus st;
    portENTER_CRITICAL(&mux);
    st.active = active;
    st.haveData = haveData;
    st.sensors = haveData ? count : 0;
    st.band = band;
    st.centerMhz = rfBandFoFreqMhz(band);
    st.filterId = filterId;
    strlcpy(st.stopReason, stopReason, sizeof st.stopReason);
    if (active) {
        const uint32_t used = (uint32_t)millis() - startMs;
        st.remainingSec = used < durationMs ? (durationMs - used) / 1000 : 0;
    }
    portEXIT_CRITICAL(&mux);
    return st;
}

RfProbeHints rfProbeHints(int i)
{
    RfProbeHints h;
    portENTER_CRITICAL(&mux);   // rt[] belongs to the loop task; two small fields
    if (haveData && i >= 0 && i < count) { h.lnaBypassed = rt[i].bypass == 1; h.tooLong = rt[i].longWarned; h.tooLongStrong = rt[i].longStrong; }
    portEXIT_CRITICAL(&mux);
    return h;
}

bool rfProbeSensorCopy(int i, RfProbeSensor& out, const char** model)
{
    bool ok = false;
    portENTER_CRITICAL(&mux);
    if (haveData && sens && i >= 0 && i < count) { out = sens[i]; if (model) *model = models[i]; ok = true; }
    portEXIT_CRITICAL(&mux);
    return ok;
}

const char* rfProbeStateName(const RfProbeSensor& s)
{
    switch (s.stage) {
        case RF_PS_COARSE: return "coarse pass";
        case RF_PS_FINE:   return "fine pass";
        case RF_PS_DONE:   return s.result == RF_PR_TWO_PEAKS ? "done" : "done, one peak";
        default:           return "no clean peaks";
    }
}

void rfProbeResultText(const RfProbeSensor& s, float center, char* out, size_t len)
{
    out[0] = '\0';
    const int n = rfProbeSampleCount(s);
    if (s.stage == RF_PS_FAILED) { snprintf(out, len, "no clean peaks (%d samples)", n); return; }
    if (s.stage != RF_PS_DONE) return;
    const double carrier = (double)center + s.carrierKhz / 1000.0;
    if (s.result == RF_PR_TWO_PEAKS)
        snprintf(out, len, "carrier %.3f MHz, deviation \xC2\xB1%.0f kHz (peaks %d / %d dBm, %d samples)", carrier, (double)s.deviationKhz,
                 s.peakRssi[0], s.peakRssi[1], n);
    else
        snprintf(out, len, "one peak at %.3f MHz, deviation unknown (%d dBm, %d samples)", carrier, s.peakRssi[0], n);
}

void rfProbeWriteFile(RfTraceWriter w, void* ctx, const char* hostname)
{
    char b[384];
    auto line = [&](const char* s) { w(s, strlen(s), ctx); };
    const RfProbeStatus st = rfProbeStatusNow();
    snprintf(b, sizeof b, "# Universal Weather Node - frequency probe\n# Firmware: %s\n# Host: %s\n", FIRMWARE_VERSION, hostname && hostname[0] ? hostname : "node");
    line(b);
    if (startEpoch) {
        time_t tt = (time_t)startEpoch;
        struct tm tm;
        localTimeOf(tt, tm);
        snprintf(b, sizeof b, "# Started: %04d-%02d-%02d %02d:%02d\n", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
        line(b);
    }
    snprintf(b, sizeof b, "# Band: %s, Fine Offset / IT+ centre %.3f MHz (each sensor names its own)\n# Filter 9.7 kHz, steps %d kHz (coarse) / 2.5 kHz (fine); sample columns: offset kHz, max RSSI dBm, flag (signal / no-energy / invalid)\n# %s\n\n",
             rfBandName(st.band), (double)st.centerMhz, RF_PROBE_COARSE_STEP_KHZ,
             st.active ? "running" : st.stopReason[0] ? st.stopReason : "no run");
    line(b);
    for (int i = 0; i < st.sensors; i++) {
        RfProbeSensor s;
        const char* model = nullptr;
        if (!rfProbeSensorCopy(i, s, &model)) continue;
        snprintf(b, sizeof b, "ID %08lX %s: %s, %d samples, offsets relative to %.3f MHz%s\n", (unsigned long)s.id, model ? model : "",
                 rfProbeStateName(s), rfProbeSampleCount(s), (double)s.centerMhz, rt[i].bypass == 1 ? ", LNA bypassed (dBm about 23 dB lower)" : "");
        line(b);
        static const char* const flags[] = { "invalid", "signal", "no-energy" };
        for (int k = 0; k < rfProbeSampleCount(s); k++) {
            const RfProbeSample& a = s.samples[k];
            snprintf(b, sizeof b, "  %+7.1f kHz  %4d dBm  %s\n", a.off2 / 2.0f, (int)a.rssi, flags[a.flag <= RF_PF_NO_ENERGY ? a.flag : 0]);
            line(b);
        }
        char res[160];
        rfProbeResultText(s, s.centerMhz, res, sizeof res);
        if (res[0]) { snprintf(b, sizeof b, "  Result: %s\n", res); line(b); }
        line("\n");
    }
}
