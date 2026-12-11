#include "storage_blob.h"
#include "psram.h"
#include "serial_log.h"
#include <stdlib.h>
#include <string.h>

bool blobSave(Preferences& p, const char* key, const uint8_t* data, size_t n)
{
    if (!key || !data || !n) return false;
    if (p.isKey(key) && p.getBytesLength(key) == n) {
        uint8_t* old = static_cast<uint8_t*>(bigAlloc(n));
        if (old) {
            const bool same = p.getBytes(key, old, n) == n && !memcmp(old, data, n);
            memset(old, 0, n);   // may hold a private key
            free(old);
            if (same) return true;   // unchanged: no flash write
        }
    }
    if (p.putBytes(key, data, n) != n) {
        dbgSerial.printf("Config save: FAILED to write '%s' (NVS full or error?)\n", key);
        return false;
    }
    return true;
}

BlobRaw::BlobRaw(Preferences& p, const char* key, size_t readMax, bool wipe) : wipe_(wipe)
{
    stored_ = p.isKey(key) ? p.getBytesLength(key) : 0;
    if (!storedBlobLengthReadable(stored_, readMax)) return;
    uint8_t* b = static_cast<uint8_t*>(bigAlloc(stored_));
    if (!b) return;
    if (p.getBytes(key, b, stored_) != stored_) { free(b); return; }
    buf_ = b;
    n_ = stored_;
}

BlobRaw::~BlobRaw()
{
    if (wipe_ && buf_) memset(buf_, 0, n_);
    free(buf_);
}

BlobLoad::BlobLoad(Preferences& p, const char* key, StoredFormat f, uint8_t current, size_t payloadLen, size_t maxPayload, bool wipe)
    : raw_(p, key, maxPayload + 1 > STORED_BLOB_READ_MAX ? maxPayload + 1 : STORED_BLOB_READ_MAX, wipe), wipe_(wipe)
{
    if (!raw_.ok()) return;
    scratchLen_ = maxPayload + 1;
    scratch_ = static_cast<uint8_t*>(bigAlloc(scratchLen_));   // room for a migrated older layout
    payload_ = storedBlobLoad(f, raw_.data(), raw_.size(), current, payloadLen, scratch_, scratch_ ? scratchLen_ : 0, &len_);
}

BlobLoad::~BlobLoad()
{
    if (wipe_ && scratch_) memset(scratch_, 0, scratchLen_);
    free(scratch_);
}
