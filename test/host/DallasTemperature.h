#pragma once
#include <OneWire.h>
constexpr float DEVICE_DISCONNECTED_C=-127.0f;
typedef uint8_t DeviceAddress[8];
extern int hostProbeCount;
extern bool hostConversionComplete;
extern int hostProbeFailReads;
extern float hostProbeTemps[3];
extern uint64_t hostProbeRoms[3];
struct DallasTemperature {
    explicit DallasTemperature(OneWire*) {}
    void begin() {}
    int getDeviceCount() { return hostProbeCount; }
    void setWaitForConversion(bool) {}
    void requestTemperatures() {}
    bool isConversionComplete() { return hostConversionComplete; }
    float getTempCByIndex(int i) { return hostProbeTemps[i]; }
    bool getAddress(uint8_t* a, int i) { for (int b = 0; b < 8; b++) a[b] = (uint8_t)(hostProbeRoms[i] >> (56 - 8 * b)); return hostProbeRoms[i] != 0; }
    float getTempC(const uint8_t* a) {
        if (hostProbeFailReads > 0) { hostProbeFailReads--; return DEVICE_DISCONNECTED_C; }
        uint64_t v = 0; for (int b = 0; b < 8; b++) v = v << 8 | a[b];
        for (int i = 0; i < hostProbeCount; i++) if (hostProbeRoms[i] == v) return hostProbeTemps[i];
        return DEVICE_DISCONNECTED_C;
    }
};
