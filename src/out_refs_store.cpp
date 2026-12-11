#include "out_refs_store.h"
#include "psram.h"
#include <mutex>
#include "locks.h"
#include <new>
#include <stdlib.h>
#include <string.h>

namespace {
std::mutex mtx;
OutRefs* store = nullptr;
uint32_t gen = 1;

OutRefs& get()   // under mtx
{
    if (!store) {
        void* p = bigAlloc(sizeof(OutRefs));   // ~15 KB: PSRAM on the V4
        if (!p) abort();
        store = new (p) OutRefs();
    }
    return *store;
}
} // namespace

void orefsRefOf(int target, int field, char* out, size_t len)
{
    LeafLock g(mtx);
    ofRefOf(get(), target, field, out, len);
}

int orefsTargetRefs(int target, char (*refs)[VR_TEXT_MAX], int maxFields)
{
    LeafLock g(mtx);
    const int n = ofFields(target).n < maxFields ? ofFields(target).n : maxFields;
    for (int i = 0; i < n; i++) ofRefOf(get(), target, i, refs[i], VR_TEXT_MAX);
    return n;
}

bool orefsSet(int target, int field, const char* text)
{
    LeafLock g(mtx);
    const bool ok = ofSet(get(), target, field, text);
    if (ok) gen++;
    return ok;
}

int orefsResetTarget(int target)
{
    LeafLock g(mtx);
    const int n = ofResetTarget(get(), target);
    if (n) gen++;
    return n;
}

void orefsSnapshot(OutRefs& out) { LeafLock g(mtx); out = get(); }
void orefsReplace(const OutRefs& in) { LeafLock g(mtx); get() = in; gen++; }
int orefsRename(const char* from, const char* to)
{
    LeafLock g(mtx);
    OutRefs& t = get();
    const size_t fl = strlen(from);
    int n = 0;
    for (int i = 0; i < t.n; i++) {
        char* r = t.e[i].ref;
        if (strncmp(r, from, fl) || (r[fl] && r[fl] != '.')) continue;
        char nr[VR_TEXT_MAX];
        if (snprintf(nr, sizeof nr, "%s%s", to, r + fl) >= (int)sizeof nr) continue;
        strlcpy(r, nr, sizeof t.e[i].ref);
        n++;
    }
    if (n) gen++;
    return n;
}
uint32_t orefsGen() { LeafLock g(mtx); return gen; }

size_t orefsPackNode(uint8_t* out, size_t len) { LeafLock g(mtx); return ofPack(get(), out, len); }
bool orefsUnpackNode(const uint8_t* in, size_t len)
{
    LeafLock g(mtx);
    const bool ok = ofUnpack(get(), in, len);
    gen++;
    return ok;
}
