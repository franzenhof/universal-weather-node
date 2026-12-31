#pragma once
// Receiver for the VEVOR 7-in-1 outdoor sensor on an SX1262 (RadioLib 7.x),
// same usage pattern as FineOffsetSensor:
//
//   VevorSensor::setRadio(&radio);   // the application's SX1262
//   vs.startReceive(cfg);            // again after other users of the radio
//   uint8_t b[VEVOR_FRAME_LEN]; float rssi;
//   if (vs.getRaw(b, rssi)) { VevorFrame f; if (vevorDecode(b, sizeof(b), f) == VEVOR_OK) ... }
//
// The radio is not owned: the application may use it for something else
// (e.g. LoRaWAN) and calls startReceive() again afterwards.
#include <RadioLib.h>
#include "VevorDecoder.h"

class VevorSensor {
public:
    struct RxConfig {
        // EU: public reports name 868.35 MHz and 867.98 MHz, so a wide window (867.92-868.38 MHz); US YT60234: 915.0 MHz / 312 kHz
        float frequencyMhz = 868.15f;
        // SX1262 double-sided RX bandwidth: the signal (+-37 kHz, 11.26 kBd) is about 85 kHz wide
        float bandwidthKhz = 467.0f;
    };

    static void setRadio(SX1262* r) { radio = r; }

    // Configures FSK (11.26 kBd, sync CA CA 54, 21-byte frames, no CRC) and
    // starts interrupt-driven reception. Returns a RadioLib error code.
    int16_t startReceive(const RxConfig& cfg);

    // true = a frame was received since the last call: its VEVOR_FRAME_LEN
    // bytes after the sync word (not checked). Restarts the reception.
    bool getRaw(uint8_t* buf, float& rssi);

    // Time from the packet interrupt to the getRaw() that read it, ms (diagnostics).
    static uint32_t lastReadDelayMs() { return readDelayMs; }

private:
    static SX1262* radio;
    static volatile bool received;
    static volatile uint32_t irqMs;
    static uint32_t readDelayMs;
    static void onPacket();
};
