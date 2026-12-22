#pragma once
// The plain unit factors in one place (no dependencies, so the host tests of the
// weather-network formats can use it too). units.h builds the output tables on them.

constexpr float UM_IN_MM     = 25.4f;     // 1 inch in mm
constexpr float UM_INHG_HPA  = 33.8639f;  // 1 inHg in hPa
constexpr float UM_MS_TO_KMH = 3.6f;      // m/s -> km/h

inline float unitCtoF(float c) { return c * 1.8f + 32.0f; }
inline float unitFtoC(float f) { return (f - 32.0f) / 1.8f; }
