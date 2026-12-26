// The offset of a correction (src/corr_units.h): stored metric, entered and shown in the display units; a temperature offset is a
// difference (x1.8, never +-32); a form saved untouched keeps the stored value (no rounding drift).
#include "corr_units.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

static bool near(float a, float b) { return std::fabs(a - b) <= 1e-4f * (1.0f + std::fabs(b)); }
static float typed(uint8_t q, float stored, const Config& c, const char* edited = nullptr)
{
    char t[24];
    corrOffsetText(t, sizeof t, q, stored, c);
    const char* posted = edited ? edited : t;   // an untouched form posts exactly the rendered text
    return corrOffsetStore(q, strtof(posted, nullptr), posted, stored, c);
}

int main()
{
    Config metric, imperial, kmh, mph;
    metric.unitSystem = 0; metric.windUnitMs = 1;
    imperial.unitSystem = 1;
    kmh.unitSystem = 0; kmh.windUnitMs = 0;
    mph.unitSystem = 0; mph.windUnitMs = 2;
    const uint8_t T = VQ_TEMPERATURE, P = VQ_PRESSURE, W = VQ_WIND_SPEED, R = VQ_PRECIPITATION, H = VQ_HUMIDITY;
    char t[24];

    // the kind: a temperature offset is a difference, the others convert like the value
    assert(corrOffsetKind(T) == PK_TEMP_DELTA && corrOffsetKind(P) == PK_PRESS && corrOffsetKind(W) == PK_SPEED && corrOffsetKind(H) == PK_PLAIN);
    // shown: 0.5 K = 0.9 F (no 32), -0.5 K = -0.9 F
    corrOffsetText(t, sizeof t, T, 0.5f, imperial);  assert(!strcmp(t, "0.9"));
    corrOffsetText(t, sizeof t, T, -0.5f, imperial); assert(!strcmp(t, "-0.9"));
    corrOffsetText(t, sizeof t, T, 0.5f, metric);    assert(!strcmp(t, "0.5"));
    // the case of GitHub #16: -0.9 typed in F is -0.5 K, not -0.9
    assert(near(corrOffsetStore(T, -0.9f, "-0.9", 0.0f, imperial), -0.5f));
    assert(near(corrOffsetStore(T, 0.9f, "0.9", 0.0f, imperial), 0.5f));
    assert(corrOffsetStore(T, 0.0f, "0", 0.7f, imperial) == 0.0f);          // 0 is 0 (a difference has no 32)
    // metric: unchanged
    assert(corrOffsetStore(T, -0.9f, "-0.9", 0.0f, metric) == -0.9f);
    // pressure, wind, rain: by factor
    assert(near(corrOffsetStore(P, 0.03f, "0.03", 0.0f, imperial), 0.03f * 33.8639f));
    assert(near(corrOffsetStore(W, 1.0f, "1", 0.0f, kmh), 1.0f / 3.6f));
    assert(near(corrOffsetStore(W, 1.0f, "1", 0.0f, mph), 1.0f / 2.23694f));
    assert(near(corrOffsetStore(R, 0.1f, "0.1", 0.0f, imperial), 0.1f * 25.4f));
    assert(corrOffsetStore(H, 3.0f, "3", 0.0f, imperial) == 3.0f);          // a plain quantity never converts

    // round trip: an untouched form keeps the stored value exactly, whatever the units
    for (const Config* c : { &metric, &imperial, &kmh, &mph })
        for (uint8_t q : { T, P, W, R, H })
            for (float v : { 0.5f, -0.5f, 0.1f, -0.9f, 1.37f, 12.345f, 0.0f, 100.0f }) assert(typed(q, v, *c) == v);
    // 0.5 C -> 0.9 F -> still 0.5 after saving; an edited field is converted
    assert(typed(T, 0.5f, imperial) == 0.5f);
    assert(near(typed(T, 0.5f, imperial, "-0.9"), -0.5f));
    // the stored value of a text that differs from the rendered one is the converted text, not the old value
    assert(near(corrOffsetStore(T, 1.8f, "1.8", 0.5f, imperial), 1.0f));

    // a wind direction takes only its alignment (GitHub #16 screenshot: dir x 1 + 32): factor forced to 1, -180 ... +180
    {
        float f = 1.1f;
        assert(corrDirAlign("dir", f, 32.0f) && f == 1.0f);
        f = 1.0f; assert(corrDirAlign("dir", f, -180.0f) && corrDirAlign("dir", f, 180.0f));
        f = 1.0f; assert(!corrDirAlign("dir", f, 181.0f) && !corrDirAlign("dir", f, -200.0f));
        f = 1.2f; assert(corrDirAlign("temp", f, 500.0f) && f == 1.2f);     // any other value: unchanged, no range
    }
    return 0;
}
