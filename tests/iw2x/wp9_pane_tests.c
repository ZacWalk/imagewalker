/* WP9 image pane checks, without a window: the zoom's parse and its words, the scroll range and the centring of a picture, the
   cross-fade's steps and ticks, and the collage and compare rules the pane applies. The rules are the pure functions of
   iw_image_pane.h, iw_render_surface.h and iw_image.h (iw_layout_collage); no window is created here. */

#include "iw_base.h"
#include "iw_image.h"
#include "iw_image_pane.h"
#include "iw_render_surface.h"
#include "iw_test.h"
#include "iw_text.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static iw_size wp9p_size(int32_t cx, int32_t cy)
{
	iw_size size;

	size.cx = cx;
	size.cy = cy;
	return size;
}

static RECT wp9p_rect(LONG left, LONG top, LONG right, LONG bottom)
{
	RECT rc = {left, top, right, bottom};

	return rc;
}

static POINT wp9p_point(LONG x, LONG y)
{
	POINT pt = {x, y};

	return pt;
}

static bool wp9p_same_rect(RECT a, RECT b)
{
	return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

/* Parses text with the English words the string table holds, as the pane does with its own. */
static bool wp9p_parse(iw_zoom* zoom, const wchar_t* text)
{
	return iw_zoom_parse_text(zoom, iw_wstring_make(text, wcslen(text)), IW_WSTR("Fill"), IW_WSTR("Fit"), IW_WSTR("Up"),
	                          IW_WSTR("Down"));
}

static void wp9p_parse_words(iw_check_ctx* ctx)
{
	iw_zoom zoom;

	iw_zoom_init(&zoom);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"Fill"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_FILL);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"Fit"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_FIT);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"Up"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_UP);
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 100);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"Down"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_DOWN);
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 100);
}

static void wp9p_parse_matches_by_case_and_substring(iw_check_ctx* ctx)
{
	iw_zoom zoom;

	iw_zoom_init(&zoom);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"FILL"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_FILL);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"best fit for me"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_FIT);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"sup"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_UP);
}

static void wp9p_parse_reads_percents(iw_check_ctx* ctx)
{
	iw_zoom zoom;

	iw_zoom_init(&zoom);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"50%"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_NORMAL);
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 50);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"150"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 150);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"1500"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 1000);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"0"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 1);
}

static void wp9p_parse_reads_ratios(iw_check_ctx* ctx)
{
	iw_zoom zoom;

	iw_zoom_init(&zoom);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"3:4"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 75);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"1:3"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 33);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"2:3"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 67);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"5:1"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 500);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"100:1"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 1000);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"1:1000"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 1);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"2:0"));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 200);
}

static void wp9p_parse_invalid_text_gives_one_percent(iw_check_ctx* ctx)
{
	iw_zoom zoom;

	iw_zoom_init(&zoom);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"abc"));
	IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_NORMAL);
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 1);
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"200"));
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L""));
	IW_TEST_CHECK_EQ(ctx, zoom.percent, 1);
}

static void wp9p_parse_reports_only_a_change(iw_check_ctx* ctx)
{
	iw_zoom zoom;

	iw_zoom_init(&zoom);
	iw_zoom_set_percent(&zoom, 100);
	IW_TEST_CHECK(ctx, !wp9p_parse(&zoom, L"100"));
	IW_TEST_CHECK(ctx, wp9p_parse(&zoom, L"Fit"));
	IW_TEST_CHECK(ctx, !wp9p_parse(&zoom, L"Fit"));
}

/* Every level the readout shows, typed back as "n%", gives the same level in Normal mode. */
static void wp9p_parse_every_level_round_trips(iw_check_ctx* ctx)
{
	static const int32_t levels[] = {1,   2,   3,   5,   10,  25,  33,  50,  66,   75,   99,
	                                 100, 101, 150, 200, 250, 300, 400, 500, 750, 999, 1000};
	size_t i;

	for (i = 0; i < sizeof levels / sizeof levels[0]; ++i)
	{
		iw_zoom zoom;
		wchar_t text[16];

		iw_zoom_init(&zoom);
		swprintf_s(text, 16, L"%d%%", (int)levels[i]);
		(void)wp9p_parse(&zoom, text);
		IW_TEST_CHECK_EQ(ctx, zoom.mode, IW_ZOOM_NORMAL);
		IW_TEST_CHECK_EQ(ctx, zoom.percent, levels[i]);
	}
}

static void wp9p_clamp_scroll_keeps_the_canvas_in_the_viewport(iw_check_ctx* ctx)
{
	const iw_size canvas = wp9p_size(500, 400);
	const iw_size client = wp9p_size(200, 100);
	POINT out;

	out = iw_pane_clamp_scroll(wp9p_point(-10, 1000), canvas, client);
	IW_TEST_CHECK(ctx, out.x == 0 && out.y == 300);
	out = iw_pane_clamp_scroll(wp9p_point(250, 150), canvas, client);
	IW_TEST_CHECK(ctx, out.x == 250 && out.y == 150);
	out = iw_pane_clamp_scroll(wp9p_point(301, 301), canvas, client);
	IW_TEST_CHECK(ctx, out.x == 300 && out.y == 300);
}

static void wp9p_clamp_scroll_is_zero_when_the_canvas_fits(iw_check_ctx* ctx)
{
	POINT out;

	out = iw_pane_clamp_scroll(wp9p_point(50, 50), wp9p_size(150, 80), wp9p_size(200, 100));
	IW_TEST_CHECK(ctx, out.x == 0 && out.y == 0);
	out = iw_pane_clamp_scroll(wp9p_point(10, 10), wp9p_size(200, 100), wp9p_size(200, 100));
	IW_TEST_CHECK(ctx, out.x == 0 && out.y == 0);
}

/* A picture of 1000 by 800 at 100 percent, in a viewport of 200 by 100: centred, the scroll puts the picture's middle over the
   viewport's middle. */
static void wp9p_centre_a_picture_larger_than_the_viewport(iw_check_ctx* ctx)
{
	iw_zoom zoom;
	iw_pane_geometry geometry;
	const RECT display = wp9p_rect(0, 0, 200, 100);

	iw_zoom_init(&zoom);
	iw_zoom_set_percent(&zoom, 100);
	iw_pane_geometry_compute(&zoom, wp9p_size(1000, 800), display, wp9p_size(200, 100), wp9p_size(200, 100), true,
	                         wp9p_point(0, 0), &geometry);
	IW_TEST_CHECK(ctx, geometry.drawn.cx == 1000 && geometry.drawn.cy == 800);
	IW_TEST_CHECK(ctx, geometry.canvas.cx == 1000 && geometry.canvas.cy == 800);
	IW_TEST_CHECK(ctx, geometry.origin.x == 0 && geometry.origin.y == 0);
	IW_TEST_CHECK(ctx, geometry.scroll.x == 400 && geometry.scroll.y == 350);
	IW_TEST_CHECK(ctx, geometry.scroll.x + 200 / 2 == 1000 / 2);
	IW_TEST_CHECK(ctx, geometry.scroll.y + 100 / 2 == 800 / 2);
}

static void wp9p_keep_the_previous_scroll_when_not_centring(iw_check_ctx* ctx)
{
	iw_zoom zoom;
	iw_pane_geometry geometry;
	const RECT display = wp9p_rect(0, 0, 200, 100);

	iw_zoom_init(&zoom);
	iw_zoom_set_percent(&zoom, 100);
	iw_pane_geometry_compute(&zoom, wp9p_size(1000, 800), display, wp9p_size(200, 100), wp9p_size(200, 100), false,
	                         wp9p_point(900, 900), &geometry);
	IW_TEST_CHECK(ctx, geometry.scroll.x == 800 && geometry.scroll.y == 700);
	iw_pane_geometry_compute(&zoom, wp9p_size(1000, 800), display, wp9p_size(200, 100), wp9p_size(200, 100), false,
	                         wp9p_point(123, 45), &geometry);
	IW_TEST_CHECK(ctx, geometry.scroll.x == 123 && geometry.scroll.y == 45);
}

static void wp9p_centre_a_small_picture_without_scroll(iw_check_ctx* ctx)
{
	iw_zoom zoom;
	iw_pane_geometry geometry;
	const RECT display = wp9p_rect(0, 0, 200, 100);

	iw_zoom_init(&zoom);
	iw_zoom_set_percent(&zoom, 100);
	iw_pane_geometry_compute(&zoom, wp9p_size(100, 100), display, wp9p_size(200, 100), wp9p_size(200, 100), true,
	                         wp9p_point(0, 0), &geometry);
	IW_TEST_CHECK(ctx, geometry.origin.x == 50 && geometry.origin.y == 0);
	IW_TEST_CHECK(ctx, geometry.canvas.cx == 100 && geometry.canvas.cy == 100);
	IW_TEST_CHECK(ctx, geometry.scroll.x == 0 && geometry.scroll.y == 0);
}

static void wp9p_fade_steps_are_the_legacy_steps(iw_check_ctx* ctx)
{
	IW_TEST_CHECK_EQ(ctx, iw_fade_step_for(5), 51);
	IW_TEST_CHECK_EQ(ctx, iw_fade_step_for(2), 127);
	IW_TEST_CHECK_EQ(ctx, iw_fade_step_for(3), 85);
	IW_TEST_CHECK_EQ(ctx, iw_fade_step_for(0), 255);
	IW_TEST_CHECK_EQ(ctx, iw_fade_step_for(1000), 1);
}

/* Five ticks of a fade that starts at 255 with the default step: 204, 153, 102, 51, then 0, when the back buffer is freed. */
static void wp9p_fade_ends_after_five_ticks(iw_check_ctx* ctx)
{
	iw_fade fade;

	memset(&fade, 0, sizeof fade);
	fade.alpha = 255;
	fade.step = iw_fade_step_for(5);
	(void)iw_fade_animate(&fade);
	IW_TEST_CHECK_EQ(ctx, fade.alpha, 204);
	(void)iw_fade_animate(&fade);
	IW_TEST_CHECK_EQ(ctx, fade.alpha, 153);
	(void)iw_fade_animate(&fade);
	IW_TEST_CHECK_EQ(ctx, fade.alpha, 102);
	(void)iw_fade_animate(&fade);
	IW_TEST_CHECK_EQ(ctx, fade.alpha, 51);
	IW_TEST_CHECK(ctx, iw_fade_active(&fade));
	(void)iw_fade_animate(&fade);
	IW_TEST_CHECK_EQ(ctx, fade.alpha, 0);
	IW_TEST_CHECK(ctx, !iw_fade_active(&fade));
	IW_TEST_CHECK(ctx, !iw_fade_animate(&fade));
}

/* Three ticks of the quick fade: 170, 85, then 0. */
static void wp9p_fade_ends_after_three_ticks(iw_check_ctx* ctx)
{
	iw_fade fade;

	memset(&fade, 0, sizeof fade);
	fade.alpha = 255;
	fade.step = iw_fade_step_for(3);
	(void)iw_fade_animate(&fade);
	IW_TEST_CHECK_EQ(ctx, fade.alpha, 170);
	(void)iw_fade_animate(&fade);
	IW_TEST_CHECK_EQ(ctx, fade.alpha, 85);
	IW_TEST_CHECK(ctx, iw_fade_active(&fade));
	(void)iw_fade_animate(&fade);
	IW_TEST_CHECK_EQ(ctx, fade.alpha, 0);
	IW_TEST_CHECK(ctx, !iw_fade_active(&fade));
}

/* For one to 24 selected items, the pane lays the cells out exactly as iw_layout_collage does for the same sizes: one cell for
   each item, each non-empty and inside the view. */
static void wp9p_collage_cells_equal_the_layout_for_one_to_twenty_four(iw_check_ctx* ctx)
{
	const RECT view = wp9p_rect(0, 0, 640, 480);
	size_t n;

	for (n = 1; n <= 24; ++n)
	{
		iw_size dims[24];
		RECT cells[24];
		RECT expected[24];
		size_t got;
		size_t want;
		size_t i;

		for (i = 0; i < n; ++i)
		{
			dims[i] = i % 3 == 0 ? wp9p_size(400, 300) : i % 3 == 1 ? wp9p_size(300, 400) : wp9p_size(800, 600);
		}
		got = iw_pane_layout_cells(dims, n, view, cells);
		want = iw_layout_collage(dims, n, view, expected);
		IW_TEST_CHECK_EQ(ctx, got, n);
		IW_TEST_CHECK_EQ(ctx, want, n);
		for (i = 0; i < got && i < want; ++i)
		{
			IW_TEST_CHECK(ctx, wp9p_same_rect(cells[i], expected[i]));
			IW_TEST_CHECK(ctx, cells[i].right > cells[i].left && cells[i].bottom > cells[i].top);
			IW_TEST_CHECK(ctx, cells[i].left >= view.left && cells[i].top >= view.top && cells[i].right <= view.right &&
			                       cells[i].bottom <= view.bottom);
		}
	}
}

static void wp9p_collage_item_without_size_is_four_by_three(iw_check_ctx* ctx)
{
	const RECT view = wp9p_rect(0, 0, 640, 480);
	iw_size dims[2] = {wp9p_size(0, 0), wp9p_size(800, 600)};
	iw_size fixed[2] = {wp9p_size(4, 3), wp9p_size(800, 600)};
	RECT cells[2];
	RECT expected[2];

	IW_TEST_CHECK_EQ(ctx, iw_pane_layout_cells(dims, 2, view, cells), 2);
	IW_TEST_CHECK_EQ(ctx, iw_layout_collage(fixed, 2, view, expected), 2);
	IW_TEST_CHECK(ctx, wp9p_same_rect(cells[0], expected[0]) && wp9p_same_rect(cells[1], expected[1]));
}

/* Two pictures take the comparison's split when their shapes match within 6 percent (106 by 100 matches 100 by 100; 107 does not). */
static void wp9p_compare_aspects_match_within_six_percent(iw_check_ctx* ctx)
{
	IW_TEST_CHECK(ctx, iw_pane_aspects_match(wp9p_size(100, 100), wp9p_size(100, 100)));
	IW_TEST_CHECK(ctx, iw_pane_aspects_match(wp9p_size(100, 100), wp9p_size(106, 100)));
	IW_TEST_CHECK(ctx, !iw_pane_aspects_match(wp9p_size(100, 100), wp9p_size(107, 100)));
	IW_TEST_CHECK(ctx, iw_pane_aspects_match(wp9p_size(800, 600), wp9p_size(1600, 1200)));
	IW_TEST_CHECK(ctx, !iw_pane_aspects_match(wp9p_size(4, 3), wp9p_size(16, 9)));
	IW_TEST_CHECK(ctx, !iw_pane_aspects_match(wp9p_size(0, 10), wp9p_size(10, 10)));
}

static const iw_test_case iw2x_wp9_pane_cases[] = {
	{"ParseSetsTheFillFitUpAndDownWords", wp9p_parse_words},
	{"ParseMatchesByCaseAndSubstring", wp9p_parse_matches_by_case_and_substring},
	{"ParseReadsPercentsAndClampsToOneThousand", wp9p_parse_reads_percents},
	{"ParseReadsRatiosAndRoundsToNearest", wp9p_parse_reads_ratios},
	{"ParseInvalidTextGivesOnePercent", wp9p_parse_invalid_text_gives_one_percent},
	{"ParseReportsOnlyAChangedZoom", wp9p_parse_reports_only_a_change},
	{"ParseEveryPercentLevelRoundTrips", wp9p_parse_every_level_round_trips},
	{"ClampScrollKeepsTheCanvasInTheViewport", wp9p_clamp_scroll_keeps_the_canvas_in_the_viewport},
	{"ClampScrollIsZeroWhenTheCanvasFits", wp9p_clamp_scroll_is_zero_when_the_canvas_fits},
	{"CentreAPictureLargerThanTheViewport", wp9p_centre_a_picture_larger_than_the_viewport},
	{"KeepsThePreviousScrollWhenNotCentring", wp9p_keep_the_previous_scroll_when_not_centring},
	{"CentresASmallPictureWithoutScroll", wp9p_centre_a_small_picture_without_scroll},
	{"FadeStepsAreTheLegacySteps", wp9p_fade_steps_are_the_legacy_steps},
	{"FadeEndsAfterFiveTicks", wp9p_fade_ends_after_five_ticks},
	{"FadeEndsAfterThreeTicks", wp9p_fade_ends_after_three_ticks},
	{"CollageCellsEqualTheLayoutForOneToTwentyFourCells", wp9p_collage_cells_equal_the_layout_for_one_to_twenty_four},
	{"CollageItemWithoutSizeIsFourByThree", wp9p_collage_item_without_size_is_four_by_three},
	{"CompareAspectsMatchWithinSixPercent", wp9p_compare_aspects_match_within_six_percent},
};

const iw_test_suite iw2x_wp9_pane = IW_TEST_SUITE("pane", iw2x_wp9_pane_cases);
