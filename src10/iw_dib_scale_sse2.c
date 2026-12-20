#include "iw_dib_scale.h"

#include <emmintrin.h>
#include <windows.h>

static void dib_scale_sse2_row(dd_view_u32 top, dd_view_u32 bottom, iw_dib_samples columns, uint32_t y, dd_slice_u8 dst)
{
	const __m128i zero = _mm_setzero_si128();
	const __m128i full = _mm_set1_epi16(256);
	const __m128i sign = _mm_set1_epi16(INT16_MIN);
	const __m128i vertical = _mm_set1_epi32((int32_t)((y << 16) | (256 - y)));
	const __m128i bias_and_round = _mm_set1_epi32(32768 * 256 + 32768);
	for (size_t x = 0; x < columns.len; ++x)
	{
		const iw_dib_sample column = columns.p[x];
		const uint32_t tl = top.p[column.first];
		const uint32_t tr = top.p[column.second];
		const uint32_t bl = bottom.p[column.first];
		const uint32_t br = bottom.p[column.second];
		uint32_t pixel;
		if (((tl & tr & bl & br) >> 24) == 255)
		{
			const __m128i left = _mm_unpacklo_epi8(_mm_setr_epi32((int32_t)tl, (int32_t)bl, 0, 0), zero);
			const __m128i right = _mm_unpacklo_epi8(_mm_setr_epi32((int32_t)tr, (int32_t)br, 0, 0), zero);
			const __m128i wx = _mm_set1_epi16((int16_t)column.weight);
			const __m128i horizontal = _mm_add_epi16(_mm_mullo_epi16(left, _mm_sub_epi16(full, wx)),
			                                         _mm_mullo_epi16(right, wx));

			/* The horizontal sums fit in unsigned words. Bias them into signed words for madd, then
			   restore 32768 * 256 and round only after both axes, just as the opaque scalar result does. */
			const __m128i signed_sum = _mm_xor_si128(horizontal, sign);
			const __m128i pairs = _mm_unpacklo_epi16(signed_sum, _mm_srli_si128(signed_sum, 8));
			const __m128i channels = _mm_srli_epi32(_mm_add_epi32(_mm_madd_epi16(pairs, vertical), bias_and_round), 16);
			pixel = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(_mm_packs_epi32(channels, zero), zero));
		}
		else
		{
			const uint32_t colours[4] = {tl, tr, bl, br};
			pixel = iw_dib_interpolate(colours, column.weight, y);
		}
		memcpy(dst.p + x * sizeof pixel, &pixel, sizeof pixel);
	}
}

iw_dib_bilinear_row iw_dib_bilinear_sse2(void)
{
	return IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE) ? dib_scale_sse2_row : NULL;
}
