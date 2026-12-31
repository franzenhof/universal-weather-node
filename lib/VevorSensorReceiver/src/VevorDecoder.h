#pragma once
// Decoder / encoder for the VEVOR 7-in-1 weather station's outdoor sensor
// (YT60231 868 MHz EU, YT60234 915 MHz US; also sold as R53 / R56, made by
// Fujian Youtong). Written from the protocol as public sources describe it
// (rtl_433 vevor_7in1.c, read for the protocol only; the MIT ESPHome
// component parrel/esphome-vevor-7in1) - NOT yet checked against a real
// sensor by this library.
//
// Radio: 2-FSK, +-37 kHz deviation, about 11.26 kBd (11.11 kBd already slips
// bits), preamble AA AA AA, sync word CA CA 54, then a 21-byte frame. One
// burst of about 85 ms every 20 s holds the frame twice (about 30 ms apart);
// every value is in every frame.
//
// Frame (byte 0 = the first byte after the sync word):
//   0      0xAA
//   1      high nibble: kind (0), low nibble: channel
//   2-3    sensor ID (16 bits, new after a battery change)
//   4      bit 7: battery low (not confirmed)
//   5-6    temperature, 12 bits: (raw - 500) / 10 degC
//   7      humidity, %
//   8-9    wind mean: raw / 8.333 km/h          (each byte sent + 1)
//   10     gust: raw / 1.25 km/h
//   11-12  wind direction, 12 bits, degrees     (each byte sent + 1)
//   13-14  rain counter: 0.233 mm per step      (each byte sent + 1)
//   15     UV index: (low 5 bits) - 1
//   16-17  light: bit 15 = x10, 15 bits lux     (each byte sent + 1)
//   18     transmission counter
//   19     sum of bytes 0-18 (8 bits)
//   20     byte 18 + 1
// "Each byte sent + 1": the sensor adds 1 to every byte of these fields, so
// they never contain 0x00; the largest value per byte is 0xFE.
//
// No Arduino dependency: host-tested (test/firmware_vevor.cpp).
#include <stddef.h>
#include <stdint.h>

constexpr size_t  VEVOR_FRAME_LEN = 21;
constexpr uint8_t VEVOR_HEADER    = 0xAA;
constexpr float   VEVOR_BITRATE_KBPS   = 11.26f;
constexpr float   VEVOR_DEVIATION_KHZ  = 37.0f;
constexpr uint32_t VEVOR_INTERVAL_MS   = 20000;   // one burst every 20 s
constexpr float   VEVOR_RAIN_MM_PER_STEP = 0.233f;
// sync word (after the AA preamble)
constexpr uint8_t VEVOR_SYNC[3] = { 0xCA, 0xCA, 0x54 };

struct VevorFrame {
    uint8_t  channel    = 0;
    uint16_t id         = 0;
    bool     batteryLow = false;
    float    tempC      = 0;
    uint8_t  humidity   = 0;
    float    windKmh    = 0;
    float    gustKmh    = 0;
    uint16_t dirDeg     = 0;
    uint16_t rainSteps  = 0;
    float    rainMm     = 0;   // rainSteps * 0.233
    uint8_t  uvIndex    = 0;
    uint32_t lux        = 0;
    uint8_t  counter    = 0;
};

// Why a frame was refused (radio trace); VEVOR_OK = decoded.
enum VevorCheck : uint8_t { VEVOR_OK = 0, VEVOR_E_SHORT, VEVOR_E_HEADER, VEVOR_E_SUM, VEVOR_E_COUNTER, VEVOR_E_RANGE };
const char* vevorCheckName(VevorCheck c);

// The integrity checks only (header, sum, counter), no values.
VevorCheck vevorCheck(const uint8_t* b, size_t len);

// Checks and decodes a frame (len >= VEVOR_FRAME_LEN). VEVOR_E_RANGE: the sum
// matched but a value is impossible (humidity 0 or > 100, direction > 359,
// temperature outside -40..80 degC) - an 8-bit sum lets noise through now and then.
VevorCheck vevorDecode(const uint8_t* b, size_t len, VevorFrame& f);

// Builds a frame (virtual sensor, host tests): out = VEVOR_FRAME_LEN bytes.
// Values outside what a field holds are clamped.
void vevorEncode(const VevorFrame& f, uint8_t* out);
