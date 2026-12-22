// half.hpp - Half: a 16-bit float sample, and fast row conversions to and from float.
//
// Half is a struct, not a uint16_t, on purpose: the Image16 helpers take uint16_t and read it as
// 0..65535, so a bare integer would compile there and be silently wrong.
//
// halfToFloatRow / floatToHalfRow use the CPU's F16C instructions when it has them (checked once at
// run time, so the program still starts on a CPU without them) and the scalar code otherwise.
#pragma once
#include <cstddef>
#include <cstdint>

#include "liteui.hpp" // halfToFloat / floatToHalf (declarations only, no LITEUI_IMPLEMENTATION)

#if defined(__x86_64__) || defined(_M_X64)
#define LITEROOM_HALF_F16C 1
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#define LITEROOM_F16C_TARGET
#else
#define LITEROOM_F16C_TARGET __attribute__((target("avx,f16c")))
#endif
#endif

struct Half
{
  uint16_t bits = 0;
};
static_assert(sizeof(Half) == 2);

// One sample. The bit conversions are LiteUI's (nearest-even rounding, the same as F16C).
inline float toFloat(Half h) noexcept { return halfToFloat(h.bits); }
inline Half toHalf(float f) noexcept { return Half{floatToHalf(f)}; }

namespace half_detail
{
#if defined(LITEROOM_HALF_F16C)
  inline bool detectF16c() noexcept
  {
#if defined(_MSC_VER)
    int r[4];
    __cpuid(r, 1);
    const int need = (1 << 27) | (1 << 28) | (1 << 29); // OSXSAVE, AVX, F16C
    return (r[2] & need) == need && (_xgetbv(0) & 6) == 6;
#else
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx") && __builtin_cpu_supports("f16c");
#endif
  }
  inline bool hasF16c() noexcept
  {
    static const bool has = detectF16c();
    return has;
  }
  // Return how many samples were converted (a multiple of 8); the caller does the rest.
  LITEROOM_F16C_TARGET inline size_t toFloatF16c(const Half *src, float *dst, size_t n) noexcept
  {
    size_t i = 0;
    for (; i + 8 <= n; i += 8)
      _mm256_storeu_ps(dst + i, _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(src + i))));
    return i;
  }
  LITEROOM_F16C_TARGET inline size_t toHalfF16c(const float *src, Half *dst, size_t n) noexcept
  {
    size_t i = 0;
    for (; i + 8 <= n; i += 8)
      _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + i),
                       _mm256_cvtps_ph(_mm256_loadu_ps(src + i), _MM_FROUND_TO_NEAREST_INT));
    return i;
  }
#endif
} // namespace half_detail

inline void halfToFloatRow(const Half *src, float *dst, size_t n) noexcept
{
  size_t i = 0;
#if defined(LITEROOM_HALF_F16C)
  if (half_detail::hasF16c())
    i = half_detail::toFloatF16c(src, dst, n);
#endif
  for (; i < n; ++i)
    dst[i] = toFloat(src[i]);
}

inline void floatToHalfRow(const float *src, Half *dst, size_t n) noexcept
{
  size_t i = 0;
#if defined(LITEROOM_HALF_F16C)
  if (half_detail::hasF16c())
    i = half_detail::toHalfF16c(src, dst, n);
#endif
  for (; i < n; ++i)
    dst[i] = toHalf(src[i]);
}
