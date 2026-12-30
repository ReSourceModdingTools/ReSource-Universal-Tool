// Read before every SDK header. Declares what those headers use without declaring it.
#pragma once
#include <intrin.h>

// tier0/threadtools.h calls this in a template without declaring it. Newer compilers look the name up when they read
// the template and stop there. As a template this gives way to a declaration of the SDK's own, if it has one.
template <class T> inline T ThreadInterlockedExchangeAdd64(T volatile* p, T value)
{
    static_assert(sizeof(T) == sizeof(__int64));
    return static_cast<T>(_InterlockedExchangeAdd64(reinterpret_cast<__int64 volatile*>(p), static_cast<__int64>(value)));
}
