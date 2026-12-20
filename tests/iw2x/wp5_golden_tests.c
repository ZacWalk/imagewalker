/* WP5 golden checks: the legacy's results, as tests\golden\iw2x\codec\codec.golden records them. The harness that wrote
   that file, its fixtures and its full outputs is not in the repository (tests\golden\iw2x\README.md). Each check reads
   a fixture the harness wrote, or builds the picture the harness builds, and compares the result with its golden line: a
   decoded page as its size and the FNV-1a 64 of its BGRA32 words; an encoded or transformed file as its length and the
   FNV-1a 64 of its bytes; a General or Details metadata value as text; a camera value as its number; each fixture's size
   and bit depth as the legacy's loader sets them. */

#include "iw_codec.h"
#include "iw_meta.h"
#include "iw_frames.h"
#include "iw_test.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#ifndef IW2X_GOLDEN_DIR
#define IW2X_GOLDEN_DIR "tests/golden/iw2x"
#endif

#define WP5_GOLDEN_FNV_OFFSET UINT64_C(0xcbf29ce484222325)
#define WP5_GOLDEN_FNV_PRIME UINT64_C(0x100000001b3)
#define WP5_GOLDEN_MAX_FILE (64u * 1024u * 1024u)
#define WP5_GOLDEN_TEXT 1024

/* A fixture the harness wrote, the extension its loader is asked for first, and the golden key suffix it is checked against. */
typedef struct wp5_golden_fixture
{
	const char* file;
	const wchar_t* type;
} wp5_golden_fixture;

static const wp5_golden_fixture wp5_golden_libfiles_fixtures[] = {
	{"psd.psd", L"psd"}, {"pcx.pcx", L"pcx"},  {"png.png", L"png"},    {"jpeg.jpg", L"jpg"}, {"bmp.bmp", L"bmp"},
	{"gif.gif", L"gif"}, {"tiff.tif", L"tif"}, {"webp.webp", L"webp"}, {"meta.jpg", L"jpg"}, {"oriented.jpg", L"jpg"},
};

static const wp5_golden_fixture wp5_golden_service_fixtures[] = {
	{"ico.ico", L"ico"}, {"wmf.wmf", L"wmf"},      {"aldus.wmf", L"wmf"},
	{"emf.emf", L"emf"}, {"compound.ppt", L"ppt"}, {"rle8.bmp", L"bmp"},
};

/* An encoder the golden checks run: the golden key suffix, the extension its loader is found by, and the picture it writes. */
typedef struct wp5_golden_encoder
{
	const char* name;
	const wchar_t* type;
	bool alpha;
} wp5_golden_encoder;

static const wp5_golden_encoder wp5_golden_encoders[] = {
	{"jpeg", L"jpg", false}, {"png", L"png", true},   {"bmp", L"bmp", false},
	{"gif", L"gif", false},  {"tiff", L"tif", false}, {"webp", L"webp", true},
};

/* The harness's pictures: the same words the legacy's pages hold, opaque pictures in 24-bit and alpha pictures in 32-bit. */
#define WP5_GOLDEN_OPAQUE_WIDTH 48
#define WP5_GOLDEN_OPAQUE_HEIGHT 32
#define WP5_GOLDEN_OPAQUE_SEED 1
#define WP5_GOLDEN_ALPHA_WIDTH 24
#define WP5_GOLDEN_ALPHA_HEIGHT 16
#define WP5_GOLDEN_ALPHA_SEED 2

static uint32_t wp5_golden_word(int32_t x, int32_t y, int32_t seed, bool alpha)
{
	const uint32_t b0 = (uint32_t)((x * 7 + y * 3 + seed) & 0xFF);
	const uint32_t b1 = (uint32_t)((y * 5 + x * 2 + seed * 2) & 0xFF);
	const uint32_t b2 = (uint32_t)((x * y + seed * 3) & 0xFF);
	const uint32_t b3 = alpha ? 255u - (uint32_t)((x * 11 + y * 7 + seed * 5) % 96) : 255u;

	return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

static bool wp5_golden_picture(iw_image* image, int32_t width, int32_t height, int32_t seed, bool alpha)
{
	iw_page page;
	uint32_t* line;
	int32_t x, y;

	iw_image_init(image);
	if (iw_page_alloc(&image->arena, alpha ? IW_PF_32_ALPHA : IW_PF_24, 0, 0, width, height, &page) != IW_OK)
		return false;
	line = iw_arena_alloc(&image->arena, (size_t)width * sizeof(uint32_t), 4);
	if (line == NULL) return false;
	for (y = 0; y < height; ++y)
	{
		for (x = 0; x < width; ++x) line[x] = wp5_golden_word(x, y, seed, alpha);
		iw_page_set_line(&page, y, 0, width, line);
	}
	image->width = width;
	image->height = height;
	image->original_width = width;
	image->original_height = height;
	image->x_pels_per_meter = 2834;
	image->y_pels_per_meter = 2834;
	return iw_image_append_page(image, &page) == IW_OK;
}

static iw_codec_settings wp5_golden_settings(void)
{
	iw_codec_settings settings;

	memset(&settings, 0, sizeof settings);
	settings.quality = 75;
	return settings;
}

static iw_progress wp5_golden_progress(void)
{
	iw_progress progress;

	memset(&progress, 0, sizeof progress);
	return progress;
}

/* Reads codec\relative into arena. False when the file is missing, empty or too large. */
static bool wp5_golden_read(const char* relative, iw_arena* arena, iw_view_u8* out)
{
	char path[512];
	HANDLE file;
	LARGE_INTEGER size;
	uint8_t* bytes;
	DWORD got = 0;

	(void)snprintf(path, sizeof path, "%s/codec/%s", IW2X_GOLDEN_DIR, relative);
	file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;
	if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > (LONGLONG)WP5_GOLDEN_MAX_FILE)
	{
		CloseHandle(file);
		return false;
	}
	bytes = iw_arena_alloc(arena, (size_t)size.QuadPart, 1);
	if (bytes == NULL || !ReadFile(file, bytes, (DWORD)size.QuadPart, &got, NULL) || got != (DWORD)size.QuadPart)
	{
		CloseHandle(file);
		return false;
	}
	CloseHandle(file);
	*out = iw_view_u8_make(bytes, (size_t)size.QuadPart);
	return true;
}

/* Copies the value of key's line of the golden text into out. False when the text has no such line. */
static bool wp5_golden_value(iw_view_u8 text, const char* key, char* out, size_t capacity)
{
	const size_t key_len = strlen(key);
	size_t line = 0;

	while (line < text.len)
	{
		size_t end = line;
		size_t value_end;

		while (end < text.len && text.p[end] != '\n') ++end;
		value_end = end;
		if (value_end > line && text.p[value_end - 1] == '\r') --value_end;
		if (text.p[line] != '#' && value_end - line > key_len && memcmp(text.p + line, key, key_len) == 0 &&
		    text.p[line + key_len] == '=')
		{
			const size_t value_len = value_end - line - key_len - 1;

			if (value_len + 1 > capacity) return false;
			memcpy(out, text.p + line + key_len + 1, value_len);
			out[value_len] = '\0';
			return true;
		}
		line = end + 1;
	}
	return false;
}

/* Counts a check that the golden line key exists, and copies its value. A missing line fails the check. */
static bool wp5_golden_require(iw_check_ctx* ctx, iw_view_u8 text, const char* key, char* out, size_t capacity)
{
	char message[WP5_GOLDEN_TEXT];

	if (wp5_golden_value(text, key, out, capacity)) return true;
	ctx->checks++;
	(void)snprintf(message, sizeof message, "golden line %s is missing or too long", key);
	iw_test_fail(ctx, message, __FILE__, __LINE__);
	return false;
}

/* Counts a check that actual equals the golden value, and names both when it does not. */
static void wp5_golden_expect(iw_check_ctx* ctx, const char* key, const char* expected, const char* actual)
{
	char message[WP5_GOLDEN_TEXT];

	ctx->checks++;
	if (strcmp(expected, actual) == 0) return;
	(void)snprintf(message, sizeof message, "golden %s: expected \"%s\", got \"%s\"", key, expected, actual);
	iw_test_fail(ctx, message, __FILE__, __LINE__);
}

/* The same for a General value, which the golden text holds as ASCII. */
static void wp5_golden_expect_wide(iw_check_ctx* ctx, const char* key, const char* expected, iw_wstring actual)
{
	char narrow[WP5_GOLDEN_TEXT];
	size_t i;
	size_t n = actual.len < sizeof narrow - 1 ? actual.len : sizeof narrow - 1;

	for (i = 0; i < n; ++i) narrow[i] = actual.p[i] < 0x80 ? (char)actual.p[i] : '?';
	narrow[n] = '\0';
	wp5_golden_expect(ctx, key, expected, narrow);
}

static uint64_t wp5_golden_fnv_bytes(uint64_t hash, const uint8_t* p, size_t n)
{
	size_t i;

	for (i = 0; i < n; ++i) hash = (hash ^ p[i]) * WP5_GOLDEN_FNV_PRIME;
	return hash;
}

static uint64_t wp5_golden_fnv_word(uint64_t hash, uint32_t word)
{
	const uint8_t b[4] = {(uint8_t)word, (uint8_t)(word >> 8), (uint8_t)(word >> 16), (uint8_t)(word >> 24)};

	return wp5_golden_fnv_bytes(hash, b, sizeof b);
}

/* "length:hash" of a byte stream, as codec.golden records it. */
static void wp5_golden_format_bytes(iw_view_u8 bytes, char* out, size_t capacity)
{
	const uint64_t hash = wp5_golden_fnv_bytes(WP5_GOLDEN_FNV_OFFSET, bytes.p, bytes.len);

	(void)snprintf(out, capacity, "%zu:%016llx", bytes.len, (unsigned long long)hash);
}

/* "WxH:hash" of a page's BGRA32 words, the size first, as codec.golden records it. */
static bool wp5_golden_format_page(const iw_page* page, iw_arena* arena, char* out, size_t capacity)
{
	uint32_t* line = iw_arena_alloc(arena, (size_t)page->width * sizeof(uint32_t), 4);
	uint64_t hash = WP5_GOLDEN_FNV_OFFSET;
	int32_t x, y;

	if (line == NULL) return false;
	hash = wp5_golden_fnv_word(hash, (uint32_t)page->width);
	hash = wp5_golden_fnv_word(hash, (uint32_t)page->height);
	for (y = 0; y < page->height; ++y)
	{
		iw_page_render_line(page, y, 0, page->width, line);
		for (x = 0; x < page->width; ++x) hash = wp5_golden_fnv_word(hash, line[x]);
	}
	(void)snprintf(out, capacity, "%dx%d:%016llx", (int)page->width, (int)page->height, (unsigned long long)hash);
	return true;
}

/* Loads the golden text, or counts a failed check. */
static bool wp5_golden_load_text(iw_check_ctx* ctx, iw_arena* arena, iw_view_u8* text)
{
	const bool ok = wp5_golden_read("codec.golden", arena, text);

	ctx->checks++;
	if (!ok) iw_test_fail(ctx, "codec.golden could not be read from IW2X_GOLDEN_DIR/codec", __FILE__, __LINE__);
	return ok;
}

/* A decode that failed: the status and the loader's text. */
static void wp5_golden_load_failed(iw_check_ctx* ctx, const char* key, iw_status status, const iw_error* error)
{
	char message[512];

	ctx->checks++;
	(void)snprintf(message, sizeof message, "%s status %d: %s", key, (int)status, error->text);
	iw_test_fail(ctx, message, __FILE__, __LINE__);
}

/* The Aldus fixture's 600-by-480 box at 1440 units per inch is rounded to hundredths of a millimetre by the legacy loader. */
static iw_size wp5_placeable_size(void)
{
	iw_size size = {0};
	const HDC screen = GetDC(NULL);
	if (screen != NULL)
	{
		const int32_t mm_x = GetDeviceCaps(screen, HORZSIZE);
		const int32_t mm_y = GetDeviceCaps(screen, VERTSIZE);
		if (mm_x > 0 && mm_y > 0)
		{
			size.cx = MulDiv(1058, GetDeviceCaps(screen, HORZRES), mm_x * 100);
			size.cy = MulDiv(847, GetDeviceCaps(screen, VERTRES), mm_y * 100);
		}
		ReleaseDC(NULL, screen);
	}
	return size;
}

/* With different display metrics, check the fixture's white page, filled rectangle and ellipse instead of a raster hash. */
static void wp5_placeable_render(iw_check_ctx* ctx, const iw_page* page, iw_size size)
{
	IW_TEST_CHECK_EQ(ctx, page->width, size.cx);
	IW_TEST_CHECK_EQ(ctx, page->height, size.cy);
	if (page->width != size.cx || page->height != size.cy) return;
	if (size.cx < 12 || size.cy < 12)
	{
		iw_test_fail(ctx, "placeable WMF raster is too small to check the fixture shapes", __FILE__, __LINE__);
		return;
	}
	uint32_t pixel;
	iw_page_render_line(page, size.cy / 10, size.cx / 10, 1, &pixel);
	IW_TEST_CHECK_EQ(ctx, pixel & 0xFFFFFFu, 0xC8281Eu);
	iw_page_render_line(page, size.cy / 4, size.cx / 4, 1, &pixel);
	IW_TEST_CHECK_EQ(ctx, pixel & 0xFFFFFFu, 0x1E78DCu);
	iw_page_render_line(page, size.cy / 2, size.cx / 2, 1, &pixel);
	IW_TEST_CHECK_EQ(ctx, pixel & 0xFFFFFFu, 0xFFFFFFu);
}

/* The size and depth the legacy's loader sets for a decoded fixture, against iw_meta_read_camera's. */
static void wp5_golden_geometry(iw_check_ctx* ctx, iw_view_u8 text, const char* file, const iw_image* image,
                                iw_arena* arena, const iw_size* placeable)
{
	char key[128], expected[WP5_GOLDEN_TEXT];
	iw_meta_camera camera;
	iw_error error;
	iw_status status;

	memset(&error, 0, sizeof error);
	status = iw_meta_read_camera(image, arena, &camera, &error);
	ctx->checks++;
	if (status != IW_OK)
	{
		iw_test_fail(ctx, "iw_meta_read_camera", __FILE__, __LINE__);
		return;
	}
	(void)snprintf(key, sizeof key, "size.%s", file);
	if (wp5_golden_require(ctx, text, key, expected, sizeof expected))
	{
		char actual[WP5_GOLDEN_TEXT];
		if (placeable != NULL) (void)snprintf(expected, sizeof expected, "%dx%d", placeable->cx, placeable->cy);
		(void)snprintf(actual, sizeof actual, "%ldx%ld", (long)camera.original_width, (long)camera.original_height);
		wp5_golden_expect(ctx, key, expected, actual);
	}
	(void)snprintf(key, sizeof key, "bpp.%s", file);
	if (wp5_golden_require(ctx, text, key, expected, sizeof expected))
		wp5_golden_expect_wide(ctx, key, expected, camera.original_bpp);
}

/* Decodes each fixture through the loader its extension names, and compares its first page with the legacy's render. The
   legacy rendered them with ExifAutoRotate on, its default. */
static void wp5_golden_decode_fixtures(iw_check_ctx* ctx, const wp5_golden_fixture* fixtures, size_t count)
{
	iw_arena arena, scratch;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);
	const bool auto_rotate = iw_codec_auto_rotate();
	size_t i;

	iw_codec_set_auto_rotate(true);
	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		for (i = 0; i < count; ++i)
		{
			char relative[128], key[128], expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];
			iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
			iw_image image;
			iw_error error;
			iw_status status;
			const bool placeable = strcmp(fixtures[i].file, "aldus.wmf") == 0;
			const iw_size raster = placeable ? wp5_placeable_size() : (iw_size){0};

			(void)snprintf(relative, sizeof relative, "fixtures/%s", fixtures[i].file);
			(void)snprintf(key, sizeof key, "decode.%s", fixtures[i].file);
			memset(&error, 0, sizeof error);
			ctx->checks++;
			if (!wp5_golden_read(relative, &arena, &bytes)) iw_test_fail(ctx, relative, __FILE__, __LINE__);
			if (!wp5_golden_require(ctx, text, key, expected, sizeof expected)) continue;
			iw_image_init(&image);
			status = iw_load_bytes(bytes, iw_wstring_make(fixtures[i].type, wcslen(fixtures[i].type)), &scratch,
			                       wp5_golden_progress(), &image, &error);
			ctx->checks++;
			if (status != IW_OK) wp5_golden_load_failed(ctx, key, status, &error);
			else if (placeable && image.page_count != 0 &&
			         (snprintf(actual, sizeof actual, "%dx%d:", raster.cx, raster.cy) <= 0 ||
			          strncmp(expected, actual, strlen(actual)) != 0))
				wp5_placeable_render(ctx, &image.pages[0], raster);
			else if (image.page_count == 0 || !wp5_golden_format_page(&image.pages[0], &arena, actual, sizeof actual))
				wp5_golden_expect(ctx, key, expected, "no page");
			else wp5_golden_expect(ctx, key, expected, actual);
			if (status == IW_OK) wp5_golden_geometry(ctx, text, fixtures[i].file, &image, &arena, placeable ? &raster : NULL);
			iw_image_free(&image);
		}
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
	iw_codec_set_auto_rotate(auto_rotate);
}

static void wp5_golden_libfiles_case(iw_check_ctx* ctx)
{
	wp5_golden_decode_fixtures(ctx, wp5_golden_libfiles_fixtures,
	                           sizeof wp5_golden_libfiles_fixtures / sizeof wp5_golden_libfiles_fixtures[0]);
}

static void wp5_golden_service_case(iw_check_ctx* ctx)
{
	wp5_golden_decode_fixtures(ctx, wp5_golden_service_fixtures,
	                           sizeof wp5_golden_service_fixtures / sizeof wp5_golden_service_fixtures[0]);
}

/* Encodes the harness's pictures with each writer at quality 75, and compares the bytes with the legacy's. */
static void wp5_golden_encode_case(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);
	size_t i;

	iw_arena_init_growable(&arena, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		for (i = 0; i < sizeof wp5_golden_encoders / sizeof wp5_golden_encoders[0]; ++i)
		{
			const wp5_golden_encoder* encoder = &wp5_golden_encoders[i];
			char key[64], expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];
			iw_image image;
			iw_arena encoded;
			bool built;
			iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
			iw_codec_settings settings = wp5_golden_settings();
			iw_error error;
			const iw_loader* loader = iw_loader_find(iw_wstring_make(encoder->type, wcslen(encoder->type)));

			(void)snprintf(key, sizeof key, "encode.%s", encoder->name);
			memset(&error, 0, sizeof error);
			if (!wp5_golden_require(ctx, text, key, expected, sizeof expected)) continue;
			ctx->checks++;
			if (loader == NULL) iw_test_fail(ctx, key, __FILE__, __LINE__);
			if (loader == NULL) continue;
			built = encoder->alpha ? wp5_golden_picture(&image, WP5_GOLDEN_ALPHA_WIDTH, WP5_GOLDEN_ALPHA_HEIGHT,
			                                            WP5_GOLDEN_ALPHA_SEED, true)
			                       : wp5_golden_picture(&image, WP5_GOLDEN_OPAQUE_WIDTH, WP5_GOLDEN_OPAQUE_HEIGHT,
			                                            WP5_GOLDEN_OPAQUE_SEED, false);
			iw_arena_init_growable(&encoded, 1 << 16);
			ctx->checks++;
			if (!built ||
			    iw_encode_image(&image, loader, &settings, &encoded, &bytes, wp5_golden_progress(), &error) != IW_OK)
			{
				iw_test_fail(ctx, key, __FILE__, __LINE__);
			}
			else
			{
				wp5_golden_format_bytes(bytes, actual, sizeof actual);
				wp5_golden_expect(ctx, key, expected, actual);
			}
			iw_image_free(&image);
			iw_arena_free(&encoded);
		}
	}
	iw_arena_free(&arena);
}

/* The lossless turns of the harness's JPEG, each through the plain transform that names it, with no density written. */
static void wp5_golden_turns_case(iw_check_ctx* ctx)
{
	static const struct
	{
		const char* name;
		iw_jpeg_turn turn;
	} turns[] = {
		{"right", IW_JPEG_TURN_RIGHT},
		{"left", IW_JPEG_TURN_LEFT},
		{"half", IW_JPEG_TURN_180},
		{"mirror_lr", IW_JPEG_TURN_MIRROR_LR},
		{"mirror_tb", IW_JPEG_TURN_MIRROR_TB},
		{"transpose", IW_JPEG_TURN_TRANSPOSE},
		{"transverse", IW_JPEG_TURN_TRANSVERSE},
	};
	iw_arena arena;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);
	iw_view_u8 jpeg = iw_view_u8_make(NULL, 0);
	size_t i;

	iw_arena_init_growable(&arena, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		ctx->checks++;
		if (!wp5_golden_read("fixtures/jpeg.jpg", &arena, &jpeg))
			iw_test_fail(ctx, "fixtures/jpeg.jpg", __FILE__, __LINE__);
		for (i = 0; i < sizeof turns / sizeof turns[0] && jpeg.len != 0; ++i)
		{
			char key[64], expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];
			iw_jpeg_options options;
			iw_view_u8 out = iw_view_u8_make(NULL, 0);
			iw_error error;
			iw_status status;

			(void)snprintf(key, sizeof key, "turn.%s", turns[i].name);
			memset(&error, 0, sizeof error);
			memset(&options, 0, sizeof options);
			if (!wp5_golden_require(ctx, text, key, expected, sizeof expected)) continue;
			options.turn = turns[i].turn;
			status = iw_jpeg_transform_bytes(jpeg, &options, &arena, wp5_golden_progress(), &out, &error);
			ctx->checks++;
			if (status != IW_OK) iw_test_fail(ctx, key, __FILE__, __LINE__);
			wp5_golden_format_bytes(out, actual, sizeof actual);
			wp5_golden_expect(ctx, key, expected, actual);
		}
	}
	iw_arena_free(&arena);
}

/* The General values of the harness's metadata JPEG, read through iw_meta_read_general. */
static void wp5_golden_metadata_case(iw_check_ctx* ctx)
{
	iw_arena arena, scratch;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);
	iw_view_u8 bytes = iw_view_u8_make(NULL, 0);

	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		iw_image image;
		iw_meta_general general;
		iw_error error;
		iw_status status;
		char expected[WP5_GOLDEN_TEXT];

		ctx->checks++;
		if (!wp5_golden_read("fixtures/meta.jpg", &arena, &bytes))
			iw_test_fail(ctx, "fixtures/meta.jpg", __FILE__, __LINE__);
		memset(&error, 0, sizeof error);
		memset(&general, 0, sizeof general);
		iw_image_init(&image);
		status = iw_load_bytes(bytes, IW_WSTR("jpg"), &scratch, wp5_golden_progress(), &image, &error);
		ctx->checks++;
		if (status != IW_OK) iw_test_fail(ctx, "meta.jpg loads", __FILE__, __LINE__);
		if (status == IW_OK)
		{
			status = iw_meta_read_general(&image, &arena, &general, &error);
			ctx->checks++;
			if (status != IW_OK) iw_test_fail(ctx, "iw_meta_read_general", __FILE__, __LINE__);
			if (status == IW_OK && wp5_golden_require(ctx, text, "meta.title", expected, sizeof expected))
				wp5_golden_expect_wide(ctx, "meta.title", expected, general.title);
			if (status == IW_OK && wp5_golden_require(ctx, text, "meta.tags", expected, sizeof expected))
				wp5_golden_expect_wide(ctx, "meta.tags", expected, general.tags);
			if (status == IW_OK && wp5_golden_require(ctx, text, "meta.description", expected, sizeof expected))
				wp5_golden_expect_wide(ctx, "meta.description", expected, general.description);
			if (status == IW_OK && wp5_golden_require(ctx, text, "meta.byline", expected, sizeof expected))
				wp5_golden_expect_wide(ctx, "meta.byline", expected, general.byline);
			if (status == IW_OK && wp5_golden_require(ctx, text, "meta.copyright", expected, sizeof expected))
				wp5_golden_expect_wide(ctx, "meta.copyright", expected, general.copyright);
			if (status == IW_OK && wp5_golden_require(ctx, text, "meta.subcategory", expected, sizeof expected))
				wp5_golden_expect_wide(ctx, "meta.subcategory", expected, general.sub_category);
			if (status == IW_OK && wp5_golden_require(ctx, text, "meta.objectname", expected, sizeof expected))
				wp5_golden_expect_wide(ctx, "meta.objectname", expected, general.object_name);
		}
		iw_image_free(&image);
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* Appends text to out, which holds capacity bytes past used. False when it does not fit. */
static bool wp5_golden_put(char* out, size_t capacity, size_t* used, const char* text)
{
	const size_t n = strlen(text);

	if (n > capacity - *used) return false;
	memcpy(out + *used, text, n);
	*used += n;
	return true;
}

/* Appends a list text, narrowed: the golden lists hold ASCII only. */
static bool wp5_golden_put_wide(char* out, size_t capacity, size_t* used, iw_wstring text)
{
	size_t i;

	if (text.len > capacity - *used) return false;
	for (i = 0; i < text.len; ++i) out[*used + i] = text.p[i] < 0x80 ? (char)text.p[i] : '?';
	*used += text.len;
	return true;
}

/* One row as full\lists.txt records it: label, section, key, title, description and value, tab-separated, then a newline. */
static bool wp5_golden_put_row(char* out, size_t capacity, size_t* used, const char* label, const iw_meta_row* row)
{
	return wp5_golden_put(out, capacity, used, label) && wp5_golden_put(out, capacity, used, "\t") &&
	       wp5_golden_put_wide(out, capacity, used, row->section) && wp5_golden_put(out, capacity, used, "\t") &&
	       wp5_golden_put_wide(out, capacity, used, row->key) && wp5_golden_put(out, capacity, used, "\t") &&
	       wp5_golden_put_wide(out, capacity, used, row->title) && wp5_golden_put(out, capacity, used, "\t") &&
	       wp5_golden_put_wide(out, capacity, used, row->description) && wp5_golden_put(out, capacity, used, "\t") &&
	       wp5_golden_put_wide(out, capacity, used, row->value) && wp5_golden_put(out, capacity, used, "\n");
}

/* Copies the data lines of a golden text, those not starting with '#', into out with LF line endings. */
static bool wp5_golden_data(iw_view_u8 text, char* out, size_t capacity, size_t* used)
{
	size_t line = 0;

	while (line < text.len)
	{
		size_t end = line;

		while (end < text.len && text.p[end] != '\n') ++end;
		const size_t data_end = end > line && text.p[end - 1] == '\r' ? end - 1 : end;
		if (data_end > line && text.p[line] != '#')
		{
			if (data_end - line + 1 > capacity - *used) return false;
			memcpy(out + *used, text.p + line, data_end - line);
			*used += data_end - line;
			out[(*used)++] = '\n';
		}
		line = end + 1;
	}
	return true;
}

/* Counts a check that the two texts are the same, and names the first byte where they differ when they are not. */
static void wp5_golden_expect_text(iw_check_ctx* ctx, const char* what, const char* expected, size_t expected_len,
                                   const char* actual, size_t actual_len)
{
	char message[WP5_GOLDEN_TEXT];
	const size_t shared = expected_len < actual_len ? expected_len : actual_len;
	size_t k = 0;

	ctx->checks++;
	while (k < shared && expected[k] == actual[k]) ++k;
	if (k == shared && expected_len == actual_len) return;
	(void)snprintf(message, sizeof message,
	               "golden %s differs at byte %zu (lengths %zu and %zu): expected \"%.*s\", got \"%.*s\"", what, k,
	               expected_len, actual_len,
	               (int)(expected_len > k ? (expected_len - k < 80 ? expected_len - k : 80) : 0), expected + k,
	               (int)(actual_len > k ? (actual_len - k < 80 ? actual_len - k : 80) : 0), actual + k);
	iw_test_fail(ctx, message, __FILE__, __LINE__);
}

/* Lists one kind of an image's metadata and appends its rows under label. False when the list fails or does not fit. */
static bool wp5_golden_append_list(iw_check_ctx* ctx, iw_arena* arena, const iw_image* image, iw_meta_list_kind kind,
                                   const char* label, char* out, size_t capacity, size_t* used)
{
	iw_meta_list list;
	iw_error error;
	size_t i;

	memset(&list, 0, sizeof list);
	memset(&error, 0, sizeof error);
	ctx->checks++;
	if (iw_meta_read_list(image, kind, arena, &list, &error) != IW_OK)
	{
		iw_test_fail(ctx, label, __FILE__, __LINE__);
		return false;
	}
	for (i = 0; i < list.count; ++i)
	{
		if (!wp5_golden_put_row(out, capacity, used, label, &list.rows[i]))
		{
			ctx->checks++;
			iw_test_fail(ctx, "the golden lists are larger than their buffer", __FILE__, __LINE__);
			return false;
		}
	}
	return true;
}

#define WP5_GOLDEN_LIST_BYTES ((size_t)1 << 18)

/* The harness's picture with the EXIF block of fixtures/fix_exif.bin, which states orientation 6, turned upright by iw_codec_upright:
   the legacy's pixel FixOrientation of the same picture. The block is read into arena. False when the fixture or the turn fails. */
static bool wp5_golden_fixed(iw_check_ctx* ctx, iw_arena* arena, iw_arena* scratch, iw_image* out)
{
	iw_view_u8 exif = iw_view_u8_make(NULL, 0);
	iw_error error;
	iw_status status;

	memset(&error, 0, sizeof error);
	ctx->checks++;
	if (!wp5_golden_read("fixtures/fix_exif.bin", arena, &exif))
	{
		iw_test_fail(ctx, "fixtures/fix_exif.bin", __FILE__, __LINE__);
		return false;
	}
	if (!wp5_golden_picture(out, WP5_GOLDEN_OPAQUE_WIDTH, WP5_GOLDEN_OPAQUE_HEIGHT, WP5_GOLDEN_OPAQUE_SEED, false))
		return false;
	out->metadata[IW_META_EXIF] = exif;
	out->orientation = 6;
	status = iw_codec_upright(out, scratch, &error);
	ctx->checks++;
	if (status != IW_OK)
	{
		wp5_golden_load_failed(ctx, "fix", status, &error);
		return false;
	}
	return true;
}

/* The IPTC, XMP and EXIF lists of the harness's IIM block and of meta.jpg, row by row, against the legacy's rows in full\lists.txt. */
static void wp5_golden_lists_case(iw_check_ctx* ctx)
{
	iw_arena arena, scratch;
	iw_view_u8 text = iw_view_u8_make(NULL, 0), iim = iw_view_u8_make(NULL, 0), jpeg = iw_view_u8_make(NULL, 0);
	char* expected;
	char* actual;
	size_t expected_used = 0, actual_used = 0;
	iw_image blob, picture, fixed;
	iw_error error;
	bool ready;

	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	iw_image_init(&blob);
	iw_image_init(&picture);
	iw_image_init(&fixed);
	memset(&error, 0, sizeof error);
	expected = iw_arena_alloc_uninit(&arena, WP5_GOLDEN_LIST_BYTES, 1);
	actual = iw_arena_alloc_uninit(&arena, WP5_GOLDEN_LIST_BYTES, 1);
	ready = expected != NULL && actual != NULL && wp5_golden_read("full/lists.txt", &arena, &text) &&
	        wp5_golden_data(text, expected, WP5_GOLDEN_LIST_BYTES, &expected_used) &&
	        wp5_golden_read("fixtures/iim.bin", &arena, &iim) && wp5_golden_read("fixtures/meta.jpg", &arena, &jpeg);
	ctx->checks++;
	if (!ready) iw_test_fail(ctx, "the list golden or its fixtures could not be read", __FILE__, __LINE__);
	if (ready)
	{
		/* The IIM block as the image's IPTC block; meta.jpg's IPTC is its Photoshop block, which the IPTC list does not read. */
		blob.metadata[IW_META_IPTC] = iim;
		ctx->checks++;
		ready = iw_load_bytes(jpeg, IW_WSTR("jpg"), &scratch, wp5_golden_progress(), &picture, &error) == IW_OK;
		if (!ready) iw_test_fail(ctx, "fixtures/meta.jpg loads", __FILE__, __LINE__);
	}
	if (ready)
	{
		ready = wp5_golden_append_list(ctx, &arena, &blob, IW_META_LIST_IPTC, "iptc.blob", actual,
		                               WP5_GOLDEN_LIST_BYTES, &actual_used) &&
		        wp5_golden_append_list(ctx, &arena, &picture, IW_META_LIST_IPTC, "iptc.jpeg", actual,
		                               WP5_GOLDEN_LIST_BYTES, &actual_used) &&
		        wp5_golden_append_list(ctx, &arena, &picture, IW_META_LIST_XMP, "xmp", actual, WP5_GOLDEN_LIST_BYTES,
		                               &actual_used) &&
		        wp5_golden_append_list(ctx, &arena, &picture, IW_META_LIST_EXIF, "exif", actual, WP5_GOLDEN_LIST_BYTES,
		                               &actual_used);
		if (ready && wp5_golden_fixed(ctx, &arena, &scratch, &fixed))
			ready = wp5_golden_append_list(ctx, &arena, &fixed, IW_META_LIST_EXIF, "fix.exif", actual,
			                               WP5_GOLDEN_LIST_BYTES, &actual_used);
		if (ready) wp5_golden_expect_text(ctx, "lists", expected, expected_used, actual, actual_used);
	}
	iw_image_free(&fixed);
	iw_image_free(&picture);
	iw_image_free(&blob);
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* The legacy's pixel FixOrientation of a picture whose EXIF block says orientation 6: the first page's pixels and the EXIF block after
   the turn, as the legacy's hashes give them. */
static void wp5_golden_fix_case(iw_check_ctx* ctx)
{
	iw_arena arena, scratch;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);

	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		iw_image fixed;
		char expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];

		iw_image_init(&fixed);
		if (wp5_golden_fixed(ctx, &arena, &scratch, &fixed))
		{
			if (wp5_golden_require(ctx, text, "fix.pixels", expected, sizeof expected))
			{
				ctx->checks++;
				if (fixed.page_count == 0 || !wp5_golden_format_page(&fixed.pages[0], &arena, actual, sizeof actual))
					iw_test_fail(ctx, "fix.pixels", __FILE__, __LINE__);
				else wp5_golden_expect(ctx, "fix.pixels", expected, actual);
			}
			if (wp5_golden_require(ctx, text, "fix.exif", expected, sizeof expected))
			{
				wp5_golden_format_bytes(fixed.metadata[IW_META_EXIF], actual, sizeof actual);
				wp5_golden_expect(ctx, "fix.exif", expected, actual);
			}
		}
		iw_image_free(&fixed);
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* A JPEG-to-JPEG save with a density writes the density in centimetres, rounded, through the lossless transform: the legacy's
   bytes for two densities that test the rounding. */
static void wp5_golden_density_case(iw_check_ctx* ctx)
{
	static const struct
	{
		const char* name;
		int32_t x;
		int32_t y;
	} densities[] = {{"x3150y118", 3150, 118}, {"x2834y5000", 2834, 5000}};
	iw_arena arena, scratch;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);
	iw_view_u8 jpeg = iw_view_u8_make(NULL, 0);
	size_t i;

	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		ctx->checks++;
		if (!wp5_golden_read("fixtures/jpeg.jpg", &arena, &jpeg))
			iw_test_fail(ctx, "fixtures/jpeg.jpg", __FILE__, __LINE__);
		for (i = 0; i < sizeof densities / sizeof densities[0] && jpeg.len != 0; ++i)
		{
			char key[64], expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];
			const iw_loader* loader = iw_loader_find(IW_WSTR("jpg"));
			iw_codec_settings settings = wp5_golden_settings();
			iw_image image;
			iw_arena encoded;
			iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
			iw_error error;
			iw_status status;

			(void)snprintf(key, sizeof key, "density.%s", densities[i].name);
			memset(&error, 0, sizeof error);
			if (!wp5_golden_require(ctx, text, key, expected, sizeof expected)) continue;
			iw_image_init(&image);
			status = iw_load_bytes(jpeg, IW_WSTR("jpg"), &scratch, wp5_golden_progress(), &image, &error);
			ctx->checks++;
			if (status != IW_OK || loader == NULL)
			{
				if (status != IW_OK) wp5_golden_load_failed(ctx, key, status, &error);
				else iw_test_fail(ctx, key, __FILE__, __LINE__);
				iw_image_free(&image);
				continue;
			}
			image.x_pels_per_meter = densities[i].x;
			image.y_pels_per_meter = densities[i].y;
			iw_arena_init_growable(&encoded, 1 << 16);
			ctx->checks++;
			if (iw_encode_image(&image, loader, &settings, &encoded, &bytes, wp5_golden_progress(), &error) != IW_OK)
			{
				iw_test_fail(ctx, key, __FILE__, __LINE__);
			}
			else
			{
				wp5_golden_format_bytes(bytes, actual, sizeof actual);
				wp5_golden_expect(ctx, key, expected, actual);
			}
			iw_image_free(&image);
			iw_arena_free(&encoded);
		}
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* An oriented JPEG (EXIF orientation 6) decodes upright with ExifAutoRotate on, and its JPEG-to-JPEG save writes the upright
   bytes the legacy writes. */
static void wp5_golden_oriented_case(iw_check_ctx* ctx)
{
	iw_arena arena, scratch;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);
	iw_view_u8 oriented = iw_view_u8_make(NULL, 0);
	const bool auto_rotate = iw_codec_auto_rotate();

	iw_codec_set_auto_rotate(true);
	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		char expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];
		const iw_loader* loader = iw_loader_find(IW_WSTR("jpg"));
		iw_codec_settings settings = wp5_golden_settings();
		iw_image image;
		iw_arena encoded;
		iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
		iw_error error;
		iw_status status;

		ctx->checks++;
		if (!wp5_golden_read("fixtures/oriented.jpg", &arena, &oriented))
			iw_test_fail(ctx, "fixtures/oriented.jpg", __FILE__, __LINE__);
		memset(&error, 0, sizeof error);
		if (oriented.len != 0 && wp5_golden_require(ctx, text, "encode.oriented.jpg", expected, sizeof expected))
		{
			iw_image_init(&image);
			status = iw_load_bytes(oriented, IW_WSTR("jpg"), &scratch, wp5_golden_progress(), &image, &error);
			ctx->checks++;
			if (status != IW_OK || loader == NULL)
			{
				if (status != IW_OK) wp5_golden_load_failed(ctx, "encode.oriented.jpg", status, &error);
				else iw_test_fail(ctx, "encode.oriented.jpg", __FILE__, __LINE__);
			}
			else
			{
				iw_arena_init_growable(&encoded, 1 << 16);
				ctx->checks++;
				if (iw_encode_image(&image, loader, &settings, &encoded, &bytes, wp5_golden_progress(), &error) !=
				    IW_OK)
				{
					iw_test_fail(ctx, "encode.oriented.jpg", __FILE__, __LINE__);
				}
				else
				{
					wp5_golden_format_bytes(bytes, actual, sizeof actual);
					wp5_golden_expect(ctx, "encode.oriented.jpg", expected, actual);
				}
				iw_arena_free(&encoded);
			}
			iw_image_free(&image);
		}
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
	iw_codec_set_auto_rotate(auto_rotate);
}

/* Loads the harness's metadata JPEG into image. False, after a counted failure, when it cannot be read or loads. */
static bool wp5_golden_load_meta(iw_check_ctx* ctx, iw_arena* arena, iw_arena* scratch, iw_image* image)
{
	iw_view_u8 bytes = iw_view_u8_make(NULL, 0);
	iw_error error;
	iw_status status;

	memset(&error, 0, sizeof error);
	ctx->checks++;
	if (!wp5_golden_read("fixtures/meta.jpg", arena, &bytes))
	{
		iw_test_fail(ctx, "fixtures/meta.jpg", __FILE__, __LINE__);
		return false;
	}
	iw_image_init(image);
	status = iw_load_bytes(bytes, IW_WSTR("jpg"), scratch, wp5_golden_progress(), image, &error);
	ctx->checks++;
	if (status != IW_OK)
	{
		iw_test_fail(ctx, "meta.jpg loads", __FILE__, __LINE__);
		iw_image_free(image);
		return false;
	}
	return true;
}

/* The Details fields and their golden key names, in the order iw_meta_details declares them. */
static const struct
{
	const char* name;
	size_t offset;
} wp5_golden_details_fields[] = {
	{"captionwriter", offsetof(iw_meta_details, caption_writer)},
	{"specialinstructions", offsetof(iw_meta_details, special_instructions)},
	{"byline", offsetof(iw_meta_details, byline)},
	{"bylinetitle", offsetof(iw_meta_details, byline_title)},
	{"credit", offsetof(iw_meta_details, credit)},
	{"source", offsetof(iw_meta_details, source)},
	{"copyright", offsetof(iw_meta_details, copyright)},
	{"category", offsetof(iw_meta_details, category)},
	{"subcategory", offsetof(iw_meta_details, sub_category)},
	{"objectname", offsetof(iw_meta_details, object_name)},
	{"datecreated", offsetof(iw_meta_details, date_created)},
	{"city", offsetof(iw_meta_details, city)},
	{"provincestate", offsetof(iw_meta_details, province_or_state)},
	{"country", offsetof(iw_meta_details, country_name)},
	{"transmission", offsetof(iw_meta_details, transmission_reference)},
};

/* Counts a check that each Details field equals the golden line prefix + its name. */
static void wp5_golden_details_check(iw_check_ctx* ctx, iw_view_u8 text, const char* prefix, const iw_meta_details* details)
{
	size_t i;

	for (i = 0; i < sizeof wp5_golden_details_fields / sizeof wp5_golden_details_fields[0]; ++i)
	{
		char key[128], expected[WP5_GOLDEN_TEXT];
		const iw_wstring* field = (const iw_wstring*)((const char*)details + wp5_golden_details_fields[i].offset);

		(void)snprintf(key, sizeof key, "%s%s", prefix, wp5_golden_details_fields[i].name);
		if (wp5_golden_require(ctx, text, key, expected, sizeof expected)) wp5_golden_expect_wide(ctx, key, expected, *field);
	}
}

/* The Details values of the harness's metadata JPEG, read through iw_meta_read_details: first as the JPEG loads, whose IIM the
   legacy never reads, then with fixtures\iim.bin as its IPTC block, against the legacy's getters (meta.NAME and details.NAME). */
static void wp5_golden_details_case(iw_check_ctx* ctx)
{
	iw_arena arena, scratch;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);
	iw_view_u8 iim = iw_view_u8_make(NULL, 0);

	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		iw_image image;

		ctx->checks++;
		if (!wp5_golden_read("fixtures/iim.bin", &arena, &iim))
			iw_test_fail(ctx, "fixtures/iim.bin", __FILE__, __LINE__);
		else if (wp5_golden_load_meta(ctx, &arena, &scratch, &image))
		{
			iw_meta_details details;
			iw_error error;
			iw_status status;

			memset(&error, 0, sizeof error);
			status = iw_meta_read_details(&image, &arena, &details, &error);
			ctx->checks++;
			if (status != IW_OK)
				iw_test_fail(ctx, "iw_meta_read_details", __FILE__, __LINE__);
			else
				wp5_golden_details_check(ctx, text, "meta.", &details);
			image.metadata[IW_META_IPTC] = iim;
			status = iw_meta_read_details(&image, &arena, &details, &error);
			ctx->checks++;
			if (status != IW_OK)
				iw_test_fail(ctx, "iw_meta_read_details", __FILE__, __LINE__);
			else
				wp5_golden_details_check(ctx, text, "details.", &details);
			iw_image_free(&image);
		}
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* Counts a check that a camera value's golden text matches: its %.17g when present, else empty. */
static void wp5_golden_expect_real(iw_check_ctx* ctx, iw_view_u8 text, const char* key, bool present, double value)
{
	char expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];

	if (!wp5_golden_require(ctx, text, key, expected, sizeof expected)) return;
	if (present)
		(void)snprintf(actual, sizeof actual, "%.17g", value);
	else
		actual[0] = '\0';
	wp5_golden_expect(ctx, key, expected, actual);
}

/* Counts a check that a camera number's golden text, the number itself, matches. */
static void wp5_golden_expect_count(iw_check_ctx* ctx, iw_view_u8 text, const char* key, uint32_t value)
{
	char expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];

	if (!wp5_golden_require(ctx, text, key, expected, sizeof expected)) return;
	(void)snprintf(actual, sizeof actual, "%u", (unsigned)value);
	wp5_golden_expect(ctx, key, expected, actual);
}

/* Counts a check that the date taken, as the camera's clock showed it to the millisecond, matches the golden text. */
static void wp5_golden_expect_taken(iw_check_ctx* ctx, iw_view_u8 text, bool present, const FILETIME* taken)
{
	char expected[WP5_GOLDEN_TEXT], actual[WP5_GOLDEN_TEXT];
	FILETIME local;
	SYSTEMTIME st;

	if (!wp5_golden_require(ctx, text, "camera.taken", expected, sizeof expected)) return;
	actual[0] = '\0';
	if (present && FileTimeToLocalFileTime(taken, &local) && FileTimeToSystemTime(&local, &st))
	{
		(void)snprintf(actual, sizeof actual, "%04u-%02u-%02u %02u:%02u:%02u.%03u", (unsigned)st.wYear, (unsigned)st.wMonth,
		               (unsigned)st.wDay, (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
		               (unsigned)st.wMilliseconds);
	}
	wp5_golden_expect(ctx, "camera.taken", expected, actual);
}

/* The camera values of the harness's metadata JPEG, read through iw_meta_read_camera, against the legacy's CameraSettings. */
static void wp5_golden_camera_case(iw_check_ctx* ctx)
{
	iw_arena arena, scratch;
	iw_view_u8 text = iw_view_u8_make(NULL, 0);

	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	if (wp5_golden_load_text(ctx, &arena, &text))
	{
		iw_image image;

		if (wp5_golden_load_meta(ctx, &arena, &scratch, &image))
		{
			iw_meta_camera camera;
			iw_error error;
			iw_status status;

			memset(&error, 0, sizeof error);
			status = iw_meta_read_camera(&image, &arena, &camera, &error);
			ctx->checks++;
			if (status != IW_OK)
			{
				iw_test_fail(ctx, "iw_meta_read_camera", __FILE__, __LINE__);
			}
			else
			{
				wp5_golden_expect_real(ctx, text, "camera.aperture", camera.has_f_number, camera.f_number);
				wp5_golden_expect_count(ctx, text, "camera.iso", camera.has_iso_speed ? camera.iso_speed : 0);
				wp5_golden_expect_count(ctx, text, "camera.whitebalance", camera.white_balance);
				ctx->checks++;
				if (camera.has_white_balance) iw_test_fail(ctx, "the white balance is never read", __FILE__, __LINE__);
				wp5_golden_expect_real(ctx, text, "camera.exposure", camera.has_exposure_time, camera.exposure_time);
				wp5_golden_expect_real(ctx, text, "camera.focal", camera.has_focal_length, camera.focal_length);
				wp5_golden_expect_count(ctx, text, "camera.focal35", camera.focal_length_35mm);
				wp5_golden_expect_taken(ctx, text, camera.has_date_taken, &camera.date_taken);
			}
			iw_image_free(&image);
		}
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

static void wp5_golden_info_panel_case(iw_check_ctx* ctx)
{
	iw_arena arena, scratch;
	iw_arena_init_growable(&arena, 1 << 16);
	iw_arena_init_growable(&scratch, 1 << 16);
	iw_view_u8 iim = {NULL, 0};
	iw_image image;
	if (wp5_golden_read("fixtures/iim.bin", &arena, &iim) && wp5_golden_load_meta(ctx, &arena, &scratch, &image))
	{
		image.metadata[IW_META_IPTC] = iim;
		iw_info_panel panel;
		iw_info_panel_init(&panel);
		iw_info_panel_refresh(&panel, &image, IW_WSTR("meta.jpg"), 2);
		IW_TEST_CHECK(ctx, iw_wstring_eq(panel.camera.text, IW_WSTR(
			"Aperture: f/2.8\nISO: 200\nExposure: 1/250 s\nFocal Length: 35.0 mm (52mm film eq)")));
		IW_TEST_CHECK(ctx, iw_wstring_eq(panel.metadata_text, IW_WSTR(
			"Title: XMP headline\n"
			"Object Name: XMP object name\n"
			"Tags: xmp tag one; \"xmp; tag two\"\n"
			"Category: IIM category one; IIM category two\n"
			"Sub Category: sports; \"xmp; item\"\n"
			"Date Created: 2026-01-03\n"
			"Byline: XMP creator\n"
			"Byline Title: XMP by-line title\n"
			"Caption Writer: IIM caption writer\n"
			"Credit: XMP credit\n"
			"Source: IIM source\n"
			"Copyright: XMP copyright\n"
			"City: XMP city\n"
			"Province/State: IIM province\n"
			"Country: IIM country\n"
			"Instructions: IIM special instructions\n"
			"Transmission Ref: IIM transmission reference")));
		iw_info_panel_free(&panel);
		iw_image_free(&image);
	}
	else
	{
		iw_test_fail(ctx, "the image info fixture loads", __FILE__, __LINE__);
	}
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

static const iw_test_case iw2x_wp5_golden_cases[] = {
	{"DecodeMatchesTheLegacyLibfilesFormats", wp5_golden_libfiles_case},
	{"DecodeMatchesTheLegacyWindowsServiceFormats", wp5_golden_service_case},
	{"EncodedBytesMatchTheLegacyWriters", wp5_golden_encode_case},
	{"LosslessJpegTurnsMatchTheLegacyBytes", wp5_golden_turns_case},
	{"GeneralMetadataMatchesTheLegacyValues", wp5_golden_metadata_case},
	{"DetailsMatchTheLegacyGetters", wp5_golden_details_case},
	{"CameraValuesMatchTheLegacySettings", wp5_golden_camera_case},
	{"ImageInfoMatchesTheLegacyCameraAndMetadataText", wp5_golden_info_panel_case},
	{"MetadataListsMatchTheLegacyRows", wp5_golden_lists_case},
	{"JpegToJpegSaveWritesTheDensityLikeTheLegacy", wp5_golden_density_case},
	{"OrientedJpegDecodesUprightAndSavesTheLegacyBytes", wp5_golden_oriented_case},
	{"FixOrientationOfAPixelTurnMatchesTheLegacy", wp5_golden_fix_case},
};

const iw_test_suite iw2x_wp5_golden = IW_TEST_SUITE("golden", iw2x_wp5_golden_cases);
