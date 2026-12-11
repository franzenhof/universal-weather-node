// Compact binary encoder (FPort 3): thin wrappers around the table-driven encoder (payload_fields.cpp). Plain C++ on purpose - see payload.h.
#include "payload_fields.h"

size_t encodeBinary(const Measurements& m, uint8_t* out)
{
    return encodeBinaryValues(binFromMeasurements(m), out);
}

const char* dropNextGroup(Measurements& m)
{
    // the order of BIN_GROUPS; the flags of the measurements, not the encoded bits, decide what is still there
    if (m.debug)         { m.debug = false;         return "debug"; }
    if (m.hasAuxPulses)  { m.hasAuxPulses = false;  return "AUX pulses"; }
    if (m.hasAuxAin)     { m.hasAuxAin = false;     return "AUX analog"; }
    if (m.hasSources)    { m.hasSources = false;    return "sources"; }
    if (m.hasLight)      { m.hasLight = false;      return "light"; }
    if (m.hasUv)         { m.hasUv = false;         return "UV"; }
    if (m.hasWind2)      { m.hasWind2 = false;      return "wind 2"; }
    if (m.hasFanRpm)     { m.hasFanRpm = false;     return "fan speed"; }
    if (m.hasOutputs)    { m.hasOutputs = false;    return "output power"; }
    if (m.hasIoStatus)   { m.hasIoStatus = false;   return "I/O status"; }
    if (m.hasVe)         { m.hasVe = false;         return "Victron"; }
    if (m.hasBattery)    { m.hasBattery = false;    return "LiPo"; }
    for (int i = 2; i >= 0; i--)
        if (m.hasDs18b20[i]) {
            m.hasDs18b20[i] = false;
            static const char* const names[] = { "DS18B20 #0", "DS18B20 #1", "DS18B20 #2" };
            return names[i];
        }
    if (m.hasBme || m.hasPressure) { m.hasBme = m.hasPressure = false; return "temperature/humidity/pressure"; }
    if (m.hasRain)       { m.hasRain = false;       return "rain"; }
    if (m.hasWind)       { m.hasWind = false;       return "wind"; }
    return nullptr;
}

size_t encodeBinaryFitted(Measurements m, uint8_t* out, size_t limit, char* dropped, size_t droppedSize)
{
    return encodeBinaryFittedValues(binFromMeasurements(m), out, limit, dropped, droppedSize);
}
