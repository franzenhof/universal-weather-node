// Host helper of lw_calc_ui.test.js: the payload field table as the page gets it (LWF, LWG) and random configurations with the
// encoder's own length and drop list - the calculator must agree with the firmware's encoder.
#include <stdio.h>
#include <random>
#include <string.h>
#include "payload_fields.h"

int main()
{
    std::mt19937 rng(99);
    printf("{\"F\": [");
    for (int i = 0; i < BIN_FIELD_COUNT; i++) printf("%s[%zu, %d]", i ? ", " : "", binFieldSize(i), BIN_FIELDS[i].group == BIN_NO_GROUP ? -1 : (int)BIN_FIELDS[i].group);
    printf("], \"G\": [");
    for (int g = 0; g < BIN_GROUP_COUNT; g++) printf("%s\"%s\"", g ? ", " : "", BIN_GROUPS[g].name);
    printf("], \"cases\": [\n");
    for (int c = 0; c < 3000; c++) {
        BinValues bv;
        bv.version = 5;
        binPut(bv, BIN_STATUS, 0);
        const int density = 1 + (int)(rng() % 4);
        for (int i = 0; i < BIN_FIELD_COUNT; i++) if (i != BIN_STATUS && rng() % 4 < (unsigned)density) binPut(bv, i, 1.0);
        for (int i = 0; i < LW_CUSTOM_MAX; i++) if (rng() % 3 == 0) { bv.c[i].on = bv.c[i].has = true; bv.c[i].code = (uint8_t)(VQ_VOLTAGE | ((rng() & 1) ? 0x80 : 0)); bv.c[i].v = 1; }
        const size_t limits[] = { 11, 51, 115, 242 };
        const size_t limit = limits[rng() % 4];
        uint8_t buf[BIN_MAX_SIZE];
        const size_t full = encodeBinaryValues(bv, buf);
        char dropped[400];
        const size_t fitted = encodeBinaryFittedValues(bv, buf, limit, dropped, sizeof dropped);
        printf("%s{\"present\": [", c ? ",\n" : "");
        bool first = true;
        for (int i = 0; i < BIN_FIELD_COUNT; i++) if (bv.present & (1ULL << i)) { printf("%s%d", first ? "" : ", ", i); first = false; }
        printf("], \"custom\": [");
        for (int i = 0; i < LW_CUSTOM_MAX; i++) printf("%s%d", i ? ", " : "", (bv.c[i].on && bv.c[i].has) ? (int)binCustomSize(bv.c[i]) : 0);
        printf("], \"size\": %zu, \"limit\": %zu, \"fitted\": %zu, \"dropped\": \"%s\"}", full, limit, fitted, dropped);
    }
    printf("\n]}\n");
    return 0;
}
