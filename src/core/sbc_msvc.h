// Forced into libsbc on MSVC only: it has no __builtin_clz.
#pragma once
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static __inline int lunalink_clz(unsigned v) {
    unsigned long i;
    _BitScanReverse(&i, v);
    return 31 - (int)i;
}
#define __builtin_clz(n) lunalink_clz(n)
#endif
