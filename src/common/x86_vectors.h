// SPDX-FileCopyrightText: Copyright 2026 GRRport contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/arch.h"

#ifdef ARCH_X86_64

#include <immintrin.h>

#else

#include <cstring>

#include "common/types.h"

// The few x86-64 vector operations the port uses, by the same names and with the same results, for
// other architectures. The compiler makes the vector code of the machine from them.

using __m64 = float __attribute__((vector_size(8)));
using __m128 = float __attribute__((vector_size(16)));
using __m128i = s32 __attribute__((vector_size(16)));
using __m256 = float __attribute__((vector_size(32)));
using __m256d = double __attribute__((vector_size(32)));

namespace Common::Vectors {

using Longs = s64 __attribute__((vector_size(32)));

template <typename V, typename T>
V Load(const T* from) {
    V v;
    std::memcpy(&v, from, sizeof(v));
    return v;
}

/// A bit for each lane, set where the lane's sign is.
template <u32 Lanes, typename Lane, typename V>
int Signs(V v) {
    Lane lanes[Lanes];
    std::memcpy(lanes, &v, sizeof(lanes));
    int bits = 0;
    for (u32 i = 0; i < Lanes; ++i) {
        bits |= (lanes[i] < 0 ? 1 : 0) << i;
    }
    return bits;
}

} // namespace Common::Vectors

// clang-format off
inline void _mm_pause() { __builtin_arm_yield(); }
/// Another mix than the CRC of x86-64: the port only spreads hash table entries with it.
inline u64 _mm_crc32_u64(u64 crc, u64 value) {
    const u64 mixed = (crc ^ value) * 0x9e3779b97f4a7c15ull;
    return mixed ^ mixed >> 32;
}

inline __m128 _mm_setzero_ps() { return __m128{}; }
inline __m128 _mm_set1_ps(float x) { return __m128{x, x, x, x}; }
inline __m128 _mm_loadu_ps(const float* from) { return Common::Vectors::Load<__m128>(from); }
inline __m128 _mm_loadl_pi(__m128 v, const __m64* from) { std::memcpy(&v, from, 8); return v; }
inline void _mm_storeh_pi(__m64* to, __m128 v) { std::memcpy(to, reinterpret_cast<const char*>(&v) + 8, 8); }
inline float _mm_cvtss_f32(__m128 v) { return v[0]; }
inline __m128 _mm_add_ps(__m128 a, __m128 b) { return a + b; }
inline __m128 _mm_sub_ps(__m128 a, __m128 b) { return a - b; }
inline __m128 _mm_mul_ps(__m128 a, __m128 b) { return a * b; }
inline __m128 _mm_min_ps(__m128 a, __m128 b) { return a < b ? a : b; }
inline __m128 _mm_max_ps(__m128 a, __m128 b) { return a > b ? a : b; }
inline __m128 _mm_add_ss(__m128 a, __m128 b) { a[0] += b[0]; return a; }
inline __m128 _mm_castsi128_ps(__m128i v) { return reinterpret_cast<__m128>(v); }
inline __m128 _mm_cmple_ps(__m128 a, __m128 b) { return reinterpret_cast<__m128>(a <= b); }
inline __m128 _mm_and_ps(__m128 a, __m128 b) { return reinterpret_cast<__m128>(reinterpret_cast<__m128i>(a) & reinterpret_cast<__m128i>(b)); }
inline __m128 _mm_blendv_ps(__m128 a, __m128 b, __m128 mask) { return reinterpret_cast<__m128i>(mask) < 0 ? b : a; }
inline int _mm_movemask_ps(__m128 v) { return Common::Vectors::Signs<4, s32>(v); }
#define _mm_shuffle_ps(a, b, order) __builtin_shufflevector(a, b, (order) & 3, (order) >> 2 & 3, ((order) >> 4 & 3) + 4, ((order) >> 6 & 3) + 4)

inline __m128i _mm_set_epi32(int d, int c, int b, int a) { return __m128i{a, b, c, d}; }
inline __m128i _mm_set1_epi32(int x) { return __m128i{x, x, x, x}; }
inline __m128i _mm_and_si128(__m128i a, __m128i b) { return a & b; }
inline __m128i _mm_cmpeq_epi32(__m128i a, __m128i b) { return a == b; }

inline __m256 _mm256_setzero_ps() { return __m256{}; }
inline __m256 _mm256_set1_ps(float x) { return __m256{x, x, x, x, x, x, x, x}; }
inline __m256 _mm256_load_ps(const float* from) { return Common::Vectors::Load<__m256>(from); }
inline __m256 _mm256_loadu_ps(const float* from) { return Common::Vectors::Load<__m256>(from); }
inline void _mm256_storeu_ps(float* to, __m256 v) { std::memcpy(to, &v, sizeof(v)); }
inline __m256 _mm256_broadcast_ps(const __m128* from) { const __m128 v = Common::Vectors::Load<__m128>(from); return __builtin_shufflevector(v, v, 0, 1, 2, 3, 0, 1, 2, 3); }
inline __m256 _mm256_add_ps(__m256 a, __m256 b) { return a + b; }
inline __m256 _mm256_mul_ps(__m256 a, __m256 b) { return a * b; }
#define _mm256_permute_ps(v, order) __builtin_shufflevector(v, v, (order) & 3, (order) >> 2 & 3, (order) >> 4 & 3, (order) >> 6 & 3, ((order) & 3) + 4, ((order) >> 2 & 3) + 4, ((order) >> 4 & 3) + 4, ((order) >> 6 & 3) + 4)
#define _mm256_extractf128_ps(v, half) __builtin_shufflevector(v, v, (half) * 4, (half) * 4 + 1, (half) * 4 + 2, (half) * 4 + 3)
#define _CMP_GT_OQ 30
#define _mm256_cmp_ps(a, b, is_greater) reinterpret_cast<__m256>((a) > (b))
inline int _mm256_movemask_ps(__m256 v) { return Common::Vectors::Signs<8, s32>(v); }

inline __m256d _mm256_setzero_pd() { return __m256d{}; }
inline __m256d _mm256_set1_pd(double x) { return __m256d{x, x, x, x}; }
inline __m256d _mm256_cvtps_pd(__m128 v) { return __builtin_convertvector(v, __m256d); }
inline void _mm256_store_pd(double* to, __m256d v) { std::memcpy(to, &v, sizeof(v)); }
inline __m256d _mm256_add_pd(__m256d a, __m256d b) { return a + b; }
inline __m256d _mm256_sub_pd(__m256d a, __m256d b) { return a - b; }
inline __m256d _mm256_mul_pd(__m256d a, __m256d b) { return a * b; }
inline __m256d _mm256_max_pd(__m256d a, __m256d b) { return a > b ? a : b; }
inline __m256d _mm256_andnot_pd(__m256d a, __m256d b) { return reinterpret_cast<__m256d>(~reinterpret_cast<Common::Vectors::Longs>(a) & reinterpret_cast<Common::Vectors::Longs>(b)); }
#define _mm256_cmp_pd(a, b, is_greater) reinterpret_cast<__m256d>((a) > (b))
inline int _mm256_movemask_pd(__m256d v) { return Common::Vectors::Signs<4, s64>(v); }
// clang-format on

#endif
