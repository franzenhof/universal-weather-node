#pragma once
// The offset of a value's correction (value x factor + offset): stored in the quantity's metric unit (value_meta.h, backups, MQTT and
// downlink parameters), but entered and shown in the device's display units (Settings -> Basics -> Units, the wind unit). The factor has
// no unit. A temperature offset is a difference: x1.8 between C and F, never +-32. Every conversion is the one table of units.h.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include "units.h"
#include "value_pool.h"

// the conversion kind of a quantity's offset: a temperature offset is a difference
inline PhKind corrOffsetKind(uint8_t quantity)
{
    if (quantity >= VQ_COUNT) return PK_PLAIN;
    const PhKind k = VP_QUANTITIES[quantity].kind;
    return k == PK_TEMP ? PK_TEMP_DELTA : k;
}
// metric -> the text shown (6 significant digits: enough that the text converts back to the same stored value)
inline void corrOffsetText(char* buf, size_t n, uint8_t quantity, float metric, const Config& c)
{
    snprintf(buf, n, "%.6g", (double)unitOut(corrOffsetKind(quantity), metric, c));
}
// the text posted for an offset -> the metric value to store. When the text is the one the stored value renders as, the stored value
// itself is returned: saving a form without touching the field never changes what is stored (no rounding drift).
inline float corrOffsetStore(uint8_t quantity, float shown, const char* postedText, float stored, const Config& c)
{
    char now[24];
    corrOffsetText(now, sizeof now, quantity, stored, c);
    if (postedText && postedText[0] && !strcmp(postedText, now)) return stored;
    return unitIn(corrOffsetKind(quantity), shown, c);
}

// A wind direction (key "dir") takes only its alignment: the factor is always 1 and the offset -180 ... +180 degrees (value_meta.cpp
// keeps the corrected direction on the circle). false = an offset outside that range (rejected, nothing stored).
inline bool corrDirAlign(const char* key, float& factor, float offset)
{
    if (!key || strcmp(key, "dir")) return true;
    factor = 1.0f;
    return offset >= -180.0f && offset <= 180.0f;
}
