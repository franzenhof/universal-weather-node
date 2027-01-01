#pragma once
#include <string.h>
// Board air sensors on the I2C bus (sensors.cpp): which chip is where, which
// one feeds which value, and the SHT4x frame. Pure functions, host-tested
// (test/firmware_airchips.cpp).
//
//   SHT4x  (0x44)         temperature + humidity
//   BME280 (0x76 / 0x77)  temperature + humidity + pressure
//   BMP390 (0x76 / 0x77)  pressure (BMP388 too: same driver)
//   BMP280 (0x76 / 0x77)  pressure
//   VEML7700 (0x10)       illuminance
//   BH1750 (0x23 / 0x5C)  illuminance
//   SHT3x  (0x44 / 0x45)  temperature + humidity
//   AHT20  (0x38)         temperature + humidity
//   MLX90614 (0x5A)       sky temperature (infrared) -> cloud cover
//   SCD41  (0x62)         CO2
//   ADS1115 (0x48 / 0x49) four analog inputs
//   INA219 / INA226 (0x40 / 0x41)  voltage, current, power
//   HTU21D (0x40; SHT21 / Si7021 too, GY-21 modules)  temperature + humidity
//   BMP581 (0x46 / 0x47; BMP585 too: same registers)  pressure
// (decoders of the last six: i2c_extra.h)
//
// Any combination works; 0x76 and 0x77 hold at most two of the Bosch chips.
// Temperature / humidity come from the best hygrometer, pressure from the
// best barometer, illuminance from the best light sensor; the chips' own
// temperature on a BMP280 / BMP390 is never used as the air temperature.
#include <stdint.h>
#include <stdio.h>
#include "hash_util.h"
#include <math.h>

enum AirChip : uint8_t { AIR_SHT4X, AIR_BME280, AIR_BMP390, AIR_BMP280, AIR_VEML7700, AIR_BH1750,
                         AIR_SHT3X, AIR_AHT20, AIR_MLX90614, AIR_SCD41, AIR_ADS1115, AIR_INA219, AIR_INA226,
                         AIR_HTU21, AIR_BMP581, AIR_CHIP_COUNT };   // new chips at the end: settings keyed by index (Config::chipName)

typedef uint16_t AirMask;   // airBit() of several chips
static_assert(AIR_CHIP_COUNT <= 16, "AirMask holds 16 chips");
constexpr AirMask airBit(AirChip c) { return (AirMask)(1u << c); }
constexpr AirMask AIR_TH_CHIPS    = (1u << AIR_SHT4X) | (1u << AIR_SHT3X) | (1u << AIR_HTU21) | (1u << AIR_BME280) | (1u << AIR_AHT20);
constexpr AirMask AIR_PRESS_CHIPS = (1u << AIR_BMP581) | (1u << AIR_BMP390) | (1u << AIR_BME280) | (1u << AIR_BMP280);
constexpr AirMask AIR_LIGHT_CHIPS = (1u << AIR_VEML7700) | (1u << AIR_BH1750);
constexpr AirMask AIR_POWER_CHIPS = (1u << AIR_INA226) | (1u << AIR_INA219);
constexpr uint8_t SHT4X_ADDR = 0x44;
constexpr uint8_t VEML7700_ADDR = 0x10;
constexpr uint8_t BH1750_ADDR_LOW = 0x23, BH1750_ADDR_HIGH = 0x5C;   // ADDR pin low / high

inline const char* airChipName(AirChip c)
{
    switch (c) {
        case AIR_SHT4X:  return "SHT4x";
        case AIR_BME280: return "BME280";
        case AIR_BMP390: return "BMP390";
        case AIR_BMP280: return "BMP280";
        case AIR_VEML7700: return "VEML7700";
        case AIR_BH1750: return "BH1750";
        case AIR_SHT3X:  return "SHT3x";
        case AIR_AHT20:  return "AHT20";
        case AIR_MLX90614: return "MLX90614";
        case AIR_SCD41:  return "SCD41";
        case AIR_ADS1115: return "ADS1115";
        case AIR_INA219: return "INA219";
        case AIR_INA226: return "INA226";
        case AIR_HTU21:  return "HTU21D";
        case AIR_BMP581: return "BMP581";
        default:         return "?";
    }
}

// Order of preference: the first chip in the list that is present (and read
// fine) feeds the value. -1 = none.
inline int airThChip(AirMask mask)
{
    if (mask & airBit(AIR_SHT4X))  return AIR_SHT4X;
    if (mask & airBit(AIR_SHT3X))  return AIR_SHT3X;
    if (mask & airBit(AIR_HTU21))  return AIR_HTU21;
    if (mask & airBit(AIR_BME280)) return AIR_BME280;
    if (mask & airBit(AIR_AHT20))  return AIR_AHT20;
    return -1;
}
inline int airPowerChip(AirMask mask)
{
    if (mask & airBit(AIR_INA226)) return AIR_INA226;
    if (mask & airBit(AIR_INA219)) return AIR_INA219;
    return -1;
}
inline int airPressChip(AirMask mask)
{
    if (mask & airBit(AIR_BMP581)) return AIR_BMP581;   // the most accurate barometer first
    if (mask & airBit(AIR_BMP390)) return AIR_BMP390;
    if (mask & airBit(AIR_BME280)) return AIR_BME280;
    if (mask & airBit(AIR_BMP280)) return AIR_BMP280;
    return -1;
}
inline int airLightChip(AirMask mask)
{
    if (mask & airBit(AIR_VEML7700)) return AIR_VEML7700;
    if (mask & airBit(AIR_BH1750))   return AIR_BH1750;
    return -1;
}

// A Bosch chip at 0x76 / 0x77 from its two ID registers (-1 = read failed).
// BME280 / BMP280 keep the ID in 0xD0 (0x60 / 0x58), the BMP3 family in 0x00
// (BMP390 0x60, BMP388 0x50). Both registers are read, so a chip whose other
// register happens to hold an ID value is not taken for the wrong one; a
// chip that matches both ways is left alone. AIR_CHIP_COUNT = none.
inline AirChip boschIdentify(int reg00, int regD0)
{
    const bool bmx2 = regD0 == 0x60 || regD0 == 0x58;
    const bool bmp3 = reg00 == 0x60 || reg00 == 0x50;
    if (bmx2 && !bmp3) return regD0 == 0x60 ? AIR_BME280 : AIR_BMP280;
    if (bmp3 && !bmx2) return AIR_BMP390;
    return AIR_CHIP_COUNT;
}

// What the Bosch ID registers say, for the I2C test report: reg 0xD0 (BME280 / BMP280) and reg 0x00 (BMP3 family).
inline const char* boschRegDName(int id)
{
    switch (id) {
        case 0x58: return "BMP280";
        case 0x56: case 0x57: return "BMP280 (early sample)";
        case 0x60: return "BME280";
        case 0x61: return "BME680 / BME688 family";
        default:   return id < 0 ? "no answer" : "not a Bosch ID";
    }
}
inline const char* boschReg00Name(int id)
{
    switch (id) {
        case 0x50: return "BMP388";
        case 0x60: return "BMP390";
        default:   return id < 0 ? "no answer" : "not a BMP3 ID";
    }
}

// BMP280 that gave no plausible pressure (GitHub #17): one log line with what the chip holds, so the
// cause shows - regs = 0xF3..0xFC (status, ctrl_meas, config, pressure MSB LSB XLSB, temperature MSB LSB
// XLSB), digT1 / digP1 = the first temperature and pressure calibration words (0x88, 0x8E, LSB first).
// A raw value of 0x80000 is the reset value: no measurement was made; a calibration word of 0 or 0xFFFF
// was not read (the pressure formula then gives 0). Returns the snprintf length.
inline int bmp280Diag(char* out, size_t n, float hPa, const uint8_t* regs, uint16_t digT1, uint16_t digP1)
{
    const uint32_t rawP = (uint32_t)regs[3] << 12 | (uint32_t)regs[4] << 4 | regs[5] >> 4;
    const uint32_t rawT = (uint32_t)regs[6] << 12 | (uint32_t)regs[7] << 4 | regs[8] >> 4;
    const bool calOk = digT1 != 0 && digT1 != 0xFFFF && digP1 != 0 && digP1 != 0xFFFF;
    return snprintf(out, n, "BMP280: read %.1f hPa - raw pressure 0x%05lX%s, raw temperature 0x%05lX%s, "
                            "status 0x%02X, ctrl 0x%02X, config 0x%02X, calibration T1 %u P1 %u%s",
                    hPa, (unsigned long)rawP, rawP == 0x80000 ? " (no measurement)" : "",
                    (unsigned long)rawT, rawT == 0x80000 ? " (no measurement)" : "", regs[0], regs[1], regs[2],
                    (unsigned)digT1, (unsigned)digP1, calOk ? "" : " (calibration not read)");
}

// The I2C test's verdict in plain words (TODO 93, from GitHub #17: a module that answered at 0x76 but never measured - its raw
// registers read 0x00000 / 0xFFFFC in every reading, and only a second module showed it was the chip, not the node).
// The bus: idle levels and how many addresses answered.
inline const char* i2cBusVerdict(int sdaLevel, int sclLevel, int answering)
{
    if (sdaLevel == 0 || sclLevel == 0) return "SDA or SCL is held low: a short circuit, a chip that hangs the bus, or no pull-up resistors";
    if (answering == 0) return "no chip answers: check 3V3, GND, SDA and SCL (not swapped), and that the pins are the ones above";
    return "the bus works (levels 1, at least one chip answers)";
}
// A BMP280 / BME280 over the test's readings: regs[k] = 0xF3..0xFC after reading k, okCount = readings with a plausible value,
// digT1 / digP1 = the first calibration words. Returns nullptr when the chip looks fine.
inline const char* boschVerdict(const uint8_t (*regs)[10], int n, int okCount, uint16_t digT1, uint16_t digP1)
{
    if (n <= 0) return nullptr;
    if (digT1 == 0 || digT1 == 0xFFFF || digP1 == 0 || digP1 == 0xFFFF)
        return "the calibration bytes read as 0 or FF: the chip answers, but its memory cannot be read - a loose contact, or a faulty or fake module";
    if (okCount == n) return nullptr;
    bool same = true, reset = true, rail = true;
    for (int k = 0; k < n; k++) {
        const uint32_t rawP = (uint32_t)regs[k][3] << 12 | (uint32_t)regs[k][4] << 4 | regs[k][5] >> 4;
        const uint32_t rawT = (uint32_t)regs[k][6] << 12 | (uint32_t)regs[k][7] << 4 | regs[k][8] >> 4;
        if (memcmp(regs[k] + 3, regs[0] + 3, 6)) same = false;
        if (rawP != 0x80000 || rawT != 0x80000) reset = false;
        if (!(rawP == 0 || rawP >= 0xFFFF0) && !(rawT == 0 || rawT >= 0xFFFF0)) rail = false;
    }
    if (reset) return "the chip never measured (raw values stay at their reset value 0x80000): the start command does not arrive - check the wiring; if it stays, the module is faulty";
    if (same && rail) return "the chip answers, but its raw values are stuck at 0 or all ones in every reading: the module is probably faulty (try another one)";
    if (same) return "the raw values do not change between readings: the chip does not measure any more - power it off and on, else try another module";
    return "some readings were implausible although the chip measures: a loose contact or interference on long wires (keep them under about 30 cm)";
}

// BMP581 / BMP585 (Bosch datasheet BST-BMP581-DS004): no calibration data -
// the chip delivers compensated values. Registers: CHIP_ID 0x01 (0x50 BMP581,
// 0x51 BMP585), INT_STATUS 0x27 (bit 4: power-on / reset done), STATUS 0x28
// (bit 1 NVM ready, bit 2 NVM error), data 0x1D..0x22 (temperature then
// pressure, each 24 bit, XLSB first), OSR_CONFIG 0x36 (bit 6 pressure on,
// bits 5:3 pressure oversampling, 2:0 temperature), ODR_CONFIG 0x37 (bits 1:0
// power mode: 0 standby, 2 forced; bit 7 deep standby off), CMD 0x7E (0xB6
// soft reset). A forced measurement returns to standby when done.
constexpr uint8_t BMP581_ADDR_LOW = 0x46, BMP581_ADDR_HIGH = 0x47;
constexpr uint8_t BMP581_REG_ID = 0x01, BMP581_REG_INT_STATUS = 0x27, BMP581_REG_STATUS = 0x28, BMP581_REG_DATA = 0x1D;
constexpr uint8_t BMP581_REG_OSR = 0x36, BMP581_REG_ODR = 0x37, BMP581_REG_CMD = 0x7E;
constexpr uint8_t BMP581_CMD_RESET = 0xB6;
// pressure on, pressure x16 (4), temperature x2 (1): about 30 ms per forced reading
constexpr uint8_t BMP581_OSR = 0x40 | 4 << 3 | 1;
constexpr uint8_t BMP581_ODR_STANDBY = 0x80, BMP581_ODR_FORCED = 0x82;
inline bool bmp581IdOk(int id) { return id == 0x50 || id == 0x51; }
inline bool bmp581NvmOk(int status) { return status >= 0 && (status & 0x02) && !(status & 0x04); }
// The six data bytes: temperature (signed, 1/65536 °C) and pressure (1/64 Pa) -> °C, hPa.
inline void bmp581Decode(const uint8_t* b, float& tC, float& hPa)
{
    int32_t t = (int32_t)((uint32_t)b[2] << 16 | (uint32_t)b[1] << 8 | b[0]);
    if (t & 0x800000) t -= 0x1000000;
    const uint32_t p = (uint32_t)b[5] << 16 | (uint32_t)b[4] << 8 | b[3];
    tC = t / 65536.0f;
    hPa = p / 64.0f / 100.0f;
}

// Sensirion CRC-8 (polynomial 0x31, start 0xFF) over two data bytes.
inline uint8_t sht4xCrc(const uint8_t* d) { return crc8Poly31(d, 2, 0xFF); }

// The 6-byte answer to a measurement (0xFD): T msb lsb crc, RH msb lsb crc.
// Datasheet: T = -45 + 175 * raw / 65535, RH = -6 + 125 * raw / 65535,
// RH limited to 0..100 %. false = CRC error.
inline bool sht4xDecode(const uint8_t* b, float& tC, float& rh)
{
    if (sht4xCrc(b) != b[2] || sht4xCrc(b + 3) != b[5]) return false;
    const uint16_t rt = (uint16_t)(b[0] << 8 | b[1]), rr = (uint16_t)(b[3] << 8 | b[4]);
    tC = -45.0f + 175.0f * rt / 65535.0f;
    rh = -6.0f + 125.0f * rr / 65535.0f;
    rh = fminf(100.0f, fmaxf(0.0f, rh));
    return true;
}

// The serial-number answer (0x89) only proves the chip is there: both CRCs.
inline bool sht4xSerialOk(const uint8_t* b) { return sht4xCrc(b) == b[2] && sht4xCrc(b + 3) == b[5]; }

// ---- Light sensors. Both range themselves between readings: a reading
// picks the setting for the next one (the node samples every 10 s, far
// longer than any integration time), so a jump is caught one sample later.

// VEML7700 (Vishay datasheet rev. 1.8, application note "Designing the
// VEML7700 Into an Application"): ALS_CONF (register 0x00) gain bits 12:11
// (10 = x1/8, 00 = x1, 01 = x2), integration time bits 9:6 (1100 = 25 ms,
// 0000 = 100 ms), bit 0 = shut down; result in register 0x04, ID 0x81 in the
// low byte of register 0x07. 0.0042 lx per count at x2 / 800 ms, doubling
// with each halving of time or gain. Gains x1 / x2 turn non-linear above
// about 100 lx; x1/8 and x1/4 take Vishay's correction polynomial.
//   step 0: x1/8, 25 ms   2.1504 lx/count, up to about 140 klx (full sun)
//   step 1: x1/8, 100 ms  0.5376 lx/count, up to about 35 klx
//   step 2: x2, 100 ms    0.0336 lx/count, up to about 2.2 klx (dusk, night)
constexpr int VEML_STEPS = 3;
inline uint16_t vemlConf(int step)
{
    return step == 0 ? (uint16_t)(0x2u << 11 | 0xCu << 6) : step == 1 ? (uint16_t)(0x2u << 11) : (uint16_t)(0x1u << 11);
}
inline float vemlLux(uint16_t raw, int step)
{
    const float res = step == 0 ? 2.1504f : step == 1 ? 0.5376f : 0.0336f;
    const double x = raw * (double)res;
    if (step == 2) return (float)x;   // linear below ~100 lx; step 2 is left above 80 lx
    return (float)(((6.0135e-13 * x - 9.3924e-9) * x + 8.1488e-5) * x * x + 1.0023 * x);
}
// The step for the next reading; a saturated count (>= 65000) also asks for
// step 0 (that reading is dropped, vemlSaturated()).
inline bool vemlSaturated(uint16_t raw, int step) { return step != 0 && raw >= 65000; }
inline int vemlNextStep(uint16_t raw, int step)
{
    if (vemlSaturated(raw, step)) return 0;
    const float lx = vemlLux(raw, step);
    if (lx > 25000.0f) return 0;
    if (step == 2) return lx > 80.0f ? 1 : 2;
    if (lx < 50.0f) return 2;
    return step == 0 && lx > 20000.0f ? 0 : 1;
}

// BH1750 (ROHM BH1750FVI): no ID register. Commands 0x01 power on, 0x10
// continuous high-resolution mode, measurement time MTreg (31..254, default
// 69) set with 0x40 | MT[7:5] and 0x60 | MT[4:0]; lux = count / 1.2 x 69 /
// MTreg. MTreg 31 reaches about 121 klx (full sun, 1.85 lx/count), 254 gives
// 0.23 lx/count for dusk (up to about 14.8 klx).
constexpr uint8_t BH1750_MT_SUN = 31, BH1750_MT_DUSK = 254;
inline float bh1750Lux(uint16_t raw, uint8_t mt) { return raw / 1.2f * 69.0f / mt; }
inline bool  bh1750Saturated(uint16_t raw, uint8_t mt) { return mt != BH1750_MT_SUN && raw >= 65000; }
inline uint8_t bh1750NextMt(uint16_t raw, uint8_t mt)
{
    if (bh1750Saturated(raw, mt)) return BH1750_MT_SUN;
    const float lx = bh1750Lux(raw, mt);
    if (mt == BH1750_MT_SUN) return lx < 500.0f ? BH1750_MT_DUSK : BH1750_MT_SUN;
    return lx > 10000.0f ? BH1750_MT_SUN : BH1750_MT_DUSK;
}
