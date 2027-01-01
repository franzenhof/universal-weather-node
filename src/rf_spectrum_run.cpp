// Spectrum (band overview) on the device: rf_spectrum.h for the idea and the pure part.
//
// Runs in the loop task from rfSensorsLoop() (like the frequency probe): the radio is taken for short chunks (at most about
// 150 ms, several points each) when the radio plan (rf_plan.h, RP_SCAN) says it is free; between two chunks the normal receiver
// runs again. One sweep = all points low to high, collected in a private row and pushed into the ring of sweeps (PSRAM).
//
// A level = the maximum of the chip's RSSI over a short dwell at a narrow FSK receive filter. The first point of a chunk starts
// receive, the others retune it while it runs (radio.retuneInReceive(), rf_spectrum.h). After a chunk the normal
// receiver sets itself up again (afterRadio()).
#include "rf_spectrum.h"
#include "rf_iq_run.h"
#include "rf_band.h"
#include "rf_plan.h"
#include "rf_probe_run.h"
#include "rf_plan.h"
#include "rf_sensors.h"
#include "config.h"
#include "globals.h"
#include "fw_update.h"
#include "psram.h"
#include "radio_board.h"
#include "serial_log.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace {
constexpr uint32_t CHUNK_MS        = 120;   // a chunk takes points until this has passed (the last point may end a little later)
constexpr uint32_t CHUNK_WINDOW_MS = 160;   // what the radio plan is asked for: set-up + the chunk + the last point + restore
constexpr uint32_t PAUSE_MS        = 100;   // normal reception between two chunks
constexpr uint32_t RSSI_SETTLE_US  = 300;   // PLL / filter settle after a frequency change
constexpr uint32_t RSSI_DWELL_US   = 2000;  // RSSI is read for this long per point, the maximum counts

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
RfSpecRing   ring;
void*        ringMem = nullptr;             // PSRAM, allocated once by rfSpectrumStart()

// request (web task -> loop task)
bool     startRequested = false, stopRequested = false;
uint32_t reqStep = 10, reqMinutes = RF_SPEC_DEFAULT_MIN;

// session (written by the loop task under mux, read by the status)
bool       active = false, haveData = false;
int        band = RF_BAND_EU868;
RfSpecPlan plan;
uint32_t   startMs = 0, durationMs = 0, lastSweepMs = 0;
uint8_t    stopCode = RF_SPEC_STOP_NONE;
int16_t    stopDetail = 0;
uint32_t   sessionNo = 0;

// loop task only
int8_t   cur[RF_SPEC_MAX_POINTS];
int      nextPoint = 0;
uint32_t sweepStartMs = 0, lastChunkEndMs = 0;

void dbg(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void dbg(const char* fmt, ...)
{
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    dbgSerial.printf("Spectrum: %s\n", b);
}

// Asleep when nothing listens, else the normal receiver sets itself up again.
void afterRadio()
{
    if (!gCfg.rfEn) radio.sleep();
    else rfSensorsRadioUsedElsewhere();
}

void endSession(uint8_t code, int16_t detail)
{
    if (code != RF_SPEC_STOP_SETTINGS) {   // (Davis mode: the Davis receiver sets the radio up itself)
        afterRadio();
    }
    portENTER_CRITICAL(&mux);
    active = false;
    stopCode = code;
    stopDetail = detail;
    portEXIT_CRITICAL(&mux);
    static const char* const names[] = { "", "stopped by the user", "time is up", "reception settings changed", "radio set-up failed" };
    dbg("%s (%u sweeps)", names[code <= RF_SPEC_STOP_RADIO ? code : 0], (unsigned)ring.total);
    if (detail) dbg("RadioLib code %d", (int)detail);
}

// Chunk set-up: the FSK receiver at the first point with the filter of the step.
int16_t prepare(float firstMhz, uint8_t& failStop)
{
    radio.standby();
    radio.clearPacketReceivedAction();   // the normal receivers' handlers see nothing
    ConfigFSK_t c;
    c.frequency          = firstMhz;
    c.bitRate            = 17.241f;
    c.frequencyDeviation = 50.0f;
    c.receiverBandwidth  = plan.bwKhz;
    c.power              = 10;
    c.preambleLength     = 8;
    int16_t st = radio.beginFSK(c);
    if (st != RADIOLIB_ERR_NONE) failStop = RF_SPEC_STOP_RADIO;
    return st;
}

// One point: the level in dBm. first = the chunk's first point: receive is started there, later points retune it.
int16_t measure(uint32_t khz, bool first, int8_t& out, uint8_t& failStop)
{
    int16_t st;
    if (first) {
        radio.standby();
        st = radio.setFrequency((float)khz / 1000.0f, true);   // no image calibration: the whole sweep lies in the band set up by beginFSK()
        if (st == RADIOLIB_ERR_NONE) st = radio.startReceive();
    } else {
        st = radio.retuneInReceive(rfSpecFrfWord(khz));
    }
    if (st != RADIOLIB_ERR_NONE) { failStop = RF_SPEC_STOP_RADIO; return st; }
    delayMicroseconds(RSSI_SETTLE_US);
    float mx = -200.0f;
    const uint32_t u0 = (uint32_t)micros();
    do {
        const float r = radio.getRSSI(false);
        if (r > mx) mx = r;
    } while ((uint32_t)micros() - u0 < RSSI_DWELL_US);
    const long v = lroundf(mx);
    out = (int8_t)(v < -127 ? -127 : v > 0 ? 0 : v);
    return RADIOLIB_ERR_NONE;
}

void runChunk()
{
    const uint32_t t0 = (uint32_t)millis();
    if (nextPoint == 0) { sweepStartMs = t0; }
    uint8_t failStop = RF_SPEC_STOP_RADIO;
    int16_t st = prepare((float)rfSpecPointKhz(plan, nextPoint) / 1000.0f, failStop);
    bool first = true;
    while (st == RADIOLIB_ERR_NONE && nextPoint < plan.count && (uint32_t)millis() - t0 < CHUNK_MS) {
        int8_t v = 0;
        st = measure(rfSpecPointKhz(plan, nextPoint), first, v, failStop);
        first = false;
        if (st != RADIOLIB_ERR_NONE) break;
        cur[nextPoint++] = v;
    }
    if (st != RADIOLIB_ERR_NONE) {
        dbg("point %d (%.3f MHz): RadioLib error %d", nextPoint, (double)rfSpecPointKhz(plan, nextPoint) / 1000.0, (int)st);
        endSession(failStop, (int16_t)st);
        return;
    }
    if (nextPoint >= plan.count) {
        const uint32_t now = (uint32_t)millis();
        portENTER_CRITICAL(&mux);
        ring.push(cur, now);
        lastSweepMs = now - sweepStartMs;
        portEXIT_CRITICAL(&mux);
        nextPoint = 0;
    }
    radio.standby();
    afterRadio();
    lastChunkEndMs = (uint32_t)millis();
}
} // namespace

bool rfSpectrumActive() { return active || startRequested; }

RfSpecStart rfSpectrumStart(uint32_t stepKhz, uint32_t minutes)
{
    if (active || startRequested) return RF_SPEC_E_RUNNING;
    if (minutes < RF_SPEC_MIN_MIN || minutes > RF_SPEC_MAX_MIN) return RF_SPEC_E_MINUTES;
    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) return RF_SPEC_E_DAVIS;
    if (gCfg.rfBand != RF_BAND_EU868 && !rfBandUs(gCfg.rfBand)) return RF_SPEC_E_BAND;
    if (!rfSpecPlan(gCfg.rfBand, (int)stepKhz).count) return RF_SPEC_E_STEP;
    if (rpExclusiveUser() == RP_PROBE) return RF_SPEC_E_PROBE;
    if (rfIqActive()) return RF_SPEC_E_IQ;
    if (fwUpdateBusy()) return RF_SPEC_E_UPLOAD;
    if (!ringMem) {
        // one block: the sweep times, then the sweeps (RF_SPEC_RING x RF_SPEC_MAX_POINTS bytes, about 80 KB)
        ringMem = bigAlloc(sizeof(uint32_t) * RF_SPEC_RING + (size_t)RF_SPEC_RING * RF_SPEC_MAX_POINTS);
        if (!ringMem) return RF_SPEC_E_MEMORY;
        ring.use(reinterpret_cast<int8_t*>(ringMem) + sizeof(uint32_t) * RF_SPEC_RING, static_cast<uint32_t*>(ringMem), RF_SPEC_RING);
    }
    portENTER_CRITICAL(&mux);
    startRequested = true;
    stopRequested = false;
    reqStep = stepKhz;
    reqMinutes = minutes;
    portEXIT_CRITICAL(&mux);
    return RF_SPEC_STARTED;
}

void rfSpectrumStop()
{
    portENTER_CRITICAL(&mux);
    stopRequested = true;
    startRequested = false;
    portEXIT_CRITICAL(&mux);
}

void rfSpectrumLoop()
{
    const uint32_t now = (uint32_t)millis();
    bool doStart, doStop;
    portENTER_CRITICAL(&mux);
    doStart = startRequested; startRequested = false;
    doStop = stopRequested;   stopRequested = false;
    portEXIT_CRITICAL(&mux);
    if (doStart && ringMem && !active) {
        if (!rpMayStartExclusive(RP_SCAN, rpExclusiveUser(), false)) return;   // a probe started in this pass: its request came first
        const RfSpecPlan p = rfSpecPlan(gCfg.rfBand, (int)reqStep);
        if (!p.count || rfDavisMode(gCfg.rfEn, gCfg.rfProto)) return;   // the settings changed since the request
        portENTER_CRITICAL(&mux);
        plan = p;
        band = gCfg.rfBand;
        durationMs = reqMinutes * 60000UL;
        startMs = now;
        lastSweepMs = 0;
        stopCode = RF_SPEC_STOP_NONE;
        stopDetail = 0;
        ring.reset(p.count);
        haveData = true;
        active = true;
        sessionNo++;
        portEXIT_CRITICAL(&mux);
        nextPoint = 0;
        lastChunkEndMs = 0;
        dbg("started: RSSI sampling, %.3f - %.3f MHz, step %u kHz (%d points), filter %.1f kHz, %u min",
            (double)p.startKhz / 1000.0, (double)rfSpecPointKhz(p, p.count - 1) / 1000.0, (unsigned)p.stepKhz, p.count, (double)p.bwKhz,
            (unsigned)reqMinutes);
        return;
    }
    if (!active) return;
    if (doStop) { endSession(RF_SPEC_STOP_USER, 0); return; }
    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto) || gCfg.rfBand != band) { endSession(RF_SPEC_STOP_SETTINGS, 0); return; }
    if ((uint32_t)(now - startMs) >= durationMs) { endSession(RF_SPEC_STOP_TIME, 0); return; }
    if (lastChunkEndMs && (uint32_t)(now - lastChunkEndMs) < PAUSE_MS) return;   // the normal receiver runs between two chunks
    // the radio plan (rf_plan.h): LoRaWAN, a predicted sensor packet, a virtual-sensor frame, a probe window or a firmware upload
    // in the chunk's time keeps it back; asked again on the next pass
    if (!rpFree(RP_SCAN, now, now + CHUNK_WINDOW_MS).free) return;
    runChunk();
}

RfSpecStatus rfSpectrumStatus()
{
    RfSpecStatus st;
    portENTER_CRITICAL(&mux);
    st.active = active;
    st.haveData = haveData;
    st.band = band;
    st.startKhz = plan.startKhz;
    st.stepKhz = plan.stepKhz;
    st.points = haveData ? plan.count : 0;
    st.sweepMs = lastSweepMs;
    st.session = sessionNo;
    st.stop = stopCode;
    st.detail = stopDetail;
    st.total = haveData ? ring.total : 0;
    st.first = haveData ? ring.first() : 0;
    if (active) {
        const uint32_t used = (uint32_t)millis() - startMs;
        st.remainingSec = used < durationMs ? (durationMs - used) / 1000 : 0;
    }
    portEXIT_CRITICAL(&mux);
    return st;
}

int rfSpectrumRows(uint32_t since, int maxRows, int8_t* rows, uint32_t* tMs, int& points, uint32_t& nextSeq)
{
    int n = 0;
    portENTER_CRITICAL(&mux);
    const bool ok = haveData && ringMem;
    const uint32_t first = ok ? ring.first() : 0, total = ok ? ring.total : 0, session = sessionNo, base = startMs;
    points = ok ? ring.points : 0;
    portEXIT_CRITICAL(&mux);
    uint32_t seq = since < first ? first : since;
    for (; ok && seq < total && n < maxRows; seq++) {
        uint32_t t = 0;
        portENTER_CRITICAL(&mux);   // one row at a time: a short critical section (the sweeps are in PSRAM)
        const bool same = session == sessionNo;
        const bool got = same && ring.get(seq, rows + (size_t)n * points, &t);
        portEXIT_CRITICAL(&mux);
        if (!same) break;
        if (!got) continue;         // overwritten meanwhile
        tMs[n++] = t - base;
    }
    nextSeq = ok ? seq : since;
    return n;
}
