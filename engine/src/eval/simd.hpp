// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include <cstdint>
#include <cstddef>
#include <algorithm>

#if defined(__AVX512F__) && defined(__AVX512BW__)
    #include <immintrin.h>
    #define RS_SIMD_AVX512 1
#elif defined(__AVX2__)
    #include <immintrin.h>
    #define RS_SIMD_AVX2 1
#elif defined(__aarch64__)
    // every 64-bit ARM CPU has NEON; vaddvq and some others do not exist on 32-bit ARM
    #include <arm_neon.h>
    #define RS_SIMD_NEON 1
#else
    // Below the minimum requirement (no AVX2 and no NEON). It compiles and plays correctly, but the net is evaluated
    // without SIMD and is several times slower. Not a supported target.
    #define RS_SIMD_SCALAR 1
#endif

namespace rs::simd {

inline const char* backend_name() {
#if defined(RS_SIMD_AVX512)
    return "AVX-512";
#elif defined(RS_SIMD_AVX2)
    return "AVX2";
#elif defined(RS_SIMD_NEON)
    return "ARM NEON";
#else
    return "Scalar";
#endif
}

// One register of weights from a row of int16 or of int8 numbers. Rows of int8 take half the memory.
#if defined(RS_SIMD_AVX512)
inline __m512i load_row(const int16_t* p) { return _mm512_loadu_si512(reinterpret_cast<const __m512i*>(p)); }
inline __m512i load_row(const int8_t* p) { return _mm512_cvtepi8_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p))); }
#elif defined(RS_SIMD_AVX2)
inline __m256i load_row(const int16_t* p) { return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)); }
inline __m256i load_row(const int8_t* p) { return _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))); }
#elif defined(RS_SIMD_NEON)
inline int16x8_t load_row(const int16_t* p) { return vld1q_s16(p); }
inline int16x8_t load_row(const int8_t* p) { return vmovl_s8(vld1_s8(p)); }
#endif

// dst[i] += src[i] for rows of weights. len must be a multiple of 32.
template<class W>
inline void vec_add_i16(int16_t* dst, const W* src, size_t len) {
    size_t i = 0;
#if defined(RS_SIMD_AVX512)
    for (; i + 32 <= len; i += 32) {
        __m512i a = _mm512_loadu_si512(reinterpret_cast<const __m512i*>(dst + i));
        __m512i b = load_row(src + i);
        _mm512_storeu_si512(reinterpret_cast<__m512i*>(dst + i), _mm512_add_epi16(a, b));
    }
#elif defined(RS_SIMD_AVX2)
    for (; i + 16 <= len; i += 16) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
        __m256i b = load_row(src + i);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), _mm256_add_epi16(a, b));
    }
#elif defined(RS_SIMD_NEON)
    for (; i + 8 <= len; i += 8) {
        int16x8_t a = vld1q_s16(dst + i);
        int16x8_t b = load_row(src + i);
        vst1q_s16(dst + i, vaddq_s16(a, b));
    }
#endif
    for (; i < len; ++i) dst[i] = static_cast<int16_t>(dst[i] + src[i]);
}

// dst[i] -= src[i] for rows of weights
template<class W>
inline void vec_sub_i16(int16_t* dst, const W* src, size_t len) {
    size_t i = 0;
#if defined(RS_SIMD_AVX512)
    for (; i + 32 <= len; i += 32) {
        __m512i a = _mm512_loadu_si512(reinterpret_cast<const __m512i*>(dst + i));
        __m512i b = load_row(src + i);
        _mm512_storeu_si512(reinterpret_cast<__m512i*>(dst + i), _mm512_sub_epi16(a, b));
    }
#elif defined(RS_SIMD_AVX2)
    for (; i + 16 <= len; i += 16) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
        __m256i b = load_row(src + i);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), _mm256_sub_epi16(a, b));
    }
#elif defined(RS_SIMD_NEON)
    for (; i + 8 <= len; i += 8) {
        int16x8_t a = vld1q_s16(dst + i);
        int16x8_t b = load_row(src + i);
        vst1q_s16(dst + i, vsubq_s16(a, b));
    }
#endif
    for (; i < len; ++i) dst[i] = static_cast<int16_t>(dst[i] - src[i]);
}

// dst[i] = src[i] + sum(add[k][i]) - sum(sub[k][i]) in one pass, for accumulator updates. int16 arithmetic wraps the
// same way in any order, so this equals a copy followed by vec_add_i16 and vec_sub_i16. The numbers of rows are
// template parameters, so the compiler unrolls the inner loops.
template<int NA, int NS, class W>
inline void vec_copy_update_rows(int16_t* dst, const int16_t* src, const W* const* add, const W* const* sub, size_t len) {
    const W* a[NA + 1] = {};
    const W* b[NS + 1] = {};
    for (int k = 0; k < NA; ++k) a[k] = add[k];
    for (int k = 0; k < NS; ++k) b[k] = sub[k];
    size_t i = 0;
#if defined(RS_SIMD_AVX512)
    for (; i + 32 <= len; i += 32) {
        __m512i v = _mm512_loadu_si512(reinterpret_cast<const __m512i*>(src + i));
        for (int k = 0; k < NA; ++k) v = _mm512_add_epi16(v, load_row(a[k] + i));
        for (int k = 0; k < NS; ++k) v = _mm512_sub_epi16(v, load_row(b[k] + i));
        _mm512_storeu_si512(reinterpret_cast<__m512i*>(dst + i), v);
    }
#elif defined(RS_SIMD_AVX2)
    for (; i + 16 <= len; i += 16) {
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i));
        for (int k = 0; k < NA; ++k) v = _mm256_add_epi16(v, load_row(a[k] + i));
        for (int k = 0; k < NS; ++k) v = _mm256_sub_epi16(v, load_row(b[k] + i));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), v);
    }
#elif defined(RS_SIMD_NEON)
    for (; i + 8 <= len; i += 8) {
        int16x8_t v = vld1q_s16(src + i);
        for (int k = 0; k < NA; ++k) v = vaddq_s16(v, load_row(a[k] + i));
        for (int k = 0; k < NS; ++k) v = vsubq_s16(v, load_row(b[k] + i));
        vst1q_s16(dst + i, v);
    }
#endif
    for (; i < len; ++i) {
        int16_t v = src[i];
        for (int k = 0; k < NA; ++k) v = static_cast<int16_t>(v + a[k][i]);
        for (int k = 0; k < NS; ++k) v = static_cast<int16_t>(v - b[k][i]);
        dst[i] = v;
    }
}

// The same for na <= 3 and ns <= 3, the most that one move can change
template<class W>
inline void vec_copy_update_i16(int16_t* dst, const int16_t* src, const W* const* add, int na,
                                const W* const* sub, int ns, size_t len) {
    switch (na * 4 + ns) {
        case 0 * 4 + 1: vec_copy_update_rows<0, 1>(dst, src, add, sub, len); break;
        case 1 * 4 + 0: vec_copy_update_rows<1, 0>(dst, src, add, sub, len); break;
        case 1 * 4 + 1: vec_copy_update_rows<1, 1>(dst, src, add, sub, len); break;   // quiet move
        case 1 * 4 + 2: vec_copy_update_rows<1, 2>(dst, src, add, sub, len); break;   // capture
        case 2 * 4 + 1: vec_copy_update_rows<2, 1>(dst, src, add, sub, len); break;   // capture undone
        case 2 * 4 + 2: vec_copy_update_rows<2, 2>(dst, src, add, sub, len); break;   // castling
        default:
            vec_copy_update_rows<0, 0>(dst, src, add, sub, len);
            for (int k = 0; k < na; ++k) vec_add_i16(dst, add[k], len);
            for (int k = 0; k < ns; ++k) vec_sub_i16(dst, sub[k], len);
    }
}

// Update for threat inputs in one pass, with int8 rows sign-extended to int16:
//   dst[i] = (src ? src[i] : 0) + sum(add[k][i]) - sum(sub[k][i])
//   comb[i] = dst[i] + base[i]          (only if comb is not null: the piece-square part plus the threat part)
// len must be a multiple of 64. int16 arithmetic wraps the same way in any order, so the result equals adding row by
// row.
inline void vec_threat_update(int16_t* dst, const int16_t* src, const int8_t* const* add, int na,
                              const int8_t* const* sub, int ns, const int16_t* base, int16_t* comb, size_t len) {
    size_t i = 0;
#if defined(RS_SIMD_AVX512)
    for (; i + 64 <= len; i += 64) {
        __m512i v0 = src ? _mm512_loadu_si512(reinterpret_cast<const __m512i*>(src + i)) : _mm512_setzero_si512();
        __m512i v1 = src ? _mm512_loadu_si512(reinterpret_cast<const __m512i*>(src + i + 32)) : _mm512_setzero_si512();
        for (int k = 0; k < na; ++k) {
            const __m512i r = _mm512_loadu_si512(reinterpret_cast<const __m512i*>(add[k] + i));
            v0 = _mm512_add_epi16(v0, _mm512_cvtepi8_epi16(_mm512_castsi512_si256(r)));
            v1 = _mm512_add_epi16(v1, _mm512_cvtepi8_epi16(_mm512_extracti64x4_epi64(r, 1)));
        }
        for (int k = 0; k < ns; ++k) {
            const __m512i r = _mm512_loadu_si512(reinterpret_cast<const __m512i*>(sub[k] + i));
            v0 = _mm512_sub_epi16(v0, _mm512_cvtepi8_epi16(_mm512_castsi512_si256(r)));
            v1 = _mm512_sub_epi16(v1, _mm512_cvtepi8_epi16(_mm512_extracti64x4_epi64(r, 1)));
        }
        _mm512_storeu_si512(reinterpret_cast<__m512i*>(dst + i), v0);
        _mm512_storeu_si512(reinterpret_cast<__m512i*>(dst + i + 32), v1);
        if (comb) {
            _mm512_storeu_si512(reinterpret_cast<__m512i*>(comb + i),
                                _mm512_add_epi16(v0, _mm512_loadu_si512(reinterpret_cast<const __m512i*>(base + i))));
            _mm512_storeu_si512(reinterpret_cast<__m512i*>(comb + i + 32),
                                _mm512_add_epi16(v1, _mm512_loadu_si512(reinterpret_cast<const __m512i*>(base + i + 32))));
        }
    }
#elif defined(RS_SIMD_AVX2)
    for (; i + 32 <= len; i += 32) {
        __m256i v0 = src ? _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i)) : _mm256_setzero_si256();
        __m256i v1 = src ? _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i + 16)) : _mm256_setzero_si256();
        for (int k = 0; k < na; ++k) {
            const __m256i r = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(add[k] + i));
            v0 = _mm256_add_epi16(v0, _mm256_cvtepi8_epi16(_mm256_castsi256_si128(r)));
            v1 = _mm256_add_epi16(v1, _mm256_cvtepi8_epi16(_mm256_extracti128_si256(r, 1)));
        }
        for (int k = 0; k < ns; ++k) {
            const __m256i r = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sub[k] + i));
            v0 = _mm256_sub_epi16(v0, _mm256_cvtepi8_epi16(_mm256_castsi256_si128(r)));
            v1 = _mm256_sub_epi16(v1, _mm256_cvtepi8_epi16(_mm256_extracti128_si256(r, 1)));
        }
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), v0);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i + 16), v1);
        if (comb) {
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(comb + i),
                                _mm256_add_epi16(v0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(base + i))));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(comb + i + 16),
                                _mm256_add_epi16(v1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(base + i + 16))));
        }
    }
#elif defined(RS_SIMD_NEON)
    for (; i + 16 <= len; i += 16) {
        int16x8_t v0 = src ? vld1q_s16(src + i) : vdupq_n_s16(0);
        int16x8_t v1 = src ? vld1q_s16(src + i + 8) : vdupq_n_s16(0);
        for (int k = 0; k < na; ++k) {
            const int8x16_t r = vld1q_s8(add[k] + i);
            v0 = vaddq_s16(v0, vmovl_s8(vget_low_s8(r)));
            v1 = vaddq_s16(v1, vmovl_s8(vget_high_s8(r)));
        }
        for (int k = 0; k < ns; ++k) {
            const int8x16_t r = vld1q_s8(sub[k] + i);
            v0 = vsubq_s16(v0, vmovl_s8(vget_low_s8(r)));
            v1 = vsubq_s16(v1, vmovl_s8(vget_high_s8(r)));
        }
        vst1q_s16(dst + i, v0);
        vst1q_s16(dst + i + 8, v1);
        if (comb) {
            vst1q_s16(comb + i, vaddq_s16(v0, vld1q_s16(base + i)));
            vst1q_s16(comb + i + 8, vaddq_s16(v1, vld1q_s16(base + i + 8)));
        }
    }
#endif
    for (; i < len; ++i) {
        int16_t v = src ? src[i] : int16_t(0);
        for (int k = 0; k < na; ++k) v = static_cast<int16_t>(v + add[k][i]);
        for (int k = 0; k < ns; ++k) v = static_cast<int16_t>(v - sub[k][i]);
        dst[i] = v;
        if (comb) comb[i] = static_cast<int16_t>(v + base[i]);
    }
}

// Clipped ReLU of a[i] + b[i]: clamp to 0..127 and store as uint8_t. The sum wraps as int16, as if it had been
// written to a buffer first. len must be a multiple of 32.
inline void crelu_pair_i16_to_u8(const int16_t* a, const int16_t* b, uint8_t* dst, size_t len) {
    size_t i = 0;
#if defined(RS_SIMD_AVX512)
    const __m512i zero = _mm512_setzero_si512();
    const __m512i maxv = _mm512_set1_epi16(127);
    for (; i + 32 <= len; i += 32) {
        __m512i v = _mm512_add_epi16(_mm512_loadu_si512(reinterpret_cast<const __m512i*>(a + i)),
                                     _mm512_loadu_si512(reinterpret_cast<const __m512i*>(b + i)));
        v = _mm512_min_epi16(_mm512_max_epi16(v, zero), maxv);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), _mm512_cvtepi16_epi8(v));
    }
#elif defined(RS_SIMD_AVX2)
    const __m256i zero = _mm256_setzero_si256();
    const __m256i maxv = _mm256_set1_epi16(127);
    for (; i + 32 <= len; i += 32) {
        __m256i v0 = _mm256_add_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(a + i)),
                                      _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b + i)));
        __m256i v1 = _mm256_add_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(a + i + 16)),
                                      _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b + i + 16)));
        v0 = _mm256_min_epi16(_mm256_max_epi16(v0, zero), maxv);
        v1 = _mm256_min_epi16(_mm256_max_epi16(v1, zero), maxv);
        __m256i packed = _mm256_permute4x64_epi64(_mm256_packus_epi16(v0, v1), 0xD8);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), packed);
    }
#endif
    for (; i < len; ++i) {
        const int v = int16_t(a[i] + b[i]);
        dst[i] = uint8_t(v < 0 ? 0 : (v > 127 ? 127 : v));
    }
}

inline void crelu_i16_to_u8(const int16_t* src, uint8_t* dst, size_t len) {
    size_t i = 0;
#if defined(RS_SIMD_AVX512)
    const __m512i zero = _mm512_setzero_si512();
    const __m512i maxv = _mm512_set1_epi16(127);
    for (; i + 32 <= len; i += 32) {
        __m512i v = _mm512_loadu_si512(reinterpret_cast<const __m512i*>(src + i));
        v = _mm512_min_epi16(_mm512_max_epi16(v, zero), maxv);
        __m256i packed = _mm512_cvtepi16_epi8(v);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), packed);
    }
#elif defined(RS_SIMD_AVX2)
    const __m256i zero = _mm256_setzero_si256();
    const __m256i maxv = _mm256_set1_epi16(127);
    for (; i + 32 <= len; i += 32) {
        __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i));
        __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i + 16));
        v0 = _mm256_min_epi16(_mm256_max_epi16(v0, zero), maxv);
        v1 = _mm256_min_epi16(_mm256_max_epi16(v1, zero), maxv);
        __m256i packed = _mm256_packus_epi16(v0, v1);
        packed = _mm256_permute4x64_epi64(packed, 0xD8);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), packed);
    }
#elif defined(RS_SIMD_NEON)
    const int16x8_t zero = vdupq_n_s16(0);
    const int16x8_t maxv = vdupq_n_s16(127);
    for (; i + 8 <= len; i += 8) {
        int16x8_t v = vld1q_s16(src + i);
        v = vminq_s16(vmaxq_s16(v, zero), maxv);
        vst1_u8(dst + i, vqmovun_s16(v));
    }
#endif
    for (; i < len; ++i) {
        int16_t v = src[i];
        dst[i] = static_cast<uint8_t>(std::clamp<int16_t>(v, 0, 127));
    }
}

// Dot product: sum(a[i] * b[i]) for uint8_t activations and int8_t weights
inline int32_t dot_u8_i8(const uint8_t* a, const int8_t* b, size_t len) {
    int32_t sum = 0;
    size_t i = 0;
#if defined(RS_SIMD_AVX512)
    __m512i acc = _mm512_setzero_si512();
    const __m512i ones = _mm512_set1_epi16(1);
    for (; i + 64 <= len; i += 64) {
        __m512i va = _mm512_loadu_si512(reinterpret_cast<const __m512i*>(a + i));
        __m512i vb = _mm512_loadu_si512(reinterpret_cast<const __m512i*>(b + i));
        __m512i prod = _mm512_maddubs_epi16(va, vb);
        acc = _mm512_add_epi32(acc, _mm512_madd_epi16(prod, ones));
    }
    sum += _mm512_reduce_add_epi32(acc);
#elif defined(RS_SIMD_AVX2)
    __m256i acc = _mm256_setzero_si256();
    const __m256i ones = _mm256_set1_epi16(1);
    for (; i + 32 <= len; i += 32) {
        __m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(a + i));
        __m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b + i));
        __m256i prod = _mm256_maddubs_epi16(va, vb);
        acc = _mm256_add_epi32(acc, _mm256_madd_epi16(prod, ones));
    }
    __m128i lo = _mm256_castsi256_si128(acc);
    __m128i hi = _mm256_extracti128_si256(acc, 1);
    __m128i s = _mm_add_epi32(lo, hi);
    s = _mm_hadd_epi32(s, s);
    s = _mm_hadd_epi32(s, s);
    sum += _mm_cvtsi128_si32(s);
#elif defined(RS_SIMD_NEON)
    int32x4_t acc = vdupq_n_s32(0);
    for (; i + 16 <= len; i += 16) {
        uint8x16_t va = vld1q_u8(a + i);
        int8x16_t  vb = vld1q_s8(b + i);
        int16x8_t lo = vmull_s8(vreinterpret_s8_u8(vget_low_u8(va)), vget_low_s8(vb));
        int16x8_t hi = vmull_s8(vreinterpret_s8_u8(vget_high_u8(va)), vget_high_s8(vb));
        acc = vpadalq_s16(acc, lo);
        acc = vpadalq_s16(acc, hi);
    }
    sum += vaddvq_s32(acc);
#endif
    for (; i < len; ++i) sum += static_cast<int32_t>(a[i]) * static_cast<int32_t>(b[i]);
    return sum;
}

// Dot product of two float arrays, for the ResNet and tensor code
inline float dot_f32(const float* a, const float* b, size_t len) {
    float sum = 0.0f;
    size_t i = 0;
#if defined(RS_SIMD_AVX512)
    __m512 acc = _mm512_setzero_ps();
    for (; i + 16 <= len; i += 16) {
        acc = _mm512_fmadd_ps(_mm512_loadu_ps(a + i), _mm512_loadu_ps(b + i), acc);
    }
    sum += _mm512_reduce_add_ps(acc);
#elif defined(RS_SIMD_AVX2)
    __m256 acc = _mm256_setzero_ps();
    for (; i + 8 <= len; i += 8) {
        acc = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), acc);
    }
    __m128 lo = _mm256_castps256_ps128(acc);
    __m128 hi = _mm256_extractf128_ps(acc, 1);
    __m128 s = _mm_add_ps(lo, hi);
    s = _mm_hadd_ps(s, s);
    s = _mm_hadd_ps(s, s);
    sum += _mm_cvtss_f32(s);
#elif defined(RS_SIMD_NEON)
    float32x4_t acc = vdupq_n_f32(0.0f);
    for (; i + 4 <= len; i += 4) {
        acc = vfmaq_f32(acc, vld1q_f32(a + i), vld1q_f32(b + i));
    }
    sum += vaddvq_f32(acc);
#endif
    for (; i < len; ++i) sum += a[i] * b[i];
    return sum;
}

} // namespace rs::simd
