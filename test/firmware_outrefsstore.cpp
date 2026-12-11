// The node's store of the field references (src/out_refs_store.cpp): per-field effective reference, set / reset, the blob, the generation.
#include "out_refs_store.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main()
{
    char b[VR_TEXT_MAX];
    const int f = ofFieldIndex(OFT_WU, "temp");
    const uint32_t g0 = orefsGen();
    orefsRefOf(OFT_WU, f, b, sizeof b); assert(!strcmp(b, "station.temp"));
    assert(orefsSet(OFT_WU, f, "@L3F9A2C.temp") && orefsGen() > g0);
    orefsRefOf(OFT_WU, f, b, sizeof b); assert(!strcmp(b, "@L3F9A2C.temp"));
    static char rows[OF_FIELDS_MAX][VR_TEXT_MAX];
    assert(orefsTargetRefs(OFT_WU, rows, OF_FIELDS_MAX) == ofFields(OFT_WU).n && !strcmp(rows[f], "@L3F9A2C.temp"));
    assert(orefsTargetRefs(OFT_WNETPRO, rows, OF_FIELDS_MAX) > 0 && !strcmp(rows[f], "station.temp"));
    assert(!orefsSet(OFT_WU, f, "bogus"));
    static uint8_t blob[OF_BLOB_MAX];
    const size_t n = orefsPackNode(blob, sizeof blob);
    assert(n > 3);
    assert(orefsResetTarget(OFT_WU) == 1);
    orefsRefOf(OFT_WU, f, b, sizeof b); assert(!strcmp(b, "station.temp"));
    assert(orefsUnpackNode(blob, n));
    orefsRefOf(OFT_WU, f, b, sizeof b); assert(!strcmp(b, "@L3F9A2C.temp"));
    assert(!orefsUnpackNode(blob, 2));
    orefsRefOf(OFT_WU, f, b, sizeof b); assert(!strcmp(b, "station.temp"));   // damaged: empty
    OutRefs* s = new OutRefs();
    orefsSnapshot(*s); assert(s->n == 0);
    ofSet(*s, OFT_WU, f, "@L3F9A2D"); orefsReplace(*s);
    orefsRefOf(OFT_WU, f, b, sizeof b); assert(!strcmp(b, "@L3F9A2D"));
    delete s;
    puts("outrefsstore ok");
    return 0;
}
