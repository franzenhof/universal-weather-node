// Computed sensors, pure part (src/computed.h): NVS payload, evaluation of a slot.
#include "../src/computed.h"
#include "../src/storage_layout.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace {
bool lookup(const char* n, float& v, void*)
{
    if (!strcmp(n, "garden_temp")) { v = 20.0f; return true; }
    if (!strcmp(n, "ds1_temp"))    { v = 18.0f; return true; }
    if (!strcmp(n, "silent_hum"))  { v = NAN;   return true; }
    return false;
}
float isday(float, float, void*) { return 1.0f; }
}

int main()
{
    std::unique_ptr<CompSettings> s(new CompSettings()), back(new CompSettings());
    s->slot[0].on = 1;
    strcpy(s->slot[0].f[VF_TEMP], "min(garden_temp, ds1_temp)");
    strcpy(s->slot[0].f[VF_HUM], "silent_hum");
    memset(s->slot[3].f[VF_LUX], 'x', FORMULA_MAX_LEN);   // the longest formula
    s->slot[3].f[VF_LUX][FORMULA_MAX_LEN] = '\0';
    assert(compAnyOn(*s));

    // round trip
    std::unique_ptr<uint8_t[]> buf(new uint8_t[COMP_BLOB_MAX]);
    const size_t n = compPack(*s, buf.get(), COMP_BLOB_MAX);
    assert(n > 1 && buf[0] == STORED_COMPUTED_SENSORS_VERSION);
    assert(compFromPayload(buf.get() + 1, n - 1, *back));
    assert(back->slot[0].on == 1 && back->slot[1].on == 0);
    assert(!strcmp(back->slot[0].f[VF_TEMP], "min(garden_temp, ds1_temp)"));
    assert(strlen(back->slot[3].f[VF_LUX]) == FORMULA_MAX_LEN && back->slot[2].f[VF_TEMP][0] == '\0');
    assert(compPack(*s, buf.get(), n - 1) == 0);           // no room

    // damaged payloads: defaults
    assert(!compFromPayload(buf.get() + 1, n - 2, *back) && !compAnyOn(*back));   // cut short
    buf[n] = 0;
    assert(!compFromPayload(buf.get() + 1, n, *back) && back->slot[0].f[VF_TEMP][0] == '\0');   // trailing byte
    buf[2] = FORMULA_MAX_LEN + 1;                          // slot 0, temperature: length too big
    assert(!compFromPayload(buf.get() + 1, n - 1, *back));
    {   // all empty: on byte + 9 zero lengths per slot
        uint8_t empty[COMP_SLOTS * (1 + VF_COUNT)] = {};
        assert(compFromPayload(empty, sizeof(empty), *back) && !compAnyOn(*back));
    }

    // a slot's values: a formula with a value, one without, one with an error, empty ones
    FormulaEnv env; env.lookup = lookup; env.isday = isday; env.ctx = nullptr;
    strcpy(s->slot[0].f[VF_PRESS], "nope + 1");
    VsValues vs;
    uint8_t err[VF_COUNT];
    compEvalSlot(s->slot[0], env, vs, err);
    assert((vs.has & (1u << VF_TEMP)) && std::fabs(vs.v[VF_TEMP] - 18.0f) < 0.001f);
    assert(!(vs.has & (1u << VF_HUM)) && err[VF_HUM] == FE_OK);       // known, no value now
    assert(!(vs.has & (1u << VF_PRESS)) && err[VF_PRESS] == FE_UNKNOWN_NAME);
    assert(err[VF_WIND] == FE_EMPTY && vs.has == (1u << VF_TEMP));

    // IDs
    assert(compSensorId(0) == 0xE2000001UL && compSensorId(3) == 0xE2000004UL);
    assert(compSlotOfId(0xE2000001UL) == 0 && compSlotOfId(0xE2000004UL) == 3);
    assert(compSlotOfId(0xE2000000UL) < 0 && compSlotOfId(0xE2000005UL) < 0 && compSlotOfId(0xE1000001UL) < 0);

    puts("computed ok");
    return 0;
}
