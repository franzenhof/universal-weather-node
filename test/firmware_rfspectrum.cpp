// Spectrum (src/rf_spectrum.h): the sweep plan, the ring of sweeps.
#include "rf_spectrum.h"
#include "rf_band.h"
#include <cassert>
#include <cstdio>

int main()
{
    // the plan: EU 868.0 .. 868.6, US 914.0 .. 916.0, three steps, nothing else
    {
        const RfSpecPlan p = rfSpecPlan(RF_BAND_EU868, 10);
        assert(p.startKhz == 868000 && p.stepKhz == 10 && p.count == 61 && rfSpecPointKhz(p, p.count - 1) == 868600);
        assert(p.bwKhz > 11.6f && p.bwKhz < 11.8f);
        assert(rfSpecPlan(RF_BAND_EU868, 5).count == 121 && rfSpecPlan(RF_BAND_EU868, 25).count == 25);
        assert(rfSpecPointKhz(rfSpecPlan(RF_BAND_EU868, 25), 24) == 868600);
        const RfSpecPlan u = rfSpecPlan(RF_BAND_US915, 5);
        assert(u.startKhz == 914000 && u.count == 401 && u.count <= RF_SPEC_MAX_POINTS && rfSpecPointKhz(u, 400) == 916000);
        assert(rfSpecPlan(RF_BAND_US915, 10).count == 201 && rfSpecPlan(RF_BAND_US915, 25).count == 81);
        assert(rfSpecPlan(RF_BAND_EU868, 5).count <= RF_SPEC_MAX_POINTS);
        assert(rfSpecPlan(RF_BAND_AU921, 10).count == 0);
        assert(rfSpecPlan(RF_BAND_EU868, 7).count == 0 && rfSpecPlan(RF_BAND_EU868, 0).count == 0);
        for (int i = 0; i + 1 < rfSpecPlan(RF_BAND_EU868, 10).count; i++)   // strictly rising points
            assert(rfSpecPointKhz(p, i) < rfSpecPointKhz(p, i + 1));
    }

    // the frequency word: Hz x 2^25 / 32 MHz, rounded (868.3 MHz = 910478540.8, 915.0 and 868.0 exact)
    {
        assert(rfSpecFrfWord(868300) == 910478541u && rfSpecFrfWord(915000) == 959447040u && rfSpecFrfWord(868000) == 910163968u);
        assert(rfSpecFrfWord(916000) - rfSpecFrfWord(915990) == 10486u);   // 10 kHz = 10485.76 steps
    }

    // the ring: fills, wraps, serves the held sweeps
    {
        int8_t mem[3 * 4];
        uint32_t ms[3];
        RfSpecRing r;
        r.use(mem, ms, 3);
        r.reset(4);
        int8_t row[4], out[4];
        uint32_t t = 0;
        assert(r.total == 0 && r.first() == 0 && !r.get(0, out, &t));
        for (int n = 0; n < 2; n++) { for (int k = 0; k < 4; k++) row[k] = (int8_t)(-100 + n * 10 + k); r.push(row, 1000 + n); }
        assert(r.total == 2 && r.first() == 0);
        assert(r.get(1, out, &t) && t == 1001 && out[0] == -90 && out[3] == -87);
        assert(!r.get(2, out, &t));
        for (int n = 2; n < 5; n++) { for (int k = 0; k < 4; k++) row[k] = (int8_t)(-100 + n * 10 + k); r.push(row, 1000 + n); }
        assert(r.total == 5 && r.first() == 2);            // 0 and 1 are overwritten
        assert(!r.get(1, out, &t));
        assert(r.get(2, out, &t) && t == 1002 && out[0] == -80);
        assert(r.get(4, out, &t) && t == 1004 && out[0] == -60 && out[3] == -57);
        assert(!r.get(5, out, &t));
        r.reset(2);                                        // a new session: empty again
        assert(r.total == 0 && r.first() == 0 && !r.get(0, out, &t));
        RfSpecRing none;                                   // no memory: nothing happens
        none.push(row, 1);
        assert(!none.get(0, out, &t));
    }

    std::puts("rfspectrum: ok");
    return 0;
}
