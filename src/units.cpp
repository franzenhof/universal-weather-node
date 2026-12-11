#include "units.h"

// The fixed station fields use the same table as every value (units.h: unitOut / unitLabelOf).
float windSpeedForOutput(float ms, const Config& c) { return unitOut(PK_SPEED, ms, c); }
const char* windSpeedUnitLabel(const Config& c) { return unitLabelOf(PK_SPEED, "", c); }

float temperatureForOutput(float celsius, const Config& c) { return unitOut(PK_TEMP, celsius, c); }
const char* temperatureUnitLabel(const Config& c) { return unitLabelOf(PK_TEMP, "", c); }

float rainForOutput(float mm, const Config& c) { return unitOut(PK_RAIN, mm, c); }
const char* rainUnitLabel(const Config& c) { return unitLabelOf(PK_RAIN, "", c); }

float rainRateForOutput(float mmPerHour, const Config& c) { return unitOut(PK_RATE, mmPerHour, c); }
const char* rainRateUnitLabel(const Config& c) { return unitLabelOf(PK_RATE, "", c); }

float pressureForOutput(float hPa, const Config& c) { return unitOut(PK_PRESS, hPa, c); }
const char* pressureUnitLabel(const Config& c) { return unitLabelOf(PK_PRESS, "", c); }
