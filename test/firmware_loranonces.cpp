// DevNonce stored before the join: the bumped buffer.
#include "lora_nonces.h"
#include <cassert>
#include <cstdio>

// RadioLib's checkSum16, copied from LoRaWAN.cpp (the library's own is protected): our copy must give the same
static uint16_t sum16(const uint8_t* key, uint16_t keyLen)
{
    uint16_t checkSum = 0;
    for (uint16_t i = 0; i < keyLen; i += 2) {
        uint16_t word = (uint16_t)(key[i] << 8);
        if (i + 1 < keyLen) word |= key[i + 1];
        checkSum ^= word;
    }
    return checkSum;
}

int main()
{
    // as RadioLib fills it (hton = low byte first): version 3, mode, plan, key checksum, DevNonce 5, JoinNonce
    uint8_t a[LORA_NONCES_SIZE] = { 3, 0, 1, 0, 1, 0x34, 0x12, 0x05, 0x00, 0xAA, 0xBB, 0xCC, 0, 0 };
    const uint16_t s0 = sum16(a, LORA_NONCES_SIZE - 2);
    a[12] = (uint8_t)s0; a[13] = (uint8_t)(s0 >> 8);
    uint8_t b[LORA_NONCES_SIZE];
    assert(loraNoncesBump(a, b, sizeof a));
    assert(b[7] == 0x06 && b[8] == 0x00);                        // 5 -> 6
    assert((b[12] | (b[13] << 8)) == sum16(b, LORA_NONCES_SIZE - 2));   // signature valid
    assert(a[7] == 0x05);                                        // input untouched
    for (int i = 0; i < 7; i++) assert(a[i] == b[i]);            // the rest identical
    assert(loraNoncesSum(a, 12) == sum16(a, 12) && loraNoncesSum(a, 13) == sum16(a, 13));
    // carry into the high byte and wrap at 65535
    a[7] = 0xFF; a[8] = 0x00;
    assert(loraNoncesBump(a, b, sizeof a) && b[7] == 0x00 && b[8] == 0x01);
    a[7] = 0xFF; a[8] = 0xFF;
    assert(loraNoncesBump(a, b, sizeof a) && b[7] == 0 && b[8] == 0);
    // in place; too small refused
    assert(loraNoncesBump(b, b, sizeof b) && b[7] == 1);
    assert(!loraNoncesBump(a, b, 8));
    puts("lora nonces ok");
    return 0;
}
