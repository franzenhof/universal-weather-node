#include "adc_lock.h"
#include "sensors.h"
#include "heltec_board.h"
#include "globals.h"
#include "serial_log.h"
#include "sources.h"
#include "station_table.h"
#include "air_chips.h"
#include "i2c_extra.h"
#include "config.h"
#include "board_sensors.h"
#include "locks.h"
#if __has_include("generated_version.h")
#include "generated_version.h"
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

#include <Wire.h>
#include <stdarg.h>
#include <mutex>
#include <string>
#include "esp_log.h"
#include "driver/gpio.h"
#include <Adafruit_Sensor.h>
#include <Adafruit_BME280.h>
#include <Adafruit_BMP280.h>
#include <Adafruit_BMP3XX.h>
#include <OneWire.h>
#include <DallasTemperature.h>

// ============================================================================
// SENSOR STATE (declared extern in globals.h)
// ============================================================================
bool     boardThPresent    = false;
bool     boardPressPresent = false;
bool     boardLightPresent = false;
float    boardLux      = 0.0f;
float    boardTempC    = 0.0f;
float    boardPressAbs = 0.0f;
float    boardHumidity = 0.0f;

float    bus1Temps[MAX_SENSORS_PER_BUS];
int      bus1Count = 0;
static uint16_t bus1Fails[MAX_SENSORS_PER_BUS];   // consecutive bad-CRC cycles per slot (board_sensors.h bsFailCycles)

// This cycle's bus search: the probes found, their ROM codes and slots (board_sensors.h)
static uint64_t foundRom[BS_FOUND_MAX];
static int      foundSlot[BS_FOUND_MAX];
static int      foundN = 0;

// Saves Config::probeRom (config.cpp); weak default for the host tests.
__attribute__((weak)) void saveProbeSlots(const Config&) {}

int boardProbeFailCycles(int p)
{
    return p >= 0 && p < MAX_SENSORS_PER_BUS ? bus1Fails[p] : 0;
}

bool boardProbeTempC(int p, float& c)
{
    if (p < 0 || p >= bus1Count || p >= MAX_SENSORS_PER_BUS || !(bus1Temps[p] > -100.0f)) return false;   // DEVICE_DISCONNECTED_C = -127
    c = bus1Temps[p];
    return true;
}

float    batteryVolt   = 0.0f;
float    cpuTemperature = 0.0f;

// RTC_NOINIT_ATTR, not RTC_DATA_ATTR: the bootloader re-initializes
// RTC_DATA_ATTR on every boot except a deep-sleep wake - and this node never
// deep-sleeps, so the accumulator would reset on every ESP.restart() (e.g.
// after a manual restart) or watchdog reset. RTC_NOINIT survives those; it
// holds garbage after power-on, hence the magic word (see
// restoreRainAccumulator()).
static RTC_NOINIT_ATTR float    rainMMSinceStart;
static RTC_NOINIT_ATTR uint32_t rainMMSinceStartMagic;
static constexpr uint32_t RAIN_ACCU_MAGIC = 0x5241494E;   // "RAIN"

static void rainTotalMirror() { stUpdate([](StationSnap& s) { s.rainTotalMm = rainMMSinceStart; }); }

float rainSinceStartMm() { return rainMMSinceStart; }

void rainSinceStartAdd(float mm)
{
    rainMMSinceStart += mm;
    rainTotalMirror();
}

static void restoreRainAccumulator()
{
    esp_reset_reason_t reason = esp_reset_reason();
    bool keep = reason != ESP_RST_POWERON && reason != ESP_RST_BROWNOUT &&
                rainMMSinceStartMagic == RAIN_ACCU_MAGIC &&
                isfinite(rainMMSinceStart) && rainMMSinceStart >= 0.0f;
    if (!keep) {
        rainMMSinceStart      = 0.0f;
        rainMMSinceStartMagic = RAIN_ACCU_MAGIC;
    }
    rainTotalMirror();
    dbgSerial.printf("Rain since start: %.1f mm (%s)\n", rainMMSinceStart, keep ? "kept across restart" : "reset");
}

// Rain taken away by resetRainAccumulator() since boot (the windows restart
// with the boot anyway).
static float rainResetMm = 0.0f;

float rainWindowTotalMm() { return rainMMSinceStart + rainResetMm; }

void resetRainAccumulator()
{
    rainResetMm     += rainMMSinceStart;
    rainMMSinceStart = 0.0f;
    rainTotalMirror();
}

PinSet gPins = { .windSpeed = 3, .rain = 4, .oneWire = 5 };   // set by sensorsInit()

namespace {

TwoWire            Wire2(1);
Adafruit_BME280    bme;
Adafruit_BMP280    bmp280(&Wire2);
Adafruit_BMP3XX    bmp390;
OneWire*           oneWireBus1 = nullptr;
DallasTemperature* sensorsBus1 = nullptr;

bool windPcntConfigured = false;
bool rainPcntConfigured = false;
uint32_t pulsesLastCountWindspeed = 0;
uint32_t pulsesLastCountRain      = 0;
unsigned long previousMillis     = 0;

} // namespace

// Pulses since the previous read (the driver accumulates the counter's
// overflows, pulse_counter.h).
static int32_t pcntPulses(PulseCounterId id, uint32_t& last)
{
    const uint32_t cur = pulseCounterRead(id);
    const uint32_t d = cur - last;
    last = cur;
    return (int32_t)d;
}

PinSet getPins()
{
    // V4 on a PCB (V4 Full / V4 Light): wind 44, rain 16, 1-Wire 43; without PCB none
    const BoardPins b = boardPins();
    return { .windSpeed = b.windSpeed, .rain = b.rain, .oneWire = b.oneWire };
}

int windDirPin() { return boardPins().windDir; }

// V4 Full / V4 Light: an inverting Schmitt trigger (74LVC2G14 / 74HC14) sits between the RC
// filter and the GPIO, so what was the rising edge at the sensor is the
// falling edge here — count negative edges, one count per physical pulse.
static bool pulseInputsInverted() { return true; }

void configureWindPcnt()
{
    windPcntConfigured |= pulseCounterStart(PCNT_UNIT_WINDSPEED, gPins.windSpeed, pulseInputsInverted());
    pulsesLastCountWindspeed = 0;
}

void configureRainPcnt()
{
    rainPcntConfigured |= pulseCounterStart(PCNT_UNIT_RAIN, gPins.rain, pulseInputsInverted());
    pulsesLastCountRain = 0;
}

void stopWindPcnt()
{
    if (!windPcntConfigured) return;
    pulseCounterStop(PCNT_UNIT_WINDSPEED);
    pulsesLastCountWindspeed = 0;
}

void stopRainPcnt()
{
    if (!rainPcntConfigured) return;
    pulseCounterStop(PCNT_UNIT_RAIN);
    pulsesLastCountRain = 0;
}

void sensorsEarlyInit()
{
    restoreRainAccumulator();
    pinMode(PIN_ADC_BATCTRL,       OUTPUT);
    pinMode(PIN_ADC_VOLTBATTERY,   INPUT);   // analogRead() attaches the ADC channel
    // GPIO2 is the RF front end's chip enable on a Heltec V4 (heltec_board.h)
    if (boardPcbAllowed()) {
        pinMode(windDirPin(), INPUT);
    }
    analogReadResolution(12);
}

// ---- Board air sensors (air_chips.h): SHT4x, BME280, BMP390, BMP280, and
// the light sensors VEML7700, BH1750 ----
// All on one I2C bus (the S3's second controller, heltec_board.h
// bmePinSelect). Chips that are missing are probed again at every slow
// sample (hot-plug; a missing device just NACKs its address). A failed or
// implausible reading marks that chip missing; the next sample re-probes it
// (begin() re-reads its calibration and restores its settings, also after
// the chip was power-cycled).
static AirMask airMask = 0;                        // airBit() of the chips found
static uint8_t airAddrs[AIR_CHIP_COUNT] = {};
static AirMask airSeen = 0;                        // found since boot / the last bus search: one that drops out is shown as missing
static uint16_t airMiss[AIR_CHIP_COUNT] = {};      // samples in a row such a chip did not answer (board_sensors.h bsMissCycles)
static BmePins bmePins = { BME_WIRELESS_SDA, BME_WIRELESS_SCL, false };
static bool    wireStarted = false;
static int     vemlStep = 0;                        // air_chips.h VEML_STEPS: the setting in effect
static uint8_t bh1750Mt = BH1750_MT_SUN;            // its measurement time (MTreg)
static bool    aht20Triggered = false;              // a measurement was started (read at the next sample)
// HTU21D / SHT21 / Si7021: temperature and humidity measured alternately, one
// per sample (each read at the next sample, no waiting); the last of each
static bool    htuHumNext = false;                  // the measurement running: humidity (else temperature)
static float   htuT = NAN, htuRh = NAN;
static uint8_t htuMisses = 0;                       // samples in a row without an answer
I2cExtra gI2c;

static void airForgetSeen()
{
    airSeen = 0;
    for (uint16_t& m : airMiss) m = 0;
}

static void airUpdatePresence()
{
    boardThPresent    = (airMask & AIR_TH_CHIPS) != 0;
    boardPressPresent = (airMask & AIR_PRESS_CHIPS) != 0;
    boardLightPresent = (airMask & AIR_LIGHT_CHIPS) != 0;
}

// One register of a device on the bus; -1 = no answer.
static int i2cRead8(uint8_t addr, uint8_t reg)
{
    Wire2.beginTransmission(addr);
    Wire2.write(reg);
    if (Wire2.endTransmission(false) != 0) return -1;
    if (Wire2.requestFrom(addr, (uint8_t)1) != 1) return -1;
    return Wire2.read();
}

static bool i2cWrite8(uint8_t addr, uint8_t reg, uint8_t v)
{
    Wire2.beginTransmission(addr);
    Wire2.write(reg);
    Wire2.write(v);
    return Wire2.endTransmission() == 0;
}

// n consecutive registers from reg (BMP581 data); false = no full answer.
static bool i2cReadN(uint8_t addr, uint8_t reg, uint8_t* b, uint8_t n)
{
    Wire2.beginTransmission(addr);
    Wire2.write(reg);
    if (Wire2.endTransmission(false) != 0) return false;
    if (Wire2.requestFrom(addr, n) != n) return false;
    for (uint8_t i = 0; i < n; i++) b[i] = (uint8_t)Wire2.read();
    return true;
}

// A 16-bit register, low byte first (VEML7700); -1 = no answer.
static int i2cRead16le(uint8_t addr, uint8_t reg)
{
    Wire2.beginTransmission(addr);
    Wire2.write(reg);
    if (Wire2.endTransmission(false) != 0) return -1;
    if (Wire2.requestFrom(addr, (uint8_t)2) != 2) return -1;
    const int lo = Wire2.read(), hi = Wire2.read();
    return lo | hi << 8;
}

static bool i2cWrite16le(uint8_t addr, uint8_t reg, uint16_t v)
{
    Wire2.beginTransmission(addr);
    Wire2.write(reg);
    Wire2.write((uint8_t)v);
    Wire2.write((uint8_t)(v >> 8));
    return Wire2.endTransmission() == 0;
}

// A big-endian 16-bit register (TI parts); -1 = no answer.
static int i2cRead16be(uint8_t addr, uint8_t reg)
{
    Wire2.beginTransmission(addr);
    Wire2.write(reg);
    if (Wire2.endTransmission(false) != 0) return -1;
    if (Wire2.requestFrom(addr, (uint8_t)2) != 2) return -1;
    const int hi = Wire2.read(), lo = Wire2.read();
    return hi << 8 | lo;
}

static bool i2cWrite16be(uint8_t addr, uint8_t reg, uint16_t v)
{
    Wire2.beginTransmission(addr);
    Wire2.write(reg);
    Wire2.write((uint8_t)(v >> 8));
    Wire2.write((uint8_t)v);
    return Wire2.endTransmission() == 0;
}

// A 16-bit command (Sensirion SHT3x / SCD41), then after waitMs n bytes back
// (n = 0: the command alone).
static bool i2cCommand16(uint8_t addr, uint16_t cmd, unsigned waitMs, uint8_t* b, int n)
{
    Wire2.beginTransmission(addr);
    Wire2.write((uint8_t)(cmd >> 8));
    Wire2.write((uint8_t)cmd);
    if (Wire2.endTransmission() != 0) return false;
    if (!n) return true;
    delay(waitMs);
    if (Wire2.requestFrom(addr, (uint8_t)n) != n) return false;
    for (int i = 0; i < n; i++) b[i] = (uint8_t)Wire2.read();
    return true;
}

// MLX90614: one RAM word with its PEC; false = no answer, PEC wrong or the
// error flag set.
static bool mlxRead(uint8_t addr, uint8_t cmd, float& c)
{
    Wire2.beginTransmission(addr);
    Wire2.write(cmd);
    if (Wire2.endTransmission(false) != 0) return false;
    if (Wire2.requestFrom(addr, (uint8_t)3) != 3) return false;
    const uint8_t lo = (uint8_t)Wire2.read(), hi = (uint8_t)Wire2.read(), pec = (uint8_t)Wire2.read();
    return mlxPec(addr, cmd, lo, hi) == pec && mlxTemp((uint16_t)(hi << 8 | lo), c);
}

// AHT20: starts a measurement; its result is read at the next sample.
static bool aht20Trigger(uint8_t addr)
{
    Wire2.beginTransmission(addr);
    Wire2.write(0xAC); Wire2.write(0x33); Wire2.write(0x00);
    aht20Triggered = Wire2.endTransmission() == 0;
    return aht20Triggered;
}

// HTU21D: starts a measurement (0xF3 temperature, 0xF5 humidity).
static bool htuTrigger(uint8_t addr, bool humidity)
{
    Wire2.beginTransmission(addr);
    Wire2.write(humidity ? 0xF5 : 0xF3);
    htuHumNext = humidity;
    return Wire2.endTransmission() == 0;
}

// HTU21D: the answer of the running measurement; false = none yet / CRC.
static bool htuResult(uint8_t addr, float& v)
{
    if (Wire2.requestFrom(addr, (uint8_t)3) != 3) return false;
    uint8_t b[3];
    for (int i = 0; i < 3; i++) b[i] = (uint8_t)Wire2.read();
    return htuDecode(b, htuHumNext, v);
}

// BH1750: one command byte (no registers).
static bool bh1750Command(uint8_t addr, uint8_t cmd)
{
    Wire2.beginTransmission(addr);
    Wire2.write(cmd);
    return Wire2.endTransmission() == 0;
}

// BH1750: measurement time, then continuous high-resolution mode (the new
// time counts from the next measurement).
static bool bh1750Setup(uint8_t addr, uint8_t mt)
{
    return bh1750Command(addr, 0x01) && bh1750Command(addr, (uint8_t)(0x40 | mt >> 5)) &&
           bh1750Command(addr, (uint8_t)(0x60 | (mt & 0x1F))) && bh1750Command(addr, 0x10);
}

// SHT4x: one command, then (after waitMs) the 6-byte answer.
static bool sht4xCommand(uint8_t addr, uint8_t cmd, unsigned waitMs, uint8_t* b)
{
    Wire2.beginTransmission(addr);
    Wire2.write(cmd);
    if (Wire2.endTransmission() != 0) return false;
    delay(waitMs);
    if (Wire2.requestFrom(addr, (uint8_t)6) != 6) return false;
    for (int i = 0; i < 6; i++) b[i] = (uint8_t)Wire2.read();
    return true;
}

static bool initAirChip(AirChip c, uint8_t addr)
{
    switch (c) {
        case AIR_BME280:
            if (!bme.begin(addr, &Wire2)) return false;
            // Forced mode: measures only on request → ~0 µA idle
            bme.setSampling(Adafruit_BME280::MODE_FORCED,
                            Adafruit_BME280::SAMPLING_X1,   // temperature
                            Adafruit_BME280::SAMPLING_X1,   // pressure
                            Adafruit_BME280::SAMPLING_X1,   // humidity
                            Adafruit_BME280::FILTER_OFF,
                            Adafruit_BME280::STANDBY_MS_0_5);
            return true;
        case AIR_BMP280:
            if (!bmp280.begin(addr, BMP280_CHIPID)) return false;
            bmp280.setSampling(Adafruit_BMP280::MODE_FORCED,
                               Adafruit_BMP280::SAMPLING_X2,    // temperature
                               Adafruit_BMP280::SAMPLING_X4,    // pressure
                               Adafruit_BMP280::FILTER_OFF,
                               Adafruit_BMP280::STANDBY_MS_1);
            return true;
        case AIR_BMP390:
            if (!bmp390.begin_I2C(addr, &Wire2)) return false;
            bmp390.setTemperatureOversampling(BMP3_OVERSAMPLING_2X);
            bmp390.setPressureOversampling(BMP3_OVERSAMPLING_8X);
            bmp390.setIIRFilterCoeff(BMP3_IIR_FILTER_DISABLE);   // the cycle mean smooths
            return true;
        case AIR_SHT4X: {
            uint8_t b[6];
            return sht4xCommand(addr, 0x89, 1, b) && sht4xSerialOk(b);   // serial number
        }
        case AIR_VEML7700:   // ID 0x81, then on in the sunlight setting
            if ((i2cRead16le(addr, 0x07) & 0xFF) != 0x81) return false;
            vemlStep = 0;
            return i2cWrite16le(addr, 0x00, vemlConf(0));
        case AIR_BH1750:     // no ID register: it answers and takes the commands
            bh1750Mt = BH1750_MT_SUN;
            return bh1750Setup(addr, bh1750Mt);
        case AIR_SHT3X: {    // status register: one word with a valid CRC
            uint8_t b[3];
            return i2cCommand16(addr, 0xF32D, 1, b, 3) && sensirionCrc(b) == b[2];
        }
        case AIR_AHT20: {    // status byte: calibrated (bit 3), else the init command first
            Wire2.beginTransmission(addr);
            if (Wire2.endTransmission() != 0) return false;   // nobody there: a read of an absent address logs an I2C error
            if (Wire2.requestFrom(addr, (uint8_t)1) != 1) return false;
            const int st = Wire2.read();
            if (!(st & 0x08)) {
                Wire2.beginTransmission(addr);
                Wire2.write(0xBE); Wire2.write(0x08); Wire2.write(0x00);
                if (Wire2.endTransmission() != 0) return false;
                delay(10);
            }
            return aht20Trigger(addr);
        }
        case AIR_MLX90614: { // the sensor's own temperature with a valid PEC, plausible
            float ta;
            return mlxRead(addr, 0x06, ta) && ta > -40.0f && ta < 125.0f;
        }
        case AIR_SCD41: {    // stop a running measurement (500 ms), serial number, start (5 s)
            uint8_t b[9];
            if (!i2cCommand16(addr, 0x3F86, 0, b, 0)) return false;   // no answer: none there
            delay(500);
            uint16_t w[3];
            return i2cCommand16(addr, 0x3682, 1, b, 9) && scd41Words(b, 3, w) && i2cCommand16(addr, 0x21B1, 0, b, 0);
        }
        case AIR_ADS1115: {  // config register: the comparator bits as after a reset / as we set them
            const int cfg = i2cRead16be(addr, 0x01);
            return cfg >= 0 && (cfg & 0xFF) == 0x83;
        }
        case AIR_HTU21:      // a temperature measurement with a valid CRC (an INA at 0x40 has none), then humidity
            htuT = htuRh = NAN; htuMisses = 0;
            if (!htuTrigger(addr, false)) return false;
            delay(90);
            return htuResult(addr, htuT) && htuT > -40.0f && htuT < 125.0f && htuTrigger(addr, true);
        case AIR_INA226:     // manufacturer and die ID, then 16 averages
            if (i2cRead16be(addr, 0xFE) != 0x5449 || (i2cRead16be(addr, 0xFF) & 0xFFFE) != 0x2260) return false;
            return i2cWrite16be(addr, 0x00, INA226_CONFIG);
        case AIR_INA219:     // no ID: the configuration after a reset (32 V, +-320 mV, continuous)
            return i2cRead16be(addr, 0x00) == INA219_CONFIG_RESET;
        case AIR_BMP581: {   // ID, soft reset, NVM loaded, then oversampling (air_chips.h); measured on request
            if (!bmp581IdOk(i2cRead8(addr, BMP581_REG_ID))) return false;
            if (!i2cWrite8(addr, BMP581_REG_CMD, BMP581_CMD_RESET)) return false;
            delay(3);
            if (!bmp581IdOk(i2cRead8(addr, BMP581_REG_ID)) || !bmp581NvmOk(i2cRead8(addr, BMP581_REG_STATUS))) return false;
            i2cRead8(addr, BMP581_REG_INT_STATUS);   // clears the reset flag
            return i2cWrite8(addr, BMP581_REG_ODR, BMP581_ODR_STANDBY) && i2cWrite8(addr, BMP581_REG_OSR, BMP581_OSR);
        }
        default:
            return false;
    }
}

// Looks for the chips not found yet. 0x76 / 0x77: the ID registers first
// (air_chips.h boschIdentify), so a driver's begin() - the BMP3 one starts
// with a soft reset - only ever talks to its own chip. An address a found
// chip already holds is left alone.
static bool addrHeld(uint8_t addr)
{
    for (int c = 0; c < AIR_CHIP_COUNT; c++)
        if ((airMask & airBit((AirChip)c)) && airAddrs[c] == addr) return true;
    return false;
}

static constexpr unsigned long AIR_REPROBE_MS = 5UL * 60UL * 1000UL;   // hot-plug detection of a chip that was never found
static unsigned long airLastProbeMs = 0;
static bool airProbeDue = true;

static void probeAir()
{
    for (uint8_t addr : { (uint8_t)0x76, (uint8_t)0x77 }) {
        if (addrHeld(addr)) continue;
        const int d0 = i2cRead8(addr, 0xD0);
        if (d0 < 0) continue;                       // nobody there
        const AirChip c = boschIdentify(i2cRead8(addr, 0x00), d0);
        if (c == AIR_CHIP_COUNT || (airMask & airBit(c))) continue;   // unknown, or a second one of a kind
        if (!initAirChip(c, addr)) continue;
        airMask |= airBit(c);
        airSeen |= airBit(c);
        airAddrs[c] = addr;
        dbgSerial.printf("Air sensor: %s found at 0x%02X\n", airChipName(c), addr);
    }
    auto at = [](AirChip c, uint8_t addr) {
        if ((airMask & airBit(c)) || addrHeld(addr) || !initAirChip(c, addr)) return;
        airMask |= airBit(c);
        airSeen |= airBit(c);
        airAddrs[c] = addr;
        dbgSerial.printf("Air sensor: %s found at 0x%02X\n", airChipName(c), addr);
    };
    at(AIR_SHT4X, SHT4X_ADDR);
    at(AIR_VEML7700, VEML7700_ADDR);
    at(AIR_BH1750, BH1750_ADDR_LOW);
    at(AIR_BH1750, BH1750_ADDR_HIGH);   // only while none was found at 0x23
    at(AIR_SHT3X, 0x44);                // after the SHT4x: 0x44 is either one's
    at(AIR_SHT3X, 0x45);
    at(AIR_AHT20, 0x38);
    at(AIR_MLX90614, 0x5A);
    at(AIR_SCD41, 0x62);
    at(AIR_HTU21, 0x40);                // before the INA: their ID read (0xFE) is the HTU21D's soft reset
    at(AIR_INA226, 0x40);               // the INA226 by its ID first, an INA219 otherwise
    at(AIR_INA226, 0x41);
    at(AIR_INA219, 0x40);
    at(AIR_INA219, 0x41);
    at(AIR_ADS1115, 0x48);
    at(AIR_ADS1115, 0x49);
    at(AIR_BMP581, BMP581_ADDR_HIGH);   // the breakout boards' default
    at(AIR_BMP581, BMP581_ADDR_LOW);
    airUpdatePresence();
}

// The air sensors' own I2C bus on a pin pair; forgets what was found.
static void airBus(int sda, int scl)
{
    if (wireStarted) Wire2.end();
    Wire2.begin(sda, scl, I2C_FREQUENCY);
    Wire2.setTimeOut(50);
    wireStarted = true;
    airMask = 0;
    airForgetSeen();
    airUpdatePresence();
    airProbeDue = true;
}

void sensorsAirBus(int& sda, int& scl, bool& oldWiring)
{
    if (!wireStarted) {   // before sensorsInit(): where it will be looked for
        const bool full = boardPcbFull();
        bmePins = bmePinSelect(full, gnssActiveFor(full, gCfg.gnssEn), false, false);
    }
    sda = bmePins.sda;
    scl = bmePins.scl;
    oldWiring = bmePins.oldWiring;
}

static volatile bool airRescanReq = false;
void sensorsAirRescan() { airRescanReq = true; }

bool sensorsAirChip(AirChip c, uint8_t& addr)
{
    if (!(airMask & airBit(c))) return false;
    addr = airAddrs[c];
    return true;
}

int sensorsAirChipMissing(AirChip c, uint8_t& addr)
{
    if (c >= AIR_CHIP_COUNT || !airMiss[c]) return 0;
    addr = airAddrs[c];
    return airMiss[c];
}

void sensorsInit(const PinSet& pins)
{
    gPins = pins;

    for (int i = 0; i < MAX_SENSORS_PER_BUS; i++)
        bus1Temps[i] = DEVICE_DISCONNECTED_C;

    // High-side switch for VCC_1WIRE (V4 Full / V4 Light; without PCB the
    // probes sit on 3V3 directly)
    if (boardPins().oneWireSw >= 0) {
        pinMode(boardPins().oneWireSw, OUTPUT);
        digitalWrite(boardPins().oneWireSw, LOW);   // sensors off at startup
        dbgSerial.printf("1-Wire HSS (GPIO%d) initialized – sensors off.\n", boardPins().oneWireSw);
    }

    // Air sensors (heltec_board.h bmePinSelect): V4 Full 41/42; V4 Light and
    // without PCB 47/48, the old wiring on 41/42 only without PCB and while
    // GNSS is off. A pin pair counts as found when any air chip answers.
    {
        const bool full = boardPcbFull();
        const bool pcb = boardPcbAllowed();
        const bool gnssOn = gnssActiveFor(full, gCfg.gnssEn);
        bool found4748 = false, found4142 = false;
        if (full) {
            airBus(BME_PCB_SDA, BME_PCB_SCL);
            probeAir();
            found4142 = airMask != 0;
        } else {
            airBus(BME_WIRELESS_SDA, BME_WIRELESS_SCL);
            probeAir();
            found4748 = airMask != 0;
            if (!pcb && bmeProbeOldPins(full, gnssOn, found4748)) {   // the V4 Light has nothing on 41/42
                airBus(BME_PCB_SDA, BME_PCB_SCL);
                probeAir();
                found4142 = airMask != 0;
            }
        }
        const BmePins sel = bmePinSelect(full, gnssOn, found4748, found4142);
        if (!found4748 && !found4142 && !full) airBus(sel.sda, sel.scl);   // none: wait for them on 47/48 (hot-plug)
        bmePins = sel;
        if (airMask)
            dbgSerial.printf("Air sensors on GPIO%d/%d (SDA/SCL): temperature/humidity %s, pressure %s\n", sel.sda, sel.scl,
                             airThChip(airMask) >= 0 ? airChipName((AirChip)airThChip(airMask)) : "-",
                             airPressChip(airMask) >= 0 ? airChipName((AirChip)airPressChip(airMask)) : "-");
        else
            dbgSerial.printf("No I2C sensor on GPIO%d/%d (SDA/SCL) - check wiring.\n", sel.sda, sel.scl);
        if (sel.oldWiring)
            dbgSerial.println("Air sensors on the old pins 41/42 - works; move them to GPIO47/48 for a GNSS module.");
    }

    // 1-Wire on GPIO43 (both PCBs and without PCB). The bus is searched in
    // startOneWireConversion(), once it is powered; with nothing wired no
    // device answers the reset and bus1Count stays 0.
    delete sensorsBus1; sensorsBus1 = nullptr;   // a second init (host tests) must not leak the first bus
    delete oneWireBus1; oneWireBus1 = nullptr;
    if (pins.oneWire >= 0) {
        oneWireBus1 = new OneWire(pins.oneWire);
        sensorsBus1 = new DallasTemperature(oneWireBus1);
    }

    // PCNT counters are configured once and can be toggled later via downlink.
    if (gCfg.windEn) configureWindPcnt();
    if (gCfg.rainEn) configureRainPcnt();

    previousMillis = millis();
}

int adcAverage(int pin, int samples)
{
    int sum = 0;
    AdcLock adcLock;   // the web task's calibration sample reads the ADC too (adc_lock.h)
    for (int i = 0; i < samples; i++) {
        sum += analogRead(pin);
        delayMicroseconds(200);   // ESP32 ADC: ~200 µs settling time between samples
    }
    return sum / samples;
}

float readBatteryVoltage()
{
    constexpr int   ADC_BITS   = 12;
    constexpr float ADC_MAX    = (1 << ADC_BITS) - 1;
    constexpr float ADC_VREF   = 3.3f;
    constexpr int   R_UPPER    = 390;   // R13
    constexpr int   R_LOWER    = 100;   // R14
    // Calibration measurement: 4.095 V measured when 4.2 V was applied
    constexpr float CAL_FACTOR = (ADC_VREF / ADC_MAX)
                                 * ((R_UPPER + R_LOWER) / (float)R_LOWER)
                                 * (4.2f / 4.095f);

    digitalWrite(PIN_ADC_BATCTRL, HIGH);
    delay(100);
    int raw = adcAverage(PIN_ADC_VOLTBATTERY);
    digitalWrite(PIN_ADC_BATCTRL, LOW);
    return CAL_FACTOR * raw;
}

uint16_t readWindDirection()
{
    if (!boardPcbAllowed()) return 0;   // Heltec V4: GPIO2 = FEM enable, never an ADC
    int raw = adcAverage(windDirPin());
    int rawDeg;

    if (gCfg.windDirSensorType == 1 && gCfg.windDirCalCount > 0) {
        // Calibrated lookup table (e.g. reed-switch/resistor-ladder vanes,
        // which output discrete voltage steps rather than a continuous
        // ramp) — nearest-neighbor match against the calibrated ADC values
        // captured via the "Calibrate Wind Direction" page.
        int bestIdx  = 0;
        int bestDiff = abs(raw - (int)gCfg.windDirCalAdc[0]);
        for (int i = 1; i < gCfg.windDirCalCount; i++) {
            int diff = abs(raw - (int)gCfg.windDirCalAdc[i]);
            if (diff < bestDiff) { bestDiff = diff; bestIdx = i; }
        }
        rawDeg = gCfg.windDirCalDeg[bestIdx];
    } else {
        // Potentiometer powered by full VCC3.3, linear 0–4095 → 0–359°.
        rawDeg = map(raw, 0, 4095, 0, 359);
    }

    // windDirOffsetDeg corrects the north alignment during installation,
    // applied on top of either sensing mode above.
    // Double modulo: correct for any offset, including values below -360
    // (the web settings / params limit it, but a stale NVS value must not wrap the
    // uint16 result to 65xxx°).
    return (uint16_t)(((rawDeg + gCfg.windDirOffsetDeg) % 360 + 360) % 360);
}

// Pulses seen while the chip was in light sleep (low_power.cpp): the PCNT
// units are not clocked then, so those edges are counted in software.
volatile uint32_t sleepPulsesWind = 0, sleepPulsesRain = 0;

static unsigned long settleFromMs = 0;
static bool          settleStarted = false, settled = false;
void pulseSettleStart() { settleFromMs = millis(); settleStarted = true; }
bool pulseSettling()
{
    if (settled) return false;
    if (!settleStarted || millis() - settleFromMs < PULSE_SETTLE_MS) return true;
    settled = true;
    return false;
}

// A single sub-sample far above the last minute's wind waits for the next
// one to confirm it (wind_window.h); its pulses are kept meanwhile.
static WindSpikeGuard windGuard;
static uint32_t heldWindPulses = 0;
static unsigned long heldWindMs = 0;

PulseSample readPulseCounters()
{
    unsigned long now     = millis();
    unsigned long elapsed = now - previousMillis;
    previousMillis = now;
    PulseSample out;
    out.elapsedMs = (uint16_t)(elapsed > 65535 ? 65535 : elapsed);

    if (gCfg.windEn) {
        int32_t pulsesWind = pcntPulses(PCNT_UNIT_WINDSPEED, pulsesLastCountWindspeed)
                           + (int32_t)sleepPulsesWind;
        sleepPulsesWind = 0;
        float pps    = (elapsed > 0) ? (float)pulsesWind / ((float)elapsed / 1000.0f) : 0.0f;
        // gCfg.windMsPerPps: sensor-specific calibration (Davis default: 1.00584,
        // derived from "2.25 mph per Hz"); configurable for other anemometers.
        float newSpeedMs = pps * gCfg.windMsPerPps;
        if (pulseSettling()) {
            if (pulsesWind) dbgSerial.printf("Wind: %ld pulses ignored (inputs settling after the start)\n", (long)pulsesWind);
        } else if (newSpeedMs > MAX_PLAUSIBLE_WIND_SPEED_MS || newSpeedMs < 0.0f || elapsed > 65535) {
            // Reed-switch contact bounce / EMI burst on the pulse line can
            // produce a short, physically impossible pulse rate on a single
            // sub-sample. Drop the sample entirely so neither the means nor
            // the gust ever see it (see MAX_PLAUSIBLE_WIND_SPEED_MS).
            dbgSerial.printf("Wind: %ld pulses → %.1f m/s REJECTED (implausible)\n", (long)pulsesWind, newSpeedMs);
        } else {
            const SpikeVerdict v = WIND_SPIKE_GUARD_ON ? windGuard.check(newSpeedMs, now) : SPIKE_TAKE;
            if (v == SPIKE_HOLD) {
                heldWindPulses = (uint32_t)pulsesWind; heldWindMs = elapsed;
                dbgSerial.printf("Wind: %ld pulses → %.1f m/s held (far above the last minute, waits for the next sample)\n", (long)pulsesWind, newSpeedMs);
            } else {
                if (v == SPIKE_TAKE_WITH_HELD) {   // confirmed: both samples count, as one
                    pulsesWind += (int32_t)heldWindPulses;
                    elapsed    += heldWindMs;
                    out.elapsedMs = (uint16_t)(elapsed > 65535 ? 65535 : elapsed);
                } else if (heldWindMs) {
                    dbgSerial.println("Wind: held sample not confirmed - dropped");
                }
                heldWindPulses = 0; heldWindMs = 0;
                out.windValid  = true;
                out.windPulses = (uint32_t)pulsesWind;
                dbgSerial.printf("Wind: %ld pulses in %lu ms → %.1f m/s\n", (long)pulsesWind, elapsed, newSpeedMs);
            }
        }
    }

    if (gCfg.rainEn) {
        int32_t pulsesRain = pcntPulses(PCNT_UNIT_RAIN, pulsesLastCountRain)
                           + (int32_t)sleepPulsesRain;
        sleepPulsesRain = 0;
        // gCfg.rainMmPerTip: sensor-specific calibration (Davis default: 0.2mm/tip);
        // configurable for other tipping-bucket rain gauges.
        if (pulseSettling()) {
            if (pulsesRain) dbgSerial.printf("Rain: %ld pulses ignored (inputs settling after the start)\n", (long)pulsesRain);
            pulsesRain = 0;
        }
        out.rainMm        = (float)pulsesRain * gCfg.rainMmPerTip;
        srcBoardRain(out.rainMm);   // into rainMMSinceStart only while the board gauge is the rain source
        if (pulsesRain) dbgSerial.printf("Rain: %ld pulses → %.1f mm\n", (long)pulsesRain, out.rainMm);
    }
    // rainMM/rainRateMmH are deliberately NOT written here: they are the
    // finished cycle's values (computeFinalValues() in main.cpp) and are read
    // by the web UI/API at any time - a 3 s sub-sample would show 0 most of
    // the time, or 240 mm/h for a single tip.
    return out;
}

// One reading of a chip found. ok = false when it fails or lies outside the
// chip's range (a corrupted read: I2C glitch, calibration lost after a
// brown-out, a chip power-cycled into its sleep defaults).
struct ChipReading {
    bool  ok = false, skip = false;                 // skip: fine, but no new value this sample
    float t = NAN, h = NAN, p = NAN, lux = NAN;
    float sky = NAN, co2 = NAN, busV = NAN, amps = NAN;   // MLX90614 (t = its own), SCD41 (t / h its own), INA
    float ainV[ADS_CHANNELS] = { NAN, NAN, NAN, NAN };
};

// A BMP280 reading outside 300..1100 hPa: log what the chip holds (air_chips.h bmp280Diag, GitHub #17).
static void bmp280LogDiag(float hPa)
{
    const uint8_t a = airAddrs[AIR_BMP280];
    uint8_t regs[10], cal[8];
    if (!i2cReadN(a, 0xF3, regs, sizeof(regs)) || !i2cReadN(a, 0x88, cal, sizeof(cal))) {
        dbgSerial.printf("BMP280: read %.1f hPa - its registers do not answer either (wiring, supply)\n", hPa);
        return;
    }
    char line[200];
    bmp280Diag(line, sizeof(line), hPa, regs, (uint16_t)(cal[0] | cal[1] << 8), (uint16_t)(cal[6] | cal[7] << 8));
    dbgSerial.println(line);
}

static ChipReading readAirChip(AirChip c)
{
    ChipReading r;
    switch (c) {
        case AIR_BME280:   // datasheet: -40..85 °C, 300..1100 hPa, 0..100 %
            if (!bme.takeForcedMeasurement()) return r;
            r.t = bme.readTemperature(); r.p = bme.readPressure() / 100.0f; r.h = bme.readHumidity();
            r.ok = r.t >= -40.0f && r.t <= 85.0f && r.p >= 300.0f && r.p <= 1100.0f && r.h >= 0.0f && r.h <= 100.0f;
            break;
        case AIR_BMP280:   // 300..1100 hPa
            if (!bmp280.takeForcedMeasurement()) return r;
            r.p = bmp280.readPressure() / 100.0f;
            r.ok = r.p >= 300.0f && r.p <= 1100.0f;
            if (!r.ok) bmp280LogDiag(r.p);
            break;
        case AIR_BMP390:   // 300..1250 hPa
            if (!bmp390.performReading()) return r;
            r.p = (float)(bmp390.pressure / 100.0);
            r.ok = r.p >= 300.0f && r.p <= 1250.0f;
            break;
        case AIR_BMP581: { // 300..1250 hPa; forced: back in standby when done (at most ~50 ms)
            const uint8_t a = airAddrs[AIR_BMP581];
            if (!i2cWrite8(a, BMP581_REG_ODR, BMP581_ODR_FORCED)) return r;
            delay(30);
            int odr = -1;
            for (int i = 0; i < 10 && ((odr = i2cRead8(a, BMP581_REG_ODR)) < 0 || (odr & 0x03)); i++) delay(5);
            if (odr < 0 || (odr & 0x03)) return r;
            uint8_t b[6];
            if (!i2cReadN(a, BMP581_REG_DATA, b, 6)) return r;
            float t;
            bmp581Decode(b, t, r.p);
            r.ok = r.p >= 300.0f && r.p <= 1250.0f && t >= -40.0f && t <= 85.0f;
            break;
        }
        case AIR_SHT4X: {  // -40..125 °C; high repeatability, 8.3 ms
            uint8_t b[6];
            r.ok = sht4xCommand(airAddrs[AIR_SHT4X], 0xFD, 10, b) && sht4xDecode(b, r.t, r.h) &&
                   r.t >= -40.0f && r.t <= 125.0f;
            break;
        }
        case AIR_VEML7700: {   // 0..about 140 klx; the next setting from this count
            const uint8_t a = airAddrs[AIR_VEML7700];
            const int raw = i2cRead16le(a, 0x04);
            if (raw < 0) return r;
            const int next = vemlNextStep((uint16_t)raw, vemlStep);
            r.skip = vemlSaturated((uint16_t)raw, vemlStep);   // above this setting's range: the next one tells
            r.lux = vemlLux((uint16_t)raw, vemlStep);
            if (next != vemlStep) {
                if (!i2cWrite16le(a, 0x00, vemlConf(next))) return r;
                vemlStep = next;
            }
            r.ok = r.lux >= 0.0f && r.lux <= 200000.0f;
            break;
        }
        case AIR_SHT3X: {      // -40..125 °C; high repeatability, max. 15.5 ms
            uint8_t b[6];
            r.ok = i2cCommand16(airAddrs[AIR_SHT3X], 0x2400, 16, b, 6) && sht3xDecode(b, r.t, r.h) &&
                   r.t >= -40.0f && r.t <= 125.0f;
            break;
        }
        case AIR_AHT20: {      // the measurement started at the previous sample; then the next one
            const uint8_t a = airAddrs[AIR_AHT20];
            if (!aht20Triggered) { r.ok = aht20Trigger(a); r.skip = true; break; }
            uint8_t b[7];
            if (Wire2.requestFrom(a, (uint8_t)7) != 7) return r;
            for (int i = 0; i < 7; i++) b[i] = (uint8_t)Wire2.read();
            if (b[0] & 0x80) { r.ok = r.skip = true; break; }   // still busy: read next time
            r.ok = aht20Decode(b, r.t, r.h) && r.t >= -40.0f && r.t <= 85.0f && aht20Trigger(a);
            break;
        }
        case AIR_HTU21: {      // the measurement started at the previous sample, then the other one
            const uint8_t a = airAddrs[AIR_HTU21];
            float v;
            const bool hum = htuHumNext;
            if (!htuResult(a, v)) {               // not finished, or gone: three samples in a row = missing
                r.ok = ++htuMisses < 3 && htuTrigger(a, hum);
                r.skip = true;
                break;
            }
            htuMisses = 0;
            if (hum) htuRh = v; else htuT = v;
            if (!htuTrigger(a, !hum)) return r;
            r.t = htuT; r.h = htuRh;
            r.ok = !isnan(htuT) && htuT > -40.0f && htuT < 125.0f;
            r.skip = isnan(htuRh);
            break;
        }
        case AIR_MLX90614: {   // sky: -70..380 °C (datasheet object range); its own: -40..125 °C
            const uint8_t a = airAddrs[AIR_MLX90614];
            r.ok = mlxRead(a, 0x06, r.t) && mlxRead(a, 0x07, r.sky) && r.t > -40.0f && r.t < 125.0f &&
                   r.sky > -70.0f && r.sky < 380.0f;
            break;
        }
        case AIR_SCD41: {      // a new value every 5 s; 0..40000 ppm
            const uint8_t a = airAddrs[AIR_SCD41];
            uint8_t b[9];
            uint16_t w;
            if (!i2cCommand16(a, 0xE4B8, 1, b, 3) || !scd41Words(b, 1, &w)) return r;
            if (!(w & 0x07FF)) { r.ok = r.skip = true; break; }   // no new value yet
            r.ok = i2cCommand16(a, 0xEC05, 1, b, 9) && scd41Decode(b, r.co2, r.t, r.h) && r.co2 <= 40000.0f;
            break;
        }
        case AIR_ADS1115: {    // the inputs in use, one single shot each (7.8 ms at 128 SPS)
            const uint8_t a = airAddrs[AIR_ADS1115];
            for (int ch = 0; ch < ADS_CHANNELS; ch++) {
                AinDef d;
                if (!ainParse(gCfg.ain[ch], d) || !d.on()) continue;
                if (!i2cWrite16be(a, 0x01, adsConfig(ch))) return r;
                delay(9);
                const int raw = i2cRead16be(a, 0x00);
                if (raw < 0) return r;
                r.ainV[ch] = adsVolts((int16_t)raw);
            }
            r.ok = true;
            break;
        }
        case AIR_INA219:       // bus 0..32 V
        case AIR_INA226: {     // bus 0..36 V
            const uint8_t a = airAddrs[c];
            const int sh = i2cRead16be(a, 0x01), bus = i2cRead16be(a, 0x02);
            if (sh < 0 || bus < 0) return r;
            const float vs = c == AIR_INA226 ? ina226ShuntV((int16_t)sh) : ina219ShuntV((int16_t)sh);
            r.busV = c == AIR_INA226 ? ina226BusV((uint16_t)bus) : ina219BusV((uint16_t)bus);
            r.amps = vs / (gCfg.inaShuntMohm / 1000.0f);
            r.ok = r.busV >= 0.0f && r.busV <= 36.0f;
            break;
        }
        case AIR_BH1750: {     // 0..about 121 klx
            const uint8_t a = airAddrs[AIR_BH1750];
            if (Wire2.requestFrom(a, (uint8_t)2) != 2) return r;
            const int hi = Wire2.read(), lo = Wire2.read();
            const uint16_t raw = (uint16_t)(hi << 8 | lo);
            const uint8_t next = bh1750NextMt(raw, bh1750Mt);
            r.skip = bh1750Saturated(raw, bh1750Mt);
            r.lux = bh1750Lux(raw, bh1750Mt);
            if (next != bh1750Mt) {
                if (!bh1750Setup(a, next)) return r;
                bh1750Mt = next;
            }
            r.ok = r.lux <= 200000.0f;
            break;
        }
        default:
            break;
    }
    return r;
}

// ---- I2C test: a plain-text report of the bus and the chips found, for an issue (docs/troubleshooting.md) ----
static volatile bool airDiagReq = false;
static I2cDiagState  airDiagState = I2C_DIAG_NONE;
static std::string        airDiagText;
static std::mutex    airDiagMutex;

void sensorsI2cDiagRequest() { airDiagReq = true; { LeafLock l(airDiagMutex); airDiagState = I2C_DIAG_WAITING; } }
I2cDiagState sensorsI2cDiagState() { LeafLock l(airDiagMutex); return airDiagState; }
std::string sensorsI2cDiagReport() { LeafLock l(airDiagMutex); return airDiagState == I2C_DIAG_DONE ? airDiagText : std::string(); }

static void diagAdd(std::string& s, const char* fmt, ...)
{
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    s += b;
}

static void diagBytes(std::string& s, const char* label, bool ok, const uint8_t* b, uint8_t n)
{
    s += label;
    if (!ok) { s += " not readable\n"; return; }
    for (uint8_t i = 0; i < n; i++) diagAdd(s, " %02X", b[i]);
    s += "\n";
}

static void diagReading(std::string& s, int n, const ChipReading& r)
{
    diagAdd(s, "    reading %d: %s", n, r.ok ? (r.skip ? "ok, no new value yet" : "ok") : "FAILED or implausible");
    const struct { const char* name; float v; } vals[] = { { "T", r.t }, { "RH", r.h }, { "p", r.p }, { "lux", r.lux }, { "sky", r.sky },
                                                           { "CO2", r.co2 }, { "busV", r.busV }, { "A", r.amps } };
    for (const auto& v : vals) if (!isnan(v.v)) diagAdd(s, ", %s %.2f", v.name, (double)v.v);
    for (int ch = 0; ch < ADS_CHANNELS; ch++) if (!isnan(r.ainV[ch])) diagAdd(s, ", AIN%d %.3f V", ch + 1, (double)r.ainV[ch]);
    s += "\n";
}

static std::string i2cDiagBuild()
{
    std::string s;
    s.reserve(6144);
    s += "Universal Weather Node - I2C test (no passwords or keys in this file)\n";
    diagAdd(s, "Firmware: %s\nBoard: Heltec WiFi LoRa 32 V4, PCB %s\nUptime: %lu s\n\n", FIRMWARE_VERSION, boardPcbName(),
            (unsigned long)(millis() / 1000));
    if (!wireStarted) { s += "The I2C bus is not started.\n"; return s; }
    int sda = -1, scl = -1;
    bool old = false;
    sensorsAirBus(sda, scl, old);
    diagAdd(s, "Bus: SDA GPIO%d, SCL GPIO%d, clock %lu Hz\n", sda, scl, (unsigned long)Wire2.getClock());
    const int lvSda = gpio_get_level((gpio_num_t)sda), lvScl = gpio_get_level((gpio_num_t)scl);
    diagAdd(s, "Idle level: SDA %d, SCL %d (both should be 1; 0 = short circuit or a missing pull-up)\n", lvSda, lvScl);

    s += "Answering addresses:";
    int found = 0;
    const esp_log_level_t oldLevel = esp_log_level_get("*");
    esp_log_level_set("*", ESP_LOG_NONE);   // every absent address would log an error
    for (uint8_t a = 0x08; a <= 0x77; a++) {
        Wire2.beginTransmission(a);
        const uint8_t e = Wire2.endTransmission();
        if (e == 2) continue;   // NACK: nobody there
        found++;
        if (e == 0) diagAdd(s, " 0x%02X", a); else diagAdd(s, " 0x%02X(error %u)", a, e);
    }
    esp_log_level_set("*", oldLevel);
    s += found ? "\n" : " none\n";
    diagAdd(s, "Verdict (bus): %s\n", i2cBusVerdict(lvSda, lvScl, found));

    for (uint8_t a : { (uint8_t)0x76, (uint8_t)0x77 }) {
        const int d0 = i2cRead8(a, 0xD0), r0 = i2cRead8(a, 0x00);
        if (d0 < 0 && r0 < 0) continue;
        diagAdd(s, "0x%02X: register 0xD0 = 0x%02X (%s), register 0x00 = 0x%02X (%s)\n", a, d0 & 0xFF, boschRegDName(d0), r0 & 0xFF, boschReg00Name(r0));
    }

    s += "\nChips the firmware uses:\n";
    int used = 0;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        const AirChip c = (AirChip)i;
        const bool inUse = airMask & airBit(c);
        if (!inUse && !airAddrs[i]) continue;   // airAddrs: set once the chip's init succeeded (also when marked missing since)
        used++;
        const uint8_t a = airAddrs[i];
        diagAdd(s, "  %s at 0x%02X%s\n", airChipName(c), a, inUse ? "" : " (marked missing after a failed or implausible reading)");
        const bool bosch = c == AIR_BMP280 || c == AIR_BME280;
        uint8_t cal[24] = {}, regs[3][10] = {};
        bool calOk = false;
        if (bosch) { calOk = i2cReadN(a, 0x88, cal, sizeof(cal)); diagBytes(s, "    calibration 0x88..0x9F:", calOk, cal, sizeof(cal)); }
        int okCount = 0;
        for (int n = 1; n <= 3; n++) {
            if (n > 1) delay(120);
            const ChipReading r = readAirChip(c);
            diagReading(s, n, r);
            if (r.ok) okCount++;
            if (bosch) { const bool ok = i2cReadN(a, 0xF3, regs[n - 1], sizeof(regs[0])); diagBytes(s, "      registers 0xF3..0xFC:", ok, regs[n - 1], sizeof(regs[0])); }
        }
        const char* v = bosch ? boschVerdict(regs, 3, okCount, calOk ? (uint16_t)(cal[0] | cal[1] << 8) : 0, calOk ? (uint16_t)(cal[6] | cal[7] << 8) : 0)
                              : (okCount == 0 ? "no reading was plausible: check the wiring, else try another module" : nullptr);
        diagAdd(s, "    Verdict: %s\n", v ? v : (okCount == 3 ? "works" : "works, with a failed reading in between"));
    }
    if (!used) s += "  none found\n";
    return s;
}

static void i2cDiagRun()
{
    std::string r = i2cDiagBuild();
    LeafLock l(airDiagMutex);
    airDiagText = std::move(r);
    airDiagState = I2C_DIAG_DONE;
}

AirRead readBoardAir()
{
    if (airRescanReq) { airRescanReq = false; airMask = 0; airForgetSeen(); airUpdatePresence(); airProbeDue = true; }   // the settings page's "Search the bus again"
    // Chips not found yet (hot-plug): an absent address makes the I2C driver log an error on every try, so the search runs on a
    // request, after a chip dropped out, and otherwise every AIR_REPROBE_MS - not on every slow sample.
    if (airProbeDue || millis() - airLastProbeMs >= AIR_REPROBE_MS) { airProbeDue = false; airLastProbeMs = millis(); probeAir(); }
    if (airDiagReq) { airDiagReq = false; i2cDiagRun(); }

    ChipReading rd[AIR_CHIP_COUNT];
    AirMask okMask = 0;
    for (int i = 0; i < AIR_CHIP_COUNT; i++) {
        const AirChip c = (AirChip)i;
        if (!(airMask & airBit(c))) continue;
        rd[i] = readAirChip(c);
        if (rd[i].ok) { if (!rd[i].skip) okMask |= airBit(c); continue; }
        airMask &= (AirMask)~airBit(c);   // AirMask, not uint8_t: that cast also dropped every chip from index 8 on
        dbgSerial.printf("I2C sensor: %s reading failed or implausible - marked missing, will re-probe.\n", airChipName(c));
        airProbeDue = true;
    }
    for (int i = 0; i < AIR_CHIP_COUNT; i++)
        airMiss[i] = bsMissCycles(airMiss[i], airMask & airBit((AirChip)i), airSeen & airBit((AirChip)i));
    airUpdatePresence();

    AirRead out;
    const int th = airThChip(okMask), pc = airPressChip(okMask);
    if (th >= 0) { boardTempC = rd[th].t; boardHumidity = rd[th].h; out.th = true; }
    if (pc >= 0) { boardPressAbs = rd[pc].p; out.press = true; }
    // illuminance: the best light sensor; a saturated reading (skipped) lets a
    // spare stand in for this sample
    const int lc = airLightChip(okMask);
    if (lc >= 0) { boardLux = rd[lc].lux; out.light = true; }
    // the further values (i2c_extra.h): kept over a skipped sample while the chip is there
    if (okMask & airBit(AIR_MLX90614)) {
        const ChipReading& m = rd[AIR_MLX90614];
        gI2c.skyC = m.sky; gI2c.skyAmbC = m.t;
        const StationSnap stn = stSnap();
        gI2c.cloudPct = cloudCoverPct(stn.tempValid ? stn.tempC : m.t, m.sky);   // the air: the selected source, else the sensor's own
        gI2c.skyOk = true;
    } else gI2c.skyOk = false;
    if (okMask & airBit(AIR_SCD41)) {
        const ChipReading& s = rd[AIR_SCD41];
        if (!s.skip) { gI2c.co2Ppm = s.co2; gI2c.co2TempC = s.t; gI2c.co2Hum = s.h; gI2c.co2Ok = true; }
    } else if (!(airMask & airBit(AIR_SCD41))) gI2c.co2Ok = false;
    const int pw = airPowerChip(okMask);
    if (pw >= 0) {
        gI2c.busV = rd[pw].busV; gI2c.currentA = rd[pw].amps; gI2c.powerW = rd[pw].busV * rd[pw].amps;
        gI2c.powerOk = true;
    } else gI2c.powerOk = false;
    for (int ch = 0; ch < ADS_CHANNELS; ch++) {
        AinDef d;
        const bool have = (okMask & airBit(AIR_ADS1115)) && ainParse(gCfg.ain[ch], d) && d.on() && !isnan(rd[AIR_ADS1115].ainV[ch]);
        if (have) { gI2c.ainV[ch] = rd[AIR_ADS1115].ainV[ch]; gI2c.ain[ch] = d.value(gI2c.ainV[ch]); }
        gI2c.ainOk[ch] = have;
    }
    if (out.th || out.press || out.light) {
        char a[48] = "", b[40] = "", c[32] = "";
        if (out.th) snprintf(a, sizeof(a), "%.1f °C, %.1f %%rH (%s)", boardTempC, boardHumidity, airChipName((AirChip)th));
        if (out.press) snprintf(b, sizeof(b), "%s%.1f hPa abs (%s)", out.th ? ", " : "", boardPressAbs, airChipName((AirChip)pc));
        if (out.light) snprintf(c, sizeof(c), "%s%.0f lx (%s)", out.th || out.press ? ", " : "", boardLux, airChipName((AirChip)lc));
        dbgSerial.printf("Air: %s%s%s\n", a, b, c);
    }
    return out;
}

static bool oneWireHssPowered = false;
static unsigned long oneWireStartedMs = 0;

static void powerDownOneWire()
{
    if (!oneWireHssPowered) return;
    digitalWrite(boardPins().oneWireSw, LOW);
    pinMode(gPins.oneWire, INPUT);
    oneWireHssPowered = false;
}

static bool oneWireMeasuredOnce = false;
bool oneWireMeasured() { return oneWireMeasuredOnce; }

void startOneWireConversion()
{
    // Rev 1.3+: power up VCC_1WIRE now; switched back off once the
    // conversion completes, in pollOneWireConversion().
    if (!sensorsBus1) { bus1Count = 0; oneWireMeasuredOnce = true; return; }   // no 1-Wire bus (sensorsInit() not run): nothing to wait for
    oneWireHssPowered = boardPins().oneWireSw >= 0;   // V4 Full / V4 Light: switched 1-Wire supply
    if (oneWireHssPowered) {
        digitalWrite(boardPins().oneWireSw, HIGH);
        delay(5);   // DS18B20 needs ≥1 ms after VDD power-on before first reset
    }

    // Search the bus every cycle, after VCC_1WIRE is up: getDeviceCount()
    // only returns the count from the last begin(), and on Rev 1.3 the bus is
    // unpowered at boot (a search there finds nothing). This also makes the
    // probes genuinely hot-pluggable on both revisions.
    sensorsBus1->begin();
    // each probe into its slot by ROM code (board_sensors.h): bus1Temps[s] is
    // always the same probe, whatever the bus order or which probes are plugged in
    foundN = min((int)sensorsBus1->getDeviceCount(), BS_FOUND_MAX);
    for (int k = 0; k < foundN; k++) {
        DeviceAddress a;
        foundRom[k] = sensorsBus1->getAddress(a, k) ? bsRomPack(a) : 0;
    }
    if (bsAssignProbes(gCfg.probeRom, foundRom, foundN, foundSlot)) {
        dbgSerial.println("1-Wire: new DS18B20 bound to a probe slot.");
        saveProbeSlots(gCfg);
    }
    bus1Count = 0;   // array length: the highest slot found + 1 (a slot whose probe is away reads as disconnected)
    for (int k = 0; k < foundN; k++) if (foundSlot[k] >= bus1Count) bus1Count = foundSlot[k] + 1;
    for (int i = 0; i < MAX_SENSORS_PER_BUS; i++) {
        bool here = false;
        for (int k = 0; k < foundN; k++) here |= foundSlot[k] == i;
        if (!here) { bus1Temps[i] = DEVICE_DISCONNECTED_C; bus1Fails[i] = 0; }
    }
    if (bus1Count > 0) {
        sensorsBus1->setWaitForConversion(false);   // non-blocking: request returns immediately
        sensorsBus1->requestTemperatures();
        oneWireStartedMs = millis();
    } else {
        // what the line says: idle level (the pull-up holds it high) and whether
        // anything answers a reset with a presence pulse - wiring vs. sensor
        // read against the internal pull-down (~45 kOhm): only an external
        // pull-up (4.7 kOhm) keeps the line high, an open line reads low
        pinMode(gPins.oneWire, INPUT_PULLDOWN);
        delayMicroseconds(50);
        const int pulled = digitalRead(gPins.oneWire);
        pinMode(gPins.oneWire, INPUT);
        const bool presence = oneWireBus1 && oneWireBus1->reset();
        dbgSerial.printf("1-Wire: no sensor found (GPIO%d: %s, %s)\n", gPins.oneWire,
                         pulled ? "pull-up present" : "no pull-up or line shorted to GND",
                         presence ? "presence pulse seen - a device answers but the search failed" : "no presence pulse");
        powerDownOneWire();
    }
}

bool pollOneWireConversion()
{
    if (bus1Count == 0) { oneWireMeasuredOnce = true; return true; }   // nothing was requested, see startOneWireConversion()
    // the conversion time, not the bus's "done" (board_sensors.h bsDsReadable): the loop goes on meanwhile
    const uint32_t elapsed = (uint32_t)(millis() - oneWireStartedMs);
    static bool earlyWarned = false;   // once per start
    if (!earlyWarned && elapsed < BS_DS_EARLY_MS && bsDsEarlyDone(elapsed, sensorsBus1->isConversionComplete())) {
        earlyWarned = true;
        dbgSerial.printf("1-Wire: a DS18B20 on the bus reports its measurement done after %lu ms (a real one needs about 750 ms) - "
                         "probably a copy, or wired with two wires only (parasite power); it is read after %lu ms anyway, so its values stay right\n",
                         (unsigned long)elapsed, (unsigned long)BS_DS_CONVERSION_MS);
    }
    if (!bsDsReadable(elapsed)) return false;

    for (int k = 0; k < foundN; k++) {
        const int s = foundSlot[k];
        if (s < 0) continue;   // no free slot (more probes than slots)
        DeviceAddress a;
        bsRomUnpack(foundRom[k], a);
        // A bad scratchpad CRC reads as "disconnected" although the probe answered (the conversion is done, the scratchpad
        // is still there): read again, up to two more times, before the slot counts as gone for this cycle
        for (int attempt = 0; attempt < 3; attempt++) {
            bus1Temps[s] = sensorsBus1->getTempC(a);
            if (bus1Temps[s] != DEVICE_DISCONNECTED_C) break;
        }
        bus1Fails[s] = bsFailCycles(bus1Fails[s], bus1Temps[s] != DEVICE_DISCONNECTED_C);
        if (bus1Temps[s] != DEVICE_DISCONNECTED_C)
            dbgSerial.printf("1-Wire probe %d: %.1f °C\n", s + 1, bus1Temps[s]);
        else
            dbgSerial.printf("1-Wire probe %d: read failed (bad CRC), slot empty this cycle\n", s + 1);
    }

    powerDownOneWire();
    oneWireMeasuredOnce = true;
    return true;
}

// The unit set for analog input ch (series_def.h seriesFieldUnit()); a
// stable buffer per input, refreshed on every call.
const char* seriesAinUnit(int ch)
{
    static char unit[ADS_CHANNELS][AIN_UNIT_LEN];
    if (ch < 0 || ch >= ADS_CHANNELS) return "";
    AinDef d;
    ainParse(gCfg.ain[ch], d);
    memcpy(unit[ch], d.unit, sizeof(unit[ch]));
    return unit[ch];
}
