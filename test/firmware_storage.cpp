// Storage layout (src/storage_layout.h): the version rule every loader of a
// [version][payload] blob follows, and that 4.0.0's migration hook knows no
// older formats yet.
#include "custom_upload.h"
#include "storage_layout.h"
#include <cassert>
#include <cstdio>
#include <cstring>

int main()
{
    assert(storedVersionAction(1, 1) == STORED_TAKE);
    assert(storedVersionAction(0, 1) == STORED_MIGRATE);
    assert(storedVersionAction(2, 1) == STORED_NEWER);

    const uint8_t blob[] = { 1, 0xAA, 0xBB, 0xCC };
    uint8_t scratch[16];
    size_t n = 99;
    StoredVersionAction a;
    // current version, any / exact payload length
    assert(storedBlobPayload(blob, sizeof(blob), 1, 0, &a) == blob + 1 && a == STORED_TAKE);
    assert(storedBlobLoad(SF_NETWORK_SENSORS, blob, sizeof(blob), 1, 3, scratch, sizeof(scratch), &n) == blob + 1 && n == 3);
    // right version, wrong size: damaged, not taken (and not "migrated")
    assert(!storedBlobPayload(blob, sizeof(blob), 1, 2, &a) && a == STORED_MIGRATE);
    assert(!storedBlobLoad(SF_NETWORK_SENSORS, blob, sizeof(blob), 1, 2, scratch, sizeof(scratch), &n) && n == 0);
    // a newer firmware's blob (downgrade): never read
    assert(!storedBlobPayload(blob, sizeof(blob), 0, 0, &a) && a == STORED_NEWER);
    assert(!storedBlobLoad(SF_NETWORK_SENSORS, blob, sizeof(blob), 0, 0, scratch, sizeof(scratch)));
    // an older blob goes to the hook; this 4-byte blob converts only as network sensors (1 -> 2: the same bytes; custom uploads need their exact old size)
    for (int f = 0; f < SF_FORMAT_COUNT; f++) {
        const size_t m = storageMigrateBlob((StoredFormat)f, 1, blob, sizeof(blob), scratch, sizeof(scratch));
        if (f == SF_NETWORK_SENSORS) assert(m == sizeof(blob) && scratch[0] == 2 && !memcmp(scratch + 1, blob + 1, sizeof(blob) - 1));
        else assert(m == 0);
    }
    assert(storedBlobLoad(SF_NETWORK_SENSORS, blob, sizeof(blob), 2, 3, scratch, sizeof(scratch), &n) == scratch + 1 && n == 3);
    assert(!storedBlobLoad(SF_SERIES, blob, sizeof(blob), 2, 0, scratch, sizeof(scratch), &n) && n == 0);
    // a loader reads a stored blob longer than its current format (an older, longer
    // layout) up to the common ceiling, so the hook gets to see it
    assert(storedBlobLengthReadable(1) && storedBlobLengthReadable(STORED_BLOB_READ_MAX));
    assert(!storedBlobLengthReadable(0) && !storedBlobLengthReadable(STORED_BLOB_READ_MAX + 1));
    assert(storedBlobLengthReadable(STORED_HISTORY_TIER_READ_MAX, STORED_HISTORY_TIER_READ_MAX));
    {
        const uint8_t older[] = { 1, 1, 2, 3, 4, 5, 6, 7, 8, 9 };   // version 1, longer than the current payload of 3
        StoredVersionAction olderAction;
        assert(!storedBlobPayload(older, sizeof(older), 2, 3, &olderAction) && olderAction == STORED_MIGRATE);
    }
    {   // custom uploads 1 -> 2 (4.1.15): URL template 256 -> 512 bytes, body / method / interval kept
        struct V1 { char url[256]; char body[256]; uint8_t post; uint16_t intervalSec; };
        V1 v1[CUSTOM_UPLOADS] = {};
        std::memset(v1[0].url, 'u', 255);   // a full old template (255 + NUL)
        std::strcpy(v1[0].body, "{\"t\":{temp}}");
        v1[0].post = CU_POST; v1[0].intervalSec = 600;
        std::strcpy(v1[1].url, "http://x/?t={temp}");
        v1[1].post = CU_ECOWITT; v1[1].intervalSec = 60;
        uint8_t old[1 + sizeof(v1)];
        old[0] = 1;
        std::memcpy(old + 1, v1, sizeof(v1));
        static uint8_t big[1 + sizeof(CustomUpload) * CUSTOM_UPLOADS];
        size_t got = 0;
        const uint8_t* p = storedBlobLoad(SF_CUSTOM_UPLOADS, old, sizeof(old), STORED_CUSTOM_UPLOADS_VERSION,
                                          sizeof(CustomUpload) * CUSTOM_UPLOADS, big, sizeof(big), &got);
        assert(STORED_CUSTOM_UPLOADS_VERSION == 2 && p && got == sizeof(CustomUpload) * CUSTOM_UPLOADS);
        CustomUpload cu[CUSTOM_UPLOADS];
        std::memcpy(cu, p, sizeof(cu));
        assert(std::strlen(cu[0].url) == 255 && cu[0].url[0] == 'u' && !std::strcmp(cu[0].body, "{\"t\":{temp}}"));
        assert(cu[0].post == CU_POST && cu[0].intervalSec == 600);
        assert(!std::strcmp(cu[1].url, "http://x/?t={temp}") && cu[1].post == CU_ECOWITT && cu[1].intervalSec == 60);
        // a damaged old blob (wrong length) or too little room: not converted
        assert(!storageMigrateBlob(SF_CUSTOM_UPLOADS, 1, old, sizeof(old) - 1, big, sizeof(big)));
        assert(!storageMigrateBlob(SF_CUSTOM_UPLOADS, 1, old, sizeof(old), big, sizeof(big) - 1));
    }
    // nothing stored
    assert(!storedBlobLoad(SF_SERIES, nullptr, 0, 1, 0, scratch, sizeof(scratch)));
    assert(!storedBlobPayload(blob, 0, 1, 0, &a) && a == STORED_MIGRATE);
    std::puts("storage ok");
    return 0;
}
