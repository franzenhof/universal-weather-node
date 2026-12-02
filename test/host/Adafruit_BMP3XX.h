#pragma once
#include "host_air.h"
#define BMP3_OVERSAMPLING_2X 1
#define BMP3_OVERSAMPLING_8X 3
#define BMP3_IIR_FILTER_DISABLE 0
struct Adafruit_BMP3XX {
    double temperature = 0, pressure = 0;
    bool begin_I2C(int a, TwoWire* w) { return hostAirAt(2, a, w); }
    bool setTemperatureOversampling(int) { return true; }
    bool setPressureOversampling(int) { return true; }
    bool setIIRFilterCoeff(int) { return true; }
    bool performReading() { if (!hostAirOn[2] || hostAirFail[2]) return false; temperature = hostAirT[2]; pressure = hostAirP[2]; return true; }
};
