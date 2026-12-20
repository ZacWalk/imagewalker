/* WP4 pixel rules: the arithmetic the imaging engine's results rest on, checked on its own against the legacy formulas
   (Imaging.h, ImagingLock.h, Legacy.h and channelaverage.h). The byte-level results are covered by the golden cases. */

#include "iw_image.h"
#include "iw_test.h"

#include <stddef.h>
#include <stdint.h>
#include <windows.h>

/* iw_mul_div is MulDiv: ties round away from zero, and a zero denominator gives -1. The SDK's MulDiv is the reference. */
static void wp4_rules_mul_div_matches_the_sdk(iw_check_ctx* ctx)
{
	static const int32_t numbers[] = {0, 1, -1, 2, -2, 3, -3, 7, -7, 255, -255, 1000, -1000, 65535, -65535};
	static const int32_t denominators[] = {1, 2, 3, 6, 7, 1000, -3, -7};
	static const int32_t factors[] = {1, 2, 3, 4096, 65536, 100, 7};
	size_t i;
	size_t j;
	size_t k;

	for (i = 0; i < sizeof numbers / sizeof numbers[0]; ++i)
	{
		for (j = 0; j < sizeof factors / sizeof factors[0]; ++j)
		{
			for (k = 0; k < sizeof denominators / sizeof denominators[0]; ++k)
			{
				IW_TEST_CHECK_EQ(ctx, iw_mul_div(numbers[i], factors[j], denominators[k]),
				                 MulDiv(numbers[i], factors[j], denominators[k]));
			}
		}
	}
	IW_TEST_CHECK_EQ(ctx, iw_mul_div(5, 3, 0), -1);
	IW_TEST_CHECK_EQ(ctx, MulDiv(5, 3, 0), -1);
}

/* DoubleToFixed is (int)(x * 65536 + 0.5), which truncates toward zero; FixedToInt floors; FixedDiv is (x << 16) / sum. */
static void wp4_rules_fixed_point_follows_the_legacy(iw_check_ctx* ctx)
{
	IW_TEST_CHECK_EQ(ctx, iw_double_to_fixed(0.5), 32768);
	IW_TEST_CHECK_EQ(ctx, iw_double_to_fixed(-0.5), -32767);
	IW_TEST_CHECK_EQ(ctx, iw_double_to_fixed(1.0 / 3.0), 21845);
	IW_TEST_CHECK_EQ(ctx, iw_fixed_to_int(-1), -1);
	IW_TEST_CHECK_EQ(ctx, iw_fixed_to_int(65535), 0);
	IW_TEST_CHECK_EQ(ctx, iw_fixed_to_int(-65536), -1);
	IW_TEST_CHECK_EQ(ctx, iw_fixed_div(32768, 65536), 32768);
	IW_TEST_CHECK_EQ(ctx, iw_fixed_div(-32768, 65536), -32768);
}

/* ByteClamp clamps; RGBA, which the blitters use, truncates each byte; SaturateRGBA clamps each one. */
static void wp4_rules_bytes_clamp_and_truncate(iw_check_ctx* ctx)
{
	IW_TEST_CHECK_EQ(ctx, iw_byte_clamp(-5), 0);
	IW_TEST_CHECK_EQ(ctx, iw_byte_clamp(300), 255);
	IW_TEST_CHECK_EQ(ctx, iw_byte_clamp(128), 128);
	IW_TEST_CHECK_EQ(ctx, iw_saturate_word(-1, 256, 128, 0), 0x0080FF00u);
	IW_TEST_CHECK_EQ(ctx, iw_word(0x1FFu, 0, 0, 0), 0xFFu);
}

/* ChannelAverage (channelaverage.h): (sum + count / 2) / count when rounding, a byte at most, and 0 for an empty count. */
static void wp4_rules_channel_average_rounds_as_the_legacy(iw_check_ctx* ctx)
{
	IW_TEST_CHECK_EQ(ctx, iw_channel_average(7, 2, true), 4);
	IW_TEST_CHECK_EQ(ctx, iw_channel_average(7, 2, false), 3);
	IW_TEST_CHECK_EQ(ctx, iw_channel_average(0, 0, true), 0);
	IW_TEST_CHECK_EQ(ctx, iw_channel_average(1000, 2, true), 255);
}

/* The 15 and 16-bit pixels widen by plain shifts and pack by truncation (RGB555to888, RGB565to888, RGB888to555, RGB888to565). */
static void wp4_rules_555_and_565_widen_by_shifts(iw_check_ctx* ctx)
{
	IW_TEST_CHECK_EQ(ctx, iw_word_from_555(0x7FFFu), 0xFFF8F8F8u);
	IW_TEST_CHECK_EQ(ctx, iw_word_from_565(0xFFFFu), 0xFFF8FCF8u);
	IW_TEST_CHECK_EQ(ctx, (uint32_t)iw_555_from_word(0xFFF8F8F8u), 0x7FFFu);
	IW_TEST_CHECK_EQ(ctx, (uint32_t)iw_565_from_word(0xFFF8FCF8u), 0xFFFFu);
}

/* PremultiplyStraight: (channel * alpha + 127) / 255 for each colour, alpha kept. */
static void wp4_rules_premultiply_rounds_as_the_legacy(iw_check_ctx* ctx)
{
	IW_TEST_CHECK_EQ(ctx, iw_premultiply(iw_word(200, 0, 0, 128)), iw_word(100, 0, 0, 128));
	IW_TEST_CHECK_EQ(ctx, iw_premultiply(0xFFFFFFFFu), 0xFFFFFFFFu);
	IW_TEST_CHECK_EQ(ctx, iw_premultiply(iw_word(9, 9, 9, 0)), 0u);
}

/* UnpremultiplyPixel (16.16) clamps each channel to 255; ImagingLock's UnpremultiplyStraight rounds by half of alpha. */
static void wp4_rules_unpremultiply_clamps_and_rounds(iw_check_ctx* ctx)
{
	IW_TEST_CHECK_EQ(ctx, iw_unpremultiply_fixed(iw_word(200, 0, 0, 128)), iw_word(255, 0, 0, 128));
	IW_TEST_CHECK_EQ(ctx, iw_unpremultiply_straight(iw_word(100, 0, 0, 128)), iw_word(199, 0, 0, 128));
	IW_TEST_CHECK_EQ(ctx, iw_unpremultiply_straight(iw_word(9, 9, 9, 0)), 0u);
}

static const iw_test_case iw2x_wp4_rules_cases[] = {
	{"MulDivMatchesTheSdk", wp4_rules_mul_div_matches_the_sdk},
	{"FixedPointFollowsTheLegacy", wp4_rules_fixed_point_follows_the_legacy},
	{"BytesClampAndTruncateAsTheLegacy", wp4_rules_bytes_clamp_and_truncate},
	{"ChannelAverageRoundsAsTheLegacy", wp4_rules_channel_average_rounds_as_the_legacy},
	{"FifteenAndSixteenBitWidenByShifts", wp4_rules_555_and_565_widen_by_shifts},
	{"PremultiplyRoundsAsTheLegacy", wp4_rules_premultiply_rounds_as_the_legacy},
	{"UnpremultiplyClampsAndRounds", wp4_rules_unpremultiply_clamps_and_rounds},
};

const iw_test_suite iw2x_wp4_rules = IW_TEST_SUITE("rules", iw2x_wp4_rules_cases);
