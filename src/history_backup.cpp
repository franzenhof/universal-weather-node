#include "history_backup.h"
#include <string.h>

namespace {
void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
}

uint32_t hbCrc32(const uint8_t* p, size_t n, uint32_t crc)
{
    crc = ~crc;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

size_t hbBegin(uint8_t* out, size_t cap, uint32_t createdEpoch, const char* firmware)
{
    if (!out || cap < HB_HEADER) return 0;
    memset(out, 0, HB_HEADER);
    memcpy(out, "UWHB", 4);
    out[4] = HB_VERSION;
    put32(out + 8, createdEpoch);
    if (firmware) strncpy((char*)out + 12, firmware, HB_FW_LEN);   // 0-padded, not terminated at 20
    return HB_HEADER;
}

size_t hbAdd(uint8_t* out, size_t cap, size_t pos, uint8_t tag, const uint8_t* data, uint32_t len)
{
    if (!pos || pos > cap || cap - pos < HB_SECTION_HEADER || cap - pos - HB_SECTION_HEADER < len) return 0;
    const uint16_t count = get16(out + 6);
    if (count >= HB_MAX_SECTIONS) return 0;
    uint8_t* s = out + pos;
    memset(s, 0, HB_SECTION_HEADER);
    s[0] = tag;
    put32(s + 4, len);
    if (len) memcpy(s + HB_SECTION_HEADER, data, len);
    put16(out + 6, (uint16_t)(count + 1));
    return pos + HB_SECTION_HEADER + len;
}

size_t hbFinish(uint8_t* out, size_t cap, size_t pos)
{
    if (!pos || pos > cap || cap - pos < HB_TRAILER) return 0;
    put32(out + pos, hbCrc32(out, pos));
    return pos + HB_TRAILER;
}

HbParse hbParse(const uint8_t* in, size_t n, HbSection sections[HB_MAX_SECTIONS], int& count,
                uint32_t& createdEpoch, char firmware[HB_FW_LEN + 1])
{
    count = 0;
    if (!in || n < HB_HEADER + HB_TRAILER || n > HB_MAX_SIZE || memcmp(in, "UWHB", 4)) return HB_INVALID;
    if (in[4] > HB_VERSION) return HB_NEWER;
    if (in[4] != HB_VERSION) return HB_INVALID;
    if (hbCrc32(in, n - HB_TRAILER) != get32(in + n - HB_TRAILER)) return HB_INVALID;
    const uint16_t nsec = get16(in + 6);
    if (nsec > HB_MAX_SECTIONS) return HB_INVALID;
    createdEpoch = get32(in + 8);
    memcpy(firmware, in + 12, HB_FW_LEN);
    firmware[HB_FW_LEN] = '\0';
    size_t pos = HB_HEADER;
    const size_t end = n - HB_TRAILER;
    uint32_t seen = 0;
    for (uint16_t i = 0; i < nsec; i++) {
        if (end - pos < HB_SECTION_HEADER) return HB_INVALID;
        const uint8_t tag = in[pos];
        const uint32_t len = get32(in + pos + 4);
        pos += HB_SECTION_HEADER;
        if (len > end - pos) return HB_INVALID;
        if (tag < 32) {
            if (seen & (1u << tag)) return HB_INVALID;
            seen |= 1u << tag;
        }
        sections[count].tag = tag;
        sections[count].data = in + pos;
        sections[count].len = len;
        count++;
        pos += len;
    }
    if (pos != end) { count = 0; return HB_INVALID; }
    return HB_OK;
}
