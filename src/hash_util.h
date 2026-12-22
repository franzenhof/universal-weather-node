#pragma once
// The two small hashes of the firmware, one implementation each. Several results are stored (NVS check words, announced
// IDs, record blobs) or sent (virtual-sensor / link IDs): the arithmetic must never change (test/firmware_hashutil.cpp pins it).
#include <stddef.h>
#include <stdint.h>

// 32-bit FNV-1a: offset 2166136261, prime 16777619. fnv1a() hashes n bytes after `h` (default: a fresh hash), so
// pieces chain: h = fnv1a(b, nb, fnv1a(a, na)).
constexpr uint32_t FNV1A_INIT = 2166136261u;
inline uint32_t fnv1a(const void* data, size_t n, uint32_t h = FNV1A_INIT)
{
    const uint8_t* p = (const uint8_t*)data;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}
// a C string without its terminator (a null pointer = empty)
inline uint32_t fnv1aStr(const char* s, uint32_t h = FNV1A_INIT)
{
    for (; s && *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
    return h;
}

// CRC-8, polynomial 0x31 (x8 + x5 + x4 + 1), MSB first, no final XOR. Sensirion chips start at 0xFF, the SHT21 / HTU21D at 0x00.
inline uint8_t crc8Poly31(const uint8_t* d, size_t n, uint8_t crc)
{
    for (size_t i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
    return crc;
}
