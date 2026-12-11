#include "series.h"
#include "psram.h"
#include <mutex>
#include <new>
#include <stdlib.h>
#include <string.h>

namespace {
struct Store {
    SeriesDef defs[SERIES_MAX];
};
Store* store = nullptr;
volatile bool changed = false;
std::recursive_mutex defsMutex;   // the definitions (SeriesGuard)

Store& get()
{
    if (!store) {
        void* p = bigAlloc(sizeof(Store));   // ~1.3 KB: PSRAM on the V4
        if (!p) abort();
        store = new (p) Store();
    }
    return *store;
}
} // namespace

SeriesDef* seriesDefs() { return get().defs; }

void seriesLock()   { defsMutex.lock(); }
void seriesUnlock() { defsMutex.unlock(); }

size_t seriesPackLocked(char* out, size_t len)
{
    SeriesGuard g;
    return seriesPack(get().defs, out, len);
}

void seriesUnpackLocked(const char* s)
{
    SeriesGuard g;
    seriesUnpack(s, get().defs);
}

void seriesDefsChanged() { changed = true; }

