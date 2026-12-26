#pragma once
#include <new>
#include <type_traits>

// Puts t back to its default state where it lies. "t = T();" may build the T as a temporary on the stack first
// (GCC did for the 10 KB ValueMetaTable: a settings restore overran the 12 KB web server task); value-initialising
// in place needs no second copy. Only for plain tables without a destructor of their own.
template <class T>
inline void resetInPlace(T& t)
{
    static_assert(std::is_trivially_destructible<T>::value, "resetInPlace: only for plain tables");
    new (&t) T();
}
