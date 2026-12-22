// The one place where stored formats of a newer firmware convert the
// formats of an older one (storage_layout.h, docs/design/storage-layout.md).
// 4.0.0 is the first frozen layout: nothing to convert yet - each hook below
// is where the first conversion of its format goes, as a case per version.
#include "custom_upload.h"
#include "history_migrate.h"
#include "storage_layout.h"
#include <string.h>

size_t storageMigrateBlob(StoredFormat f, uint8_t from, const uint8_t* in, size_t len, uint8_t* out, size_t outLen)
{
    (void)from; (void)in; (void)len; (void)out; (void)outLen;
    switch (f) {
        case SF_NETWORK_SENSORS:   // 1 -> 2: the same slots (format TTN added, no existing byte changes meaning)
            if (from == 1 && len >= 1 && len <= outLen) { memcpy(out, in, len); out[0] = 2; return len; }
            break;
        case SF_HISTORY_TIER:      // 4 -> 5: fixed samples + series columns -> spine + columns (history_migrate.h)
            if (from == 4) {
                HistMigRefs refs;
                HistMigSeries ser[HIST_MIG_SERIES_MAX];
                int nSer = 0;
                histMigrateContext(refs, ser, HIST_MIG_SERIES_MAX, nSer);
                return histMigrateTier(in, len, refs, ser, nSer, out, outLen);
            }
            break;
        case SF_CUSTOM_UPLOADS:    // 1 -> 2: URL template 256 -> 512 bytes, the rest unchanged
            if (from == 1) {
                struct V1 { char url[256]; char body[256]; uint8_t post; uint16_t intervalSec; };
                CustomUpload cu[CUSTOM_UPLOADS];
                if (len != 1 + sizeof(V1) * CUSTOM_UPLOADS || outLen < 1 + sizeof(cu)) break;
                for (int i = 0; i < CUSTOM_UPLOADS; i++) {
                    V1 v;
                    memcpy(&v, in + 1 + i * sizeof(V1), sizeof(V1));
                    cu[i] = CustomUpload();
                    memcpy(cu[i].url, v.url, sizeof(v.url));
                    cu[i].url[sizeof(v.url) - 1] = '\0';
                    memcpy(cu[i].body, v.body, sizeof(v.body));
                    cu[i].post = v.post;
                    cu[i].intervalSec = v.intervalSec;
                }
                out[0] = 2;
                memcpy(out + 1, cu, sizeof(cu));
                return 1 + sizeof(cu);
            }
            break;
        default: break;
    }
    return 0;
}

void storageMigrateConfig(uint8_t from)
{
    (void)from;
    // e.g. if (from < 2) { rename "oldkey" to "newkey" in the "config" namespace }
}

const uint8_t* storedBlobPayload(const uint8_t* in, size_t len, uint8_t current, size_t payloadLen,
                                 StoredVersionAction* action)
{
    StoredVersionAction a = STORED_MIGRATE;   // empty / no blob: nothing usable
    const uint8_t* p = nullptr;
    if (in && len >= 1) {
        a = storedVersionAction(in[0], current);
        if (a == STORED_TAKE && (payloadLen == 0 || len == 1 + payloadLen)) p = in + 1;
        else if (a == STORED_TAKE) a = STORED_MIGRATE;   // right version, wrong size: damaged - not taken
    }
    if (action) *action = a;
    return p;
}

const uint8_t* storedBlobLoad(StoredFormat f, const uint8_t* in, size_t len, uint8_t current, size_t payloadLen,
                              uint8_t* scratch, size_t scratchLen, size_t* gotLen)
{
    StoredVersionAction a;
    const uint8_t* p = storedBlobPayload(in, len, current, payloadLen, &a);
    size_t n = p ? len - 1 : 0;
    if (!p && a == STORED_MIGRATE && in && len >= 1 && in[0] < current && scratch) {
        const size_t m = storageMigrateBlob(f, in[0], in, len, scratch, scratchLen);
        p = m ? storedBlobPayload(scratch, m, current, payloadLen) : nullptr;
        n = p ? m - 1 : 0;
    }
    if (gotLen) *gotLen = n;
    return p;
}
