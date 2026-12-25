/* WP5 codec checks: the loader table and the Save As filter, each format's encode and decode through libfiles, the
   quantised GIF, and the lossless JPEG transforms. Pixels are compared as BGRA32 words, the form the golden files use. The
   byte-level goldens are checked by the golden cases of the harness (tests\golden\iw2x). */

#include "iw_codec.h"
#include "iw_test.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

/* An image of one 32-bit alpha page. Every byte of a word varies with x and y, so a lost byte shows in the comparison. */
static iw_status wp5_codec_image(iw_image* image, int32_t width, int32_t height, uint32_t seed)
{
	iw_page page;
	uint32_t* line;
	int32_t x, y;
	iw_status status;

	iw_image_init(image);
	status = iw_page_alloc(&image->arena, IW_PF_32_ALPHA, 0, 0, width, height, &page);
	if (status != IW_OK) return status;
	line = iw_arena_alloc(&image->arena, (size_t)width * sizeof(uint32_t), 4);
	if (line == NULL) return IW_RESOURCE_LIMIT;
	for (y = 0; y < height; ++y)
	{
		for (x = 0; x < width; ++x)
		{
			line[x] = iw_word((uint32_t)(x * 37 + y * 3 + (int32_t)seed), (uint32_t)(y * 53 + x + (int32_t)seed),
			                  (uint32_t)((x ^ y) * 11 + (int32_t)seed), 160u + (uint32_t)((x * 5 + y) % 96));
		}
		iw_page_set_line(&page, y, 0, width, line);
	}
	image->width = width;
	image->height = height;
	image->original_width = width;
	image->original_height = height;
	image->x_pels_per_meter = 2834;
	image->y_pels_per_meter = 2834;
	return iw_image_append_page(image, &page);
}

static iw_codec_settings wp5_codec_settings(void)
{
	iw_codec_settings settings;

	memset(&settings, 0, sizeof settings);
	settings.quality = 75;
	return settings;
}

static iw_progress wp5_codec_progress(void)
{
	iw_progress progress;

	memset(&progress, 0, sizeof progress);
	return progress;
}

/* Encodes image as the format the extension names, into a block of its own, and decodes it again. decoded is initialised
   on every path, so the caller frees it even when the round trip fails. */
static iw_status wp5_codec_round_trip(const iw_image* source, const wchar_t* extension, iw_image* decoded,
                                      iw_arena* scratch, iw_error* error)
{
	const iw_loader* loader = iw_loader_find(iw_wstring_make(extension, wcslen(extension)));
	iw_codec_settings settings = wp5_codec_settings();
	iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
	iw_arena encoded;
	iw_status status;

	iw_image_init(decoded);
	if (loader == NULL) return IW_UNSUPPORTED;
	iw_arena_init_growable(&encoded, (size_t)1 << 16);
	status = iw_encode_image(source, loader, &settings, &encoded, &bytes, wp5_codec_progress(), error);
	if (status == IW_OK)
	{
		status = iw_load_bytes(bytes, iw_wstring_make(extension, wcslen(extension)), scratch, wp5_codec_progress(),
		                       decoded, error);
	}
	iw_arena_free(&encoded);
	return status;
}

/* The first page's pixels as BGRA32 words, top-down, in arena. False when they cannot be read. */
static bool wp5_codec_pixels(const iw_image* image, iw_arena* arena, uint32_t** pixels)
{
	iw_error error;

	memset(&error, 0, sizeof error);
	return image->page_count != 0 && iw_lf_page_bgra(&image->pages[0], arena, pixels, &error) == IW_OK;
}

/* The source's own words for row y, as iw_page_get_line gives them. */
static void wp5_codec_source_row(const iw_image* source, int32_t y, uint32_t* row)
{
	iw_page_get_line(&source->pages[0], y, 0, source->pages[0].width, row);
}

static bool wp5_codec_contains(iw_wstring text, const wchar_t* needle)
{
	const size_t n = wcslen(needle);
	size_t i, k;

	for (i = 0; i + n <= text.len; ++i)
	{
		for (k = 0; k < n && text.p[i + k] == needle[k]; ++k)
		{
		}
		if (k == n) return true;
	}
	return false;
}

/* The loader table finds a format by key, extension and signature, as ImageLoaders::Find and the signatures do. */
static void wp5_codec_loader_table(iw_check_ctx* ctx)
{
	size_t count = 0;
	iw_arena arena;
	iw_wstring filter = iw_wstring_make(NULL, 0);
	uint32_t default_index = 0;

	IW_TEST_CHECK(ctx, iw_loaders(&count) != NULL && count > 0);
	IW_TEST_CHECK(ctx, iw_loader_find(IW_WSTR("jpg")) != NULL);
	IW_TEST_CHECK(ctx, iw_loader_find(IW_WSTR("jpg")) == iw_loader_for_signature(0xD8FFu));
	IW_TEST_CHECK(ctx, iw_loader_for_signature(0x4D42u) == iw_loader_find(IW_WSTR("bmp")));
	IW_TEST_CHECK(ctx, iw_loader_find(IW_WSTR("no-such-format")) == NULL);
	iw_arena_init_growable(&arena, 4096);
	IW_TEST_CHECK(ctx, iw_loader_save_filter(&arena, &filter, &default_index) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_codec_contains(filter, L"*.jpg"));
	IW_TEST_CHECK(ctx, wp5_codec_contains(filter, L"*.png"));
	IW_TEST_CHECK(ctx, wp5_codec_contains(filter, L"*.gif"));
	iw_arena_free(&arena);
}

/* PNG keeps every byte of straight alpha: the decoded words are the source's, exactly. */
static void wp5_codec_png_round_trip_is_exact(iw_check_ctx* ctx)
{
	iw_image source, decoded;
	iw_arena scratch, pixels_arena;
	iw_error error;
	uint32_t* pixels = NULL;
	uint32_t row[9];
	int32_t y;
	bool same = true;

	memset(&error, 0, sizeof error);
	IW_TEST_CHECK(ctx, wp5_codec_image(&source, 9, 5, 7) == IW_OK);
	iw_arena_init_growable(&scratch, 1 << 16);
	iw_arena_init_growable(&pixels_arena, 1 << 16);
	IW_TEST_CHECK(ctx, wp5_codec_round_trip(&source, L"png", &decoded, &scratch, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_codec_pixels(&decoded, &pixels_arena, &pixels));
	if (pixels != NULL)
	{
		for (y = 0; y < 5; ++y)
		{
			wp5_codec_source_row(&source, y, row);
			if (memcmp(row, pixels + (size_t)y * 9, sizeof row) != 0) same = false;
		}
		IW_TEST_CHECK(ctx, same);
	}
	IW_TEST_CHECK(ctx, decoded.width == 9 && decoded.height == 5);
	iw_image_free(&decoded);
	iw_image_free(&source);
	iw_arena_free(&scratch);
	iw_arena_free(&pixels_arena);
}

/* BMP and TIFF keep the colour exactly; the colour is compared without alpha, as a 24-bit BMP does not carry it. */
static void wp5_codec_bmp_and_tiff_keep_colour(iw_check_ctx* ctx)
{
	static const wchar_t* const extensions[] = {L"bmp", L"tif"};
	size_t e;

	for (e = 0; e < sizeof extensions / sizeof extensions[0]; ++e)
	{
		iw_image source, decoded;
		iw_arena scratch, pixels_arena;
		iw_error error;
		uint32_t* pixels = NULL;
		uint32_t row[7];
		int32_t y, x;
		bool same = true;

		memset(&error, 0, sizeof error);
		IW_TEST_CHECK(ctx, wp5_codec_image(&source, 7, 4, 3) == IW_OK);
		iw_arena_init_growable(&scratch, 1 << 16);
		iw_arena_init_growable(&pixels_arena, 1 << 16);
		IW_TEST_CHECK(ctx, wp5_codec_round_trip(&source, extensions[e], &decoded, &scratch, &error) == IW_OK);
		IW_TEST_CHECK(ctx, wp5_codec_pixels(&decoded, &pixels_arena, &pixels));
		if (pixels != NULL)
		{
			for (y = 0; y < 4; ++y)
			{
				wp5_codec_source_row(&source, y, row);
				for (x = 0; x < 7; ++x)
					if ((row[x] & 0x00FFFFFFu) != (pixels[(size_t)y * 7 + x] & 0x00FFFFFFu)) same = false;
			}
			IW_TEST_CHECK(ctx, same);
		}
		iw_image_free(&decoded);
		iw_image_free(&source);
		iw_arena_free(&scratch);
		iw_arena_free(&pixels_arena);
	}
}

/* A GIF of an indexed picture keeps each index's colour: every decoded pixel is its palette entry, opaque. */
static void wp5_codec_gif_keeps_the_palette(iw_check_ctx* ctx)
{
	iw_image source, decoded;
	iw_page page;
	iw_arena scratch, pixels_arena, encoded;
	iw_error error;
	uint32_t* pixels = NULL;
	int32_t x, y;
	bool same = true;

	memset(&error, 0, sizeof error);
	iw_image_init(&source);
	IW_TEST_CHECK(ctx, iw_page_alloc(&source.arena, IW_PF_PALETTE8, 0, 0, 4, 4, &page) == IW_OK);
	for (x = 0; x < 16; ++x)
		page.palette[x] = iw_word((uint32_t)x * 15u, 255u - (uint32_t)x * 15u, (uint32_t)x * 3u, 0xFFu);
	for (y = 0; y < 4; ++y)
		for (x = 0; x < 4; ++x) iw_page_row(&page, y)[x] = (uint8_t)((x + y * 3) % 16);
	IW_TEST_CHECK(ctx, iw_image_append_page(&source, &page) == IW_OK);
	source.width = 4;
	source.height = 4;
	source.original_width = 4;
	source.original_height = 4;

	iw_arena_init_growable(&scratch, 1 << 16);
	iw_arena_init_growable(&pixels_arena, 1 << 16);
	iw_arena_init_growable(&encoded, 1 << 16);
	{
		const iw_loader* loader = iw_loader_find(IW_WSTR("gif"));
		iw_codec_settings settings = wp5_codec_settings();
		iw_view_u8 bytes = iw_view_u8_make(NULL, 0);

		IW_TEST_CHECK(ctx, loader != NULL);
		IW_TEST_CHECK(ctx, loader != NULL && iw_encode_image(&source, loader, &settings, &encoded, &bytes,
		                                                     wp5_codec_progress(), &error) == IW_OK);
		if (loader != NULL && bytes.len != 0)
		{
			iw_image_init(&decoded);
			IW_TEST_CHECK(ctx, iw_load_bytes(bytes, IW_WSTR("gif"), &scratch, wp5_codec_progress(), &decoded, &error) ==
			                       IW_OK);
			IW_TEST_CHECK(ctx, wp5_codec_pixels(&decoded, &pixels_arena, &pixels));
			if (pixels != NULL)
			{
				for (y = 0; y < 4; ++y)
					for (x = 0; x < 4; ++x)
						if (pixels[(size_t)y * 4 + x] != page.palette[(x + y * 3) % 16]) same = false;
				IW_TEST_CHECK(ctx, same);
			}
			iw_image_free(&decoded);
		}
	}
	iw_image_free(&source);
	iw_arena_free(&scratch);
	iw_arena_free(&pixels_arena);
	iw_arena_free(&encoded);
}

/* A picture that is not indexed goes through the Wu quantiser: its GIF is opaque everywhere and close to the source. */
static void wp5_codec_gif_quantises_a_colour_picture(iw_check_ctx* ctx)
{
	iw_image source, decoded;
	iw_arena scratch, pixels_arena, encoded;
	iw_error error;
	uint32_t* pixels = NULL;
	const iw_loader* loader = iw_loader_find(IW_WSTR("gif"));
	iw_codec_settings settings = wp5_codec_settings();
	iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
	size_t i;
	bool opaque = true;

	memset(&error, 0, sizeof error);
	IW_TEST_CHECK(ctx, wp5_codec_image(&source, 16, 12, 5) == IW_OK);
	iw_arena_init_growable(&scratch, 1 << 16);
	iw_arena_init_growable(&pixels_arena, 1 << 16);
	iw_arena_init_growable(&encoded, 1 << 16);
	IW_TEST_CHECK(ctx, loader != NULL && iw_encode_image(&source, loader, &settings, &encoded, &bytes,
	                                                     wp5_codec_progress(), &error) == IW_OK);
	if (loader != NULL && bytes.len != 0)
	{
		iw_image_init(&decoded);
		IW_TEST_CHECK(ctx,
		              iw_load_bytes(bytes, IW_WSTR("gif"), &scratch, wp5_codec_progress(), &decoded, &error) == IW_OK);
		IW_TEST_CHECK(ctx, wp5_codec_pixels(&decoded, &pixels_arena, &pixels));
		if (pixels != NULL)
		{
			for (i = 0; i < 16u * 12u; ++i)
				if (iw_b3(pixels[i]) != 0xFF) opaque = false;
			IW_TEST_CHECK(ctx, opaque);
		}
		iw_image_free(&decoded);
	}
	iw_image_free(&source);
	iw_arena_free(&scratch);
	iw_arena_free(&pixels_arena);
	iw_arena_free(&encoded);
}

/* Replaces the picture with a smooth gradient, which a lossy codec reproduces closely. */
static void wp5_codec_smooth(iw_image* image)
{
	iw_page* page = &image->pages[0];
	uint32_t line[32];
	int32_t x, y;

	for (y = 0; y < page->height; ++y)
	{
		for (x = 0; x < page->width; ++x)
			line[x] = iw_word((uint32_t)x * 7u, (uint32_t)y * 9u, (uint32_t)(x + y) * 4u, 255u);
		iw_page_set_line(page, y, 0, page->width, line);
	}
}

/* JPEG at quality 75 stays close to the source: the mean error over the colour bytes is small on a smooth picture. */
static void wp5_codec_jpeg_stays_close(iw_check_ctx* ctx)
{
	iw_image source, decoded;
	iw_arena scratch, pixels_arena;
	iw_error error;
	uint32_t* pixels = NULL;
	uint32_t row[32];
	int32_t x, y;
	uint64_t total = 0;

	memset(&error, 0, sizeof error);
	IW_TEST_CHECK(ctx, wp5_codec_image(&source, 32, 24, 3) == IW_OK);
	wp5_codec_smooth(&source);
	iw_arena_init_growable(&scratch, 1 << 16);
	iw_arena_init_growable(&pixels_arena, 1 << 16);
	IW_TEST_CHECK(ctx, wp5_codec_round_trip(&source, L"jpg", &decoded, &scratch, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_codec_pixels(&decoded, &pixels_arena, &pixels));
	if (pixels != NULL)
	{
		for (y = 0; y < 24; ++y)
		{
			wp5_codec_source_row(&source, y, row);
			for (x = 0; x < 32; ++x)
			{
				const uint32_t a = row[x], b = pixels[(size_t)y * 32 + x];
				total += (uint64_t)abs((int)iw_b0(a) - (int)iw_b0(b)) + (uint64_t)abs((int)iw_b1(a) - (int)iw_b1(b)) +
				         (uint64_t)abs((int)iw_b2(a) - (int)iw_b2(b));
			}
		}
		IW_TEST_CHECK(ctx, total < (uint64_t)32 * 24 * 3 * 12);
	}
	iw_image_free(&decoded);
	iw_image_free(&source);
	iw_arena_free(&scratch);
	iw_arena_free(&pixels_arena);
}

/* A static WebP takes exactly one frame, and says so in the legacy's words. */
static void wp5_codec_webp_takes_one_frame(iw_check_ctx* ctx)
{
	iw_image source;
	iw_page page;
	iw_arena encoded;
	iw_error error;
	iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
	const iw_loader* loader = iw_loader_find(IW_WSTR("webp"));
	iw_codec_settings settings = wp5_codec_settings();

	memset(&error, 0, sizeof error);
	IW_TEST_CHECK(ctx, wp5_codec_image(&source, 8, 8, 1) == IW_OK);
	IW_TEST_CHECK(ctx, iw_page_alloc(&source.arena, IW_PF_32_ALPHA, 0, 0, 8, 8, &page) == IW_OK);
	IW_TEST_CHECK(ctx, iw_image_append_page(&source, &page) == IW_OK);
	iw_arena_init_growable(&encoded, 1 << 16);
	IW_TEST_CHECK(ctx, loader != NULL && iw_encode_image(&source, loader, &settings, &encoded, &bytes,
	                                                     wp5_codec_progress(), &error) != IW_OK);
	IW_TEST_CHECK(ctx, strcmp(error.text, "Static WebP output requires exactly one image frame.") == 0);
	iw_image_free(&source);
	iw_arena_free(&encoded);
}

/* The copy path keeps the bytes: a JPEG with no turn and no option is not rewritten. */
static void wp5_codec_jpeg_plain_copy_is_unchanged(iw_check_ctx* ctx)
{
	iw_image source;
	iw_arena encoded, out_arena;
	iw_error error;
	iw_view_u8 bytes = iw_view_u8_make(NULL, 0), copy = iw_view_u8_make(NULL, 0);
	const iw_loader* loader = iw_loader_find(IW_WSTR("jpg"));
	iw_codec_settings settings = wp5_codec_settings();
	iw_jpeg_options options;

	memset(&error, 0, sizeof error);
	memset(&options, 0, sizeof options);
	IW_TEST_CHECK(ctx, wp5_codec_image(&source, 32, 16, 9) == IW_OK);
	iw_arena_init_growable(&encoded, 1 << 16);
	iw_arena_init_growable(&out_arena, 1 << 16);
	IW_TEST_CHECK(ctx, loader != NULL && iw_encode_image(&source, loader, &settings, &encoded, &bytes,
	                                                     wp5_codec_progress(), &error) == IW_OK);
	IW_TEST_CHECK(ctx,
	              iw_jpeg_transform_bytes(bytes, &options, &out_arena, wp5_codec_progress(), &copy, &error) == IW_OK);
	IW_TEST_CHECK(ctx, copy.len == bytes.len && (bytes.len == 0 || memcmp(copy.p, bytes.p, bytes.len) == 0));
	iw_image_free(&source);
	iw_arena_free(&encoded);
	iw_arena_free(&out_arena);
}

/* The lossless turns are exact: a right turn then a left turn gives back the same pixels, two mirrors give back the same
   pixels, and a right turn swaps the sides. The JPEG is 32 by 16, so its edge blocks are whole. */
static void wp5_codec_lossless_turns_are_exact(iw_check_ctx* ctx)
{
	iw_image source;
	iw_arena encoded, turns, scratch_a, scratch_b;
	iw_error error;
	iw_view_u8 jpeg = iw_view_u8_make(NULL, 0), turned = iw_view_u8_make(NULL, 0), back = iw_view_u8_make(NULL, 0);
	iw_view_u8 mirrored = iw_view_u8_make(NULL, 0), twice = iw_view_u8_make(NULL, 0);
	const iw_loader* loader = iw_loader_find(IW_WSTR("jpg"));
	iw_codec_settings settings = wp5_codec_settings();
	iw_jpeg_options options;
	iw_image original, after_turn, after_back;
	uint32_t *p0 = NULL, *p1 = NULL, *p2 = NULL;
	iw_arena pix_a, pix_b, pix_c;
	bool same;

	memset(&error, 0, sizeof error);
	memset(&options, 0, sizeof options);
	IW_TEST_CHECK(ctx, wp5_codec_image(&source, 32, 16, 4) == IW_OK);
	iw_arena_init_growable(&encoded, 1 << 16);
	iw_arena_init_growable(&turns, 1 << 16);
	iw_arena_init_growable(&scratch_a, 1 << 16);
	iw_arena_init_growable(&scratch_b, 1 << 16);
	iw_arena_init_growable(&pix_a, 1 << 16);
	iw_arena_init_growable(&pix_b, 1 << 16);
	iw_arena_init_growable(&pix_c, 1 << 16);
	IW_TEST_CHECK(ctx, loader != NULL && iw_encode_image(&source, loader, &settings, &encoded, &jpeg,
	                                                     wp5_codec_progress(), &error) == IW_OK);
	iw_image_init(&original);
	IW_TEST_CHECK(ctx,
	              iw_load_bytes(jpeg, IW_WSTR("jpg"), &scratch_a, wp5_codec_progress(), &original, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_codec_pixels(&original, &pix_a, &p0));

	options.turn = IW_JPEG_TURN_RIGHT;
	IW_TEST_CHECK(ctx, iw_jpeg_transform_bytes(jpeg, &options, &turns, wp5_codec_progress(), &turned, &error) == IW_OK);
	iw_image_init(&after_turn);
	IW_TEST_CHECK(ctx, iw_load_bytes(turned, IW_WSTR("jpg"), &scratch_b, wp5_codec_progress(), &after_turn, &error) ==
	                       IW_OK);
	IW_TEST_CHECK(ctx, after_turn.width == 16 && after_turn.height == 32);
	options.turn = IW_JPEG_TURN_LEFT;
	IW_TEST_CHECK(ctx, iw_jpeg_transform_bytes(turned, &options, &turns, wp5_codec_progress(), &back, &error) == IW_OK);
	iw_image_init(&after_back);
	IW_TEST_CHECK(ctx,
	              iw_load_bytes(back, IW_WSTR("jpg"), &scratch_b, wp5_codec_progress(), &after_back, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_codec_pixels(&after_back, &pix_b, &p1));
	same = p0 != NULL && p1 != NULL && memcmp(p0, p1, sizeof(uint32_t) * 32 * 16) == 0;
	IW_TEST_CHECK(ctx, same);

	options.turn = IW_JPEG_TURN_MIRROR_LR;
	IW_TEST_CHECK(ctx,
	              iw_jpeg_transform_bytes(jpeg, &options, &turns, wp5_codec_progress(), &mirrored, &error) == IW_OK);
	IW_TEST_CHECK(ctx,
	              iw_jpeg_transform_bytes(mirrored, &options, &turns, wp5_codec_progress(), &twice, &error) == IW_OK);
	iw_image_free(&after_back);
	iw_image_init(&after_back);
	IW_TEST_CHECK(ctx,
	              iw_load_bytes(twice, IW_WSTR("jpg"), &scratch_a, wp5_codec_progress(), &after_back, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_codec_pixels(&after_back, &pix_c, &p2));
	IW_TEST_CHECK(ctx, p0 != NULL && p2 != NULL && memcmp(p0, p2, sizeof(uint32_t) * 32 * 16) == 0);

	iw_image_free(&after_back);
	iw_image_free(&after_turn);
	iw_image_free(&original);
	iw_image_free(&source);
	iw_arena_free(&encoded);
	iw_arena_free(&turns);
	iw_arena_free(&scratch_a);
	iw_arena_free(&scratch_b);
	iw_arena_free(&pix_a);
	iw_arena_free(&pix_b);
	iw_arena_free(&pix_c);
}

/* An orientation of 6 turns a quarter clockwise: the decoded JPEG's sides swap, and bytes that are not a JPEG are refused. */
static void wp5_codec_orientation_and_bad_input(iw_check_ctx* ctx)
{
	iw_image source, turned;
	iw_arena encoded, out, scratch;
	iw_error error;
	iw_view_u8 jpeg = iw_view_u8_make(NULL, 0), oriented = iw_view_u8_make(NULL, 0);
	const iw_loader* loader = iw_loader_find(IW_WSTR("jpg"));
	iw_codec_settings settings = wp5_codec_settings();
	static const uint8_t junk[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
	iw_jpeg_options options;

	memset(&error, 0, sizeof error);
	memset(&options, 0, sizeof options);
	IW_TEST_CHECK(ctx, wp5_codec_image(&source, 32, 16, 6) == IW_OK);
	iw_arena_init_growable(&encoded, 1 << 16);
	iw_arena_init_growable(&out, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	IW_TEST_CHECK(ctx, loader != NULL && iw_encode_image(&source, loader, &settings, &encoded, &jpeg,
	                                                     wp5_codec_progress(), &error) == IW_OK);
	IW_TEST_CHECK(ctx,
	              iw_jpeg_orient_bytes(jpeg, 6, 2834, 2834, &out, &oriented, wp5_codec_progress(), &error) == IW_OK);
	iw_image_init(&turned);
	IW_TEST_CHECK(ctx,
	              iw_load_bytes(oriented, IW_WSTR("jpg"), &scratch, wp5_codec_progress(), &turned, &error) == IW_OK);
	IW_TEST_CHECK(ctx, turned.width == 16 && turned.height == 32);

	options.turn = IW_JPEG_TURN_RIGHT;
	IW_TEST_CHECK(ctx, iw_jpeg_transform_bytes(iw_view_u8_make(junk, sizeof junk), &options, &out, wp5_codec_progress(),
	                                           &oriented, &error) != IW_OK);
	IW_TEST_CHECK(ctx, error.text[0] != '\0');

	iw_image_free(&turned);
	iw_image_free(&source);
	iw_arena_free(&encoded);
	iw_arena_free(&out);
	iw_arena_free(&scratch);
}

/* An EXIF block whose first directory states orientation 6, a quarter turn clockwise. */
static const uint8_t wp5_codec_exif_turned[] = {
	'E', 'x', 'i', 'f', 0, 0, 'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0,
};

/* With auto-rotate off (ExifAutoRotate unchecked), a picture whose EXIF states orientation 6 is read as it is stored: its
   sides and orientation stay, and its file bytes are kept as they are. With it on, the JPEG is turned losslessly and the
   PNG by pixel. */
static void wp5_codec_auto_rotate_off_reads_the_picture_as_stored(iw_check_ctx* ctx)
{
	static const wchar_t* const types[] = {L"jpg", L"png"};
	const bool was = iw_codec_auto_rotate();
	iw_image source;
	iw_error error;
	size_t i;

	memset(&error, 0, sizeof error);
	IW_TEST_CHECK(ctx, wp5_codec_image(&source, 32, 16, 9) == IW_OK);
	source.metadata[IW_META_EXIF] = iw_view_u8_make(wp5_codec_exif_turned, sizeof wp5_codec_exif_turned);
	for (i = 0; i < sizeof types / sizeof types[0]; ++i)
	{
		const iw_wstring type = iw_wstring_make(types[i], wcslen(types[i]));
		const iw_loader* loader = iw_loader_find(type);
		iw_codec_settings settings = wp5_codec_settings();
		iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
		iw_arena encoded, scratch;
		iw_image kept, turned;

		iw_arena_init_growable(&encoded, 1 << 16);
		iw_arena_init_growable(&scratch, 1 << 16);
		iw_image_init(&kept);
		iw_image_init(&turned);
		IW_TEST_CHECK(ctx, loader != NULL && iw_encode_image(&source, loader, &settings, &encoded, &bytes,
		                                                     wp5_codec_progress(), &error) == IW_OK);

		iw_codec_set_auto_rotate(false);
		IW_TEST_CHECK(ctx, iw_load_bytes(bytes, type, &scratch, wp5_codec_progress(), &kept, &error) == IW_OK);
		IW_TEST_CHECK(ctx, kept.width == 32 && kept.height == 16 && kept.orientation == 6);
		IW_TEST_CHECK(ctx, bytes.len != 0 && kept.raw_bytes.len == bytes.len &&
		                       memcmp(kept.raw_bytes.p, bytes.p, bytes.len) == 0);

		iw_codec_set_auto_rotate(true);
		IW_TEST_CHECK(ctx, iw_load_bytes(bytes, type, &scratch, wp5_codec_progress(), &turned, &error) == IW_OK);
		IW_TEST_CHECK(ctx, turned.width == 16 && turned.height == 32 && turned.orientation == 1);

		iw_image_free(&kept);
		iw_image_free(&turned);
		iw_arena_free(&encoded);
		iw_arena_free(&scratch);
	}
	iw_codec_set_auto_rotate(was);
	iw_image_free(&source);
}

/* An EMF whose frame is wider than int32_t can subtract: its size is worked out in 64 bits and clamped to the largest side,
   never wrapped to a negative width. */
static void wp5_codec_emf_frame_beyond_int32_is_clamped(iw_check_ctx* ctx)
{
	const RECT frame = {0, 0, 1000, 1000};
	HDC dc = CreateEnhMetaFileW(NULL, NULL, &frame, NULL);
	IW_TEST_CHECK(ctx, dc != NULL);
	if (dc == NULL) return;
	Rectangle(dc, 1, 1, 20, 20);
	HENHMETAFILE metafile = CloseEnhMetaFile(dc);
	IW_TEST_CHECK(ctx, metafile != NULL);
	if (metafile == NULL) return;
	const UINT size = GetEnhMetaFileBits(metafile, 0, NULL);
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 1 << 16);
	uint8_t* bytes = size >= sizeof(ENHMETAHEADER) ? (uint8_t*)iw_arena_alloc(&scratch, size, 8) : NULL;
	IW_TEST_CHECK(ctx, bytes != NULL && GetEnhMetaFileBits(metafile, size, bytes) == size);
	DeleteEnhMetaFile(metafile);
	if (bytes == NULL)
	{
		iw_arena_free(&scratch);
		return;
	}

	ENHMETAHEADER header;
	memcpy(&header, bytes, sizeof header);
	header.rclFrame.left = -2000000000;
	header.rclFrame.top = -2000000000;
	header.rclFrame.right = 2000000000;
	header.rclFrame.bottom = 2000000000;
	memcpy(bytes, &header, sizeof header);

	iw_image image;
	iw_error error;
	memset(&error, 0, sizeof error);
	iw_image_init(&image);
	const iw_status status = iw_metafile_decode(iw_view_u8_make(bytes, size), wp5_codec_progress(), &image, &error);
	IW_TEST_CHECK(ctx, status == IW_OK);
	if (status == IW_OK) IW_TEST_CHECK(ctx, image.width == 2000 && image.height == 2000);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

static const iw_test_case iw2x_wp5_codec_cases[] = {
	{"LoaderTableFindsByKeyExtensionAndSignature", wp5_codec_loader_table},
	{"PngRoundTripIsExact", wp5_codec_png_round_trip_is_exact},
	{"BmpAndTiffKeepTheColour", wp5_codec_bmp_and_tiff_keep_colour},
	{"GifKeepsThePaletteOfAnIndexedPicture", wp5_codec_gif_keeps_the_palette},
	{"GifQuantisesAColourPictureOpaquely", wp5_codec_gif_quantises_a_colour_picture},
	{"JpegAtQuality75StaysClose", wp5_codec_jpeg_stays_close},
	{"WebpTakesExactlyOneFrame", wp5_codec_webp_takes_one_frame},
	{"JpegPlainCopyIsUnchanged", wp5_codec_jpeg_plain_copy_is_unchanged},
	{"LosslessJpegTurnsAreExact", wp5_codec_lossless_turns_are_exact},
	{"JpegOrientationSwapsSidesAndBadInputIsRefused", wp5_codec_orientation_and_bad_input},
	{"AutoRotateOffReadsThePictureAsStored", wp5_codec_auto_rotate_off_reads_the_picture_as_stored},
	{"EmfFrameBeyondInt32IsClamped", wp5_codec_emf_frame_beyond_int32_is_clamped},
};

const iw_test_suite iw2x_wp5_codec = IW_TEST_SUITE("codec", iw2x_wp5_codec_cases);
