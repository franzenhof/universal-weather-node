#pragma once
#include "host_air.h"
#define BMP280_CHIPID (0x58)
struct Adafruit_BMP280 {
    enum { MODE_FORCED, SAMPLING_X2, SAMPLING_X4, FILTER_OFF, STANDBY_MS_1 };
    TwoWire* w;
    explicit Adafruit_BMP280(TwoWire* wire) : w(wire) {}
    bool begin(int a, int chipid) { return chipid == BMP280_CHIPID && hostAirAt(3, a, w); }
    void setSampling(int,int,int,int,int) {}
    bool takeForcedMeasurement() { return hostAirOn[3] && !hostAirFail[3]; }
    float readPressure() { return hostAirP[3]; }
};
