#pragma once
// The DevNonce of a LoRaWAN join must never be used twice (the network server refuses a seen one). RadioLib raises it only after
// the join request went out, and we store it after activateOTAA() returns - a brownout in between would reuse it. So the next
// value is stored BEFORE the join: the buffer RadioLib hands out (getBufferNonces()) with its DevNonce one higher and the
// signature recomputed. The join itself still uses the library's own (old) value and raises it to the same number, so the stored
// buffer is what the library holds afterwards. Pure; host-tested (test/firmware_loranonces.cpp).
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Layout of RadioLib's nonces buffer (LoRaWAN.h RADIOLIB_LORAWAN_NONCES_*, checked by static_assert in lora_transport.cpp).
constexpr size_t LORA_NONCES_DEV_NONCE = 7;   // 2 bytes, little endian (RadioLib's hton / ntoh write the low byte first)
constexpr size_t LORA_NONCES_SIZE = 14;       // the signature is its last 2 bytes: XOR of the 16-bit words before it

// RadioLib's checkSum16 (protected there): XOR of the 16-bit words read high byte first (its own convention, unlike hton).
inline uint16_t loraNoncesSum(const uint8_t* k, uint16_t n)
{
    uint16_t c = 0;
    for (uint16_t i = 0; i < n; i += 2) { uint16_t w = (uint16_t)(k[i] << 8); if (i + 1 < n) w |= k[i + 1]; c ^= w; }
    return c;
}

// out = in with DevNonce + 1 (wraps) and the signature recomputed. false: size too small.
inline bool loraNoncesBump(const uint8_t* in, uint8_t* out, size_t size)
{
    if (size < LORA_NONCES_DEV_NONCE + 2 + 2) return false;
    if (out != in) memcpy(out, in, size);
    uint16_t dev = (uint16_t)(out[LORA_NONCES_DEV_NONCE] | (out[LORA_NONCES_DEV_NONCE + 1] << 8));
    dev = (uint16_t)(dev + 1);
    out[LORA_NONCES_DEV_NONCE] = (uint8_t)dev;              // low byte first, as RadioLib's hton
    out[LORA_NONCES_DEV_NONCE + 1] = (uint8_t)(dev >> 8);
    const uint16_t sig = loraNoncesSum(out, (uint16_t)(size - 2));
    out[size - 2] = (uint8_t)sig;                          // the signature too (hton)
    out[size - 1] = (uint8_t)(sig >> 8);
    return true;
}
