#pragma once
// The two ways the firmware touches an NVS blob (one read path, one write path):
//  - blobSave(): compare-then-write. An unchanged blob costs no flash write; a failed write is logged. The compare
//    buffer comes from the PSRAM (bigAlloc), so the callers keep their stack and the internal RAM small.
//  - BlobRaw / BlobLoad: read a blob into a PSRAM buffer that the destructor frees. BlobRaw hands out the stored bytes
//    as they are (loaders with their own header / no version byte); BlobLoad is the [version][payload] form of
//    storage_layout.h: the payload of the current version, or the migrated one of an older version (own scratch).
//    Not for the history tiers (own partition, own code) and the LoRaWAN session buffers (no version byte).
// Pure code except the Preferences calls, host-tested (test/firmware_storageblob.cpp).
#include <Preferences.h>
#include <stddef.h>
#include <stdint.h>
#include "storage_layout.h"

// Writes data[0..n) under key unless the stored blob is equal. true = stored (or already equal); false = failed.
bool blobSave(Preferences& p, const char* key, const uint8_t* data, size_t n);

class BlobRaw {
public:
    // Reads the blob under key; ok() only when 0 < stored length <= readMax and the read returned all of it.
    // A longer blob (a newer firmware with a bigger format, TODO 98) is not read: logged once here, the loader takes it as none.
    // wipe: the buffer is zeroed before it is freed (a private key)
    BlobRaw(Preferences& p, const char* key, size_t readMax = STORED_BLOB_READ_MAX, bool wipe = false);
    ~BlobRaw();
    BlobRaw(const BlobRaw&) = delete;
    BlobRaw& operator=(const BlobRaw&) = delete;
    bool           ok() const { return buf_ != nullptr; }
    const uint8_t* data() const { return buf_; }
    size_t         size() const { return n_; }         // the stored length
    size_t         storedLen() const { return stored_; }   // 0 = no blob, else its length even when it was not read (too long)
    bool           tooLong() const { return tooLong_; }    // stored, but longer than readMax: not read
private:
    uint8_t* buf_ = nullptr;
    size_t   n_ = 0, stored_ = 0;
    bool     wipe_ = false, tooLong_ = false;
};

class BlobLoad {
public:
    // payloadLen: the exact payload size (0 = any); maxPayload: the largest payload (the scratch for a migration).
    // A stored blob of a newer version or a wrong size is not used and logged here (TODO 98); the loader takes it as none.
    BlobLoad(Preferences& p, const char* key, StoredFormat f, uint8_t current, size_t payloadLen, size_t maxPayload, bool wipe = false);
    ~BlobLoad();
    BlobLoad(const BlobLoad&) = delete;
    BlobLoad& operator=(const BlobLoad&) = delete;
    bool           ok() const { return payload_ != nullptr; }
    const uint8_t* payload() const { return payload_; }
    size_t         size() const { return len_; }       // payload length
    size_t         storedLen() const { return raw_.storedLen(); }
    bool           read() const { return raw_.ok(); }                        // the stored bytes were read (also when not usable)
    uint8_t        storedVersion() const { return raw_.ok() ? raw_.data()[0] : 0; }   // the stored version byte
private:
    BlobRaw        raw_;
    uint8_t*       scratch_ = nullptr;
    size_t         scratchLen_ = 0;
    bool           wipe_ = false;
    const uint8_t* payload_ = nullptr;
    size_t         len_ = 0;
};
