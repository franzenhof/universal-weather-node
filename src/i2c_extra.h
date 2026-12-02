#pragma once
// Decoders of the further I2C chips (air_chips.h): SHT3x, AHT20, MLX90614,
// SCD41, ADS1115, INA219 / INA226, and the analog-input channel definition.
// Pure functions, host-tested (test/firmware_sensors.cpp). Sources: the
// manufacturers' datasheets (Sensirion SHT3x-DIS v7 and SCD4x v1.7, Melexis
// MLX90614 rev. 21, TI ADS1115 SBAS444E, INA219 SBOS448G, INA226); the AHT20
// one (Aosong) as implemented by the common drivers.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "air_chips.h"

// ---- Sensirion: CRC-8 0x31 / 0xFF over one 16-bit word (= sht4xCrc) ----
inline uint8_t sensirionCrc(const uint8_t* d) { return sht4xCrc(d); }

// SHT3x: single shot, high repeatability, no clock stretching (0x2400,
// max. 15.5 ms); status 0xF32D answers one word + CRC. T = -45 + 175 x S /
// 65535, RH = 100 x S / 65535. false = CRC error.
inline bool sht3xDecode(const uint8_t* b, float& tC, float& rh)
{
    if (sensirionCrc(b) != b[2] || sensirionCrc(b + 3) != b[5]) return false;
    tC = -45.0f + 175.0f * (uint16_t)(b[0] << 8 | b[1]) / 65535.0f;
    rh = fminf(100.0f, 100.0f * (uint16_t)(b[3] << 8 | b[4]) / 65535.0f);
    return true;
}

// AHT20 (0x38): trigger 0xAC 0x33 0x00, the answer ~80 ms later: status
// (bit 7 busy, bit 3 calibrated), 20 bits humidity, 20 bits temperature,
// CRC-8 0x31 / 0xFF over the first six bytes. RH = S / 2^20 x 100,
// T = S / 2^20 x 200 - 50. false = busy or CRC error.
inline uint8_t aht20Crc(const uint8_t* d, int n)
{
    uint8_t crc = 0xFF;
    for (int i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
    return crc;
}
inline bool aht20Decode(const uint8_t* b, float& tC, float& rh)
{
    if ((b[0] & 0x80) || aht20Crc(b, 6) != b[6]) return false;
    const uint32_t h = (uint32_t)b[1] << 12 | (uint32_t)b[2] << 4 | b[3] >> 4;
    const uint32_t t = ((uint32_t)b[3] & 0x0F) << 16 | (uint32_t)b[4] << 8 | b[5];
    rh = h * 100.0f / 1048576.0f;
    tC = t * 200.0f / 1048576.0f - 50.0f;
    return true;
}

// MLX90614 (SMBus 0x5A, max. 100 kHz): RAM 0x06 = Ta, 0x07 = Tobj1, 0.02 K
// per LSB, bit 15 = error flag. Every read word ends with a PEC: CRC-8
// x8 + x2 + x1 + 1 over address+W, command, address+R, LSB, MSB.
inline uint8_t mlxPec(uint8_t addr, uint8_t cmd, uint8_t lsb, uint8_t msb)
{
    const uint8_t d[5] = { (uint8_t)(addr << 1), cmd, (uint8_t)(addr << 1 | 1), lsb, msb };
    uint8_t crc = 0;
    for (uint8_t x : d) {
        crc ^= x;
        for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
    return crc;
}
inline bool mlxTemp(uint16_t raw, float& c)
{
    if (raw & 0x8000) return false;   // error flag
    c = raw * 0.02f - 273.15f;
    return true;
}

// Cloud cover from the sky's infrared temperature and the air temperature:
// a clear sky is far colder than the air (about 25 K and more), a low
// overcast nearly as warm (5 K or less). Linear in between; an estimate -
// dry cold air and fog shift it.
constexpr float CLOUD_CLEAR_DELTA_K = 25.0f, CLOUD_OVERCAST_DELTA_K = 5.0f;
inline float cloudCoverPct(float airC, float skyC)
{
    const float d = airC - skyC;
    const float p = (CLOUD_CLEAR_DELTA_K - d) / (CLOUD_CLEAR_DELTA_K - CLOUD_OVERCAST_DELTA_K) * 100.0f;
    return p < 0.0f ? 0.0f : p > 100.0f ? 100.0f : p;
}

// SCD41 (0x62): stop 0x3F86 (500 ms), serial 0x3682, start periodic 0x21B1
// (a value every 5 s), data ready 0xE4B8 (low 11 bits != 0), read 0xEC05:
// CO2 ppm, T = -45 + 175 x S / 65535, RH = 100 x S / 65535, each word with
// its CRC. false = CRC error.
inline bool scd41Words(const uint8_t* b, int words, uint16_t* w)
{
    for (int i = 0; i < words; i++) {
        if (sensirionCrc(b + 3 * i) != b[3 * i + 2]) return false;
        w[i] = (uint16_t)(b[3 * i] << 8 | b[3 * i + 1]);
    }
    return true;
}
inline bool scd41Decode(const uint8_t* b, float& co2, float& tC, float& rh)
{
    uint16_t w[3];
    if (!scd41Words(b, 3, w)) return false;
    co2 = w[0];
    tC = -45.0f + 175.0f * w[1] / 65535.0f;
    rh = 100.0f * w[2] / 65535.0f;
    return true;
}

// ADS1115 (0x48 / 0x49): single shot, AINn against GND (MUX 100 + n),
// +-4.096 V (PGA 001: 125 uV per count, covers a 3.3 V signal), 128 SPS
// (7.8 ms), comparator off (0x03).
constexpr int ADS_CHANNELS = 4;
inline uint16_t adsConfig(int ch) { return (uint16_t)(0x8000u | (uint16_t)(4 + ch) << 12 | 1u << 9 | 1u << 8 | 0x83u); }
inline float adsVolts(int16_t raw) { return raw * (4.096f / 32768.0f); }

// INA219: shunt register 0x01, 10 uV per count (signed); bus register 0x02,
// bits 15:3 x 4 mV. INA226: shunt 2.5 uV, bus 1.25 mV, manufacturer ID 0xFE
// = 0x5449, die ID 0xFF = 0x2260 / 0x2261; config 0x4527 = average of 16,
// 1.1 ms conversions, continuous.
constexpr uint16_t INA219_CONFIG_RESET = 0x399F, INA226_CONFIG = 0x4527;
inline float ina219ShuntV(int16_t raw) { return raw * 10e-6f; }
inline float ina219BusV(uint16_t raw)  { return (raw >> 3) * 0.004f; }
inline float ina226ShuntV(int16_t raw) { return raw * 2.5e-6f; }
inline float ina226BusV(uint16_t raw)  { return raw * 0.00125f; }

// HTU21D / SHT21 / Si7021 (0x40, GY-21): no-hold triggers 0xF3 (T, max.
// 85 ms at 14 bit on the SHT21, 50 ms HTU21D) and 0xF5 (RH, max. 29 ms at
// 12 bit); the answer is MSB, LSB, CRC-8 (x8 + x5 + x4 + 1, start 0x00).
// The two low bits are status: bit 1 = 0 temperature, 1 humidity.
// T = -46.85 + 175.72 x S / 2^16, RH = -6 + 125 x S / 2^16 (SHT21 / HTU21D
// datasheets). false = CRC error or the other measurement.
inline uint8_t htuCrc(const uint8_t* d, int n)
{
    uint8_t crc = 0x00;
    for (int i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
    return crc;
}
inline bool htuDecode(const uint8_t* b, bool humidity, float& v)
{
    if (htuCrc(b, 2) != b[2] || ((b[1] & 0x02) != 0) != humidity) return false;
    const uint16_t s = (uint16_t)((b[0] << 8 | b[1]) & 0xFFFC);
    v = humidity ? fminf(100.0f, fmaxf(0.0f, -6.0f + 125.0f * s / 65536.0f)) : -46.85f + 175.72f * s / 65536.0f;
    return true;
}

// ---- One analog input (ADS1115 channel): a name, a unit and a straight
// line through two points (input volts -> value). Config::ain[n] holds it
// as "name|unit|v0|v1|x0|x1"; empty name = channel off. E.g. a 4-20 mA
// sensor over 150 ohm: 0.6 V -> 0, 3.0 V -> 100.
constexpr int AIN_NAME_LEN = 20, AIN_UNIT_LEN = 10;
struct AinDef {
    char  name[AIN_NAME_LEN] = "";
    char  unit[AIN_UNIT_LEN] = "";
    float v0 = 0.0f, v1 = 3.3f, x0 = 0.0f, x1 = 3.3f;
    bool on() const { return name[0] != '\0'; }
    float value(float volts) const { return v1 == v0 ? x0 : x0 + (volts - v0) * (x1 - x0) / (v1 - v0); }
};
// Name and unit: no '|' and no control characters (the stored format).
inline void ainClean(const char* in, char* out, size_t len)
{
    size_t n = 0;
    const unsigned char* s = (const unsigned char*)(in ? in : "");
    while (*s == ' ') s++;
    for (; *s && n + 1 < len; s++)
        if (*s >= 0x20 && *s != '|' && *s != 0x7F) out[n++] = (char)*s;
    while (n && out[n - 1] == ' ') n--;
    out[n] = '\0';
}
inline bool ainParse(const char* s, AinDef& d)
{
    d = AinDef();
    if (!s || !s[0]) return true;   // off
    char buf[96];
    snprintf(buf, sizeof(buf), "%s", s);
    char* f[6] = {};
    int n = 0;
    for (char* p = buf; n < 6; n++) {
        f[n] = p;
        char* bar = strchr(p, '|');
        if (!bar) { n++; break; }
        *bar = '\0';
        p = bar + 1;
    }
    if (n != 6) return false;
    ainClean(f[0], d.name, sizeof(d.name));
    ainClean(f[1], d.unit, sizeof(d.unit));
    char* e;
    float* v[4] = { &d.v0, &d.v1, &d.x0, &d.x1 };
    for (int i = 0; i < 4; i++) {
        *v[i] = strtof(f[2 + i], &e);
        if (e == f[2 + i] || *e || !isfinite(*v[i])) { d = AinDef(); return false; }
    }
    return true;
}
inline void ainFormat(const AinDef& d, char* out, size_t len)
{
    if (!d.on()) { if (len) out[0] = '\0'; return; }
    snprintf(out, len, "%s|%s|%g|%g|%g|%g", d.name, d.unit, d.v0, d.v1, d.x0, d.x1);
}
