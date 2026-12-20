/* WP4 golden cases: every key of imaging.golden, checked against the C API in iw_image.h. A case covers one family of
   the golden, or one size group of a family whose keys carry a size, so a failure names the family and the key. The
   expected values come from the golden file through wp4_golden.h; this file holds none. EveryGoldenLineIsChecked is the
   last case: it fails for each golden line that no case above reached in this run. */

#include "iw_image.h"
#include "iw_test.h"
#include "wp4_golden.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#ifndef IW2X_GOLDEN_DIR
#define IW2X_GOLDEN_DIR "tests/golden/iw2x"
#endif

#define WP4_GOLDENS_COUNT(table) (sizeof(table) / sizeof((table)[0]))
#define WP4_GOLDENS_KEY_CAP 64
#define WP4_GOLDENS_SEEN_CAP 1024
#define WP4_GOLDENS_TEXT_CAP (1024 * 1024)

static char wp4_goldens_seen[WP4_GOLDENS_SEEN_CAP][WP4_GOLDENS_KEY_CAP];
static size_t wp4_goldens_seen_count;

static const iw_progress wp4_goldens_no_progress = {NULL, NULL, NULL};

/* The fixtures of each family, in the order the golden lists them. */
static const char* const wp4_goldens_all_fixtures[] = {
	"photo24", "photo32", "photo32a", "pal8", "pal8a", "gray8", "p1", "p2", "p4", "c555", "c565", "synth24",
};
static const char* const wp4_goldens_scale_draw_fixtures[] = {"photo24", "photo32a", "pal8", "c555"};
static const char* const wp4_goldens_preview_edit_fixtures[] = {"photo24", "photo32a", "pal8"};
static const char* const wp4_goldens_colour_fixtures[] = {"photo24", "photo32", "c555"};
static const char* const wp4_goldens_straighten_fixtures[] = {"photo24", "photo32"};
static const char* const wp4_goldens_presets[] = {"P1", "P2", "P3", "P4", "P5", "P6"};
static const char* const wp4_goldens_crop_presets[] = {"P3", "P4", "P5", "P6"};

/* A zoom mode of the golden: normal at a percentage, or a fit mode (whose percentage the golden does not use). */
typedef struct wp4_goldens_zoom_mode
{
	const char* name;
	bool normal;
	int32_t percent;
	iw_zoom_mode mode;
} wp4_goldens_zoom_mode;

typedef struct wp4_goldens_dib
{
	HDC dc;
	HBITMAP bitmap;
	HGDIOBJ previous;
	uint32_t* pixels;
} wp4_goldens_dib;

/* ---- Reporting, and the keys the cases reached --------------------------------------------------------------- */

/* Records that a case reached key, so EveryGoldenLineIsChecked can find it. */
static void wp4_goldens_note(const char* key)
{
	if (wp4_goldens_seen_count < WP4_GOLDENS_SEEN_CAP)
	{
		(void)snprintf(wp4_goldens_seen[wp4_goldens_seen_count], WP4_GOLDENS_KEY_CAP, "%s", key);
		wp4_goldens_seen_count++;
	}
}

static bool wp4_goldens_was_reached(const char* key)
{
	size_t i;

	for (i = 0; i < wp4_goldens_seen_count; ++i)
	{
		if (strcmp(wp4_goldens_seen[i], key) == 0) return true;
	}
	return false;
}

static void wp4_goldens_fail(iw_check_ctx* ctx, const char* text)
{
	ctx->checks++;
	iw_test_fail(ctx, text, __FILE__, __LINE__);
}

/* Fails a golden key that could not be checked. The key counts as reached, and the failure names it. */
static void wp4_goldens_fail_key(iw_check_ctx* ctx, const char* key, const char* reason)
{
	char text[256];

	wp4_goldens_note(key);
	(void)snprintf(text, sizeof text, "%s: %s", key, reason);
	wp4_goldens_fail(ctx, text);
}

/* A fixture that cannot be loaded fails once. Its keys are not reached, so the coverage case names them. */
static void wp4_goldens_no_fixture(iw_check_ctx* ctx, const char* name)
{
	char text[128];

	(void)snprintf(text, sizeof text, "fixture %s cannot be loaded from the golden folder", name);
	wp4_goldens_fail(ctx, text);
}

/* ---- Checks against the golden lines ------------------------------------------------------------------------- */

/* Whether a page holds every byte its canonical stream reads: a known format, a bitmap, a palette where the format has
   one, and rows inside the bitmap. A page that does not fails its check instead of faulting in the hash. */
static bool wp4_goldens_readable(const iw_page* page)
{
	uint32_t storage = 0;

	if ((uint32_t)page->format >= IW_PF_COUNT || page->bits == NULL) return false;
	if (page->width <= 0 || page->height <= 0) return false;
	if (iw_palette_entries(page->format) != 0 && page->palette == NULL) return false;
	if (!iw_storage_width(page->format, page->width, &storage) || page->stride < storage) return false;
	return page->bits_len >= (size_t)page->stride * (size_t)page->height;
}

/* A page result for key: the call's status first, then the page it returned, checked against the golden page line. */
static void wp4_goldens_check_page(iw_check_ctx* ctx, const char* key, iw_status status, const iw_page* page)
{
	char reason[64];

	if (status != IW_OK)
	{
		(void)snprintf(reason, sizeof reason, "the call returned status %s", iw_status_name(status));
		wp4_goldens_fail_key(ctx, key, reason);
	}
	else if (page == NULL || !wp4_goldens_readable(page))
	{
		wp4_goldens_fail_key(ctx, key, "the result is not a complete page");
	}
	else
	{
		wp4_goldens_note(key);
		wp4_check_page(ctx, key, page);
	}
}

static void wp4_goldens_check_hash(iw_check_ctx* ctx, const char* key, uint64_t hash)
{
	wp4_goldens_note(key);
	wp4_check_hash(ctx, key, hash);
}

/* A values line for key, compared item by item. wp4_check_values reports only the counts, so this reports the count, or
   the first item that differs. */
static void wp4_goldens_check_values(iw_check_ctx* ctx, const char* key, const int32_t* values, uint32_t count)
{
	wp4_golden_entry golden;
	char reason[128];
	uint32_t i;

	if (!wp4_golden_lookup(key, &golden) || golden.kind != WP4_GOLDEN_VALUES)
	{
		wp4_goldens_fail_key(ctx, key, "the golden line is missing or is not a values line");
		return;
	}
	if (golden.count != count)
	{
		(void)snprintf(reason, sizeof reason, "%" PRIu32 " values, golden has %" PRIu32, count, golden.count);
		wp4_goldens_fail_key(ctx, key, reason);
		return;
	}
	for (i = 0; i < count; ++i)
	{
		if (values[i] != golden.values[i])
		{
			(void)snprintf(reason, sizeof reason, "value %" PRIu32 " is %" PRId32 ", golden %" PRId32, i, values[i],
			               golden.values[i]);
			wp4_goldens_fail_key(ctx, key, reason);
			return;
		}
	}
	wp4_goldens_note(key);
	ctx->checks++;
}

/* ---- Fixtures and presets ------------------------------------------------------------------------------------ */

/* A fixture's page as the goldens rendered it. The legacy's CreatePage gives every page a white background, which the
   fixture layout does not store. */
static bool wp4_goldens_fixture(const char* name, iw_arena* arena, iw_page* page)
{
	iw_error error;

	if (!wp4_fixture_load(name, arena, page, &error)) return false;
	page->background = 0xFFFFFFFFu;
	return true;
}

/* A fixture as the only page of a new image. The page's storage stays in arena, which the caller keeps until the image
   is freed. */
static bool wp4_goldens_fixture_image(const char* name, iw_arena* arena, iw_image* image)
{
	iw_page page;

	if (!wp4_goldens_fixture(name, arena, &page)) return false;
	iw_image_init(image);
	if (iw_image_append_page(image, &page) == IW_OK) return true;
	iw_image_free(image);
	return false;
}

/* An edit preset of the golden cases: every field it does not name stays zero. */
static iw_edits wp4_goldens_preset(const char* name)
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
	if (strcmp(name, "P1") == 0)
	{
		edits = colour;
	}
	else if (strcmp(name, "P2") == 0)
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

/* ---- The DIB a draw lands in --------------------------------------------------------------------------------- */

static void wp4_goldens_dib_free(wp4_goldens_dib* dib)
{
	if (dib->dc != NULL && dib->previous != NULL) (void)SelectObject(dib->dc, dib->previous);
	if (dib->bitmap != NULL) (void)DeleteObject(dib->bitmap);
	if (dib->dc != NULL) (void)DeleteDC(dib->dc);
	memset(dib, 0, sizeof *dib);
}

/* The DIB is cleared to 0x00FFFFFF before the draw, as the goldens' TargetDib is cleared. */
static bool wp4_goldens_dib_make(wp4_goldens_dib* dib, int32_t width, int32_t height)
{
	BITMAPINFO info;
	void* bits = NULL;
	size_t i;

	memset(dib, 0, sizeof *dib);
	memset(&info, 0, sizeof info);
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = width;
	info.bmiHeader.biHeight = -height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	dib->dc = CreateCompatibleDC(NULL);
	if (dib->dc != NULL) dib->bitmap = CreateDIBSection(dib->dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	if (dib->bitmap == NULL || bits == NULL)
	{
		wp4_goldens_dib_free(dib);
		return false;
	}
	dib->pixels = (uint32_t*)bits;
	dib->previous = SelectObject(dib->dc, dib->bitmap);
	for (i = 0; i < (size_t)width * (size_t)height; ++i) dib->pixels[i] = 0x00FFFFFFu;
	return true;
}

/* ---- scale/<fixture>/<filter>/<w>x<h> ------------------------------------------------------------------------ */

/* Filter 0 is the optimised Scale. Filter k is the kernel k - 1 of the legacy's list, and iw_scale_page numbers its
   kernels from 1 in the same way, so the golden's filter goes in unchanged. */
/* scale/c555/0/60x45 is not compared as a whole page. The legacy leaves rows 11 and 33 of this opaque output unwritten, and
   CreatePage zeroes only alpha pages, so the page hash in imaging.golden holds allocator residue there. The row case
   GoldenScaleC555Rows compares every other row against its full stream instead. */
#define WP4_GOLDENS_RESIDUE_KEY "scale/c555/0/60x45"

static void wp4_goldens_scale(iw_check_ctx* ctx, int32_t width, int32_t height)
{
	iw_arena arena;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_scale_draw_fixtures); ++f)
	{
		const iw_arena_mark fixture_mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_scale_draw_fixtures[f];
		iw_page source;

		if (!wp4_goldens_fixture(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			int32_t filter;

			for (filter = 0; filter < IW_FILTER_COUNT; ++filter)
			{
				const iw_arena_mark mark = iw_arena_save(&arena);
				iw_page out = {0};
				iw_error error;
				char key[WP4_GOLDENS_KEY_CAP];
				const iw_status status = iw_scale_page(&source, width, height, filter, &arena, &out,
				                                       wp4_goldens_no_progress, &error);

				(void)snprintf(key, sizeof key, "scale/%s/%" PRId32 "/%" PRId32 "x%" PRId32, name, filter, width,
				               height);
				if (strcmp(key, WP4_GOLDENS_RESIDUE_KEY) == 0)
				{
					wp4_goldens_note(key);
				}
				else
				{
					wp4_goldens_check_page(ctx, key, status, &out);
				}
				iw_arena_restore(&arena, mark);
			}
		}
		iw_arena_restore(&arena, fixture_mark);
	}
	iw_arena_free(&arena);
}

static void wp4_goldens_scale_at_60x45(iw_check_ctx* ctx)
{
	wp4_goldens_scale(ctx, 60, 45);
}

static void wp4_goldens_scale_at_144x108(iw_check_ctx* ctx)
{
	wp4_goldens_scale(ctx, 144, 108);
}

/* ---- thumb/<fixture>/<w>x<h>/<hq> ---------------------------------------------------------------------------- */

/* A box's thumbnails of every fixture at quality 0 and 1: the plan, the slot it sizes, then the render. */
static void wp4_goldens_thumbnails(iw_check_ctx* ctx, int32_t box_width, int32_t box_height)
{
	iw_arena arena;
	iw_arena scratch;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_all_fixtures); ++f)
	{
		const iw_arena_mark fixture_mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_all_fixtures[f];
		iw_image source;

		if (!wp4_goldens_fixture_image(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			int32_t hq;

			for (hq = 0; hq < 2; ++hq)
			{
				const iw_arena_mark mark = iw_arena_save(&arena);
				const iw_thumb_request request = {box_width, box_height, hq != 0};
				iw_thumb_shape shape = {0};
				iw_slice_u8 slot = {NULL, 0};
				iw_page thumb = {0};
				iw_error error;
				char key[WP4_GOLDENS_KEY_CAP];
				iw_status status = iw_thumb_plan(&source, &request, &shape, &error);

				if (status == IW_OK)
				{
					slot = iw_arena_bytes(&arena, iw_palette_entries(shape.format) != 0
					                                  ? iw_thumb_palette_offset(&shape) +
					                                        iw_palette_entries(shape.format) * sizeof(uint32_t)
					                                  : (size_t)shape.stride * (size_t)shape.height);
					status = slot.p != NULL ? iw_thumb_render(&source, &request, &shape, slot, &scratch, &error)
					                        : IW_RESOURCE_LIMIT;
				}
				if (status == IW_OK) thumb = iw_thumb_page(&shape, slot);
				(void)snprintf(key, sizeof key, "thumb/%s/%" PRId32 "x%" PRId32 "/%d", name, box_width, box_height, hq);
				wp4_goldens_check_page(ctx, key, status, &thumb);
				iw_arena_restore(&arena, mark);
			}
			iw_image_free(&source);
		}
		iw_arena_restore(&arena, fixture_mark);
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

static void wp4_goldens_thumbnails_at_64x64(iw_check_ctx* ctx)
{
	wp4_goldens_thumbnails(ctx, 64, 64);
}

static void wp4_goldens_thumbnails_at_96x72(iw_check_ctx* ctx)
{
	wp4_goldens_thumbnails(ctx, 96, 72);
}

static void wp4_goldens_thumbnails_at_40x24(iw_check_ctx* ctx)
{
	wp4_goldens_thumbnails(ctx, 40, 24);
}

/* ---- preview/<fixture>/<w>x<h>/<hq> -------------------------------------------------------------------------- */

static void wp4_goldens_previews(iw_check_ctx* ctx)
{
	static const iw_size boxes[] = {{48, 36}, {120, 90}};
	iw_arena arena;
	iw_arena scratch;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_preview_edit_fixtures); ++f)
	{
		const iw_arena_mark fixture_mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_preview_edit_fixtures[f];
		iw_image source;

		if (!wp4_goldens_fixture_image(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			size_t b;

			for (b = 0; b < WP4_GOLDENS_COUNT(boxes); ++b)
			{
				int32_t hq;

				for (hq = 0; hq < 2; ++hq)
				{
					iw_image out;
					iw_error error;
					char key[WP4_GOLDENS_KEY_CAP];
					const iw_page* page = NULL;
					iw_status status;

					iw_image_init(&out);
					status = iw_create_preview(&source, boxes[b].cx, boxes[b].cy, hq != 0, &scratch, &out, &error);
					if (out.page_count != 0) page = &out.pages[0];
					(void)snprintf(key, sizeof key, "preview/%s/%" PRId32 "x%" PRId32 "/%d", name, boxes[b].cx,
					               boxes[b].cy, hq);
					wp4_goldens_check_page(ctx, key, status, page);
					iw_image_free(&out);
				}
			}
			iw_image_free(&source);
		}
		iw_arena_restore(&arena, fixture_mark);
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* ---- rot90, rot180, rot270, mirrorlr, mirrortb: <family>/<fixture> ------------------------------------------- */

/* quarter_turns of 1 to 3 rotates clockwise by that many quarter turns. 0 mirrors: left and right when left_right is
   set, else top and bottom. */
static void wp4_goldens_transform_family(iw_check_ctx* ctx, const char* family, int32_t quarter_turns, bool left_right)
{
	iw_arena arena;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_all_fixtures); ++f)
	{
		const iw_arena_mark fixture_mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_all_fixtures[f];
		iw_page source;

		if (!wp4_goldens_fixture(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			const iw_arena_mark mark = iw_arena_save(&arena);
			iw_page out = {0};
			char key[WP4_GOLDENS_KEY_CAP];
			const iw_status status = quarter_turns != 0 ? iw_rotate_page(&source, quarter_turns, &arena, &out)
			                                            : iw_mirror_page(&source, left_right, &arena, &out);

			(void)snprintf(key, sizeof key, "%s/%s", family, name);
			wp4_goldens_check_page(ctx, key, status, &out);
			iw_arena_restore(&arena, mark);
		}
		iw_arena_restore(&arena, fixture_mark);
	}
	iw_arena_free(&arena);
}

static void wp4_goldens_rotate90(iw_check_ctx* ctx)
{
	wp4_goldens_transform_family(ctx, "rot90", 1, false);
}

static void wp4_goldens_rotate180(iw_check_ctx* ctx)
{
	wp4_goldens_transform_family(ctx, "rot180", 2, false);
}

static void wp4_goldens_rotate270(iw_check_ctx* ctx)
{
	wp4_goldens_transform_family(ctx, "rot270", 3, false);
}

static void wp4_goldens_mirror_left_right(iw_check_ctx* ctx)
{
	wp4_goldens_transform_family(ctx, "mirrorlr", 0, true);
}

static void wp4_goldens_mirror_top_bottom(iw_check_ctx* ctx)
{
	wp4_goldens_transform_family(ctx, "mirrortb", 0, false);
}

/* ---- hist/<fixture> ------------------------------------------------------------------------------------------ */

static void wp4_goldens_histograms(iw_check_ctx* ctx)
{
	iw_arena arena;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_all_fixtures); ++f)
	{
		const iw_arena_mark mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_all_fixtures[f];
		iw_image source;

		if (!wp4_goldens_fixture_image(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			iw_histogram histogram;
			char key[WP4_GOLDENS_KEY_CAP];

			iw_image_histogram(&source, &histogram);
			(void)snprintf(key, sizeof key, "hist/%s", name);
			wp4_goldens_check_hash(ctx, key, wp4_hash_histogram(&histogram));
			iw_image_free(&source);
		}
		iw_arena_restore(&arena, mark);
	}
	iw_arena_free(&arena);
}

/* ---- edit/<fixture>/<preset> --------------------------------------------------------------------------------- */

static void wp4_goldens_edit_presets(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena scratch;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_preview_edit_fixtures); ++f)
	{
		const iw_arena_mark fixture_mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_preview_edit_fixtures[f];
		iw_image source;

		if (!wp4_goldens_fixture_image(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			size_t p;

			for (p = 0; p < WP4_GOLDENS_COUNT(wp4_goldens_presets); ++p)
			{
				const iw_arena_mark mark = iw_arena_save(&arena);
				const iw_edits edits = wp4_goldens_preset(wp4_goldens_presets[p]);
				iw_image out;
				iw_error error;
				char key[WP4_GOLDENS_KEY_CAP];
				const iw_page* page = NULL;
				iw_status status;

				iw_image_init(&out);
				status = iw_apply_edits(&source, &edits, &scratch, &out, &error);
				if (out.page_count != 0) page = &out.pages[0];
				(void)snprintf(key, sizeof key, "edit/%s/%s", name, wp4_goldens_presets[p]);
				wp4_goldens_check_page(ctx, key, status, page);
				iw_image_free(&out);
				iw_arena_restore(&arena, mark);
			}
			iw_image_free(&source);
		}
		iw_arena_restore(&arena, fixture_mark);
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* ---- cropbounds/<preset> on a 96x72 source ------------------------------------------------------------------- */

static void wp4_goldens_crop_bounds(iw_check_ctx* ctx)
{
	static const iw_size source = {96, 72};
	size_t p;

	for (p = 0; p < WP4_GOLDENS_COUNT(wp4_goldens_crop_presets); ++p)
	{
		const iw_edits edits = wp4_goldens_preset(wp4_goldens_crop_presets[p]);
		const RECT rc = iw_edit_crop_bounds(&edits, source);
		const int32_t values[4] = {rc.left, rc.top, rc.right, rc.bottom};
		char key[WP4_GOLDENS_KEY_CAP];

		(void)snprintf(key, sizeof key, "cropbounds/%s", wp4_goldens_crop_presets[p]);
		wp4_goldens_check_values(ctx, key, values, 4);
	}
}

/* ---- autocolour/<fixture> and autostraighten/<fixture> ------------------------------------------------------- */

static void wp4_goldens_auto_colour(iw_check_ctx* ctx)
{
	iw_arena arena;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_colour_fixtures); ++f)
	{
		const iw_arena_mark mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_colour_fixtures[f];
		iw_image source;

		if (!wp4_goldens_fixture_image(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			iw_edits edits;
			char key[WP4_GOLDENS_KEY_CAP];

			memset(&edits, 0, sizeof edits);
			iw_auto_colour(&source, &edits);
			{
				const int32_t values[9] = {edits.vibrance,   edits.darks,       edits.midtones,
				                           edits.lights,     edits.contrast,    edits.brightness,
				                           edits.saturation, edits.temperature, edits.tint};

				(void)snprintf(key, sizeof key, "autocolour/%s", name);
				wp4_goldens_check_values(ctx, key, values, 9);
			}
			iw_image_free(&source);
		}
		iw_arena_restore(&arena, mark);
	}
	iw_arena_free(&arena);
}

static void wp4_goldens_auto_straighten(iw_check_ctx* ctx)
{
	iw_arena arena;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_straighten_fixtures); ++f)
	{
		const iw_arena_mark mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_straighten_fixtures[f];
		iw_image source;

		if (!wp4_goldens_fixture_image(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			iw_edits edits;
			char key[WP4_GOLDENS_KEY_CAP];

			memset(&edits, 0, sizeof edits);
			iw_auto_straighten(&source, &edits);
			{
				const int32_t values[1] = {edits.straighten};

				(void)snprintf(key, sizeof key, "autostraighten/%s", name);
				wp4_goldens_check_values(ctx, key, values, 1);
			}
			iw_image_free(&source);
		}
		iw_arena_restore(&arena, mark);
	}
	iw_arena_free(&arena);
}

/* ---- fit/<source>/<x>,<y>,<w>,<h> ---------------------------------------------------------------------------- */

static void wp4_goldens_fit(iw_check_ctx* ctx)
{
	static const iw_size sources[] = {{96, 72}, {300, 500}, {7, 1000}, {640, 480}, {1, 1}};
	static const int32_t bounds[][4] = {{0, 0, 100, 80}, {10, 20, 40, 10}};
	size_t s;
	size_t b;

	for (s = 0; s < WP4_GOLDENS_COUNT(sources); ++s)
	{
		for (b = 0; b < WP4_GOLDENS_COUNT(bounds); ++b)
		{
			const int32_t x = bounds[b][0];
			const int32_t y = bounds[b][1];
			const int32_t w = bounds[b][2];
			const int32_t h = bounds[b][3];
			const RECT area = {x, y, x + w, y + h};
			const RECT fitted = iw_fit_centered(sources[s], area);
			const int32_t values[4] = {fitted.left, fitted.top, fitted.right - fitted.left, fitted.bottom - fitted.top};
			char key[WP4_GOLDENS_KEY_CAP];

			(void)snprintf(key, sizeof key, "fit/%" PRId32 "x%" PRId32 "/%" PRId32 ",%" PRId32 ",%" PRId32 ",%" PRId32,
			               sources[s].cx, sources[s].cy, x, y, w, h);
			wp4_goldens_check_values(ctx, key, values, 4);
		}
	}
}

/* ---- collage/<n>/<canvas> ------------------------------------------------------------------------------------ */

static void wp4_goldens_collage(iw_check_ctx* ctx, int32_t canvas_width, int32_t canvas_height)
{
	int32_t n;

	for (n = 1; n <= 24; ++n)
	{
		iw_size dims[24];
		RECT cells[24];
		int32_t values[4 * 24];
		const RECT bounds = {0, 0, canvas_width, canvas_height};
		size_t placed;
		size_t i;
		char key[WP4_GOLDENS_KEY_CAP];

		for (i = 0; i < (size_t)n; ++i)
		{
			dims[i].cx = 40 + ((int32_t)i * 37) % 91;
			dims[i].cy = 30 + ((int32_t)i * 53) % 71;
		}
		placed = iw_layout_collage(dims, (size_t)n, bounds, cells);
		for (i = 0; i < placed; ++i)
		{
			values[4 * i] = cells[i].left;
			values[4 * i + 1] = cells[i].top;
			values[4 * i + 2] = cells[i].right - cells[i].left;
			values[4 * i + 3] = cells[i].bottom - cells[i].top;
		}
		(void)snprintf(key, sizeof key, "collage/%" PRId32 "/%" PRId32 "x%" PRId32, n, canvas_width, canvas_height);
		wp4_goldens_check_values(ctx, key, values, (uint32_t)(4 * placed));
	}
}

static void wp4_goldens_collage_at_300x200(iw_check_ctx* ctx)
{
	wp4_goldens_collage(ctx, 300, 200);
}

static void wp4_goldens_collage_at_640x480(iw_check_ctx* ctx)
{
	wp4_goldens_collage(ctx, 640, 480);
}

/* ---- zoom/<mode>/<in>/<client>, in a 1024x768 window --------------------------------------------------------- */

static void wp4_goldens_zoom(iw_check_ctx* ctx)
{
	static const wp4_goldens_zoom_mode modes[] = {
		{"normal0", true, 0, IW_ZOOM_NORMAL},
		{"normal1", true, 1, IW_ZOOM_NORMAL},
		{"normal25", true, 25, IW_ZOOM_NORMAL},
		{"normal33", true, 33, IW_ZOOM_NORMAL},
		{"normal100", true, 100, IW_ZOOM_NORMAL},
		{"normal150", true, 150, IW_ZOOM_NORMAL},
		{"normal1000", true, 1000, IW_ZOOM_NORMAL},
		{"normal5000", true, 5000, IW_ZOOM_NORMAL},
		{"fit", false, 0, IW_ZOOM_FIT},
		{"fill", false, 0, IW_ZOOM_FILL},
		{"up", false, 0, IW_ZOOM_UP},
		{"down", false, 0, IW_ZOOM_DOWN},
	};
	static const iw_size ins[] = {{96, 72}, {1920, 1080}, {7, 1000}, {3, 3}};
	static const iw_size clients[] = {{640, 480}, {200, 100}};
	const iw_size window = {1024, 768};
	size_t m;
	size_t i;
	size_t c;

	for (m = 0; m < WP4_GOLDENS_COUNT(modes); ++m)
	{
		for (i = 0; i < WP4_GOLDENS_COUNT(ins); ++i)
		{
			for (c = 0; c < WP4_GOLDENS_COUNT(clients); ++c)
			{
				iw_zoom zoom;
				iw_size shown;
				int32_t values[6];
				char key[WP4_GOLDENS_KEY_CAP];

				iw_zoom_init(&zoom);
				if (modes[m].normal)
				{
					iw_zoom_set_percent(&zoom, modes[m].percent);
				}
				else
				{
					iw_zoom_set_mode(&zoom, modes[m].mode);
				}
				shown = iw_zoom_size(&zoom, ins[i], clients[c], window);
				values[0] = zoom.percent;
				values[1] = (int32_t)zoom.mode;
				values[2] = iw_zoom_scale(&zoom, ins[i], clients[c], window);
				values[3] = shown.cx;
				values[4] = shown.cy;
				values[5] = iw_zoom_percent_of(&zoom, ins[i], clients[c], window);
				(void)snprintf(key, sizeof key, "zoom/%s/%" PRId32 "x%" PRId32 "/%" PRId32 "x%" PRId32, modes[m].name,
				               ins[i].cx, ins[i].cy, clients[c].cx, clients[c].cy);
				wp4_goldens_check_values(ctx, key, values, 6);
			}
		}
	}
}

/* ---- draw/<fixture>/<w>x<h> ---------------------------------------------------------------------------------- */

static void wp4_goldens_draws(iw_check_ctx* ctx)
{
	static const iw_size sizes[] = {{96, 72}, {60, 45}, {144, 108}};
	iw_arena arena;
	size_t f;

	iw_arena_init_growable(&arena, 64u * 1024u);
	for (f = 0; f < WP4_GOLDENS_COUNT(wp4_goldens_scale_draw_fixtures); ++f)
	{
		const iw_arena_mark fixture_mark = iw_arena_save(&arena);
		const char* name = wp4_goldens_scale_draw_fixtures[f];
		iw_page source;

		if (!wp4_goldens_fixture(name, &arena, &source))
		{
			wp4_goldens_no_fixture(ctx, name);
		}
		else
		{
			size_t s;

			for (s = 0; s < WP4_GOLDENS_COUNT(sizes); ++s)
			{
				wp4_goldens_dib dib;
				char key[WP4_GOLDENS_KEY_CAP];

				(void)snprintf(key, sizeof key, "draw/%s/%" PRId32 "x%" PRId32, name, sizes[s].cx, sizes[s].cy);
				if (!wp4_goldens_dib_make(&dib, sizes[s].cx, sizes[s].cy))
				{
					wp4_goldens_fail_key(ctx, key, "the destination DIB cannot be created");
				}
				else
				{
					const RECT destination = {0, 0, sizes[s].cx, sizes[s].cy};
					uint64_t hash;

					iw_draw_page(dib.dc, &source, destination);
					hash = wp4_hash_dib(dib.pixels, sizes[s].cx, sizes[s].cy, (size_t)sizes[s].cx);
					wp4_goldens_check_hash(ctx, key, hash);
					wp4_goldens_dib_free(&dib);
				}
			}
		}
		iw_arena_restore(&arena, fixture_mark);
	}
	iw_arena_free(&arena);
}

/* ---- Coverage ------------------------------------------------------------------------------------------------ */

static bool wp4_goldens_read_golden_text(iw_arena* arena, iw_view_u8* text)
{
	char path[512];
	HANDLE file;
	LARGE_INTEGER size;
	iw_slice_u8 bytes = {NULL, 0};
	DWORD got = 0;
	bool loaded = false;

	(void)snprintf(path, sizeof path, "%s/imaging.golden", IW2X_GOLDEN_DIR);
	file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;
	if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= WP4_GOLDENS_TEXT_CAP)
	{
		bytes = iw_arena_bytes(arena, (size_t)size.QuadPart);
		loaded = bytes.p != NULL && ReadFile(file, bytes.p, (DWORD)size.QuadPart, &got, NULL) &&
		         got == (DWORD)size.QuadPart;
	}
	CloseHandle(file);
	if (loaded)
	{
		text->p = bytes.p;
		text->len = bytes.len;
	}
	return loaded;
}

/* The key at the start of a golden line, copied into key. False for a comment or a blank line. */
static bool wp4_goldens_line_key(const uint8_t* line, size_t len, char* key, size_t cap)
{
	size_t n = 0;

	if (len == 0 || line[0] == '#') return false;
	while (n < len && line[n] != ' ' && line[n] != '\r') ++n;
	(void)snprintf(key, cap, "%.*s", (int)n, (const char*)line);
	return true;
}

static void wp4_goldens_check_reached(iw_check_ctx* ctx, const char* key)
{
	char text[WP4_GOLDENS_KEY_CAP + 64];

	if (wp4_goldens_was_reached(key))
	{
		ctx->checks++;
		return;
	}
	(void)snprintf(text, sizeof text, "%s: golden line not reached by any case", key);
	wp4_goldens_fail(ctx, text);
}

/* Reads the golden keys from the file itself, so a line added to imaging.golden without a case fails here. */
static void wp4_goldens_every_line_is_checked(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_view_u8 text = {NULL, 0};
	size_t start = 0;

	iw_arena_init_growable(&arena, 64u * 1024u);
	if (!wp4_goldens_read_golden_text(&arena, &text))
	{
		wp4_goldens_fail(ctx, "imaging.golden cannot be read from the golden folder");
	}
	while (start < text.len)
	{
		size_t end = start;
		char key[WP4_GOLDENS_KEY_CAP];

		while (end < text.len && text.p[end] != '\n') ++end;
		if (wp4_goldens_line_key(text.p + start, end - start, key, sizeof key)) wp4_goldens_check_reached(ctx, key);
		start = end + 1;
	}
	iw_arena_free(&arena);
}

/* EveryGoldenLineIsChecked must stay last: it checks the keys the cases above reached. */
/* The two rows the legacy leaves unwritten (top-down rows 11 and 33 of the residue key). */
#define WP4_GOLDENS_UNWRITTEN_A 11
#define WP4_GOLDENS_UNWRITTEN_B 33

static bool wp4_goldens_unwritten_row(int32_t y)
{
	return y == WP4_GOLDENS_UNWRITTEN_A || y == WP4_GOLDENS_UNWRITTEN_B;
}

static uint32_t wp4_goldens_u32_at(iw_view_u8 bytes, size_t at)
{
	return (uint32_t)iw_view_u8_at(bytes, at) | ((uint32_t)iw_view_u8_at(bytes, at + 1) << 8) |
	       ((uint32_t)iw_view_u8_at(bytes, at + 2) << 16) | ((uint32_t)iw_view_u8_at(bytes, at + 3) << 24);
}

/* The residue key, row by row. The golden's full stream is the canonical page: format, width, height and palette count as
   u32, then the rows bottom first. Every row the legacy wrote is compared byte for byte. Rows 11 and 33 are not, because the
   legacy left them unwritten and their golden bytes are allocator residue. The port must fill them deterministically:
   a clean run and a run into a block of 0xCD must agree, and the fill is zero, as iw_page_alloc leaves it. */
static void wp4_goldens_scale_c555_rows(iw_check_ctx* ctx)
{
	const char* const key = WP4_GOLDENS_RESIDUE_KEY;
	iw_arena source_arena;
	iw_arena clean_arena;
	iw_arena dirty_arena;
	iw_page source;
	iw_page clean;
	iw_page dirty;
	iw_error error;
	iw_view_u8 golden;
	iw_slice_u8 block;
	iw_status clean_status;
	iw_status dirty_status;
	char path[512];
	char text[256];
	size_t row_bytes;
	int32_t y;

	iw_arena_init_growable(&source_arena, 64u * 1024u);
	iw_arena_init_growable(&clean_arena, 64u * 1024u);
	if (!wp4_goldens_fixture("c555", &source_arena, &source))
	{
		wp4_goldens_no_fixture(ctx, "c555");
		iw_arena_free(&clean_arena);
		iw_arena_free(&source_arena);
		return;
	}
	block = iw_arena_bytes(&source_arena, 256u * 1024u);
	IW_TEST_CHECK(ctx, block.p != NULL);
	if (block.p == NULL)
	{
		iw_arena_free(&clean_arena);
		iw_arena_free(&source_arena);
		return;
	}
	iw_slice_u8_fill(block, 0xCDu);
	iw_arena_init(&dirty_arena, block);

	clean_status = iw_scale_page(&source, 60, 45, 0, &clean_arena, &clean, wp4_goldens_no_progress, &error);
	dirty_status = iw_scale_page(&source, 60, 45, 0, &dirty_arena, &dirty, wp4_goldens_no_progress, &error);
	IW_TEST_CHECK(ctx, clean_status == IW_OK && dirty_status == IW_OK);
	if (clean_status == IW_OK && dirty_status == IW_OK)
	{
		wp4_goldens_note(key);
		row_bytes = (size_t)clean.width * 3u;
		(void)snprintf(path, sizeof path, "%s/full/scale_c555_0_60x45.bin", IW2X_GOLDEN_DIR);
		if (!wp4_read_file(path, &source_arena, &golden, &error))
		{
			(void)snprintf(text, sizeof text, "%s: cannot read %s", key, path);
			wp4_goldens_fail(ctx, text);
		}
		else
		{
			if (golden.len != 16u + row_bytes * (size_t)clean.height ||
			    wp4_goldens_u32_at(golden, 0) != (uint32_t)IW_PF_24 ||
			    wp4_goldens_u32_at(golden, 4) != (uint32_t)clean.width ||
			    wp4_goldens_u32_at(golden, 8) != (uint32_t)clean.height || wp4_goldens_u32_at(golden, 12) != 0u)
			{
				(void)snprintf(text, sizeof text, "%s: the full stream is not a 60x45 24-bit page", key);
				wp4_goldens_fail(ctx, text);
			}
			else
			{
				ctx->checks++;
				for (y = 0; y < clean.height; ++y)
				{
					const size_t offset = 16u + row_bytes * (size_t)(clean.height - 1 - y);

					if (wp4_goldens_unwritten_row(y)) continue;
					if (memcmp(iw_page_row(&clean, y), golden.p + offset, row_bytes) != 0)
					{
						(void)snprintf(text, sizeof text, "%s: row %d differs from the legacy full stream", key,
						               (int)y);
						wp4_goldens_fail(ctx, text);
					}
					else
					{
						ctx->checks++;
					}
				}
				for (y = 0; y < clean.height; ++y)
				{
					const uint8_t* first;
					const uint8_t* again;
					size_t i;
					bool zero = true;

					if (!wp4_goldens_unwritten_row(y)) continue;
					first = iw_page_row(&clean, y);
					again = iw_page_row(&dirty, y);
					for (i = 0; i < row_bytes; ++i)
					{
						if (first[i] != 0) zero = false;
					}
					if (memcmp(first, again, row_bytes) != 0)
					{
						(void)snprintf(text, sizeof text, "%s: unwritten row %d differs between two runs", key, (int)y);
						wp4_goldens_fail(ctx, text);
					}
					else
					{
						ctx->checks++;
					}
					if (!zero)
					{
						(void)snprintf(text, sizeof text, "%s: unwritten row %d is not the zero fill", key, (int)y);
						wp4_goldens_fail(ctx, text);
					}
					else
					{
						ctx->checks++;
					}
				}
			}
		}
	}
	iw_arena_free(&clean_arena);
	iw_arena_free(&source_arena);
}

static const iw_test_case iw2x_wp4_goldens_cases[] = {
	{"GoldenScaleAt60x45", wp4_goldens_scale_at_60x45},
	{"GoldenScaleC555Rows", wp4_goldens_scale_c555_rows},
	{"GoldenScaleAt144x108", wp4_goldens_scale_at_144x108},
	{"GoldenThumbnailsAt64x64", wp4_goldens_thumbnails_at_64x64},
	{"GoldenThumbnailsAt96x72", wp4_goldens_thumbnails_at_96x72},
	{"GoldenThumbnailsAt40x24", wp4_goldens_thumbnails_at_40x24},
	{"GoldenPreviews", wp4_goldens_previews},
	{"GoldenRotate90", wp4_goldens_rotate90},
	{"GoldenRotate180", wp4_goldens_rotate180},
	{"GoldenRotate270", wp4_goldens_rotate270},
	{"GoldenMirrorLeftRight", wp4_goldens_mirror_left_right},
	{"GoldenMirrorTopBottom", wp4_goldens_mirror_top_bottom},
	{"GoldenHistograms", wp4_goldens_histograms},
	{"GoldenEditPresets", wp4_goldens_edit_presets},
	{"GoldenCropBounds", wp4_goldens_crop_bounds},
	{"GoldenAutoColour", wp4_goldens_auto_colour},
	{"GoldenAutoStraighten", wp4_goldens_auto_straighten},
	{"GoldenFit", wp4_goldens_fit},
	{"GoldenCollageAt300x200", wp4_goldens_collage_at_300x200},
	{"GoldenCollageAt640x480", wp4_goldens_collage_at_640x480},
	{"GoldenZoom", wp4_goldens_zoom},
	{"GoldenDraws", wp4_goldens_draws},
	{"EveryGoldenLineIsChecked", wp4_goldens_every_line_is_checked},
};

const iw_test_suite iw2x_wp4_goldens = IW_TEST_SUITE("goldens", iw2x_wp4_goldens_cases);
