#pragma once
#include <Wire.h>
#include <math.h>
#include "air_chips.h"
// Fake I2C chips (index = AirChip: 0 SHT4x, 1 BME280, 2 BMP390, 3 BMP280,
// 4 VEML7700, 5 BH1750). hostAirOn: wired; hostAirAddr: 0x76 / 0x77 (SHT4x
// 0x44, VEML7700 0x10, BH1750 0x23 / 0x5C); hostAirSda: the SDA pin they hang
// on (-1 = any); hostAirT / P (Pa) / H / Lux: the readings; hostAirFail: the
// next readings fail. hostVemlConf / hostBh1750Mt: the light chips' setting.
extern bool  hostAirOn[AIR_CHIP_COUNT], hostAirFail[AIR_CHIP_COUNT];
extern int   hostAirAddr[AIR_CHIP_COUNT], hostAirSda;
extern float hostAirT[AIR_CHIP_COUNT], hostAirP[AIR_CHIP_COUNT], hostAirH[AIR_CHIP_COUNT], hostAirLux[AIR_CHIP_COUNT];
extern float hostAirX[AIR_CHIP_COUNT];      // MLX90614 sky °C, SCD41 CO2 ppm, INA bus volts
extern float hostAirAmps[AIR_CHIP_COUNT];   // INA current through its 0.1 ohm shunt
extern float hostAinV[4];                   // ADS1115 input volts
extern uint16_t hostVemlConf, hostAdsConf;
extern uint8_t  hostBh1750Mt;
extern bool     hostAhtTriggered;
extern int      hostHtuPending;
inline bool hostAirAt(int chip, int addr, const TwoWire* w)
{
    return hostAirOn[chip] && hostAirAddr[chip] == addr && (hostAirSda < 0 || (w && w->sda == hostAirSda));
}
