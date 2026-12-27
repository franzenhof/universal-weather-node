#pragma once
#include <stdint.h>
#include <stddef.h>
// Host I2C: the air-sensor fakes (test/host/runtime.cpp hostAir*). sda = SDA
// pin of the last begin(); a fake chip answers only on its pin (hostAirSda).
bool hostI2cWrite(int sda, uint8_t addr, const uint8_t* d, int n);   // false = NACK
int  hostI2cRead(int sda, uint8_t addr, uint8_t* d, int n);         // bytes returned
struct TwoWire {
    int sda = -1, scl = -1;
    uint8_t addr = 0, tx[4] = {}, rx[16] = {};
    int txLen = 0, rxLen = 0, rxPos = 0;
    explicit TwoWire(int) {}
    void begin(int a, int b, int) { sda = a; scl = b; }
    void end() { sda = scl = -1; }
    void setTimeOut(int) {}
    uint32_t getClock() { return 50000; }
    void beginTransmission(uint8_t a) { addr = a; txLen = 0; }
    size_t write(uint8_t b) { if (txLen < 4) tx[txLen++] = b; return 1; }
    uint8_t endTransmission(bool = true) { return hostI2cWrite(sda, addr, tx, txLen) ? 0 : 2; }
    uint8_t requestFrom(uint8_t a, uint8_t n) { rxLen = hostI2cRead(sda, a, rx, n > 16 ? 16 : n); rxPos = 0; return (uint8_t)rxLen; }
    int read() { return rxPos < rxLen ? rx[rxPos++] : -1; }
};
