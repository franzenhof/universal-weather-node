#include "lw_apply.h"
#include "out_fields.h"
#include <math.h>
#include <string.h>

void lwApply(BinValues& bv, const char (*refs)[VR_TEXT_MAX], int wide, const LwSource& src)
{
    int row = 0;
    for (int bit = 0; bit < BIN_FIELD_COUNT; bit++) {
        if (!BIN_FIELDS[bit].remap) continue;
        const char* ref = refs[row++];
        if (!strcmp(ref, "fixed")) continue;   // the slot's content as in version 4
        float v;
        if (ref[0] && src.read(ref, v, src.ctx)) {
            const float out = src.toOutput(BIN_FIELDS[bit].unit, v, src.ctx);
            if (isfinite(out)) { binPut(bv, bit, out); continue; }
        }
        binClear(bv, bit);   // off, or no value now
    }
    for (int i = 0; i < LW_CUSTOM_ROWS; i++) {
        const char* ref = refs[LW_SLOT_ROWS + i];
        BinCustom& c = bv.c[i];
        c = BinCustom();
        if (!ref[0]) continue;
        c.on = true;
        uint8_t q = src.quantity(ref, src.ctx);
        if (q >= VQ_COUNT) q = VQ_NUMBER;
        c.code = (uint8_t)(q | (((wide >> i) & 1) ? 0x80 : 0));
        float v;
        if (src.read(ref, v, src.ctx) && isfinite(v)) { c.has = true; c.v = v; }
    }
    bv.version = lwIsV5(refs) ? BIN_PROTO_VERSION_V5 : BIN_PROTO_VERSION;
}
