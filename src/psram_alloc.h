#pragma once
// std allocator on bigAlloc() (psram.h): PSRAM when there is one, else internal RAM. For containers that hold many small objects
// for a short time (the /metrics collection): malloc() keeps blocks under 4 KB in internal RAM, which TLS and Wi-Fi need.
#include "psram.h"
#include <cstdlib>
#include <new>
#include <string>

template <class T>
struct PsramAlloc {
    using value_type = T;
    PsramAlloc() = default;
    template <class U> PsramAlloc(const PsramAlloc<U>&) {}
    T* allocate(size_t n)
    {
        void* p = bigAlloc(n * sizeof(T));
        if (!p) throw std::bad_alloc();
        return (T*)p;
    }
    void deallocate(T* p, size_t) { free(p); }
    template <class U> bool operator==(const PsramAlloc<U>&) const { return true; }
    template <class U> bool operator!=(const PsramAlloc<U>&) const { return false; }
};

using PsramString = std::basic_string<char, std::char_traits<char>, PsramAlloc<char>>;
