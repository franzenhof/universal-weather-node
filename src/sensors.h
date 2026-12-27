#pragma once
#include "pulse_counter.h"
#include "air_chips.h"

#include <Arduino.h>
#include <math.h>
#include <string>

// ============================================================================
// FIXED PIN ASSIGNMENT (independent of PCB revision)
// ============================================================================
#define PIN_ADC_VOLTBATTERY     1   // LiPo voltage measurement (ADC)
// Davis wind direction (ADC): GPIO2 on a V3, GPIO6 on a V4 with PCB (V4 Full / V4 Light) - boardPins() / windDirPin()
// Below this the LiPo input reads only noise: no battery connected (USB powered)
constexpr float BATTERY_PRESENT_V = 2.5f;
#define PIN_ADC_BATCTRL        37   // HIGH enables ADC measurement path (from heltec wifi lora v3 board rev. 3.2)
// 1-Wire supply switch: heltec_board.h boardPins().oneWireSw (V4 Full 47, V4 Light 33, none without PCB)
// Air sensor (I2C) pins: heltec_board.h (bmePinSelect): V4 Full 41/42, V4 Light and wireless build 47/48

// ============================================================================
// PCNT CONFIGURATION (reed switch to GND). Hardware debounce on the PCB (see
// README "Custom PCB"): wind speed 330 Ω + 4.7 kΩ + 100 nF (tau ~0.5-0.9 ms),
// rain 330 Ω + 10 kΩ + 1 µF (tau ~10-15 ms), plus a 74LVC2G14 Schmitt
// trigger on Rev 1.3+. The wind filter is deliberately short (fast pulses at
// high wind), so occasional contact bounce/EMI can still get through — see
// MAX_PLAUSIBLE_WIND_SPEED_MS below for the software-side guard.
// ============================================================================
// Counters PCNT_UNIT_WINDSPEED / PCNT_UNIT_RAIN, 1.25 µs glitch filter: pulse_counter.h

// Sub-samples above this are rejected as sensor glitches (reed-switch contact
// bounce / EMI burst on the wind pulse line), not real wind: the Davis
// anemometer's own rated measuring range ends at 175 mph / 78 m/s / 281 km/h
// (see datasheet) — nothing above that is physically producible by this
// sensor regardless of actual weather. Still well below the CayenneLPP
// analog-input encoding ceiling (~327 km/h). A rejected sample is dropped
// entirely (not averaged in, not fed into the gust ratchet) rather than
// clamped, since a clamped-but-still-wrong value would silently distort both
// windSpeedMs and windGustMs the same way the raw glitch did.
#define MAX_PLAUSIBLE_WIND_SPEED_MS  78.0f   // 281 km/h — Davis anemometer rated max

// Pulse inputs (wind, rain, AUX / 2nd anemometer) are ignored until
// PULSE_SETTLE_MS after the end of setup(): lines and outputs settle after a
// start - a burst there once read as a 226 km/h gust right after an update.
constexpr unsigned long PULSE_SETTLE_MS = 10000;
void pulseSettleStart();   // end of setup()
bool pulseSettling();      // true until PULSE_SETTLE_MS after pulseSettleStart()

// ============================================================================
// I2C (air sensors, air_chips.h)
// ============================================================================
#define I2C_FREQUENCY           50000

// DS18B20
#define MAX_SENSORS_PER_BUS     3
// Temperature of DS18B20 probe p (0-based, bus search order) from the last
// cycle; false = no such probe / no reading.
bool boardProbeTempC(int p, float& c);
int  boardProbeFailCycles(int p);   // consecutive cycles the probe was found but failed to read (0 = fine or not found)

// ============================================================================
// PIN ASSIGNMENT BY PCB REVISION (runtime)
// Rev 1.2: Wind=GPIO3, Rain=GPIO4, 1-Wire=GPIO5
// Rev 1.3: Wind=GPIO6, Rain=GPIO7, 1-Wire=GPIO5
// ============================================================================
struct PinSet { int windSpeed, rain, oneWire; };
PinSet getPins();                 // PCB pins (V4 Full / V4 Light), or none without a PCB (heltec_board.h boardPins())
int windDirPin();                 // wind direction ADC of the board in effect, -1 = none
extern PinSet gPins;

// Wind / rain pulses counted in software during light sleep (low_power.cpp),
// added to the PCNT counts by readPulseCounters()
extern volatile uint32_t sleepPulsesWind, sleepPulsesRain;

// The rain running total since the start (kept across a restart, RTC memory): the one that every output reports as
// rainSinceStart / rain_total; the station table (station_table.h) mirrors it (StationSnap::rainTotalMm).
float rainSinceStartMm();
void  rainSinceStartAdd(float mm);   // increments of the selected rain source (the board gauge, a wireless sensor)

// Running rain total for the per-path rain windows (main.cpp): never goes
// backwards, unlike rainSinceStartMm(), which resetRainAccumulator() sets to 0.
float rainWindowTotalMm();
void  resetRainAccumulator();   // the total since the start = 0, the windows keep counting

// Early ADC pin setup, so the wind-direction ADC is already usable for the
// "Calibrate Wind Direction" page (/calibrate/sample) from the first start.
// Call once from setup().
void sensorsEarlyInit();

// Full sensor init (air sensors, 1-Wire, PCNT) — run once gCfg/pcbVersion are
// known, i.e. after the settings are loaded.
void sensorsInit(const PinSet& pins);

int      adcAverage(int pin, int samples = 8);
float    readBatteryVoltage();
uint16_t readWindDirection();
// One wind sample: raw pulses since the previous read. Aggregation (means,
// 3-s gust, per-path windows) happens in wind_window.h / main.cpp.
struct PulseSample {
    bool     windValid  = false;   // wind enabled and the rate is plausible
    uint32_t windPulses = 0;
    uint16_t elapsedMs  = 0;       // time the pulses were counted over
    float    rainMm     = 0.0f;    // also added to rainMMSinceStart
};
PulseSample readPulseCounters();
// Board air sensors (air_chips.h: SHT4x, BME280, BMP390, BMP280, VEML7700, BH1750, any mix).
// The I2C pins in use (SDA, SCL); true = the old wireless wiring on 41/42
// (hint: move it to 47/48).
void     sensorsAirBus(int& sda, int& scl, bool& oldWiring);
bool     sensorsAirChip(AirChip c, uint8_t& addr);   // false = not found
int      sensorsAirChipMissing(AirChip c, uint8_t& addr);   // samples a chip found before has not answered (0 = there / never found)
void     sensorsAirRescan();                         // settings page: forget what was found, look again at the next air measurement
// I2C test (docs/troubleshooting.md): the sensor task runs it at the next air measurement and keeps the text report
// (no secrets); the web server only asks for it and fetches the copy.
enum I2cDiagState : uint8_t { I2C_DIAG_NONE, I2C_DIAG_WAITING, I2C_DIAG_DONE };
void         sensorsI2cDiagRequest();
I2cDiagState sensorsI2cDiagState();
std::string  sensorsI2cDiagReport();   // "" until one is done
// One sample: probes the chips not found yet (hot-plug), reads the others and
// sets boardTempC / boardHumidity (best hygrometer), boardPressAbs (best
// barometer; sea level: sources.cpp) and boardLux (best light sensor).
// th / press / light = that value was read now.
struct AirRead { bool th = false, press = false, light = false; };
AirRead  readBoardAir();
// The further I2C values (i2c_extra.h), the latest reading; ok = the chip is
// there and answered (SCD41: keeps its last value while no new one is due).
struct I2cExtra {
    bool  skyOk = false;   float skyC = NAN, skyAmbC = NAN, cloudPct = NAN;   // MLX90614
    bool  co2Ok = false;   float co2Ppm = NAN, co2TempC = NAN, co2Hum = NAN;   // SCD41 (its T / RH: inside the module)
    bool  powerOk = false; float busV = NAN, currentA = NAN, powerW = NAN;     // INA226 / INA219
    bool  ainOk[4] = {};   float ainV[4] = { NAN, NAN, NAN, NAN }, ain[4] = { NAN, NAN, NAN, NAN };   // ADS1115, Config::ain
};
extern I2cExtra gI2c;
// Non-blocking DS18B20 read, split across two calls so loop() (button, WiFi/
// MQTT poll, watchdog) stays responsive during the ~750 ms conversion time
// instead of blocking on it. Call startOneWireConversion() once to kick off
// the read (powers the bus, issues the non-blocking conversion request),
// then pollOneWireConversion() on every following loop() iteration until it
// returns true (conversion complete, bus1Temps[] updated, bus powered back
// down) — only then is it safe to use the DS18B20 values for this cycle.
void     startOneWireConversion();
bool     pollOneWireConversion();
// false until the first 1-Wire cycle (search + conversion) has finished since the start: a bound probe has no value before that, and
// the lists say "not measured yet" instead of "not found".
bool     oneWireMeasured();

// PCNT control, exposed for params.cpp (wind/rain sensor enable downlink/MQTT params).
void configureWindPcnt();
void stopWindPcnt();
void configureRainPcnt();
void stopRainPcnt();
