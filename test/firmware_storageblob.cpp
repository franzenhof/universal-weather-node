// NVS blob helpers (src/storage_blob.cpp): blobSave writes nothing when equal, BlobRaw / BlobLoad read current / older
// (migration hook) / newer (refused) / damaged / missing blobs.
#include "storage_blob.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

static std::vector<uint8_t> blob(uint8_t version, size_t payload)
{
    std::vector<uint8_t> v(1 + payload);
    v[0] = version;
    for (size_t i = 0; i < payload; i++) v[1 + i] = (uint8_t)(i * 7 + 1);
    return v;
}

int main()
{
    Preferences p;
    p.clear();
    hostNvs().writes = 0;

    // blobSave: new -> written, equal -> no write, different -> written, nothing / empty -> refused
    const uint8_t a[4] = {1, 2, 3, 4}, b[4] = {1, 2, 3, 5}, c[3] = {1, 2, 3};
    assert(blobSave(p, "k", a, 4) && hostNvs().writes == 1);
    assert(blobSave(p, "k", a, 4) && hostNvs().writes == 1);   // unchanged: no flash write
    assert(blobSave(p, "k", b, 4) && hostNvs().writes == 2);
    assert(blobSave(p, "k", c, 3) && hostNvs().writes == 3);   // other length
    assert(!blobSave(p, "k", nullptr, 3) && !blobSave(p, "k", a, 0) && hostNvs().writes == 3);

    // BlobRaw: the stored bytes; missing / too long -> not ok
    {
        BlobRaw r(p, "k");
        assert(r.ok() && r.size() == 3 && !memcmp(r.data(), c, 3));
        BlobRaw m(p, "missing");
        assert(!m.ok() && m.storedLen() == 0 && !m.tooLong());
        BlobRaw s(p, "k", 2);   // a newer firmware's longer blob: not read, said so (TODO 98)
        assert(!s.ok() && s.storedLen() == 3 && s.tooLong() && !r.tooLong());
    }

    // BlobLoad: current version, exact size
    const uint8_t V = STORED_NETWORK_SENSORS_V2;   // the 4.0.x slots (read only now) keep the migration hook 1 -> 2
    std::vector<uint8_t> cur = blob(V, 10);
    p.putBytes("n", cur.data(), cur.size());
    {
        BlobLoad l(p, "n", SF_NETWORK_SENSORS, V, 10, 64);
        assert(l.ok() && l.size() == 10 && l.payload()[0] == 1 && l.payload()[9] == 64);
    }
    {   // damaged: right version, wrong size -> not taken
        BlobLoad l(p, "n", SF_NETWORK_SENSORS, V, 12, 64);
        assert(!l.ok());
    }
    {   // any length (payloadLen 0)
        BlobLoad l(p, "n", SF_NETWORK_SENSORS, V, 0, 64);
        assert(l.ok() && l.size() == 10);
    }
    // older version: the migration hook (network sensors 1 -> 2 keeps the bytes)
    std::vector<uint8_t> old = blob(1, 10);
    p.putBytes("o", old.data(), old.size());
    {
        BlobLoad l(p, "o", SF_NETWORK_SENSORS, V, 10, 64);
        assert(l.ok() && l.size() == 10 && l.payload()[3] == 22);
    }
    // an older version without a hook is not usable (SF_SERIES has none)
    {
        BlobLoad l(p, "o", SF_SERIES, STORED_SERIES_VERSION + 1, 0, 64);
        assert(!l.ok());
    }
    // a newer version is refused, never migrated
    std::vector<uint8_t> nw = blob(V + 1, 10);
    p.putBytes("w", nw.data(), nw.size());
    {
        BlobLoad l(p, "w", SF_NETWORK_SENSORS, V, 10, 64);
        assert(!l.ok());
    }
    // missing
    {
        BlobLoad l(p, "nothing", SF_NETWORK_SENSORS, V, 10, 64);
        assert(!l.ok() && l.storedLen() == 0);
    }
    printf("Firmware storageblob regressions passed.\n");
    return 0;
}
