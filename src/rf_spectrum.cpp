#include "rf_spectrum.h"
#include "rf_band.h"

RfSpecPlan rfSpecPlan(int band, int stepKhz)
{
    RfSpecPlan p;
    if (stepKhz != 5 && stepKhz != 10 && stepKhz != 25) return p;
    uint32_t spanKhz;
    if (band == RF_BAND_EU868) { p.startKhz = (uint32_t)(rfBandFoFreqMhz(band) * 1000.0f + 0.5f) - 300; spanKhz = 600; }
    else if (band == RF_BAND_US915) { p.startKhz = 914000; spanKhz = 2000; }
    else return p;
    p.stepKhz = (uint16_t)stepKhz;
    p.count = (int)(spanKhz / (uint32_t)stepKhz) + 1;
    p.bwKhz = stepKhz == 5 ? 9.7f : stepKhz == 10 ? 11.7f : 29.3f;   // the filter widths the SX1262 has: about the step
    return p;
}
