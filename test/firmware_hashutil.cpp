// The shared hashes (src/hash_util.h): the values below were computed with the independent copies the code had before
// (FNV-1a 32 bit, CRC-8 0x31); persisted check words and IDs must never change. Also the public users of the chains.
#include "hash_util.h"
#include "uwn_link.h"
#include <cassert>
#include <cstring>

int main()
{
    // FNV-1a: known vectors, bytes = string, chaining = one run
    assert(fnv1a("", 0) == 0x811c9dc5u && fnv1aStr("") == 0x811c9dc5u && fnv1aStr(nullptr) == 0x811c9dc5u);
    assert(fnv1aStr("a") == 0xe40c292cu && fnv1aStr("foobar") == 0xbf9cf968u);
    assert(fnv1a("foobar", 6) == 0xbf9cf968u && fnv1a("bar", 3, fnv1a("foo", 3)) == 0xbf9cf968u);
    assert(fnv1aStr("uwn-link-key") == 0x4b83e8b2u);
    uint8_t seq[16];
    for (int i = 0; i < 16; i++) seq[i] = (uint8_t)i;
    assert(fnv1a(seq, 16) == 0xc8fff215u);
    // a row list with terminators (weewx_out): the NUL is part of the hash
    assert(fnv1a("ab\0cd\0", 6) == 0xad758c7bu);
    // the ID of a link: FNV-1a over the MAC and the tag; the tag of a key
    const uint8_t mac[6] = {0x24, 0x6F, 0x28, 0xAA, 0xBB, 0xCC};
    assert(ulLinkId(mac) == 0x07f54f6cu);
    uint8_t key[UL_KEY_LEN];
    for (size_t i = 0; i < UL_KEY_LEN; i++) key[i] = (uint8_t)i;
    assert(ulKeyTag(key) == 0x7b4a0832u);

    // CRC-8 0x31: Sensirion start 0xFF (datasheet example BE EF -> 92), SHT21 / HTU21D start 0x00
    const uint8_t beef[2] = {0xBE, 0xEF}, w66[2] = {0x66, 0x66}, six[6] = {1, 2, 3, 4, 5, 6}, dc[2] = {0xDC, 0x00};
    assert(crc8Poly31(beef, 2, 0xFF) == 0x92 && crc8Poly31(w66, 2, 0xFF) == 0x93);
    assert(crc8Poly31(six, 6, 0xFF) == 0xCE && crc8Poly31(dc, 2, 0xFF) == 0xF1);
    assert(crc8Poly31(beef, 2, 0x00) == 0x13 && crc8Poly31(w66, 2, 0x00) == 0x12);
    assert(crc8Poly31(six, 6, 0x00) == 0xA4 && crc8Poly31(dc, 2, 0x00) == 0x70);
    return 0;
}
