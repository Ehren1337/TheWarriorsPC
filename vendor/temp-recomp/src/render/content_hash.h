#pragma once

// Configure xxHash before any renderer consumer includes it. Its inline
// implementation is emitted only once per translation unit.
#if defined(_WIN32) && defined(__clang__) && defined(_M_X64) && !defined(__AVX2__)
#define XXH_DISPATCH_AVX2 1
#define XXH_TARGET_AVX2 __attribute__((target("avx2")))
#define XXH_ACC_ALIGN 32
#endif
#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#define TEMP_RECOMP_UNDEF_XXH_INLINE_ALL
#endif

#include "../../vendor/xxhash/xxhash.h"

#if defined(_WIN32) && defined(__clang__) && defined(_M_X64) && !defined(__AVX2__)
#undef XXH_ACC_ALIGN
#undef XXH_TARGET_AVX2
#undef XXH_DISPATCH_AVX2
#endif
#ifdef TEMP_RECOMP_UNDEF_XXH_INLINE_ALL
#undef XXH_INLINE_ALL
#undef TEMP_RECOMP_UNDEF_XXH_INLINE_ALL
#endif
