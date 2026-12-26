#pragma once

// Shared live state — sensor values are defined in sensors.cpp, the rest in
// main.cpp — used by the transport-agnostic modules (params, json_payload,
// wifi_mqtt, web_api) as well as by lora_payload.cpp and portal.cpp (decoder / calibration helpers).

#include "config.h"
#include <atomic>

#ifdef ARDUINO
// The settings live in the PSRAM (~10 KB less internal RAM, main.cpp): until the first
// line of setup() moves them there, gCfg reads the defaults in flash (read-only).
extern Config* gCfgPtr;
#define gCfg (*gCfgPtr)
#else
extern Config gCfg;   // host tests define it
#endif
// set by a command (LoRaWAN downlink / MQTT, another task), taken by the measurement loop
extern std::atomic<bool> setupAccessRequested;   // downlink 0x03 / MQTT "setupAp": the main loop opens the setup access point

extern float    batteryVolt;
extern float    cpuTemperature;
extern const char* gResetReason;   // cause of the last restart, set once in setup()
extern char gRollbackFrom[33];     // version of the update the bootloader rolled back from ("" = none), set in setup() (main.cpp)
extern unsigned long gBaseCycleMs; // current base cycle (shortest send interval), set by loop()

// Board air sensors (sensors.cpp, air_chips.h): present = a chip for that
// value was found; the values are the latest reading, then the cycle mean
// (main.cpp). Outputs keep the old names (bme280Present, bme280_* keys).
extern bool     boardThPresent;      // SHT4x or BME280: temperature + humidity
extern bool     boardPressPresent;   // BMP390, BME280 or BMP280: pressure
extern bool     boardLightPresent;   // VEML7700 or BH1750: illuminance
extern float    boardTempC;
extern float    boardPressAbs;
extern float    boardHumidity;
extern float    boardLux;

extern float    bus1Temps[];
extern int      bus1Count;

extern uint8_t  loopCount;
extern int      sendFailCount;

// millis() timestamp of the last completed measurement cycle (transmit +
// reset accumulators); used to compute time remaining until the next one.
extern unsigned long lastSendMs;
extern bool gLoraUplinkNextCycle;   // a LoRaWAN uplink is due at the end of the current base cycle
extern bool gLoraUplinkPending;     // the cycle that just ended is waiting for its conversion, then sends this uplink (radio plan)

// PCNT control functions (configureWindPcnt, stopWindPcnt, configureRainPcnt,
// stopRainPcnt) are declared in sensors.h, the module that defines them —
// include that directly if you need them (e.g. params.cpp).
