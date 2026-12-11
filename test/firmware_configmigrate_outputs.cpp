// The migration of the extra values (the stored extra values xsrc0..16: CmExtraSlot) to the references of the fixed outputs' fields
// (src/config_migrate_outputs.cpp, out_fields.h).
#include "config_migrate.h"
#include "out_fields.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void ref(const OutRefs& o, int t, const char* id, char* b, size_t n) { ofRefOf(o, t, ofFieldIndex(t, id), b, n); }

int main()
{
    OutRefs* o = new OutRefs();
    char b[VR_TEXT_MAX];
    CmExtraIds ids;
    strcpy(ids.board, "LB0A4D1"); strcpy(ids.probe[0], "L1AAAA0"); strcpy(ids.probe[1], "L2BBBB0");
    // the settings of a fresh install: nothing differs from the default
    char fresh[CMX_COUNT][8];
    for (int i = 0; i < CMX_COUNT; i++) strcpy(fresh[i], CM_EXTRA_DEFAULTS[i]);
    assert(cmExtraRefs(fresh, ids, *o) == 0 && o->n == 0);

    // customised slots
    char c[CMX_COUNT][8];
    memcpy(c, fresh, sizeof c);
    strcpy(c[CMX_INDOOR], "L3F9A2C");        // indoor: a ★ sensor, temperature + humidity
    strcpy(c[CMX_SOIL1], "");                 // off
    strcpy(c[CMX_SOIL2], "L3F9A2D");          // a sensor
    strcpy(c[CMX_SOIL3], "ds2");              // a probe
    strcpy(c[CMX_HUM1], "L3F9A2E");           // extra humidity
    strcpy(c[CMX_LEAF2], "L3F9A2F");
    strcpy(c[CMX_AIR], "L3F9A30");
    strcpy(c[CMX_SNOW], "L3F9A31");
    strcpy(c[CMX_MOIST4], "L3F9A32");
    assert(cmExtraRefs(c, ids, *o) > 0);
    // indoor reaches every target that has the field, with the right key
    ref(*o, OFT_WU, "indoor_temp", b, sizeof b); assert(!strcmp(b, "@L3F9A2C.temp"));
    ref(*o, OFT_WU, "indoor_hum", b, sizeof b); assert(!strcmp(b, "@L3F9A2C.hum"));
    ref(*o, OFT_WCLOUD, "indoor_temp", b, sizeof b); assert(!strcmp(b, "@L3F9A2C.temp"));
    ref(*o, OFT_ECOWITT2, "indoor_hum", b, sizeof b); assert(!strcmp(b, "@L3F9A2C.hum"));
    ref(*o, OFT_AWEKAS, "soil_temp1", b, sizeof b); assert(!strcmp(b, ""));
    ref(*o, OFT_WNETPRO, "soil_temp1", b, sizeof b); assert(!strcmp(b, ""));
    ref(*o, OFT_WU, "soil_temp2", b, sizeof b); assert(!strcmp(b, "@L3F9A2D.temp"));
    ref(*o, OFT_WU, "soil_temp3", b, sizeof b); assert(!strcmp(b, "@L2BBBB0.temp"));
    ref(*o, OFT_WU, "soil_temp4", b, sizeof b); assert(!strcmp(b, "auto"));           // unchanged: the default, no entry
    ref(*o, OFT_AWEKAS, "hum1", b, sizeof b); assert(!strcmp(b, "@L3F9A2E.hum"));
    ref(*o, OFT_AWEKAS, "hum2", b, sizeof b); assert(!strcmp(b, ""));
    ref(*o, OFT_ECOWITT1, "leaf2", b, sizeof b); assert(!strcmp(b, "@L3F9A2F.leaf"));
    ref(*o, OFT_AWEKAS, "pm1", b, sizeof b); assert(!strcmp(b, "@L3F9A30.pm1"));
    ref(*o, OFT_WU, "pm25", b, sizeof b); assert(!strcmp(b, "@L3F9A30.pm25"));
    ref(*o, OFT_WCLOUD, "pm10", b, sizeof b); assert(!strcmp(b, "@L3F9A30.pm10"));
    ref(*o, OFT_AWEKAS, "snow", b, sizeof b); assert(!strcmp(b, "@L3F9A31.dist"));
    ref(*o, OFT_WU, "moist4", b, sizeof b); assert(!strcmp(b, "@L3F9A32.moist"));
    // no field of a target that has no parameter for it appears (Windy has no extra fields)
    for (int i = 0; i < o->n; i++) assert(o->e[i].target != OFT_WINDY && o->e[i].target != OFT_WOW && o->e[i].target != OFT_CWOP && o->e[i].target != OFT_OSEM);

    // the node's own air sensor / a probe as the indoor sensor; a probe has no humidity; a missing board entry = off
    OutRefs* p = new OutRefs();
    char d[CMX_COUNT][8];
    memcpy(d, fresh, sizeof d);
    strcpy(d[CMX_INDOOR], "board");
    assert(cmExtraRefs(d, ids, *p) > 0);
    ref(*p, OFT_WU, "indoor_temp", b, sizeof b); assert(!strcmp(b, "@LB0A4D1.temp"));
    ref(*p, OFT_WU, "indoor_hum", b, sizeof b); assert(!strcmp(b, "@LB0A4D1.hum"));
    OutRefs* q = new OutRefs();
    strcpy(d[CMX_INDOOR], "ds1");
    cmExtraRefs(d, ids, *q);
    ref(*q, OFT_WU, "indoor_temp", b, sizeof b); assert(!strcmp(b, "@L1AAAA0.temp"));
    ref(*q, OFT_WU, "indoor_hum", b, sizeof b); assert(!strcmp(b, ""));
    OutRefs* r = new OutRefs();
    CmExtraIds none;
    strcpy(d[CMX_INDOOR], "board");
    assert(cmExtraRefs(d, none, *r) == 0 && r->n == 0);
    // running it again on the result changes nothing
    assert(cmExtraRefs(c, ids, *o) == 0);
    delete o; delete p; delete q; delete r;
    puts("configmigrate outputs ok");
    return 0;
}
