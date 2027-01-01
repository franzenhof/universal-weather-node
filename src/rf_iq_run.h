#pragma once
// Raw I/Q capture on the device (TODO 106): the pure part and the method are in rf_iq.h.
//
// Started from the web (POST /api/rf/iq), run by the loop task from rfSensorsLoop(): while a session runs (waiting for the
// trigger or recording) it owns the radio, normal reception pauses. The recording itself blocks the loop task for its
// length (the pin sampler must not stop): no measuring, no display, no LoRaWAN meanwhile. The result stays in PSRAM until
// it is discarded or a new capture starts; GET /api/rf/iq/file sends it.
#include "rf_iq.h"
#include <stddef.h>
#include <stdint.h>

enum RfIqState : uint8_t { RF_IQ_IDLE, RF_IQ_WAITING, RF_IQ_RECORDING, RF_IQ_DONE, RF_IQ_FAILED };

enum RfIqStart : uint8_t {
    RF_IQ_STARTED,
    RF_IQ_E_RUNNING,     // a capture waits or records
    RF_IQ_E_DAVIS,       // Davis mode: the Davis receiver owns the radio
    RF_IQ_E_BUSY,        // the spectrum or the frequency probe runs
    RF_IQ_E_UPLOAD,      // a firmware upload runs
    RF_IQ_E_FREQ,        // outside 150 .. 960 MHz
    RF_IQ_E_SECONDS,     // outside RF_IQ_MIN_SEC .. RF_IQ_MAX_SEC
    RF_IQ_E_WAIT,        // outside RF_IQ_WAIT_MIN_SEC .. RF_IQ_WAIT_MAX_SEC
    RF_IQ_E_LEVEL,       // a threshold outside RF_IQ_DET_MIN .. RF_IQ_DET_MAX, or pre / post longer than allowed
    RF_IQ_E_MEMORY,      // not enough PSRAM for that many seconds (maxSeconds says how many fit)
    RF_IQ_E_READING,     // the last result is being downloaded
};

// Why a capture ended without a result (RF_IQ_FAILED).
enum RfIqFail : uint8_t {
    RF_IQ_F_NONE,
    RF_IQ_F_CANCELLED,   // stopped by the user while waiting
    RF_IQ_F_TIMEOUT,     // signal trigger: no signal within the listening time
    RF_IQ_F_RADIO,       // the FSK receiver could not be set up (detail: RadioLib code)
    RF_IQ_F_SAMPLER,     // the pin sampler (SPI2 + DMA) could not be set up (detail: ESP-IDF code)
    RF_IQ_F_NO_CLOCK,    // the radio did not switch to I/Q output (no 16 MHz clock on BUSY)
    RF_IQ_F_SETTINGS,    // Davis mode switched on meanwhile
};

struct RfIqRequest {
    uint32_t    centreKhz = 868300;
    RfIqFilter  filter = RF_IQ_NARROW;
    uint32_t    seconds = RF_IQ_DEFAULT_SEC;
    RfIqTrigger trigger = RF_IQ_TRIG_NOW;
    // signal trigger: listen for waitSec, keep only the parts with a signal (at most `seconds` of them in all)
    uint32_t    waitSec = RF_IQ_WAIT_DEFAULT_SEC;
    uint16_t    threshold = (uint16_t)(RF_IQ_DET_DEFAULT * 1000 + 0.5f);   // x 1000
    uint16_t    preMs = RF_IQ_PRE_DEFAULT_MS, postMs = RF_IQ_POST_DEFAULT_MS;
};

struct RfIqStatus {
    RfIqState   state = RF_IQ_IDLE;
    RfIqRequest req;
    uint8_t     fail = RF_IQ_F_NONE;
    int32_t     detail = 0;
    uint32_t    waitLeftSec = 0;              // signal trigger, recording: listening time left
    uint16_t    segmentsNow = 0;              // signal trigger, recording: parts kept so far
    uint32_t    keptNow = 0;                  // of them, samples
    RfIqHeader  result;                       // RF_IQ_DONE
    uint32_t    bytes = 0;                    // the file: header + packed samples
    uint32_t    maxSecNarrow = 0, maxSecWide = 0;   // what fits in PSRAM now
    uint32_t    session = 0;
};

RfIqStart  rfIqStart(const RfIqRequest& r);
void       rfIqStop();      // cancels a waiting capture; a recording ends early and keeps what it has
void       rfIqDiscard();   // frees the result
bool       rfIqActive();    // waiting or recording (or the start request not yet taken)
RfIqStatus rfIqStatusNow();
// Loop task, from rfSensorsLoop(): true while the capture owns the radio (the caller skips normal reception).
bool       rfIqLoop();

// The file, for GET /api/rf/iq/file: begin() holds the result (no discard / new capture meanwhile) and gives its size
// and its segment table (h.segments entries, signal trigger); read() copies the next part of the file (header, segment
// table, packed samples); end() lets go. false / 0 = no result.
bool     rfIqFileBegin(uint32_t& bytes, RfIqHeader& h, const RfIqSegment*& seg);
size_t   rfIqFileRead(uint32_t offset, uint8_t* out, size_t max);
void     rfIqFileEnd();
