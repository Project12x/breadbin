// Breadbin's AVX2 implementation of the libresidfp 1.3.0 FIR dot product.
// Only this translation unit gets /arch:AVX2. Dispatch stays in baseline code.
#include <cstdint>
#include <immintrin.h>

namespace reSIDfp {
__declspec(noinline) int32_t breadbinFirAVX2(const int32_t* samples,
                                             const int16_t* taps, int count) {
  // Preserve all 32 sample bits. Integer low products and sums are associative
  // modulo 2^32. Apply the upstream rounding bias once, after reducing lanes.
  __m256i sum = _mm256_setzero_si256();
  int i = 0;
  for (; i <= count - 8; i += 8) {
    const auto x = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(samples + i));
    const auto h = _mm_loadu_si128(reinterpret_cast<const __m128i*>(taps + i));
    sum = _mm256_add_epi32(sum, _mm256_mullo_epi32(x, _mm256_cvtepi16_epi32(h)));
  }
  auto lo = _mm_add_epi32(_mm256_castsi256_si128(sum), _mm256_extracti128_si256(sum, 1));
  lo = _mm_add_epi32(lo, _mm_srli_si128(lo, 8));
  lo = _mm_add_epi32(lo, _mm_srli_si128(lo, 4));
  uint32_t total = static_cast<uint32_t>(_mm_cvtsi128_si32(lo));
  for (; i < count; ++i)
    total += static_cast<uint32_t>(samples[i]) * static_cast<uint32_t>(taps[i]);
  return static_cast<int32_t>(total + (1u << 14)) >> 15;
}
} // namespace reSIDfp
