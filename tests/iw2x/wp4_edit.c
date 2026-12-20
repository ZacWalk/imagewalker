/* WP4 geometry, histogram and edit tests: the golden cases of the rotations, mirrors, histograms, edit stacks and auto
   adjustments, plus two checks the goldens do not make: an upright turn of a narrow picture, and mirrors that undo each
   other. The golden values come from imaging.golden through wp4_golden.h. */

#include "iw_image.h"
#include "iw_test.h"
#include "wp4_golden.h"

#include <stdio.h>
#include <string.h>

static const char* const wp4_edit_fixtures[] = {
	"photo24", "photo32", "photo32a", "pal8", "pal8a", "gray8", "p1", "p2", "p4", "c555", "c565", "synth24",
};
#define WP4_EDIT_FIXTURE_COUNT (sizeof wp4_edit_fixtures / sizeof wp4_edit_fixtures[0])

/* A fixture's page. The legacy's CreatePage gives every page a white background (0xFFFFFFFF), which the fixture layout
   does not store; the goldens of the alpha fixtures were rendered over it. */
static bool wp4_edit_fixture_page(const char* name, iw_arena* arena, iw_page* page)
{
	iw_error error;

	if (!wp4_fixture_load(name, arena, page, &error)) return false;
	page->background = 0xFFFFFFFFu;
	return true;
}

/* A fixture as the only page of a new image. The page's bitmap is in arena, which the caller keeps until the image is
   freed. */
static bool wp4_edit_load(iw_arena* arena, const char* name, iw_image* image)
{
	iw_page page;

	if (!wp4_edit_fixture_page(name, arena, &page)) return false;
	iw_image_init(image);
	if (iw_image_append_page(image, &page) == IW_OK) return true;
	iw_image_free(image);
	return false;
}

typedef bool (*wp4_edit_transform_fn)(const iw_page* source, iw_arena* arena, iw_page* out);

static bool wp4_edit_rotate90(const iw_page* source, iw_arena* arena, iw_page* out)
{
	return iw_rotate_page(source, 1, arena, out) == IW_OK;
}

static bool wp4_edit_rotate270(const iw_page* source, iw_arena* arena, iw_page* out)
{
	return iw_rotate_page(source, 3, arena, out) == IW_OK;
}

static bool wp4_edit_rotate180(const iw_page* source, iw_arena* arena, iw_page* out)
{
	return iw_rotate_page(source, 2, arena, out) == IW_OK;
}

static bool wp4_edit_mirror_left_right(const iw_page* source, iw_arena* arena, iw_page* out)
{
	return iw_mirror_page(source, true, arena, out) == IW_OK;
}

static bool wp4_edit_mirror_top_bottom(const iw_page* source, iw_arena* arena, iw_page* out)
{
	return iw_mirror_page(source, false, arena, out) == IW_OK;
}

/* Runs one transform over every fixture and checks each result against the golden line family/fixture. */
static void wp4_edit_check_transform(iw_check_ctx* ctx, const char* family, wp4_edit_transform_fn transform)
{
	iw_arena arena;
	size_t i;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (i = 0; i < WP4_EDIT_FIXTURE_COUNT; ++i)
	{
		const iw_arena_mark mark = iw_arena_save(&arena);
		iw_page source;
		iw_page out;
		char key[64];
		bool done = wp4_edit_fixture_page(wp4_edit_fixtures[i], &arena, &source);

		(void)snprintf(key, sizeof key, "%s/%s", family, wp4_edit_fixtures[i]);
		done = done && transform(&source, &arena, &out);
		IW_TEST_CHECK(ctx, done);
		if (done) wp4_check_page(ctx, key, &out);
		iw_arena_restore(&arena, mark);
	}
	iw_arena_free(&arena);
}

static void wp4_edit_rot90_matches_golden(iw_check_ctx* ctx)
{
	wp4_edit_check_transform(ctx, "rot90", wp4_edit_rotate90);
}

static void wp4_edit_rot270_matches_golden(iw_check_ctx* ctx)
{
	wp4_edit_check_transform(ctx, "rot270", wp4_edit_rotate270);
}

static void wp4_edit_rot180_matches_golden(iw_check_ctx* ctx)
{
	wp4_edit_check_transform(ctx, "rot180", wp4_edit_rotate180);
}

static void wp4_edit_mirrorlr_matches_golden(iw_check_ctx* ctx)
{
	wp4_edit_check_transform(ctx, "mirrorlr", wp4_edit_mirror_left_right);
}

static void wp4_edit_mirrortb_matches_golden(iw_check_ctx* ctx)
{
	wp4_edit_check_transform(ctx, "mirrortb", wp4_edit_mirror_top_bottom);
}

static void wp4_edit_histograms_match_golden(iw_check_ctx* ctx)
{
	iw_arena arena;
	size_t i;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (i = 0; i < WP4_EDIT_FIXTURE_COUNT; ++i)
	{
		const iw_arena_mark mark = iw_arena_save(&arena);
		iw_image image;
		char key[64];
		const bool loaded = wp4_edit_load(&arena, wp4_edit_fixtures[i], &image);

		(void)snprintf(key, sizeof key, "hist/%s", wp4_edit_fixtures[i]);
		IW_TEST_CHECK(ctx, loaded);
		if (loaded)
		{
			iw_histogram histogram;

			iw_image_histogram(&image, &histogram);
			wp4_check_hash(ctx, key, wp4_hash_histogram(&histogram));
			iw_image_free(&image);
		}
		iw_arena_restore(&arena, mark);
	}
	iw_arena_free(&arena);
}

/* The edit presets of the golden cases. P6 is P1's colour with geometry added; every field not named is zero. */
static iw_edits wp4_edit_preset(const char* name)
{
	const iw_edits colour = {
		.vibrance = 40,
		.darks = -30,
		.midtones = 20,
		.lights = 10,
		.contrast = 25,
		.brightness = -10,
		.saturation = 30,
		.temperature = 15,
		.tint = -20,
	};
	iw_edits edits;

	memset(&edits, 0, sizeof edits);
	if (strcmp(name, "P1") == 0) return colour;
	if (strcmp(name, "P2") == 0)
	{
		edits.darks = 50;
		edits.midtones = -40;
		edits.lights = 60;
		edits.contrast = -35;
		edits.brightness = 25;
		edits.vibrance = -20;
	}
	else if (strcmp(name, "P3") == 0)
	{
		edits.straighten = 37;
	}
	else if (strcmp(name, "P4") == 0)
	{
		edits.perspective_h = 30;
		edits.perspective_v = -20;
	}
	else if (strcmp(name, "P5") == 0)
	{
		edits.rotate = 1;
		edits.crop = (RECT){4, 6, 83, 61};
	}
	else if (strcmp(name, "P6") == 0)
	{
		edits = colour;
		edits.straighten = -50;
		edits.perspective_h = 10;
		edits.rotate = 2;
		edits.crop = (RECT){2, 3, 90, 66};
	}
	return edits;
}

static void wp4_edit_presets_match_golden(iw_check_ctx* ctx)
{
	static const char* const fixtures[] = {"photo24", "photo32a", "pal8"};
	static const char* const presets[] = {"P1", "P2", "P3", "P4", "P5", "P6"};
	iw_arena arena;
	iw_arena scratch;
	size_t f;
	size_t p;

	iw_arena_init_growable(&arena, 64u * 1024u);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	for (f = 0; f < sizeof fixtures / sizeof fixtures[0]; ++f)
	{
		for (p = 0; p < sizeof presets / sizeof presets[0]; ++p)
		{
			const iw_arena_mark mark = iw_arena_save(&arena);
			iw_image image;
			iw_image out;
			iw_error error;
			char key[64];
			const iw_edits edits = wp4_edit_preset(presets[p]);
			bool done = wp4_edit_load(&arena, fixtures[f], &image);

			(void)snprintf(key, sizeof key, "edit/%s/%s", fixtures[f], presets[p]);
			IW_TEST_CHECK(ctx, done);
			if (done)
			{
				iw_image_init(&out);
				done = iw_apply_edits(&image, &edits, &scratch, &out, &error) == IW_OK && out.page_count != 0;
				IW_TEST_CHECK(ctx, done);
				if (done) wp4_check_page(ctx, key, &out.pages[0]);
				iw_image_free(&out);
				iw_image_free(&image);
			}
			iw_arena_restore(&arena, mark);
		}
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

static void wp4_edit_crop_bounds_match_golden(iw_check_ctx* ctx)
{
	static const char* const presets[] = {"P3", "P4", "P5", "P6"};
	const iw_size source = {96, 72};
	size_t i;

	for (i = 0; i < sizeof presets / sizeof presets[0]; ++i)
	{
		const iw_edits edits = wp4_edit_preset(presets[i]);
		const RECT rc = iw_edit_crop_bounds(&edits, source);
		const int32_t values[4] = {(int32_t)rc.left, (int32_t)rc.top, (int32_t)rc.right, (int32_t)rc.bottom};
		char key[64];

		(void)snprintf(key, sizeof key, "cropbounds/%s", presets[i]);
		wp4_check_values(ctx, key, values, 4);
	}
}

static void wp4_edit_auto_colour_matches_golden(iw_check_ctx* ctx)
{
	static const char* const fixtures[] = {"photo24", "photo32", "c555"};
	iw_arena arena;
	size_t i;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (i = 0; i < sizeof fixtures / sizeof fixtures[0]; ++i)
	{
		const iw_arena_mark mark = iw_arena_save(&arena);
		iw_image image;
		iw_edits edits;
		char key[64];
		const bool loaded = wp4_edit_load(&arena, fixtures[i], &image);

		(void)snprintf(key, sizeof key, "autocolour/%s", fixtures[i]);
		IW_TEST_CHECK(ctx, loaded);
		if (loaded)
		{
			memset(&edits, 0, sizeof edits);
			iw_auto_colour(&image, &edits);
			{
				const int32_t found[9] = {edits.vibrance,   edits.darks,       edits.midtones,
				                          edits.lights,     edits.contrast,    edits.brightness,
				                          edits.saturation, edits.temperature, edits.tint};

				wp4_check_values(ctx, key, found, 9);
			}
			iw_image_free(&image);
		}
		iw_arena_restore(&arena, mark);
	}
	iw_arena_free(&arena);
}

static void wp4_edit_auto_straighten_matches_golden(iw_check_ctx* ctx)
{
	static const char* const fixtures[] = {"photo24", "photo32"};
	iw_arena arena;
	size_t i;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (i = 0; i < sizeof fixtures / sizeof fixtures[0]; ++i)
	{
		const iw_arena_mark mark = iw_arena_save(&arena);
		iw_image image;
		iw_edits edits;
		char key[64];
		const bool loaded = wp4_edit_load(&arena, fixtures[i], &image);

		(void)snprintf(key, sizeof key, "autostraighten/%s", fixtures[i]);
		IW_TEST_CHECK(ctx, loaded);
		if (loaded)
		{
			memset(&edits, 0, sizeof edits);
			iw_auto_straighten(&image, &edits);
			{
				const int32_t value[1] = {edits.straighten};

				wp4_check_values(ctx, key, value, 1);
			}
			iw_image_free(&image);
		}
		iw_arena_restore(&arena, mark);
	}
	iw_arena_free(&arena);
}

/* A three-pixel-wide picture with orientation 6 (a quarter turn clockwise) becomes two pixels wide and three high.
   Source pixel (x, y) of a W by H picture lands at (H - 1 - y, x). */
static void wp4_edit_upright_turns_a_narrow_picture(iw_check_ctx* ctx)
{
	const int32_t src_width = 3;
	const int32_t src_height = 2;
	iw_arena arena;
	iw_arena scratch;
	iw_page page;
	iw_image image;
	iw_error error;
	bool made;
	uint32_t value[2][3];
	int32_t x;
	int32_t y;

	iw_arena_init_growable(&arena, 64u * 1024u);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = iw_page_alloc(&arena, IW_PF_24, 0, 0, src_width, src_height, &page) == IW_OK;
	IW_TEST_CHECK(ctx, made);
	for (y = 0; made && y < src_height; ++y)
	{
		for (x = 0; x < src_width; ++x)
		{
			const uint32_t word = iw_word((uint32_t)(10 + 40 * x + y), (uint32_t)(100 + 7 * y), (uint32_t)(200 - x), 0);

			value[y][x] = word;
			iw_page_set_line(&page, y, x, 1, &word);
		}
	}
	iw_image_init(&image);
	if (made) IW_TEST_CHECK(ctx, iw_image_append_page(&image, &page) == IW_OK);
	image.orientation = 6;
	image.original_width = src_width;
	image.original_height = src_height;
	image.width = src_width;
	image.height = src_height;
	IW_TEST_CHECK(ctx, iw_image_upright(&image, &scratch, &error) == IW_OK);
	IW_TEST_CHECK(ctx, image.page_count == (made ? 1u : 0u));
	IW_TEST_CHECK(ctx, image.orientation == 1);
	IW_TEST_CHECK(ctx, image.original_width == src_height && image.original_height == src_width);
	IW_TEST_CHECK(ctx, image.width == src_height && image.height == src_width);
	if (made && image.page_count == 1)
	{
		const iw_page* turned = &image.pages[0];

		IW_TEST_CHECK(ctx, turned->width == src_height && turned->height == src_width);
		for (y = 0; y < src_height; ++y)
		{
			for (x = 0; x < src_width; ++x)
			{
				uint32_t got = 0;

				iw_page_get_line(turned, x, src_height - 1 - y, 1, &got);
				IW_TEST_CHECK(ctx, (got & 0xFFFFFFu) == (value[y][x] & 0xFFFFFFu));
			}
		}
	}
	iw_image_free(&image);
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* Two mirrors of the same kind return the original bytes, padding included, for odd widths. */
static void wp4_edit_mirrors_twice_restore_the_bytes(iw_check_ctx* ctx)
{
	static const struct
	{
		iw_pixel_format format;
		int32_t width;
		int32_t height;
	} cases[] = {
		{IW_PF_24, 5, 3},
		{IW_PF_32_ALPHA, 7, 4},
		{IW_PF_PALETTE1, 9, 3},
	};
	iw_arena arena;
	size_t c;
	int32_t x;
	int32_t y;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (c = 0; c < sizeof cases / sizeof cases[0]; ++c)
	{
		iw_page original;
		iw_page once;
		iw_page twice;
		int mirror;

		const iw_status made = iw_page_alloc(&arena, cases[c].format, 0, 0, cases[c].width, cases[c].height, &original);

		IW_TEST_CHECK(ctx, made == IW_OK);
		if (made != IW_OK) continue;
		for (y = 0; y < cases[c].height; ++y)
		{
			for (x = 0; x < cases[c].width; ++x)
			{
				uint32_t word;

				if (cases[c].format == IW_PF_PALETTE1)
				{
					word = (uint32_t)((x + 2 * y) & 1);
				}
				else
				{
					word = iw_word((uint32_t)(x * 31 + y), (uint32_t)(x + 5 * y + 1), (uint32_t)(200 - 7 * x + y),
					               (uint32_t)(0x80 + x * y));
				}
				iw_page_set_line(&original, y, x, 1, &word);
			}
		}
		for (mirror = 0; mirror < 2; ++mirror)
		{
			const bool left_right = mirror == 0;
			const iw_status first = iw_mirror_page(&original, left_right, &arena, &once);
			const iw_status second = iw_mirror_page(&once, left_right, &arena, &twice);

			IW_TEST_CHECK(ctx, first == IW_OK && second == IW_OK);
			if (first == IW_OK && second == IW_OK)
			{
				IW_TEST_CHECK(ctx, twice.bits_len == original.bits_len);
				IW_TEST_CHECK(ctx, memcmp(twice.bits, original.bits, original.bits_len) == 0);
			}
		}
	}
	iw_arena_free(&arena);
}

static const iw_test_case iw2x_wp4_edit_cases[] = {
	{"HistogramsMatchTheGolden", wp4_edit_histograms_match_golden},
	{"Rotate90MatchesTheGolden", wp4_edit_rot90_matches_golden},
	{"Rotate270MatchesTheGolden", wp4_edit_rot270_matches_golden},
	{"Rotate180MatchesTheGolden", wp4_edit_rot180_matches_golden},
	{"MirrorLeftRightMatchesTheGolden", wp4_edit_mirrorlr_matches_golden},
	{"MirrorTopBottomMatchesTheGolden", wp4_edit_mirrortb_matches_golden},
	{"EditPresetsMatchTheGolden", wp4_edit_presets_match_golden},
	{"CropBoundsMatchTheGolden", wp4_edit_crop_bounds_match_golden},
	{"AutoColourMatchesTheGolden", wp4_edit_auto_colour_matches_golden},
	{"AutoStraightenMatchesTheGolden", wp4_edit_auto_straighten_matches_golden},
	{"UprightTurnsANarrowPicture", wp4_edit_upright_turns_a_narrow_picture},
	{"MirrorsTwiceRestoreTheBytes", wp4_edit_mirrors_twice_restore_the_bytes},
};

const iw_test_suite iw2x_wp4_edit = IW_TEST_SUITE("edit", iw2x_wp4_edit_cases);
