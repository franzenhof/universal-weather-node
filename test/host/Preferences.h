#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>
// A small key -> blob store for the host tests (LoRaWAN nonces / session).
struct HostNvs { std::map<std::string, std::vector<uint8_t> > blobs; int writes; };
inline HostNvs& hostNvs() { static HostNvs n = { {}, 0 }; return n; }
class Preferences { public:
    bool begin(const char*,bool=false,const char* = nullptr) { return true; }
    void clear() { hostNvs().blobs.clear(); }
    void end() {}
    size_t getBytes(const char* k, void* buf, size_t len) {
        std::map<std::string, std::vector<uint8_t> >::iterator it = hostNvs().blobs.find(k);
        if (it == hostNvs().blobs.end() || len < it->second.size()) return 0;
        memcpy(buf, it->second.data(), it->second.size()); return it->second.size();
    }
    size_t putBytes(const char* k, const void* buf, size_t len) {
        const uint8_t* p = (const uint8_t*)buf;
        hostNvs().blobs[k].assign(p, p + len); hostNvs().writes++; return len;
    }
    size_t getBytesLength(const char* k) {
        std::map<std::string, std::vector<uint8_t> >::iterator it = hostNvs().blobs.find(k);
        return it == hostNvs().blobs.end() ? 0 : it->second.size();
    }
    bool isKey(const char* k) { return hostNvs().blobs.count(k) != 0; }
    bool remove(const char* k) { return hostNvs().blobs.erase(k) != 0; }
};
