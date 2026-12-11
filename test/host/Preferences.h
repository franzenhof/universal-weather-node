#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>
// A small key -> blob store for the host tests (LoRaWAN nonces / session). namespaced = true: the keys are "<namespace>/<key>"
// (two namespaces with the same key, e.g. the counter store's "v1"); clear() then empties only the open namespace.
struct HostNvs { std::map<std::string, std::vector<uint8_t> > blobs; int writes; bool namespaced; };
inline HostNvs& hostNvs() { static HostNvs n = { {}, 0, false }; return n; }
class Preferences {
    std::string ns_;
    std::string key(const char* k) const { return hostNvs().namespaced ? ns_ + "/" + k : std::string(k); }
public:
    bool begin(const char* ns,bool=false,const char* = nullptr) { ns_ = ns ? ns : ""; return true; }
    void clear() {
        if (!hostNvs().namespaced) { hostNvs().blobs.clear(); return; }
        for (std::map<std::string, std::vector<uint8_t> >::iterator it = hostNvs().blobs.begin(); it != hostNvs().blobs.end();)
            if (it->first.compare(0, ns_.size() + 1, ns_ + "/") == 0) it = hostNvs().blobs.erase(it); else ++it;
    }
    void end() {}
    size_t getBytes(const char* k, void* buf, size_t len) {
        std::map<std::string, std::vector<uint8_t> >::iterator it = hostNvs().blobs.find(key(k));
        if (it == hostNvs().blobs.end() || len < it->second.size()) return 0;
        memcpy(buf, it->second.data(), it->second.size()); return it->second.size();
    }
    size_t putBytes(const char* k, const void* buf, size_t len) {
        const uint8_t* p = (const uint8_t*)buf;
        hostNvs().blobs[key(k)].assign(p, p + len); hostNvs().writes++; return len;
    }
    size_t getBytesLength(const char* k) {
        std::map<std::string, std::vector<uint8_t> >::iterator it = hostNvs().blobs.find(key(k));
        return it == hostNvs().blobs.end() ? 0 : it->second.size();
    }
    bool isKey(const char* k) { return hostNvs().blobs.count(key(k)) != 0; }
    bool remove(const char* k) { return hostNvs().blobs.erase(key(k)) != 0; }
};
