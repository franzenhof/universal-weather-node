// Board sensors (src/board_sensors.h): DS18B20 probes keep their slot by ROM
// code, new probes take free slots, IDs default to ds1.. / the chip name.
#include "../src/board_sensors.h"
#include <cassert>
#include <cstdio>
#include <cstring>

int main()
{
    const uint64_t A = 0x28FF641E0F1B2C3DULL, B = 0x28AA000000000001ULL, C = 0x28BB000000000002ULL, D = 0x28CC000000000003ULL;
    uint64_t slots[BS_PROBES] = { 0, 0, 0 };
    int slotOf[BS_FOUND_MAX];

    // first search: bus order fills the slots
    { const uint64_t f[] = { A, B }; assert(bsAssignProbes(slots, f, 2, slotOf)); assert(slotOf[0] == 0 && slotOf[1] == 1); }
    assert(slots[0] == A && slots[1] == B && slots[2] == 0);
    // same probes, other bus order: no change, each keeps its slot
    { const uint64_t f[] = { B, A }; assert(!bsAssignProbes(slots, f, 2, slotOf)); assert(slotOf[0] == 1 && slotOf[1] == 0); }
    // a new probe that sorts first on the bus: takes the free slot, A / B stay
    { const uint64_t f[] = { C, A, B }; assert(bsAssignProbes(slots, f, 3, slotOf)); assert(slotOf[0] == 2 && slotOf[1] == 0 && slotOf[2] == 1); }
    // A pulled: its slot stays bound (no value), B / C keep theirs
    { const uint64_t f[] = { C, B }; assert(!bsAssignProbes(slots, f, 2, slotOf)); assert(slotOf[0] == 2 && slotOf[1] == 1); assert(slots[0] == A); }
    // a fourth probe while all slots are bound: no slot
    { const uint64_t f[] = { D, B }; assert(!bsAssignProbes(slots, f, 2, slotOf)); assert(slotOf[0] == -1 && slotOf[1] == 1); }
    // slot 1 forgotten: D takes it
    slots[0] = 0;
    { const uint64_t f[] = { D, B, C }; assert(bsAssignProbes(slots, f, 3, slotOf)); assert(slotOf[0] == 0 && slots[0] == D); }
    // a zero ROM (read error) never takes a slot
    { uint64_t s2[BS_PROBES] = { 0, 0, 0 }; const uint64_t f[] = { 0 }; assert(!bsAssignProbes(s2, f, 1, slotOf)); assert(slotOf[0] == -1); }
    // a ROM bound twice (an old restore): the first slot wins
    { uint64_t s2[BS_PROBES] = { A, A, B }; const uint64_t f[] = { A, B }; assert(!bsAssignProbes(s2, f, 2, slotOf)); assert(slotOf[0] == 0 && slotOf[1] == 2); }

    // ROM pack / text
    uint8_t rom[8] = { 0x28, 0xFF, 0x64, 0x1E, 0x0F, 0x1B, 0x2C, 0x3D }, back[8];
    assert(bsRomPack(rom) == A);
    bsRomUnpack(A, back); assert(!memcmp(rom, back, 8));
    char t[24]; bsRomText(A, t, sizeof(t)); assert(!strcmp(t, "28-FF641E0F1B2C3D"));

    // IDs
    char id[BS_ID_MAX + 1];
    bsProbeId("", 1, id, sizeof(id)); assert(!strcmp(id, "ds2"));
    bsProbeId("innen", 1, id, sizeof(id)); assert(!strcmp(id, "innen"));
    bsChipId("", "BME280", id, sizeof(id)); assert(!strcmp(id, "bme280"));
    bsChipId("", "SHT4x", id, sizeof(id)); assert(!strcmp(id, "sht4x"));
    bsChipId("luft", "SHT4x", id, sizeof(id)); assert(!strcmp(id, "luft"));
    // read-failure counter: counts up, a good read resets, saturates
    assert(bsFailCycles(0, false) == 1 && bsFailCycles(41, false) == 42 && bsFailCycles(42, true) == 0);
    assert(bsFailCycles(65535, false) == 65535);
    // DS18B20: read after the conversion time, whatever the bus says (copies report "done" at once)
    assert(!bsDsReadable(0) && !bsDsReadable(1) && !bsDsReadable(749) && !bsDsReadable(BS_DS_CONVERSION_MS - 1));
    assert(bsDsReadable(BS_DS_CONVERSION_MS) && bsDsReadable(5000));
    static_assert(BS_DS_CONVERSION_MS >= 750, "the DS18B20 datasheet's 12-bit conversion time");
    assert(bsDsEarlyDone(0, true) && bsDsEarlyDone(BS_DS_EARLY_MS - 1, true));   // a copy: "done" at once
    assert(!bsDsEarlyDone(0, false) && !bsDsEarlyDone(BS_DS_EARLY_MS, true) && !bsDsEarlyDone(680, true));   // busy, or a real conversion
    // an I2C chip that dropped out: counted only once it was seen, 0 again when it answers
    assert(bsMissCycles(0, false, false) == 0 && bsMissCycles(0, false, true) == 1 && bsMissCycles(7, false, true) == 8);
    assert(bsMissCycles(7, true, true) == 0 && bsMissCycles(65535, false, true) == 65535);
    puts("boardsensors ok");
    return 0;
}
