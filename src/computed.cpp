// Computed sensors: the pure part (computed.h).
#include "computed.h"
#include "storage_layout.h"
#include <math.h>
#include <string.h>

size_t compPack(const CompSettings& s, uint8_t* out, size_t len)
{
    size_t n = 0;
    auto put = [&](uint8_t b) { if (n < len) out[n] = b; n++; };
    put(STORED_COMPUTED_SENSORS_VERSION);
    for (const auto& c : s.slot) {
        put(c.on ? 1 : 0);
        for (int f = 0; f < VF_COUNT; f++) {
            const size_t l = strnlen(c.f[f], FORMULA_MAX_LEN);
            put((uint8_t)l);
            for (size_t i = 0; i < l; i++) put((uint8_t)c.f[f][i]);
        }
    }
    return n <= len ? n : 0;
}

bool compFromPayload(const uint8_t* p, size_t len, CompSettings& s)
{
    s = CompSettings();
    size_t i = 0;
    for (auto& c : s.slot) {
        if (i >= len) { s = CompSettings(); return false; }
        c.on = p[i++] ? 1 : 0;
        for (int f = 0; f < VF_COUNT; f++) {
            if (i >= len) { s = CompSettings(); return false; }
            const size_t l = p[i++];
            if (l > FORMULA_MAX_LEN || i + l > len) { s = CompSettings(); return false; }
            memcpy(c.f[f], p + i, l);
            c.f[f][l] = '\0';
            i += l;
        }
    }
    if (i != len) { s = CompSettings(); return false; }
    return true;
}

void compEvalSlot(const CompSlotCfg& c, const FormulaEnv& env, VsValues& out, uint8_t err[VF_COUNT])
{
    out = VsValues();
    for (int f = 0; f < VF_COUNT; f++) {
        const FormulaResult r = formulaEval(c.f[f], env);
        err[f] = r.err;
        if (r.has) { out.has |= (uint16_t)(1u << f); out.v[f] = r.value; }
    }
}
