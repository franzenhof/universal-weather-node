// Raw I/Q capture on the device (rf_iq_run.h; the method and the pure part: rf_iq.h).
//
// The pin sampler: the SPI2 block (unused otherwise; the radio is on SPI3 = Arduino HSPI) as a half-duplex master that only
// reads, in dual-line mode, with DMA. Its two data inputs are routed (GPIO matrix) from the radio's MISO pad (GPIO11) and
// BUSY pad (GPIO13); its clock goes to no pad. Its outputs are switched off on both pads at once (they stay inputs: the
// radio drives them). Transfers of RF_IQ_DMA_BYTES are queued back to back; between two there is a short gap (the driver's
// interrupt), measured with the transfers' start / end times and filled with the last signs (RfIqVoter::fill), so the time
// base stays right. After the recording the register is written back blindly, checked, and the pads go back to the radio.
#include "rf_iq_run.h"
#include "rf_probe_run.h"
#include "rf_sensors.h"
#include "rf_spectrum.h"
#include "config.h"
#include "fw_update.h"
#include "globals.h"
#include "psram.h"
#include "radio_board.h"
#include "serial_log.h"
#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include <esp_rom_gpio.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>
#include <soc/spi_periph.h>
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

namespace {
constexpr int      PIN_MISO = 11, PIN_BUSY = 13;   // the radio's pads (heltec_board.cpp)
constexpr int      RF_IQ_DMA_BUFS = 4;
constexpr size_t   RF_IQ_DMA_BYTES = 4092;         // one DMA descriptor
constexpr uint32_t RF_IQ_SETTLE_US = 6000;         // between tuning and the I/Q output (SX1262-LS: shorter spoils the start)
constexpr size_t   PSRAM_RESERVE = 256 * 1024;     // left free for everything else
const uint8_t      SYNC[8] = { 0x5A, 0x3C, 0x96, 0xE1, 0x2D, 0x78, 0xB4, 0x0F };   // a sync word no sensor sends

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// request (web task -> loop task)
bool        startRequested = false, stopRequested = false;
RfIqRequest req;

// session, written by the loop task under mux (the status copies it)
RfIqState  state = RF_IQ_IDLE;
RfIqRequest cur;
uint8_t    failCode = RF_IQ_F_NONE;
int32_t    failDetail = 0;
uint32_t   waitStartMs = 0;
uint16_t   segNow = 0;       // signal trigger, while recording
uint32_t   keptNow = 0;
RfIqHeader result;
uint32_t   sessionNo = 0;

// the result in PSRAM (allocated by rfIqStart, freed by discard / the next start): header, room for RF_IQ_MAX_SEGMENTS
// packed segment entries, packed samples; the file leaves out the unused entries
uint8_t*   data = nullptr;
RfIqSegment segs[RF_IQ_MAX_SEGMENTS];   // the recording's parts (signal trigger), 6 KB
uint32_t   dataCap = 0;      // packed-sample bytes allocated
uint32_t   dataBytes = 0;    // packed-sample bytes written (RF_IQ_DONE)
int        readers = 0;      // file downloads in progress (no free meanwhile)
bool       discardRequested = false;

// loop task only
bool prepared = false;

void dbg(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void dbg(const char* fmt, ...)
{
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    dbgSerial.printf("I/Q capture: %s\n", b);
}

uint32_t freePsramForData()
{
    const size_t big = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    return big > PSRAM_RESERVE ? (uint32_t)(big - PSRAM_RESERVE) : 0;
}

void setState(RfIqState s, uint8_t fail = RF_IQ_F_NONE, int32_t detail = 0)
{
    portENTER_CRITICAL(&mux);
    state = s;
    failCode = fail;
    failDetail = detail;
    portEXIT_CRITICAL(&mux);
}

// Asleep when nothing listens, else the normal receiver sets itself up again.
void afterRadio()
{
    prepared = false;
    if (!gCfg.rfEn) radio.sleep();
    else rfSensorsRadioUsedElsewhere();
}

void samplerRelease();

void endFailed(uint8_t code, int32_t detail)
{
    samplerRelease();
    afterRadio();
    setState(RF_IQ_FAILED, code, detail);
    static const char* const names[] = { "", "cancelled", "no signal in the listening time", "radio set-up failed",
                                         "pin sampler set-up failed", "the radio did not switch to I/Q output", "Davis mode switched on" };
    dbg("ended: %s", names[code <= RF_IQ_F_SETTINGS ? code : 0]);
    if (detail) dbg("code %ld", (long)detail);
}

// The FSK receiver at the centre with the mode's filter, continuous receive. The bit rate and deviation do not matter for
// the I/Q output (only the filter does); the sync word is one no sensor sends, so the packet engine stays quiet.
int16_t prepare(const RfIqMode& m)
{
    radio.standby();
    radio.clearPacketReceivedAction();   // the normal receivers' handlers see nothing
    ConfigFSK_t c;
    c.frequency          = (float)cur.centreKhz / 1000.0f;
    c.bitRate            = 4.8f;
    c.frequencyDeviation = 5.0f;
    c.receiverBandwidth  = m.bwKhz;
    c.power              = 10;
    c.preambleLength     = 16;
    int16_t st = radio.beginFSK(c);
    if (st == RADIOLIB_ERR_NONE) st = radio.setSyncWord(const_cast<uint8_t*>(SYNC), sizeof SYNC);
    if (st == RADIOLIB_ERR_NONE) st = radio.startReceive();
    prepared = st == RADIOLIB_ERR_NONE;
    return st;
}

// ---- the pin sampler ----

struct DmaSlot {
    spi_transaction_t t;
    uint8_t* buf;
    volatile int64_t startUs, endUs;
};
DmaSlot slots[RF_IQ_DMA_BUFS];

void IRAM_ATTR preCb(spi_transaction_t* t) { static_cast<DmaSlot*>(t->user)->startUs = esp_timer_get_time(); }
void IRAM_ATTR postCb(spi_transaction_t* t) { static_cast<DmaSlot*>(t->user)->endUs = esp_timer_get_time(); }

struct Sampler {
    spi_device_handle_t dev = nullptr;
    bool bus = false;
    esp_err_t open(uint32_t hz)
    {
        spi_bus_config_t bc = {};
        bc.mosi_io_num = PIN_MISO;   // dual read: line 0 (D) and line 1 (Q); which is which the data tells (rfIqFindLayout)
        bc.miso_io_num = PIN_BUSY;
        bc.sclk_io_num = -1;         // the clock goes to no pad
        bc.quadwp_io_num = -1;
        bc.quadhd_io_num = -1;
        bc.max_transfer_sz = (int)RF_IQ_DMA_BYTES;
        bc.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_GPIO_PINS | SPICOMMON_BUSFLAG_DUAL;
        esp_err_t e = spi_bus_initialize(SPI2_HOST, &bc, SPI_DMA_CH_AUTO);
        if (e != ESP_OK) return e;
        bus = true;
        // the radio drives both pads: SPI2 must never drive them (the inputs from the GPIO matrix stay)
        gpio_set_direction((gpio_num_t)PIN_MISO, GPIO_MODE_INPUT);
        gpio_set_direction((gpio_num_t)PIN_BUSY, GPIO_MODE_INPUT);
        spi_device_interface_config_t dc = {};
        dc.clock_speed_hz = (int)hz;
        dc.mode = 0;
        dc.spics_io_num = -1;
        dc.queue_size = RF_IQ_DMA_BUFS;
        dc.flags = SPI_DEVICE_HALFDUPLEX;
        dc.pre_cb = preCb;
        dc.post_cb = postCb;
        return spi_bus_add_device(SPI2_HOST, &dc, &dev);
    }
    esp_err_t queue(DmaSlot& s)
    {
        memset(&s.t, 0, sizeof s.t);
        s.t.flags = SPI_TRANS_MODE_DIO;
        s.t.rxlength = RF_IQ_DMA_BYTES * 8;
        s.t.rx_buffer = s.buf;
        s.t.user = &s;
        return spi_device_queue_trans(dev, &s.t, 0);
    }
    void close()
    {
        if (dev) {
            spi_transaction_t* t;
            while (spi_device_get_trans_result(dev, &t, pdMS_TO_TICKS(20)) == ESP_OK) {}   // the ones still queued
            spi_bus_remove_device(dev);
            dev = nullptr;
        }
        if (bus) { spi_bus_free(SPI2_HOST); bus = false; }
        // the pads back to the radio: plain inputs, MISO into SPI3 (Arduino HSPI) again, BUSY read as a GPIO
        gpio_set_direction((gpio_num_t)PIN_MISO, GPIO_MODE_INPUT);
        gpio_set_direction((gpio_num_t)PIN_BUSY, GPIO_MODE_INPUT);
        esp_rom_gpio_connect_in_signal(PIN_MISO, spi_periph_signal[SPI3_HOST].spiq_in, false);
    }
};

// The sampler and its DMA buffers (set up at the start of the recording, freed at its end).
Sampler gSmp;
bool gSmpReady = false;

void samplerRelease()
{
    if (!gSmpReady) return;
    gSmp.close();
    for (auto& s : slots) { heap_caps_free(s.buf); s.buf = nullptr; }
    gSmpReady = false;
}

esp_err_t samplerPrepare(const RfIqMode& m)
{
    if (gSmpReady) return ESP_OK;
    for (auto& s : slots) {
        s.buf = static_cast<uint8_t*>(heap_caps_aligned_alloc(4, RF_IQ_DMA_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        if (!s.buf) { for (auto& f : slots) { heap_caps_free(f.buf); f.buf = nullptr; } return ESP_ERR_NO_MEM; }
    }
    const esp_err_t e = gSmp.open(m.spiHz);
    gSmpReady = true;   // (also on an error: release() undoes what open() got done)
    if (e != ESP_OK) samplerRelease();
    return e;
}

// The recording: blocks the loop task for the capture's length (signal trigger: the listening time).
void record(const RfIqMode& m)
{
    setState(RF_IQ_RECORDING);
    const bool gated = cur.trigger == RF_IQ_TRIG_SIGNAL;
    const uint32_t wantSamples = (uint32_t)((uint64_t)m.sampleRate * cur.seconds);
    const uint32_t capSamples = dataCap * 4 < wantSamples ? dataCap * 4 : wantSamples;
    esp_err_t e = samplerPrepare(m);
    if (e != ESP_OK) { endFailed(RF_IQ_F_SAMPLER, e); return; }
    uint8_t muxOld = 0;
    const int16_t st = radio.readIqMux(muxOld);
    if (st != RADIOLIB_ERR_NONE) { endFailed(RF_IQ_F_RADIO, st); return; }
    const uint8_t muxNew = rfIqMuxValue(muxOld);
    Sampler& smp = gSmp;
    uint8_t* const out = data + RF_IQ_HEADER_BYTES + RF_IQ_MAX_SEGMENTS * RF_IQ_SEGMENT_BYTES;
    static RfIqParts g;   // tables: not on the loop task's stack
    if (gated) g.begin(m.sampleRate, cur.threshold, cur.preMs, cur.postMs, segs);

    const uint32_t t0 = (uint32_t)millis();
    radio.writeIqMuxBlind(muxNew);   // from here BUSY is a clock and MISO the signs: no RadioLib call until it is back
    for (auto& s : slots) { e = smp.queue(s); if (e != ESP_OK) break; }

    static RfIqVoter v;   // 2.2 KB of tables (start() resets it)
    bool first = true;
    int layout = -1;
    uint32_t gaps = 0, filled = 0;
    int64_t lastEnd = 0;
    uint8_t fail = RF_IQ_F_NONE;
    int32_t detail = 0;
    const uint32_t limitMs = gated ? cur.waitSec * 1000 : cur.seconds * 1000 + 2000;
    while (e == ESP_OK) {
        spi_transaction_t* done = nullptr;
        e = spi_device_get_trans_result(smp.dev, &done, pdMS_TO_TICKS(200));
        if (e != ESP_OK) break;
        DmaSlot& s = *static_cast<DmaSlot*>(done->user);
        if (first) {
            layout = rfIqFindLayout(s.buf, 256);   // 1024 pin samples are plenty; more costs time the DMA does not wait for
            if (layout < 0) {
                char hex[3 * 16 + 1];
                for (int i = 0; i < 16; i++) snprintf(hex + 3 * i, 4, "%02X ", s.buf[i]);
                dbg("no clock found (0x0587 0x%02X -> 0x%02X). First bytes: %s", muxOld, muxNew, hex);
                fail = RF_IQ_F_NO_CLOCK;
                break;
            }
            v.start(out, capSamples, (uint8_t)layout, m.pinsPerSample, false);   // writes whole bytes: no zeroing needed
            first = false;
        } else {
            const int64_t gap = s.startUs - lastEnd;
            const uint32_t miss = rfIqGapSamples(gap > 0 ? (uint32_t)gap : 0, m.sampleRate);
            gaps++;
            filled += miss;
            v.fill(miss);
        }
        lastEnd = s.endUs;
        v.align(s.buf, 128);   // the window phase, new after every gap
        v.feed(s.buf, RF_IQ_DMA_BYTES);
        bool stop = (uint32_t)millis() - t0 > limitMs;
        if (gated) {
            if (!g.step(v, out)) stop = true;
            if (v.full() && g.open) { g.close(v.n); stop = true; }
            else if (v.full()) stop = true;   // step() found no room to move: the kept parts fill the memory
            portENTER_CRITICAL(&mux);
            segNow = g.count;
            keptNow = g.kept;
            if (stopRequested) { stopRequested = false; stop = true; }
            portEXIT_CRITICAL(&mux);
        } else if (v.full()) stop = true;
        if (stop) break;
        e = smp.queue(s);
        esp_task_wdt_reset();
    }
    // the register back, blindly, then checked the normal way (a chip that does not read back right is reset)
    radio.writeIqMuxBlind(muxOld);
    samplerRelease();
    uint8_t back = 0;
    const bool restored = radio.readIqMux(back) == RADIOLIB_ERR_NONE && back == muxOld;
    if (!restored) {
        dbg("register 0x0587 reads 0x%02X after the capture, not 0x%02X: radio reset", back, muxOld);
        radio.reset();
    }
    if (fail == RF_IQ_F_NONE && e != ESP_OK && first) { fail = RF_IQ_F_SAMPLER; detail = e; }
    if (fail == RF_IQ_F_NONE && gated) {
        if (g.open) g.close(v.n);
        if (!g.count) fail = RF_IQ_F_TIMEOUT;
    }
    if (fail != RF_IQ_F_NONE) { endFailed(fail, detail); return; }

    RfIqHeader h;
    h.centreHz = cur.centreKhz * 1000;
    h.sampleRate = m.sampleRate;
    h.bwHz = (uint32_t)(m.bwKhz * 1000.0f + 0.5f);
    h.samples = gated ? g.kept : v.n;
    h.filled = filled;
    h.gaps = gaps;
    const time_t now = time(nullptr);
    h.unixTime = now > 1700000000 ? (uint32_t)(now - (time_t)((uint32_t)millis() - t0) / 1000) : 0;
    h.trigger = cur.trigger;
    h.filter = cur.filter;
    h.muxOld = muxOld;
    h.muxNew = muxNew;
    h.layout = (uint8_t)layout;
    strncpy(h.firmware, FIRMWARE_VERSION, sizeof h.firmware - 1);
    if (gated) {
        h.segments = g.count;
        h.threshold = cur.threshold;
        h.preMs = cur.preMs;
        h.postMs = cur.postMs;
        h.streamSamples = (uint32_t)((int64_t)v.n + g.streamOffset);
    }
    rfIqPackHeader(h, data);
    for (uint16_t i = 0; i < h.segments; i++) rfIqPackSegment(segs[i], data + RF_IQ_HEADER_BYTES + i * RF_IQ_SEGMENT_BYTES);
    afterRadio();
    portENTER_CRITICAL(&mux);
    result = h;
    dataBytes = (h.samples + 3) / 4;
    state = RF_IQ_DONE;
    portEXIT_CRITICAL(&mux);
    dbg("%lu samples at %lu S/s (%.2f s), %u parts of %.2f s listened, %lu gaps (%lu samples filled), %lu window steps, layout %d, 0x0587 0x%02X -> 0x%02X%s",
        (unsigned long)h.samples, (unsigned long)m.sampleRate, (double)h.samples / m.sampleRate, (unsigned)h.segments,
        (double)(gated ? h.streamSamples : h.samples) / m.sampleRate, (unsigned long)gaps, (unsigned long)filled,
        (unsigned long)v.shifts, layout, muxOld, muxNew, restored ? "" : " (radio reset)");
}

} // namespace

RfIqStart rfIqStart(const RfIqRequest& r)
{
    if (r.centreKhz < 150000 || r.centreKhz > 960000) return RF_IQ_E_FREQ;
    if (r.seconds < RF_IQ_MIN_SEC || r.seconds > RF_IQ_MAX_SEC) return RF_IQ_E_SECONDS;
    if (r.trigger == RF_IQ_TRIG_SIGNAL) {
        if (r.waitSec < RF_IQ_WAIT_MIN_SEC || r.waitSec > RF_IQ_WAIT_MAX_SEC) return RF_IQ_E_WAIT;
        if (r.threshold < RF_IQ_DET_MIN * 1000 - 0.5f || r.threshold > RF_IQ_DET_MAX * 1000 + 0.5f || r.preMs > RF_IQ_PRE_MAX_MS ||
            r.postMs > RF_IQ_POST_MAX_MS) return RF_IQ_E_LEVEL;
    }
    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) return RF_IQ_E_DAVIS;
    if (rfSpectrumActive() || rfProbeStatusNow().active) return RF_IQ_E_BUSY;
    if (fwUpdateBusy()) return RF_IQ_E_UPLOAD;
    const uint32_t bytes = rfIqBytes(rfIqMode(r.filter), r.seconds) + RF_IQ_MAX_SEGMENTS * RF_IQ_SEGMENT_BYTES;
    // the memory: the old result goes first (not while it is being downloaded)
    portENTER_CRITICAL(&mux);
    const bool running = startRequested || state == RF_IQ_WAITING || state == RF_IQ_RECORDING;
    const bool reading = readers > 0;
    uint8_t* old = nullptr;
    if (!running && !reading) {
        old = data;
        data = nullptr;
        dataCap = dataBytes = 0;
        state = RF_IQ_IDLE;
    }
    portEXIT_CRITICAL(&mux);
    if (running) return RF_IQ_E_RUNNING;
    if (reading) return RF_IQ_E_READING;
    free(old);
    if (bytes + RF_IQ_HEADER_BYTES > freePsramForData()) return RF_IQ_E_MEMORY;
    uint8_t* mem = static_cast<uint8_t*>(heap_caps_malloc(bytes + RF_IQ_HEADER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!mem) return RF_IQ_E_MEMORY;
    portENTER_CRITICAL(&mux);
    data = mem;
    dataCap = bytes - RF_IQ_MAX_SEGMENTS * RF_IQ_SEGMENT_BYTES;   // for the samples
    req = r;
    startRequested = true;
    stopRequested = false;
    portEXIT_CRITICAL(&mux);
    return RF_IQ_STARTED;
}

void rfIqStop()
{
    portENTER_CRITICAL(&mux);
    stopRequested = true;
    portEXIT_CRITICAL(&mux);
}

void rfIqDiscard()
{
    portENTER_CRITICAL(&mux);
    discardRequested = true;
    portEXIT_CRITICAL(&mux);
}

bool rfIqActive()
{
    portENTER_CRITICAL(&mux);
    const bool a = startRequested || state == RF_IQ_WAITING || state == RF_IQ_RECORDING;
    portEXIT_CRITICAL(&mux);
    return a;
}

RfIqStatus rfIqStatusNow()
{
    RfIqStatus s;
    portENTER_CRITICAL(&mux);
    s.state = startRequested ? RF_IQ_WAITING : state;
    s.req = startRequested ? req : cur;
    s.fail = failCode;
    s.detail = failDetail;
    if (state == RF_IQ_RECORDING && cur.trigger == RF_IQ_TRIG_SIGNAL) {
        const uint32_t used = ((uint32_t)millis() - waitStartMs) / 1000;
        s.waitLeftSec = used < cur.waitSec ? cur.waitSec - used : 0;
        s.segmentsNow = segNow;
        s.keptNow = keptNow;
    }
    s.result = result;
    s.bytes = state == RF_IQ_DONE ? RF_IQ_HEADER_BYTES + result.segments * RF_IQ_SEGMENT_BYTES + dataBytes : 0;
    s.session = sessionNo;
    constexpr uint32_t FIXED = RF_IQ_HEADER_BYTES + RF_IQ_MAX_SEGMENTS * RF_IQ_SEGMENT_BYTES;
    const uint32_t own = data ? dataCap + FIXED : 0;   // the current result's memory would be freed by a start
    portEXIT_CRITICAL(&mux);
    const uint32_t avail = freePsramForData() + own;
    const RfIqMode n = rfIqMode(RF_IQ_NARROW), w = rfIqMode(RF_IQ_WIDE);
    const uint32_t room = avail > FIXED ? avail - FIXED : 0;
    s.maxSecNarrow = (uint32_t)((uint64_t)room * 4 / n.sampleRate);
    s.maxSecWide = (uint32_t)((uint64_t)room * 4 / w.sampleRate);
    if (s.maxSecNarrow > RF_IQ_MAX_SEC) s.maxSecNarrow = RF_IQ_MAX_SEC;
    if (s.maxSecWide > RF_IQ_MAX_SEC) s.maxSecWide = RF_IQ_MAX_SEC;
    return s;
}

bool rfIqLoop()
{
    bool doStart, doStop, doDiscard;
    portENTER_CRITICAL(&mux);
    doStart = startRequested;
    doStop = stopRequested; stopRequested = false;
    doDiscard = discardRequested && readers == 0;
    if (doDiscard) discardRequested = false;
    portEXIT_CRITICAL(&mux);
    if (doDiscard) {
        portENTER_CRITICAL(&mux);
        const bool busy = startRequested || state == RF_IQ_WAITING || state == RF_IQ_RECORDING;
        uint8_t* old = busy ? nullptr : data;
        if (!busy) { data = nullptr; dataCap = dataBytes = 0; state = RF_IQ_IDLE; }
        portEXIT_CRITICAL(&mux);
        free(old);
    }
    if (doStart) {
        portENTER_CRITICAL(&mux);
        startRequested = false;
        cur = req;
        state = RF_IQ_WAITING;
        failCode = RF_IQ_F_NONE;
        failDetail = 0;
        segNow = 0;
        keptNow = 0;
        sessionNo++;
        waitStartMs = (uint32_t)millis();
        portEXIT_CRITICAL(&mux);
        prepared = false;
        const RfIqMode m = rfIqMode(cur.filter);
        dbg("started: %.3f MHz, filter %.1f kHz, %lu S/s, %lu s, trigger %s", (double)cur.centreKhz / 1000.0, (double)m.bwKhz,
            (unsigned long)m.sampleRate, (unsigned long)cur.seconds, cur.trigger == RF_IQ_TRIG_NOW ? "now" : "signal parts");
    }
    RfIqState s;
    portENTER_CRITICAL(&mux);
    s = state;
    portEXIT_CRITICAL(&mux);
    if (s != RF_IQ_WAITING) return false;
    if (rfDavisMode(gCfg.rfEn, gCfg.rfProto)) { endFailed(RF_IQ_F_SETTINGS, 0); return false; }
    if (doStop) { endFailed(RF_IQ_F_CANCELLED, 0); return false; }
    const RfIqMode m = rfIqMode(cur.filter);
    const int16_t st = prepare(m);
    if (st != RADIOLIB_ERR_NONE) { endFailed(RF_IQ_F_RADIO, st); return false; }
    delayMicroseconds(RF_IQ_SETTLE_US);
    portENTER_CRITICAL(&mux);
    waitStartMs = (uint32_t)millis();   // the listening time starts with the recording
    portEXIT_CRITICAL(&mux);
    record(m);
    return false;
}

bool rfIqFileBegin(uint32_t& bytes, RfIqHeader& h, const RfIqSegment*& seg)
{
    portENTER_CRITICAL(&mux);
    const bool ok = state == RF_IQ_DONE && data;
    if (ok) { readers++; bytes = RF_IQ_HEADER_BYTES + result.segments * RF_IQ_SEGMENT_BYTES + dataBytes; h = result; seg = segs; }
    portEXIT_CRITICAL(&mux);
    return ok;
}

size_t rfIqFileRead(uint32_t offset, uint8_t* out, size_t max)
{
    // the result cannot change while a reader holds it (rfIqStart / the discard wait for readers == 0). In memory the
    // segment table has room for RF_IQ_MAX_SEGMENTS entries; the file holds only the used ones.
    if (!data) return 0;
    const uint32_t head = RF_IQ_HEADER_BYTES + result.segments * RF_IQ_SEGMENT_BYTES;
    const uint32_t gap = (RF_IQ_MAX_SEGMENTS - result.segments) * RF_IQ_SEGMENT_BYTES;
    const uint32_t total = head + dataBytes;
    size_t done = 0;
    while (done < max && offset < total) {
        const uint32_t end = offset < head ? head : total;
        const uint32_t src = offset < head ? offset : offset + gap;
        const size_t n = end - offset < max - done ? end - offset : max - done;
        memcpy(out + done, data + src, n);
        done += n;
        offset += (uint32_t)n;
    }
    return done;
}

void rfIqFileEnd()
{
    portENTER_CRITICAL(&mux);
    if (readers > 0) readers--;
    portEXIT_CRITICAL(&mux);
}
