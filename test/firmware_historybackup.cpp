// History backup file format (src/history_backup.h).
#include "history_backup.h"
#include <cassert>
#include <cstring>
#include <vector>

int main()
{
    // the standard CRC-32 check value
    assert(hbCrc32((const uint8_t*)"123456789", 9) == 0xCBF43926u);

    std::vector<uint8_t> buf(1024);
    const uint8_t a[] = { 1, 2, 3 }, b[] = { 9 };
    size_t n = hbBegin(buf.data(), buf.size(), 1764547200u, "4.0.5-test-firmware-name-long");
    n = hbAdd(buf.data(), buf.size(), n, HB_TIER_FINE, a, sizeof(a));
    n = hbAdd(buf.data(), buf.size(), n, HB_RAIN, b, sizeof(b));
    n = hbAdd(buf.data(), buf.size(), n, HB_TOTALS, nullptr, 0);
    n = hbFinish(buf.data(), buf.size(), n);
    assert(n == HB_HEADER + 3 * HB_SECTION_HEADER + 4 + HB_TRAILER);

    HbSection s[HB_MAX_SECTIONS];
    int count;
    uint32_t created;
    char fw[HB_FW_LEN + 1];
    assert(hbParse(buf.data(), n, s, count, created, fw) == HB_OK);
    assert(count == 3 && created == 1764547200u && !strcmp(fw, "4.0.5-test-firmware-"));
    assert(s[0].tag == HB_TIER_FINE && s[0].len == 3 && !memcmp(s[0].data, a, 3));
    assert(s[1].tag == HB_RAIN && s[1].len == 1 && s[1].data[0] == 9);
    assert(s[2].tag == HB_TOTALS && s[2].len == 0);

    // every single flipped bit is caught (CRC / header)
    for (size_t i = 0; i < n; i++)
        for (int bit = 0; bit < 8; bit++) {
            std::vector<uint8_t> c(buf.begin(), buf.begin() + n);
            c[i] ^= (uint8_t)(1 << bit);
            assert(hbParse(c.data(), n, s, count, created, fw) != HB_OK);
        }
    // truncated / extended
    for (size_t m = 0; m < n; m++) assert(hbParse(buf.data(), m, s, count, created, fw) == HB_INVALID);
    // a newer version is told apart
    {
        std::vector<uint8_t> c(buf.begin(), buf.begin() + n);
        c[4] = HB_VERSION + 1;
        assert(hbParse(c.data(), n, s, count, created, fw) == HB_NEWER);
    }
    // a tag twice is invalid
    {
        std::vector<uint8_t> c(256);
        size_t k = hbBegin(c.data(), c.size(), 0, "x");
        k = hbAdd(c.data(), c.size(), k, HB_RECORDS, a, 3);
        k = hbAdd(c.data(), c.size(), k, HB_RECORDS, a, 3);
        k = hbFinish(c.data(), c.size(), k);
        assert(hbParse(c.data(), k, s, count, created, fw) == HB_INVALID);
    }
    // does not fit: 0, never a write past cap
    {
        std::vector<uint8_t> c(HB_HEADER + HB_SECTION_HEADER + 2);
        size_t k = hbBegin(c.data(), c.size(), 0, "x");
        assert(hbAdd(c.data(), c.size(), k, HB_RAIN, a, 3) == 0);
        assert(hbBegin(c.data(), HB_HEADER - 1, 0, "x") == 0);
    }
    // not a backup at all
    assert(hbParse((const uint8_t*)"{\"version\":2}", 13, s, count, created, fw) == HB_INVALID);
}
