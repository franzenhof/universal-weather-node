#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "board_table.h"
#include "lsensors.h"
#include "value_ref.h"

int main()
{
    ValueRef r;
    assert(vrParse("", r) && r.kind == VR_OFF);
    assert(vrParse(nullptr, r) && r.kind == VR_OFF);
    assert(vrParse("auto", r) && r.kind == VR_AUTO);
    assert(vrParse("station", r) && r.kind == VR_STATION);
    assert(vrParse("@L3F9A2C", r) && r.kind == VR_SENSOR && !strcmp(r.internalId, "L3F9A2C"));
    assert(vrParse("@L3F9A2C.soil_moisture", r) && r.kind == VR_VALUE && !strcmp(r.key, "soil_moisture") && !r.view[0]);
    assert(vrParse("@L3F9A2C.rain.today", r) && !strcmp(r.key, "rain") && !strcmp(r.view, "today"));
    for (const char* bad : { "Auto", "stations", "L3F9A2C", "@L3F9A2", "@l3f9a2c", "@L3F9A2C.", "@L3F9A2Cx", "@L3F9A2C.Temp",
                             "@L3F9A2C.a.", "@L3F9A2C.a.b.c", "@L3F9A2C.a b", "@L3F9A2C.abcdefghijklmnopqrstuvwx" })
        assert(!vrParse(bad, r) && r.kind == VR_OFF);

    char out[VR_TEXT_MAX];
    for (const char* t : { "", "auto", "station", "@L3F9A2C", "@L3F9A2C.temp", "@L3F9A2C.rain.today" }) {
        assert(vrParse(t, r));
        assert(vrFormat(r, out, sizeof(out)) > 0 || !t[0]);
        assert(!strcmp(out, t));
    }
    assert(vrFormat(r, out, 5) == 0);   // does not fit

    // custom ID <-> internal ID over the table
    uint32_t (*rnd)() = lsRandom;
    const int gi = lsAdd(lsTestTable(), 0x12345678, "Garten", rnd);
    assert(gi >= 0 && lsSetCustomId(lsTestTable(), gi, "garten"));
    btEnsure(lsTestTable(), rnd);   // the board block goes in front of the ★ entry
    assert(btSetId(BS_PROBES, "innen"));   // the first chip
    char ig[16], ib[16];
    snprintf(ig, sizeof(ig), "@%s", lsTestTable().s[lsFindBySourceId(lsTestTable(), 0x12345678)].internalId);
    snprintf(ib, sizeof(ib), "@%s", lsTestTable().s[btFind(lsTestTable(), BS_PROBES)].internalId);

    char stored[VR_TEXT_MAX], shown[VR_TEXT_MAX], in[VR_TEXT_MAX];
    snprintf(in, sizeof(in), "%s.soil_moisture", ig);
    assert(vrToShown(in, shown, sizeof(shown)) > 0 && !strcmp(shown, "garten.soil_moisture"));
    assert(vrFromShown(shown, stored, sizeof(stored)) && !strcmp(stored, in));
    snprintf(in, sizeof(in), "%s.press.avg1h", ib);
    assert(vrToShown(in, shown, sizeof(shown)) > 0 && !strcmp(shown, "innen.press.avg1h"));
    assert(vrFromShown(shown, stored, sizeof(stored)) && !strcmp(stored, in));
    assert(vrToShown(ig, shown, sizeof(shown)) > 0 && !strcmp(shown, "garten"));
    assert(vrFromShown("garten", stored, sizeof(stored)) && !strcmp(stored, ig));
    assert(vrFromShown("auto", stored, sizeof(stored)) && !strcmp(stored, "auto"));
    assert(vrFromShown("", stored, sizeof(stored)) && !stored[0]);
    assert(!vrFromShown("niemand.temp", stored, sizeof(stored)));   // unknown sensor
    assert(vrToShown("@L000000.temp", shown, sizeof(shown)) > 0 && !strcmp(shown, "@L000000.temp"));   // shown as stored
    puts("value ref ok");
    return 0;
}
