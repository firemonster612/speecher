#pragma once

#include <immintrin.h>

#include <bit>
#include <cstddef>
#include <cstdint>

// The NPU's block float: 8 numbers as one shared exponent and 8 signed bytes.
namespace speecher::npu {

// Two blocks of 8 from 16 floats, by way of bf16, rounding to even as the NPU
// does. Each block takes 9 bytes.
inline void encodeBlocks(uint8_t *first, uint8_t *second, const float *values)
{
    const __m512i bits = _mm512_castps_si512(_mm512_loadu_ps(values));
    const __m512i one = _mm512_set1_epi32(1);
    const __m512i odd16 = _mm512_and_si512(_mm512_srli_epi32(bits, 16), one);
    const __m512i bf16 =
        _mm512_srli_epi32(_mm512_add_epi32(bits, _mm512_add_epi32(odd16, _mm512_set1_epi32(0x7fff))), 16);

    const __m512i exponent = _mm512_and_si512(_mm512_srli_epi32(bf16, 7), _mm512_set1_epi32(255));
    __m512i most = _mm512_max_epi32(exponent, _mm512_shuffle_epi32(exponent, _MM_PERM_BADC));
    most = _mm512_max_epi32(most, _mm512_shuffle_epi32(most, _MM_PERM_CDAB));
    most = _mm512_max_epi32(most, _mm512_shuffle_i32x4(most, most, _MM_SHUFFLE(2, 3, 0, 1)));

    __m512i mantissa = _mm512_slli_epi32(_mm512_and_si512(bf16, _mm512_set1_epi32(127)), 16);
    mantissa = _mm512_mask_or_epi32(mantissa, _mm512_test_epi32_mask(exponent, exponent), mantissa,
                                    _mm512_set1_epi32(0x800000));
    mantissa = _mm512_mask_sub_epi32(mantissa, _mm512_test_epi32_mask(bf16, _mm512_set1_epi32(0x8000)),
                                     _mm512_setzero_si512(), mantissa);
    const __m512i shift = _mm512_min_epi32(
        _mm512_add_epi32(_mm512_sub_epi32(most, exponent), _mm512_set1_epi32(17)), _mm512_set1_epi32(31));
    const __m512i odd = _mm512_and_si512(_mm512_srav_epi32(mantissa, shift), one);
    const __m512i belowHalf = _mm512_sub_epi32(_mm512_sllv_epi32(one, _mm512_sub_epi32(shift, one)), one);
    const __m512i rounded = _mm512_srav_epi32(_mm512_add_epi32(mantissa, _mm512_add_epi32(belowHalf, odd)), shift);
    const __m128i bytes = _mm512_cvtepi32_epi8(_mm512_min_epi32(rounded, _mm512_set1_epi32(127)));

    first[0] = uint8_t(_mm_cvtsi128_si32(_mm512_castsi512_si128(most)));
    second[0] = uint8_t(_mm_cvtsi128_si32(_mm512_extracti32x4_epi32(most, 2)));
    _mm_storel_epi64(reinterpret_cast<__m128i *>(first + 1), bytes);
    _mm_storeh_pd(reinterpret_cast<double *>(second + 1), _mm_castsi128_pd(bytes));
}

inline uint16_t toBf16(float value)
{
    const uint32_t bits = std::bit_cast<uint32_t>(value);
    return uint16_t((bits + 0x7fff + ((bits >> 16) & 1)) >> 16);
}

// count bf16 numbers as floats; count is a multiple of 16.
inline void fromBf16(float *out, const uint16_t *in, size_t count)
{
    for (size_t at = 0; at < count; at += 16) {
        const __m512i wide = _mm512_cvtepu16_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(in + at)));
        _mm512_storeu_ps(out + at, _mm512_castsi512_ps(_mm512_slli_epi32(wide, 16)));
    }
}

} // namespace speecher::npu
