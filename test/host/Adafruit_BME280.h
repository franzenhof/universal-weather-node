#pragma once
#include "host_air.h"
struct Adafruit_BME280 {
    enum { MODE_FORCED, SAMPLING_X1, FILTER_OFF, STANDBY_MS_0_5 };
    TwoWire* w = nullptr;
    bool begin(int a, TwoWire* wire) { w = wire; return hostAirAt(1, a, w); }
    void setSampling(int,int,int,int,int,int) {}
    bool takeForcedMeasurement() { return hostAirOn[1] && !hostAirFail[1]; }
    float readTemperature() { return hostAirT[1]; }
    float readPressure() { return hostAirP[1]; }
    float readHumidity() { return hostAirH[1]; }
};
