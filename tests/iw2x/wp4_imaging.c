/* WP4 imaging tests: the imaging cases of the legacy imagingtests.h, ported to the C API in iw_image.h. Pixels are
   read as the legacy reads them: img_raw_at is GetLine (the stored pixel, alpha kept) and img_render_at is RenderLine
   (opaque, composited over the background). Images are made in memory, so no codec makes a picture here. Every image
   variable is initialised at the top of its case, and each helper fills an image that is already initialised. */

#include "iw_image.h"
#include "iw_test.h"

#include <math.h>
#include <string.h>

enum
{
	IMG_CANVAS = 16,
	IMG_COLOUR_MIN = -100,
	IMG_COLOUR_MAX = 100
};

static const double img_pi = 3.14159265358979323846;
static const iw_progress img_no_progress = {NULL, NULL, NULL};

typedef uint32_t (*img_word_fn)(int32_t x, int32_t y, uint32_t arg);

/* ---- Pixels and images ------------------------------------------------------------------------------------------- */

/* The legacy's PixelAt: the pixel as RenderLine reads it. */
static uint32_t img_render_at(const iw_page* page, int32_t x, int32_t y)
{
	uint32_t word = 0;

	iw_page_render_line(page, y, x, 1, &word);
	return word;
}

/* The legacy's RawPixelAt: the stored pixel, alpha included, as GetLine reads it. */
static uint32_t img_raw_at(const iw_page* page, int32_t x, int32_t y)
{
	uint32_t word = 0;

	iw_page_get_line(page, y, x, 1, &word);
	return word;
}

static int32_t img_abs(int32_t value)
{
	return value < 0 ? -value : value;
}

/* count words from arena, or null when the arena refuses. */
static uint32_t* img_words(iw_arena* arena, size_t count)
{
	return (uint32_t*)iw_arena_array(arena, count, sizeof(uint32_t), 4);
}

/* MakeTestImage's pixel: RGBA(x & 0xFF, y & 0xFF, (x + y) & 0xFF). */
static uint32_t img_gradient_word(int32_t x, int32_t y, uint32_t arg)
{
	(void)arg;
	return iw_word((uint32_t)x & 0xFFu, (uint32_t)y & 0xFFu, (uint32_t)(x + y) & 0xFFu, 0xFFu);
}

/* MakeAlphaImage's pixel: RGBA(40 + (x & 0x3F), 80 + (y & 0x3F), 120, alpha). */
static uint32_t img_alpha_word(int32_t x, int32_t y, uint32_t alpha)
{
	return iw_word(40u + ((uint32_t)x & 0x3Fu), 80u + ((uint32_t)y & 0x3Fu), 120u, alpha);
}

static uint32_t img_uniform_word(int32_t x, int32_t y, uint32_t colour)
{
	(void)x;
	(void)y;
	return colour;
}

/* Opaque white on the first rows, transparent below them. */
static uint32_t img_band_word(int32_t x, int32_t y, uint32_t rows)
{
	(void)x;
	return (uint32_t)y < rows ? iw_word(255u, 255u, 255u, 255u) : iw_word(0u, 0u, 0u, 0u);
}

/* Opaque grey on the first columns, invisible pure red on the rest. */
static uint32_t img_bleed_word(int32_t x, int32_t y, uint32_t columns)
{
	(void)y;
	return (uint32_t)x < columns ? iw_word(128u, 128u, 128u, 255u) : iw_word(255u, 0u, 0u, 0u);
}

/* Opaque on the first columns, transparent on the rest; the colour is the same throughout. */
static uint32_t img_block_word(int32_t x, int32_t y, uint32_t columns)
{
	(void)y;
	return iw_word(200u, 30u, 40u, (uint32_t)x < columns ? 255u : 0u);
}

/* A flat ramp from 10 to 155 across the picture: dark, and short of the top of the scale. */
static uint32_t img_ramp_word(int32_t x, int32_t y, uint32_t arg)
{
	const uint32_t c = 10u + ((uint32_t)x * 145u) / 63u;

	(void)y;
	(void)arg;
	return iw_word(c, c, c, 0u);
}

/* An image of one page, format cx by cy, whose pixel at (x, y) is word(x, y, arg), written a row at a time. */
static iw_status img_make(iw_image* image, iw_pixel_format format, int32_t cx, int32_t cy, img_word_fn word,
                          uint32_t arg)
{
	iw_page page;
	iw_status status = iw_page_alloc(&image->arena, format, 0, 0, cx, cy, &page);
	uint32_t* line;
	int32_t x;
	int32_t y;

	if (status != IW_OK) return status;
	line = img_words(&image->arena, (size_t)cx);
	if (line == NULL) return IW_RESOURCE_LIMIT;
	for (y = 0; y < cy; ++y)
	{
		for (x = 0; x < cx; ++x) line[x] = word(x, y, arg);
		iw_page_set_line(&page, y, 0, cx, line);
	}
	return iw_image_append_page(image, &page);
}

/* FillIndexedTestPage: distinct palette entries, and at (x, y) the index (3x + 5y) mod the entry count. */
static iw_status img_indexed(iw_image* image, iw_pixel_format format, int32_t cx, int32_t cy)
{
	const uint32_t entries = iw_palette_entries(format);
	iw_page page;
	iw_status status = iw_page_alloc(&image->arena, format, 0, 0, cx, cy, &page);
	uint32_t i;
	int32_t x;
	int32_t y;

	if (status != IW_OK) return status;
	for (i = 0; i < entries; ++i) page.palette[i] = iw_word((i * 13u + 7u) & 0xFFu, (i * 7u) & 0xFFu, i, 0xFFu);
	for (y = 0; y < cy; ++y)
	{
		for (x = 0; x < cx; ++x)
		{
			const uint32_t index = ((uint32_t)(x * 3 + y * 5)) % entries;

			iw_page_set_line(&page, y, x, 1, &index);
		}
	}
	return iw_image_append_page(image, &page);
}

/* ---- Edits and rotations ----------------------------------------------------------------------------------------- */

/* An ImageEdits as its default constructor leaves it: zero everywhere and no crop, so the whole picture. */
static void img_edits_neutral(iw_edits* edits)
{
	memset(edits, 0, sizeof *edits);
}

/* ImageEdits::HasCrop: a crop rectangle that is not empty. */
static bool img_edits_has_crop(const iw_edits* edits)
{
	return edits->crop.right > edits->crop.left && edits->crop.bottom > edits->crop.top;
}

/* ImageEdits::HasWarp: straighten or perspective. */
static bool img_edits_has_warp(const iw_edits* edits)
{
	return edits->straighten != 0 || edits->perspective_h != 0 || edits->perspective_v != 0;
}

/* ImageEdits::HasGeometry: a quarter turn, a warp or a crop. */
static bool img_edits_has_geometry(const iw_edits* edits)
{
	return edits->rotate != 0 || img_edits_has_warp(edits) || img_edits_has_crop(edits);
}

/* ImageEdits::IsEmpty: no geometry and no colour. */
static bool img_edits_empty(const iw_edits* edits)
{
	return !img_edits_has_geometry(edits) && edits->brightness == 0 && edits->contrast == 0 && edits->darks == 0 &&
	       edits->midtones == 0 && edits->lights == 0 && edits->saturation == 0 && edits->vibrance == 0 &&
	       edits->temperature == 0 && edits->tint == 0;
}

static bool img_quarter_turn(const iw_page* in, int32_t turns, iw_arena* arena, iw_page* out)
{
	return iw_rotate_page(in, turns, arena, out) == IW_OK;
}

/* The legacy's ConvertTo for one page: a row is read with GetLine into an alpha format and with RenderLine into an
   opaque one, then written with SetLine. iw_image.h declares no conversion, so the tests convert here. */
static iw_status img_convert_page(iw_arena* arena, const iw_page* in, iw_pixel_format format, iw_page* out)
{
	const bool alpha = iw_format_has_alpha(format);
	iw_status status = iw_page_alloc(arena, format, in->left, in->top, in->width, in->height, out);
	uint32_t* line;
	int32_t y;

	if (status != IW_OK) return status;
	line = img_words(arena, (size_t)in->width);
	if (line == NULL) return IW_RESOURCE_LIMIT;
	for (y = 0; y < in->height; ++y)
	{
		if (alpha) iw_page_get_line(in, y, 0, in->width, line);
		else iw_page_render_line(in, y, 0, in->width, line);
		iw_page_set_line(out, y, 0, in->width, line);
	}
	return IW_OK;
}

/* ConvertTo on an initialised image: every page converted, and the image's metadata views kept, as ConvertTo keeps the
   image's own metadata. */
static iw_status img_convert_image(iw_image* out, const iw_image* in, iw_pixel_format format)
{
	size_t i;
	iw_status status = IW_OK;

	for (i = 0; i < in->page_count && status == IW_OK; ++i)
	{
		iw_page page;

		status = img_convert_page(&out->arena, &in->pages[i], format, &page);
		if (status == IW_OK) status = iw_image_append_page(out, &page);
	}
	for (i = 0; i < sizeof out->metadata / sizeof out->metadata[0]; ++i) out->metadata[i] = in->metadata[i];
	return status;
}

static int32_t img_alpha_at(const uint32_t* pixels, int32_t cx, int32_t x, int32_t y)
{
	return iw_b3(pixels[(size_t)y * (size_t)cx + (size_t)x]);
}

/* Opaque pixels with a fully transparent neighbour, inside the picture's border: the fringe the legacy test counts. */
static int32_t img_count_cliffs(const uint32_t* pixels, int32_t cx, int32_t cy)
{
	int32_t count = 0;
	int32_t x;
	int32_t y;

	for (y = 1; y < cy - 1; ++y)
	{
		for (x = 1; x < cx - 1; ++x)
		{
			if (img_alpha_at(pixels, cx, x, y) != 255) continue;
			if (img_alpha_at(pixels, cx, x - 1, y) == 0 || img_alpha_at(pixels, cx, x + 1, y) == 0 ||
			    img_alpha_at(pixels, cx, x, y - 1) == 0 || img_alpha_at(pixels, cx, x, y + 1) == 0)
				count++;
		}
	}
	return count;
}

/* ---- Cases ------------------------------------------------------------------------------------------------------- */

/* The screen path, not the scaler: a minified alpha page must leave the canvas where it is transparent. The legacy drew
   into a stand-in canvas; this draws into a top-down 16 by 16 DIB selected into a memory DC. */
static void MinifyingAnAlphaPageLeavesTheCanvasWhereItIsTransparent(iw_check_ctx* ctx)
{
	/* clrBack, 0x00204060 as a COLORREF, is 0x00604020 as a DIB pixel: red sits in bits 16 to 23. */
	const uint32_t back = 0x00604020u;
	const RECT destination = {0, 0, IMG_CANVAS, IMG_CANVAS};
	iw_image image;
	BITMAPINFO info;
	HDC dc = NULL;
	HBITMAP bitmap = NULL;
	void* bits = NULL;
	iw_status made;
	int32_t x;
	int32_t y;

	iw_image_init(&image);
	made = img_make(&image, IW_PF_32_ALPHA, 64, 64, img_band_word, 64 / 4);
	if (made == IW_OK) image.pages[0].background = 0x00204060u;
	memset(&info, 0, sizeof info);
	info.bmiHeader.biSize = (DWORD)sizeof info.bmiHeader;
	info.bmiHeader.biWidth = IMG_CANVAS;
	info.bmiHeader.biHeight = -IMG_CANVAS;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	dc = CreateCompatibleDC(NULL);
	if (dc != NULL) bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	IW_TEST_CHECK(ctx, made == IW_OK && bitmap != NULL);
	if (made == IW_OK && bitmap != NULL)
	{
		uint32_t* canvas = (uint32_t*)bits;
		HGDIOBJ previous;

		for (y = 0; y < IMG_CANVAS; ++y)
		{
			for (x = 0; x < IMG_CANVAS; ++x) canvas[y * IMG_CANVAS + x] = back;
		}
		previous = SelectObject(dc, bitmap);
		iw_draw_page(dc, &image.pages[0], destination);
		SelectObject(dc, previous);

		/* The band landed, and nothing below it moved. */
		IW_TEST_CHECK_EQ(ctx, iw_b2(canvas[IMG_CANVAS + IMG_CANVAS / 2]), 255);
		for (y = IMG_CANVAS / 2; y < IMG_CANVAS; ++y)
			IW_TEST_CHECK_EQ(ctx, canvas[y * IMG_CANVAS + IMG_CANVAS / 2], back);
	}
	if (bitmap != NULL) DeleteObject(bitmap);
	if (dc != NULL) DeleteDC(dc);
	iw_image_free(&image);
}

static void ImagePagesRoundTripThroughASurfaceLock(iw_check_ctx* ctx)
{
	iw_image image;
	iw_status made;

	iw_image_init(&image);
	made = img_make(&image, IW_PF_32, 64, 48, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		const iw_page* page = &image.pages[0];

		IW_TEST_CHECK_EQ(ctx, image.page_count, 1u);
		IW_TEST_CHECK_EQ(ctx, page->width, 64);
		IW_TEST_CHECK_EQ(ctx, page->height, 48);
		IW_TEST_CHECK_EQ(ctx, iw_b0(img_render_at(page, 10, 20)), 10);
		IW_TEST_CHECK_EQ(ctx, iw_b1(img_render_at(page, 10, 20)), 20);
		IW_TEST_CHECK_EQ(ctx, iw_b2(img_render_at(page, 10, 20)), 30);
	}
	iw_image_free(&image);
}

/* The scaler's accumulator was sized for the box, and the scaled extent, from two MulDivs rounding to nearest, came out
   one pixel past it. The plan is checked for that, and for its bytes fitting the box's slot. The legacy streamed these
   pictures with no pixels; the plan reads only the size and format, so each page here has no bitmap. */
static void AThumbnailNeverOverrunsItsBox(iw_check_ctx* ctx)
{
	static const int32_t sources[] = {4096, 5000, 6000, 8000, 10000, 16384};
	static const iw_size boxes[] = {{200, 200}, {160, 160}, {128, 96}};
	size_t b;
	size_t s;

	for (b = 0; b < sizeof boxes / sizeof boxes[0]; ++b)
	{
		for (s = 0; s < sizeof sources / sizeof sources[0]; ++s)
		{
			iw_image source;
			iw_page page;
			iw_thumb_request request;
			iw_thumb_shape shape = {0};
			iw_error error;
			size_t slot_row = 0;
			bool planned;

			iw_image_init(&source);
			memset(&page, 0, sizeof page);
			page.format = IW_PF_24;
			page.width = sources[s];
			page.height = sources[s];
			page.background = 0xFFFFFFFFu;
			planned = iw_storage_width(IW_PF_24, sources[s], &page.stride) &&
			          iw_image_append_page(&source, &page) == IW_OK;
			request.box_width = boxes[b].cx;
			request.box_height = boxes[b].cy;
			request.high_quality = false;
			planned = planned && iw_thumb_plan(&source, &request, &shape, &error) == IW_OK;
			IW_TEST_CHECK(ctx, planned);
			if (planned)
			{
				IW_TEST_CHECK(ctx, shape.width >= 1 && shape.width <= boxes[b].cx);
				IW_TEST_CHECK(ctx, shape.height >= 1 && shape.height <= boxes[b].cy);
				IW_TEST_CHECK(ctx, iw_thumb_row_bytes(shape.pool, boxes[b].cx, &slot_row));
				IW_TEST_CHECK(ctx, (size_t)shape.stride * (size_t)shape.height <= slot_row * (size_t)boxes[b].cy);
			}
			iw_image_free(&source);
		}
	}
}

static void ScaleProducesTheRequestedSize(iw_check_ctx* ctx)
{
	iw_image image;
	iw_arena arena;
	iw_status made;

	iw_image_init(&image);
	iw_arena_init_growable(&arena, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 64, 48, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		iw_page smaller;
		iw_page larger;
		iw_error error;
		bool scaled = iw_scale_page(&image.pages[0], 16, 12, 0, &arena, &smaller, img_no_progress, &error) == IW_OK;

		IW_TEST_CHECK(ctx, scaled);
		if (scaled)
		{
			IW_TEST_CHECK_EQ(ctx, smaller.width, 16);
			IW_TEST_CHECK_EQ(ctx, smaller.height, 12);
		}
		scaled = iw_scale_page(&image.pages[0], 200, 150, 0, &arena, &larger, img_no_progress, &error) == IW_OK;
		IW_TEST_CHECK(ctx, scaled);
		if (scaled)
		{
			IW_TEST_CHECK_EQ(ctx, larger.width, 200);
			IW_TEST_CHECK_EQ(ctx, larger.height, 150);
		}
	}
	iw_image_free(&image);
	iw_arena_free(&arena);
}

/* Four right angles must land back on the original, which catches an off-by-one in either shear buffer. */
static void FourRotationsReturnTheOriginal(iw_check_ctx* ctx)
{
	iw_image image;
	iw_arena arena;
	iw_page a = {0};
	iw_page b = {0};
	iw_page c = {0};
	iw_page d = {0};
	iw_status made;

	iw_image_init(&image);
	iw_arena_init_growable(&arena, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 40, 24, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		const iw_page* source = &image.pages[0];
		bool turned = img_quarter_turn(source, 1, &arena, &a);

		IW_TEST_CHECK(ctx, turned);
		if (turned)
		{
			IW_TEST_CHECK_EQ(ctx, a.width, 24);
			IW_TEST_CHECK_EQ(ctx, a.height, 40);
		}
		turned = turned && img_quarter_turn(&a, 1, &arena, &b);
		turned = turned && img_quarter_turn(&b, 1, &arena, &c);
		turned = turned && img_quarter_turn(&c, 1, &arena, &d);
		IW_TEST_CHECK(ctx, turned);
		if (turned)
		{
			IW_TEST_CHECK_EQ(ctx, d.width, 40);
			IW_TEST_CHECK_EQ(ctx, d.height, 24);
			IW_TEST_CHECK(ctx, img_render_at(&d, 7, 11) == img_render_at(source, 7, 11));
			IW_TEST_CHECK(ctx, img_render_at(&d, 39, 23) == img_render_at(source, 39, 23));
		}
	}
	iw_image_free(&image);
	iw_arena_free(&arena);
}

/* ItemRotater's Left button and Right button turn the picture as Rotate270 and Rotate90 do, and the JPEG transform's
   agreement with them is WP5. Here each turn is checked against the source pixel it must move: a clockwise quarter turn
   sends (x, y) of a W by H page to (H - 1 - y, x), and a counter-clockwise one sends it to (y, W - 1 - x). */
static void RotateLeftTurnsAPage(iw_check_ctx* ctx)
{
	iw_image image;
	iw_arena arena;
	iw_page left = {0};
	iw_page right = {0};
	iw_status made;

	iw_image_init(&image);
	iw_arena_init_growable(&arena, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 40, 24, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		const iw_page* source = &image.pages[0];
		const bool turned = img_quarter_turn(source, 3, &arena, &left) && img_quarter_turn(source, 1, &arena, &right);

		IW_TEST_CHECK(ctx, turned);
		if (turned)
		{
			IW_TEST_CHECK_EQ(ctx, left.width, 24);
			IW_TEST_CHECK_EQ(ctx, right.width, 24);
			/* Left: (5, 9) comes from (30, 5) and (17, 33) from (6, 17). */
			IW_TEST_CHECK(ctx, img_render_at(&left, 5, 9) == img_render_at(source, 30, 5));
			IW_TEST_CHECK(ctx, img_render_at(&left, 17, 33) == img_render_at(source, 6, 17));
			/* Right: (5, 9) comes from (9, 18) and (17, 33) from (33, 6). */
			IW_TEST_CHECK(ctx, img_render_at(&right, 5, 9) == img_render_at(source, 9, 18));
			IW_TEST_CHECK(ctx, img_render_at(&right, 17, 33) == img_render_at(source, 33, 6));
		}
	}
	iw_image_free(&image);
	iw_arena_free(&arena);
}

/* A crop is geometry: iw_apply_edit_geometry with only a crop, in transformed (here source) coordinates. */
static void CropTakesTheRequestedRectangle(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image cropped;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&cropped);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 64, 48, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		edits.crop.left = 8;
		edits.crop.top = 4;
		edits.crop.right = 40;
		edits.crop.bottom = 28;
		IW_TEST_CHECK(ctx, iw_apply_edit_geometry(&image, &edits, &scratch, &cropped, &error) == IW_OK);
		IW_TEST_CHECK(ctx, cropped.page_count != 0);
		if (cropped.page_count != 0)
		{
			const iw_page* page = &cropped.pages[0];

			IW_TEST_CHECK_EQ(ctx, page->width, 32);
			IW_TEST_CHECK_EQ(ctx, page->height, 24);
			IW_TEST_CHECK(ctx, img_render_at(page, 0, 0) == img_render_at(&image.pages[0], 8, 4));
			IW_TEST_CHECK(ctx, img_render_at(page, 5, 6) == img_render_at(&image.pages[0], 13, 10));
		}
	}
	iw_image_free(&cropped);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* The edit view fits the photo to its pane with this. */
static void FitToRectShrinksAPhotoLargerThanThePane(iw_check_ctx* ctx)
{
	const iw_size source = {1600, 1200};
	const RECT bounds = {0, 0, 880, 660};
	double scale = 0.0;
	const RECT rc = iw_fit_to_rect(source, bounds, &scale);

	IW_TEST_CHECK(ctx, scale > 0.5 && scale < 0.56);
	IW_TEST_CHECK_EQ(ctx, rc.right - rc.left, 880);
	IW_TEST_CHECK_EQ(ctx, rc.bottom - rc.top, 660);
}

/* The fit must not magnify past 100 percent, as the legacy's FitToRect does. */
static void FitToRectNeverMagnifiesAndStaysCentred(iw_check_ctx* ctx)
{
	const iw_size source = {100, 50};
	const RECT bounds = {0, 0, 900, 700};
	double scale = 0.0;
	const RECT rc = iw_fit_to_rect(source, bounds, &scale);

	IW_TEST_CHECK_EQ(ctx, (int32_t)(scale * 100.0 + 0.5), 100);
	IW_TEST_CHECK_EQ(ctx, rc.right - rc.left, 100);
	IW_TEST_CHECK_EQ(ctx, rc.bottom - rc.top, 50);
	IW_TEST_CHECK_EQ(ctx, rc.left, 400);
	IW_TEST_CHECK_EQ(ctx, rc.top, 325);
}

static void FitToRectKeepsTheAspectRatioOfATallImage(iw_check_ctx* ctx)
{
	const iw_size source = {600, 1200};
	const RECT bounds = {0, 0, 800, 600};
	double scale = 0.0;
	const RECT rc = iw_fit_to_rect(source, bounds, &scale);

	IW_TEST_CHECK_EQ(ctx, rc.bottom - rc.top, 600);
	IW_TEST_CHECK_EQ(ctx, rc.right - rc.left, 300);
	IW_TEST_CHECK_EQ(ctx, rc.left, 250);
	IW_TEST_CHECK_EQ(ctx, rc.top, 0);
}

/* Both edit paths used to read pixels back with RenderLine, which composites an alpha page over its background and
   returns a zero alpha byte. The colour edit must keep the stored alpha. */
static void ColourAdjustmentKeepsTheAlphaChannel(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image out;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&out);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32_ALPHA, 32, 24, img_alpha_word, 160);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		edits.brightness = 30;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &out, &error) == IW_OK);
		IW_TEST_CHECK(ctx, out.page_count != 0);
		if (out.page_count != 0)
		{
			IW_TEST_CHECK_EQ(ctx, iw_b3(img_raw_at(&out.pages[0], 5, 5)), 160);
			IW_TEST_CHECK_EQ(ctx, iw_b3(img_raw_at(&out.pages[0], 31, 23)), 160);
		}
	}
	iw_image_free(&out);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

static void StraightenKeepsTheAlphaChannel(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image out;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&out);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32_ALPHA, 64, 64, img_alpha_word, 200);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		IW_TEST_CHECK_EQ(ctx, iw_b3(img_raw_at(&image.pages[0], 32, 32)), 200);
		img_edits_neutral(&edits);
		edits.straighten = 50;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &out, &error) == IW_OK);
		IW_TEST_CHECK(ctx, out.page_count != 0);
		if (out.page_count != 0)
		{
			const iw_page* page = &out.pages[0];
			const int32_t alpha = iw_b3(img_raw_at(page, page->width / 2, page->height / 2));

			/* The centre is always on the picture whatever the angle; the sampler truncates each weighted term. */
			IW_TEST_CHECK(ctx, page->format == IW_PF_32_ALPHA);
			IW_TEST_CHECK(ctx, img_abs(alpha - 200) <= 2);
		}
	}
	iw_image_free(&out);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* An image with no alpha channel has to come out of the warp opaque at its centre. */
static void StraightenLeavesAnOpaqueImageOpaque(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image out;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&out);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 64, 64, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		edits.straighten = 50;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &out, &error) == IW_OK);
		IW_TEST_CHECK(ctx, out.page_count != 0);
		if (out.page_count != 0)
		{
			const iw_page* page = &out.pages[0];

			IW_TEST_CHECK(ctx, iw_b3(img_raw_at(page, page->width / 2, page->height / 2)) >= 253);
		}
	}
	iw_image_free(&out);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* The wedge boundary has to be an alpha ramp, not a cliff, and the empty corner has to be empty. */
static void StraightenLeavesARampAtTheEdgeNotAFringe(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image out;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&out);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 64, 64, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		edits.straighten = 50;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &out, &error) == IW_OK);
		IW_TEST_CHECK(ctx, out.page_count != 0);
		if (out.page_count != 0)
		{
			const iw_page* page = &out.pages[0];
			const int32_t cx = page->width;
			const int32_t cy = page->height;
			uint32_t* pixels = img_words(&scratch, (size_t)cx * (size_t)cy);
			int32_t y;

			IW_TEST_CHECK(ctx, pixels != NULL);
			if (pixels != NULL)
			{
				for (y = 0; y < cy; ++y) iw_page_get_line(page, y, 0, cx, pixels + (size_t)y * (size_t)cx);
				IW_TEST_CHECK_EQ(ctx, img_count_cliffs(pixels, cx, cy), 0);
			}
			IW_TEST_CHECK_EQ(ctx, iw_b3(img_raw_at(page, 0, 0)), 0);
		}
	}
	iw_image_free(&out);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* Interpolating straight alpha averages the RGB of a transparent pixel into its neighbours; the sampler works
   premultiplied, so no red from the invisible half reaches the grey. */
static void StraightenDoesNotBleedTransparentColour(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image out;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&out);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32_ALPHA, 64, 64, img_bleed_word, 32);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		edits.straighten = 20;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &out, &error) == IW_OK);
		IW_TEST_CHECK(ctx, out.page_count != 0);
		if (out.page_count != 0)
		{
			const iw_page* page = &out.pages[0];
			int32_t nRedTinged = 0;
			int32_t x;
			int32_t y;

			for (y = 8; y < page->height - 8; ++y)
			{
				for (x = 8; x < page->width - 8; ++x)
				{
					const uint32_t c = img_raw_at(page, x, y);

					if (iw_b3(c) == 0) continue;
					/* Grey stays grey; any red pulled out of the invisible half shows as a channel spread. */
					if (iw_b0(c) > iw_b1(c) + 8) nRedTinged++;
				}
			}
			IW_TEST_CHECK_EQ(ctx, nRedTinged, 0);
		}
	}
	iw_image_free(&out);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* Straightening turns the picture inside a frame of the same size, so the corners of the frame are empty. The crop
   handles have to stay off them. */
static void CropBoundsShrinkWhenStraightened(iw_check_ctx* ctx)
{
	const iw_size size = {400, 300};
	iw_edits edits;
	RECT rc;

	img_edits_neutral(&edits);
	rc = iw_edit_crop_bounds(&edits, size);
	IW_TEST_CHECK_EQ(ctx, rc.left, 0);
	IW_TEST_CHECK_EQ(ctx, rc.top, 0);
	IW_TEST_CHECK_EQ(ctx, rc.right, 400);
	IW_TEST_CHECK_EQ(ctx, rc.bottom, 300);

	edits.straighten = 50; /* five degrees */
	rc = iw_edit_crop_bounds(&edits, size);
	IW_TEST_CHECK(ctx, rc.right - rc.left < 400);
	IW_TEST_CHECK(ctx, rc.bottom - rc.top < 300);
	IW_TEST_CHECK(ctx, rc.right - rc.left > 300);
	IW_TEST_CHECK(ctx, rc.bottom - rc.top > 200);

	/* Centred, so the same amount comes off each side. */
	IW_TEST_CHECK_EQ(ctx, rc.left, 400 - rc.right);
	IW_TEST_CHECK_EQ(ctx, rc.top, 300 - rc.bottom);
}

/* A picture of straight bands tilted by a known angle has to come back as the angle that undoes it. */
static void AutoStraightenRecoversAKnownTilt(iw_check_ctx* ctx)
{
	static const int32_t tilts[] = {-30, -15, 15, 30};
	size_t i;

	for (i = 0; i < sizeof tilts / sizeof tilts[0]; ++i)
	{
		iw_image image;
		iw_page page;
		iw_edits edits;
		const double angle = ((double)tilts[i] / 10.0) * img_pi / 180.0;
		const double cs = cos(angle);
		const double sn = sin(angle);
		bool made;

		iw_image_init(&image);
		made = iw_page_alloc(&image.arena, IW_PF_24, 0, 0, 320, 240, &page) == IW_OK &&
		       iw_image_append_page(&image, &page) == IW_OK;
		IW_TEST_CHECK(ctx, made);
		if (made)
		{
			int32_t x;
			int32_t y;

			for (y = 0; y < 240; ++y)
			{
				for (x = 0; x < 320; ++x)
				{
					/* The sample point is rotated rather than the picture, so the bands stay hard edged. */
					const double dx = x - 160.0;
					const double dy = y - 120.0;
					const double v = -dx * sn + dy * cs;
					const int32_t band = (int32_t)floor(v / 16.0);
					const uint32_t c = (band & 1) != 0 ? 230u : 25u;
					const uint32_t word = iw_word(c, c, c, 0u);

					iw_page_set_line(&image.pages[0], y, x, 1, &word);
				}
			}
			img_edits_neutral(&edits);
			iw_auto_straighten(&image, &edits);
			IW_TEST_CHECK(ctx, edits.straighten != 0);
			IW_TEST_CHECK(ctx, img_abs(edits.straighten + tilts[i]) <= 3);
		}
		iw_image_free(&image);
	}
}

static void CropBoundsFollowAQuarterTurn(iw_check_ctx* ctx)
{
	const iw_size size = {400, 300};
	iw_edits edits;
	RECT rc;

	img_edits_neutral(&edits);
	edits.rotate = 1;
	rc = iw_edit_crop_bounds(&edits, size);
	IW_TEST_CHECK_EQ(ctx, rc.left, 0);
	IW_TEST_CHECK_EQ(ctx, rc.top, 0);
	IW_TEST_CHECK_EQ(ctx, rc.right, 300);
	IW_TEST_CHECK_EQ(ctx, rc.bottom, 400);
}

/* Every corner of the bounds has to land on the picture. Walking them back through the rotation is what a wrong formula
   fails. */
static void CropBoundsStayInsideTheStraightenedPicture(iw_check_ctx* ctx)
{
	static const int32_t angles[] = {10, 50, 120, 300, 450, -50, -200};
	const iw_size size = {400, 300};
	const double half_x = size.cx / 2.0;
	const double half_y = size.cy / 2.0;
	size_t i;

	for (i = 0; i < sizeof angles / sizeof angles[0]; ++i)
	{
		iw_edits edits;
		RECT rc;
		const double angle = -((double)angles[i] / 10.0) * img_pi / 180.0;
		const double cs = cos(angle);
		const double sn = sin(angle);

		img_edits_neutral(&edits);
		edits.straighten = angles[i];
		rc = iw_edit_crop_bounds(&edits, size);
		{
			const double xs[4] = {rc.left, rc.right, rc.right, rc.left};
			const double ys[4] = {rc.top, rc.top, rc.bottom, rc.bottom};
			size_t j;

			for (j = 0; j < 4; ++j)
			{
				const double dx = xs[j] - half_x;
				const double dy = ys[j] - half_y;
				const double sx = dx * cs - dy * sn + half_x;
				const double sy = dx * sn + dy * cs + half_y;

				IW_TEST_CHECK(ctx, sx >= -1.0 && sx <= size.cx + 1.0);
				IW_TEST_CHECK(ctx, sy >= -1.0 && sy <= size.cy + 1.0);
			}
		}
	}
}

/* Perspective empties a band along one edge of the frame and a wedge at each end of it. The crop bounds have to keep
   off that, so every pixel they enclose is on the picture. */
static void CropBoundsStayInsideThePerspectivePicture(iw_check_ctx* ctx)
{
	static const int32_t sliders[][2] = {{60, 0}, {0, 60}, {-80, 0}, {40, -40}, {100, 0}};
	const iw_size size = {160, 120};
	size_t i;

	for (i = 0; i < sizeof sliders / sizeof sliders[0]; ++i)
	{
		iw_image image;
		iw_image out;
		iw_edits edits;
		iw_arena scratch;
		iw_error error;
		RECT rc;
		iw_status made;

		iw_image_init(&image);
		iw_image_init(&out);
		iw_arena_init_growable(&scratch, 64u * 1024u);
		made = img_make(&image, IW_PF_32, 160, 120, img_gradient_word, 0);
		img_edits_neutral(&edits);
		edits.perspective_h = sliders[i][0];
		edits.perspective_v = sliders[i][1];
		rc = iw_edit_crop_bounds(&edits, size);
		IW_TEST_CHECK(ctx, rc.right - rc.left > 16 && rc.bottom - rc.top > 16);
		if (made == IW_OK && iw_apply_edits(&image, &edits, &scratch, &out, &error) == IW_OK && out.page_count != 0)
		{
			const iw_page* page = &out.pages[0];
			int32_t nEmpty = 0;
			int32_t x;
			int32_t y;

			/* Every pixel the handles can enclose has to be on the picture. */
			for (y = (int32_t)rc.top; y < (int32_t)rc.bottom; ++y)
			{
				for (x = (int32_t)rc.left; x < (int32_t)rc.right; ++x)
				{
					if (iw_b3(img_raw_at(page, x, y)) < 250) nEmpty++;
				}
			}
			IW_TEST_CHECK_EQ(ctx, nEmpty, 0);
		}
		iw_image_free(&out);
		iw_image_free(&image);
		iw_arena_free(&scratch);
	}
}

/* The legacy's free rotations by 10, 30, 100, 200 and 300 degrees. iw_image.h has no arbitrary-angle rotation, and its
   straighten is limited to 45 degrees, so each angle is written as whole quarter turns, clockwise, and the rest
   straightened: 100 is 1 and 10, 200 is 2 and 20, 300 is 3 and 30, in tenths of a degree. The pages are the thing
   checked: a three-page picture keeps its three pages through the turn. */
static void FreeRotationKeepsEveryPage(iw_check_ctx* ctx)
{
	static const int32_t turns[][2] = {{0, 100}, {0, 300}, {1, 100}, {2, 200}, {3, 300}};
	iw_image image;
	iw_arena scratch;
	bool made = true;
	size_t i;
	uint32_t p;

	iw_image_init(&image);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	for (p = 0; p < 3; ++p)
	{
		iw_page page;

		if (iw_page_alloc(&image.arena, IW_PF_32, 0, 0, 40, 24, &page) != IW_OK ||
		    iw_image_append_page(&image, &page) != IW_OK)
			made = false;
	}
	IW_TEST_CHECK_EQ(ctx, image.page_count, 3u);
	for (i = 0; made && i < sizeof turns / sizeof turns[0]; ++i)
	{
		iw_image rotated;
		iw_edits edits;
		iw_error error;

		iw_image_init(&rotated);
		img_edits_neutral(&edits);
		edits.rotate = turns[i][0];
		edits.straighten = turns[i][1];
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &rotated, &error) == IW_OK);
		IW_TEST_CHECK_EQ(ctx, rotated.page_count, 3u);
		iw_image_free(&rotated);
	}
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* filters[0] ("Box Point") declares zero support, so any output centre that did not land exactly on a source pixel
   gathered no samples and came out black. 49 and 61 are chosen because 96/64 and 72/48 map them between source
   pixels. iw_scale_page returns one page, so the legacy's page count is not checked. */
static void ResamplingScalerKeepsTheImageForEveryFilter(iw_check_ctx* ctx)
{
	iw_image image;
	iw_arena arena;
	iw_status made;
	int32_t filter;

	iw_image_init(&image);
	iw_arena_init_growable(&arena, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 64, 48, img_gradient_word, 0);
	/* The legacy's filters 0 to 15 are the C indexes 1 to 16; index 0 is the optimised path. */
	for (filter = 1; made == IW_OK && filter < IW_FILTER_COUNT; ++filter)
	{
		iw_page scaled;
		iw_error error;
		const iw_status status = iw_scale_page(&image.pages[0], 96, 72, filter, &arena, &scaled, img_no_progress,
		                                       &error);

		IW_TEST_CHECK(ctx, status == IW_OK);
		if (status == IW_OK)
		{
			IW_TEST_CHECK_EQ(ctx, scaled.width, 96);
			IW_TEST_CHECK_EQ(ctx, scaled.height, 72);
			/* Source green is the row index, so output row 61 samples source row 40. */
			IW_TEST_CHECK(ctx, iw_b1(img_render_at(&scaled, 49, 61)) > 20);
		}
	}
	iw_image_free(&image);
	iw_arena_free(&arena);
}

/* The filtered scaler creates an alpha page when the source has alpha. It must be read with GetLine, not RenderLine, or
   the test cannot see a transparent pixel. */
static void TheResamplingScalerKeepsTheAlphaChannel(iw_check_ctx* ctx)
{
	iw_image image;
	iw_arena arena;
	iw_status made;
	int32_t filter;

	iw_image_init(&image);
	iw_arena_init_growable(&arena, 64u * 1024u);
	made = img_make(&image, IW_PF_32_ALPHA, 64, 48, img_block_word, 32);
	/* The legacy's filters 1 to 15 are the C indexes 2 to 16. */
	for (filter = 2; made == IW_OK && filter < IW_FILTER_COUNT; ++filter)
	{
		iw_page scaled;
		iw_error error;
		const iw_status status = iw_scale_page(&image.pages[0], 128, 96, filter, &arena, &scaled, img_no_progress,
		                                       &error);

		IW_TEST_CHECK(ctx, status == IW_OK);
		if (status == IW_OK)
		{
			/* Deep inside each block, so no filter's support reaches the boundary. */
			IW_TEST_CHECK(ctx, iw_format_has_alpha(scaled.format));
			IW_TEST_CHECK(ctx, iw_b3(img_raw_at(&scaled, 8, 48)) >= 250);
			IW_TEST_CHECK(ctx, iw_b3(img_raw_at(&scaled, 120, 48)) <= 5);
		}
	}
	iw_image_free(&image);
	iw_arena_free(&arena);
}

/* Every indexed format must survive a set and get round trip for all of its indices, which is what catches a wrong
   sub-byte mask. 37 is deliberately not a multiple of 8. */
static void SubByteIndicesRoundTripForEveryPixel(iw_check_ctx* ctx)
{
	static const iw_pixel_format formats[] = {IW_PF_PALETTE1, IW_PF_PALETTE2, IW_PF_PALETTE4, IW_PF_PALETTE8};
	size_t f;

	for (f = 0; f < sizeof formats / sizeof formats[0]; ++f)
	{
		const uint32_t entries = iw_palette_entries(formats[f]);
		const int32_t cx = 37;
		const int32_t cy = 3;
		iw_image image;
		iw_page page;
		bool made;
		int32_t x;
		int32_t y;

		iw_image_init(&image);
		made = iw_page_alloc(&image.arena, formats[f], 0, 0, cx, cy, &page) == IW_OK &&
		       iw_image_append_page(&image, &page) == IW_OK;
		IW_TEST_CHECK(ctx, made);
		if (made)
		{
			for (y = 0; y < cy; ++y)
			{
				for (x = 0; x < cx; ++x)
				{
					const uint32_t index = (uint32_t)(x + y) % entries;

					iw_page_set_line(&image.pages[0], y, x, 1, &index);
				}
			}
			for (y = 0; y < cy; ++y)
			{
				for (x = 0; x < cx; ++x)
				{
					const uint32_t index = (uint32_t)(x + y) % entries;

					/* Masked as the legacy's GetPixel is, so an alpha byte added on the way out does not count. */
					IW_TEST_CHECK_EQ(ctx, img_raw_at(&image.pages[0], x, y) & 0x00FFFFFFu, index);
				}
			}
		}
		iw_image_free(&image);
	}
}

/* Crop on the palette formats keeps every index: the crop is taken from a page of indices, not of colours. */
static void CropPreservesPaletteIndices(iw_check_ctx* ctx)
{
	static const iw_pixel_format formats[] = {IW_PF_PALETTE1, IW_PF_PALETTE2, IW_PF_PALETTE4, IW_PF_PALETTE8};
	size_t f;

	for (f = 0; f < sizeof formats / sizeof formats[0]; ++f)
	{
		const uint32_t entries = iw_palette_entries(formats[f]);
		iw_image image;
		iw_image cropped;
		iw_edits edits;
		iw_arena scratch;
		iw_error error;
		iw_status made;

		iw_image_init(&image);
		iw_image_init(&cropped);
		iw_arena_init_growable(&scratch, 64u * 1024u);
		made = img_indexed(&image, formats[f], 20, 12);
		IW_TEST_CHECK(ctx, made == IW_OK);
		if (made == IW_OK)
		{
			img_edits_neutral(&edits);
			edits.crop.left = 4;
			edits.crop.top = 3;
			edits.crop.right = 16;
			edits.crop.bottom = 11;
			IW_TEST_CHECK(ctx, iw_apply_edit_geometry(&image, &edits, &scratch, &cropped, &error) == IW_OK);
			IW_TEST_CHECK(ctx, cropped.page_count != 0);
			if (cropped.page_count != 0)
			{
				const iw_page* page = &cropped.pages[0];
				int32_t x;
				int32_t y;

				IW_TEST_CHECK_EQ(ctx, page->width, 12);
				IW_TEST_CHECK_EQ(ctx, page->height, 8);
				for (y = 0; y < 8; ++y)
				{
					for (x = 0; x < 12; ++x)
					{
						const uint32_t index = (uint32_t)((x + 4) * 3 + (y + 3) * 5) % entries;

						IW_TEST_CHECK_EQ(ctx, img_raw_at(page, x, y) & 0x00FFFFFFu, index);
					}
				}
			}
		}
		iw_image_free(&cropped);
		iw_image_free(&image);
		iw_arena_free(&scratch);
	}
}

/* The three quarter turns of a palette page keep every index, at the place the turn sends it. */
static void RotationPreservesPaletteIndices(iw_check_ctx* ctx)
{
	static const iw_pixel_format formats[] = {IW_PF_PALETTE1, IW_PF_PALETTE2, IW_PF_PALETTE4, IW_PF_PALETTE8};
	size_t f;

	for (f = 0; f < sizeof formats / sizeof formats[0]; ++f)
	{
		const uint32_t entries = iw_palette_entries(formats[f]);
		const int32_t cx = 13;
		const int32_t cy = 7;
		iw_image image;
		iw_arena arena;
		iw_page r90 = {0};
		iw_page r180 = {0};
		iw_page r270 = {0};
		iw_status made;

		iw_image_init(&image);
		iw_arena_init_growable(&arena, 64u * 1024u);
		made = img_indexed(&image, formats[f], cx, cy);
		IW_TEST_CHECK(ctx, made == IW_OK);
		if (made == IW_OK)
		{
			const iw_page* source = &image.pages[0];
			const bool turned = img_quarter_turn(source, 1, &arena, &r90) &&
			                    img_quarter_turn(source, 2, &arena, &r180) &&
			                    img_quarter_turn(source, 3, &arena, &r270);

			IW_TEST_CHECK(ctx, turned);
			if (turned)
			{
				int32_t x;
				int32_t y;

				IW_TEST_CHECK_EQ(ctx, r90.width, cy);
				IW_TEST_CHECK_EQ(ctx, r90.height, cx);
				IW_TEST_CHECK_EQ(ctx, r180.width, cx);
				IW_TEST_CHECK_EQ(ctx, r180.height, cy);
				IW_TEST_CHECK_EQ(ctx, r270.width, cy);
				IW_TEST_CHECK_EQ(ctx, r270.height, cx);
				for (y = 0; y < cy; ++y)
				{
					for (x = 0; x < cx; ++x)
					{
						const uint32_t index = ((uint32_t)(x * 3 + y * 5)) % entries;

						IW_TEST_CHECK_EQ(ctx, img_raw_at(&r90, cy - (y + 1), x) & 0x00FFFFFFu, index);
						IW_TEST_CHECK_EQ(ctx, img_raw_at(&r180, cx - (x + 1), cy - (y + 1)) & 0x00FFFFFFu, index);
						IW_TEST_CHECK_EQ(ctx, img_raw_at(&r270, y, cx - (x + 1)) & 0x00FFFFFFu, index);
					}
				}
			}
		}
		iw_image_free(&image);
		iw_arena_free(&arena);
	}
}

/* The right-angle rotations transpose a tile of source rows at a time, so only a page taller than one tile reaches the
   second pass and the short final tile. */
static void RotationIsExactAcrossTileBoundaries(iw_check_ctx* ctx)
{
	static const iw_pixel_format formats[] = {IW_PF_PALETTE1, IW_PF_PALETTE2, IW_PF_PALETTE4, IW_PF_PALETTE8};
	size_t f;

	for (f = 0; f < sizeof formats / sizeof formats[0]; ++f)
	{
		const uint32_t entries = iw_palette_entries(formats[f]);
		const int32_t cx = 13;
		const int32_t cy = 150;
		iw_image image;
		iw_arena arena;
		iw_page r90 = {0};
		iw_page r270 = {0};
		iw_status made;

		iw_image_init(&image);
		iw_arena_init_growable(&arena, 64u * 1024u);
		made = img_indexed(&image, formats[f], cx, cy);
		IW_TEST_CHECK(ctx, made == IW_OK);
		if (made == IW_OK)
		{
			const iw_page* source = &image.pages[0];
			const bool turned = img_quarter_turn(source, 1, &arena, &r90) && img_quarter_turn(source, 3, &arena, &r270);

			IW_TEST_CHECK(ctx, turned);
			if (turned)
			{
				int32_t x;
				int32_t y;

				IW_TEST_CHECK_EQ(ctx, r90.width, cy);
				IW_TEST_CHECK_EQ(ctx, r90.height, cx);
				IW_TEST_CHECK_EQ(ctx, r270.width, cy);
				IW_TEST_CHECK_EQ(ctx, r270.height, cx);
				for (y = 0; y < cy; ++y)
				{
					for (x = 0; x < cx; ++x)
					{
						const uint32_t index = ((uint32_t)(x * 3 + y * 5)) % entries;

						IW_TEST_CHECK_EQ(ctx, img_raw_at(&r90, cy - (y + 1), x) & 0x00FFFFFFu, index);
						IW_TEST_CHECK_EQ(ctx, img_raw_at(&r270, y, cx - (x + 1)) & 0x00FFFFFFu, index);
					}
				}
			}
		}
		iw_image_free(&image);
		iw_arena_free(&arena);
	}
}

/* Mirroring reverses a whole row rather than swapping pixel pairs. An odd width is what catches a centre column
   dropped, or written twice. */
static void MirrorReversesEveryRow(iw_check_ctx* ctx)
{
	const int32_t cx = 37;
	const int32_t cy = 19;
	iw_image image;
	iw_page mirrored;
	iw_arena arena;
	iw_status made;

	iw_image_init(&image);
	iw_arena_init_growable(&arena, 64u * 1024u);
	made = img_make(&image, IW_PF_32, cx, cy, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		const bool ok = iw_mirror_page(&image.pages[0], true, &arena, &mirrored) == IW_OK;
		int32_t x;
		int32_t y;

		IW_TEST_CHECK(ctx, ok);
		if (ok)
		{
			IW_TEST_CHECK_EQ(ctx, mirrored.width, cx);
			IW_TEST_CHECK_EQ(ctx, mirrored.height, cy);
			for (y = 0; y < cy; ++y)
			{
				for (x = 0; x < cx; ++x)
					IW_TEST_CHECK(ctx,
					              img_render_at(&mirrored, x, y) == img_render_at(&image.pages[0], cx - (x + 1), y));
			}
		}
	}
	iw_image_free(&image);
	iw_arena_free(&arena);
}

/* Same shape on a palettised page, where the line the mirror reverses holds indices rather than colours. */
static void MirrorPreservesPaletteIndices(iw_check_ctx* ctx)
{
	const int32_t cx = 13;
	const int32_t cy = 7;
	const uint32_t entries = iw_palette_entries(IW_PF_PALETTE4);
	iw_image image;
	iw_page mirrored;
	iw_arena arena;
	iw_status made;

	iw_image_init(&image);
	iw_arena_init_growable(&arena, 64u * 1024u);
	made = img_indexed(&image, IW_PF_PALETTE4, cx, cy);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		const bool ok = iw_mirror_page(&image.pages[0], true, &arena, &mirrored) == IW_OK;
		int32_t x;
		int32_t y;

		IW_TEST_CHECK(ctx, ok);
		if (ok)
		{
			for (y = 0; y < cy; ++y)
			{
				for (x = 0; x < cx; ++x)
				{
					const uint32_t index = ((uint32_t)((cx - (x + 1)) * 3 + y * 5)) % entries;

					IW_TEST_CHECK_EQ(ctx, img_raw_at(&mirrored, x, y) & 0x00FFFFFFu, index);
				}
			}
		}
	}
	iw_image_free(&image);
	iw_arena_free(&arena);
}

/* Neutral edits must be a pass-through, or every preview rebuild would soften an image nobody has touched yet. */
static void NeutralEditsLeaveEveryPixelAlone(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image result;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&result);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 50, 30, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		IW_TEST_CHECK(ctx, img_edits_empty(&edits));
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &result, &error) == IW_OK);
		IW_TEST_CHECK(ctx, result.page_count != 0);
		if (result.page_count != 0)
		{
			IW_TEST_CHECK_EQ(ctx, result.pages[0].width, 50);
			IW_TEST_CHECK_EQ(ctx, result.pages[0].height, 30);
			IW_TEST_CHECK(ctx, (img_render_at(&result.pages[0], 12, 9) & 0x00FFFFFFu) ==
			                       (img_render_at(&image.pages[0], 12, 9) & 0x00FFFFFFu));
		}
	}
	iw_image_free(&result);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* The tone controls run through one curve; a full negative brightness has to bottom out rather than wrap. */
static void BrightnessMovesEveryChannelAndClamps(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image brighter;
	iw_image darker;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&brighter);
	iw_image_init(&darker);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 50, 30, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		const uint32_t original = img_render_at(&image.pages[0], 12, 9);
		uint32_t lifted;
		uint32_t floored;

		img_edits_neutral(&edits);
		edits.brightness = 50;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &brighter, &error) == IW_OK);
		IW_TEST_CHECK(ctx, brighter.page_count != 0);
		if (brighter.page_count != 0)
		{
			lifted = img_render_at(&brighter.pages[0], 12, 9);
			IW_TEST_CHECK(ctx, iw_b0(lifted) > iw_b0(original));
			IW_TEST_CHECK(ctx, iw_b1(lifted) > iw_b1(original));
			IW_TEST_CHECK(ctx, iw_b2(lifted) > iw_b2(original));
		}

		img_edits_neutral(&edits);
		edits.brightness = IMG_COLOUR_MIN;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &darker, &error) == IW_OK);
		IW_TEST_CHECK(ctx, darker.page_count != 0);
		if (darker.page_count != 0)
		{
			floored = img_render_at(&darker.pages[0], 12, 9);
			IW_TEST_CHECK_EQ(ctx, iw_b0(floored), 0);
			IW_TEST_CHECK_EQ(ctx, iw_b1(floored), 0);
			IW_TEST_CHECK_EQ(ctx, iw_b2(floored), 0);
		}
	}
	iw_image_free(&darker);
	iw_image_free(&brighter);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* The curve stretches about mid grey, so auto colour has to scale its lift by the contrast gain. Without that factor an
   underexposed picture came back underexposed. */
static void AutoColorLiftsAnUnderexposedPicture(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image out;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&out);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_24, 64, 64, img_ramp_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		iw_auto_colour(&image, &edits);
		IW_TEST_CHECK(ctx, edits.contrast > 0 && edits.contrast < IMG_COLOUR_MAX);
		IW_TEST_CHECK(ctx, edits.brightness > 0);
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &out, &error) == IW_OK);
		IW_TEST_CHECK(ctx, out.page_count != 0);
		if (out.page_count != 0)
		{
			double sum = 0.0;
			double mean;
			int32_t x;
			int32_t y;

			for (y = 0; y < 64; ++y)
			{
				for (x = 0; x < 64; ++x) sum += (double)iw_b1(img_render_at(&out.pages[0], x, y));
			}
			/* Mid grey, give or take. Without the gain the mean landed around 93. */
			mean = sum / (64.0 * 64.0);
			IW_TEST_CHECK(ctx, mean > 110.0 && mean < 145.0);
		}
	}
	iw_image_free(&out);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* Saturation at -100 collapses to luminance, so all three channels agree. */
static void FullDesaturationLeavesAGreyImage(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image grey;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&grey);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 50, 30, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		edits.saturation = IMG_COLOUR_MIN;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &grey, &error) == IW_OK);
		IW_TEST_CHECK(ctx, grey.page_count != 0);
		if (grey.page_count != 0)
		{
			const uint32_t c = img_render_at(&grey.pages[0], 12, 9);

			IW_TEST_CHECK_EQ(ctx, iw_b0(c), iw_b1(c));
			IW_TEST_CHECK_EQ(ctx, iw_b1(c), iw_b2(c));
		}
	}
	iw_image_free(&grey);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* A crop is the only part of the stack that changes the extent, and the rectangle it takes is in transformed
   coordinates, not source ones. */
static void CropEditProducesTheRequestedExtent(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image cropped;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&cropped);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 50, 30, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		edits.crop.left = 10;
		edits.crop.top = 5;
		edits.crop.right = 30;
		edits.crop.bottom = 20;
		IW_TEST_CHECK(ctx, img_edits_has_crop(&edits));
		IW_TEST_CHECK(ctx, img_edits_has_geometry(&edits));
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &cropped, &error) == IW_OK);
		IW_TEST_CHECK(ctx, cropped.page_count != 0);
		if (cropped.page_count != 0)
		{
			IW_TEST_CHECK_EQ(ctx, cropped.pages[0].width, 20);
			IW_TEST_CHECK_EQ(ctx, cropped.pages[0].height, 15);
			IW_TEST_CHECK(ctx, (img_render_at(&cropped.pages[0], 0, 0) & 0x00FFFFFFu) ==
			                       (img_render_at(&image.pages[0], 10, 5) & 0x00FFFFFFu));
		}
	}
	iw_image_free(&cropped);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* A quarter turn swaps the extent and is exact: no resampling is involved, so a pixel survives the trip byte for
   byte. */
static void RotateEditSwapsTheExtentWithoutResampling(iw_check_ctx* ctx)
{
	const iw_size source = {50, 30};
	iw_image image;
	iw_image rotated;
	iw_image restored;
	iw_edits edits;
	iw_edits back;
	iw_arena scratch;
	iw_error error;
	iw_status made;
	iw_size size;

	iw_image_init(&image);
	iw_image_init(&rotated);
	iw_image_init(&restored);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 50, 30, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		edits.rotate = 1;
		size = iw_edit_transformed_size(&edits, source);
		IW_TEST_CHECK_EQ(ctx, size.cx, 30);
		IW_TEST_CHECK_EQ(ctx, size.cy, 50);
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &rotated, &error) == IW_OK);
		IW_TEST_CHECK(ctx, rotated.page_count != 0);
		if (rotated.page_count != 0)
		{
			IW_TEST_CHECK_EQ(ctx, rotated.pages[0].width, 30);
			IW_TEST_CHECK_EQ(ctx, rotated.pages[0].height, 50);

			/* Four quarter turns are the identity, so three more turns back are the same picture. */
			img_edits_neutral(&back);
			back.rotate = 3;
			IW_TEST_CHECK(ctx, iw_apply_edits(&rotated, &back, &scratch, &restored, &error) == IW_OK);
			IW_TEST_CHECK(ctx, restored.page_count != 0);
			if (restored.page_count != 0)
			{
				IW_TEST_CHECK_EQ(ctx, restored.pages[0].width, 50);
				IW_TEST_CHECK_EQ(ctx, restored.pages[0].height, 30);
				IW_TEST_CHECK(ctx, (img_render_at(&restored.pages[0], 12, 9) & 0x00FFFFFFu) ==
				                       (img_render_at(&image.pages[0], 12, 9) & 0x00FFFFFFu));
			}
		}
	}
	iw_image_free(&restored);
	iw_image_free(&rotated);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* A straighten goes down the projective path; the frame it was given is what comes back, since only the crop
   changes the extent. */
static void AWarpKeepsTheFrameItWasGiven(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image warped;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&warped);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&image, IW_PF_32, 64, 64, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		img_edits_neutral(&edits);
		IW_TEST_CHECK(ctx, !img_edits_has_warp(&edits));
		edits.straighten = 50; /* five degrees */
		IW_TEST_CHECK(ctx, img_edits_has_warp(&edits));
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &warped, &error) == IW_OK);
		IW_TEST_CHECK(ctx, warped.page_count != 0);
		if (warped.page_count != 0)
		{
			IW_TEST_CHECK_EQ(ctx, warped.pages[0].width, 64);
			IW_TEST_CHECK_EQ(ctx, warped.pages[0].height, 64);
			/* The centre is the fixed point of a rotation about the centre, so the check is within a count, not
			   exact: the gradient is one count a pixel, and the fixed point is half a pixel off for an even width. */
			IW_TEST_CHECK(ctx, img_abs(iw_b0(img_render_at(&warped.pages[0], 32, 32)) -
			                           iw_b0(img_render_at(&image.pages[0], 32, 32))) <= 1);
		}
	}
	iw_image_free(&warped);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

/* The 555 pixel conversion goes through the paired-pixel loops, so odd widths are the interesting case: the pair loop
   consumes two pixels per test. */
static void SixteenBitConversionKeepsEveryPixel(iw_check_ctx* ctx)
{
	static const int32_t widths[] = {16, 17, 31, 32};
	size_t w;

	for (w = 0; w < sizeof widths / sizeof widths[0]; ++w)
	{
		const int32_t cx = widths[w];
		iw_image original;
		iw_image converted;
		iw_status made;
		iw_status status;

		iw_image_init(&original);
		iw_image_init(&converted);
		made = img_make(&original, IW_PF_32, cx, 5, img_gradient_word, 0);
		status = made == IW_OK ? img_convert_image(&converted, &original, IW_PF_555) : made;
		IW_TEST_CHECK(ctx, status == IW_OK);
		if (status == IW_OK)
		{
			int32_t x;
			int32_t y;

			IW_TEST_CHECK_EQ(ctx, converted.pages[0].width, cx);
			for (y = 0; y < 5; ++y)
			{
				for (x = 0; x < cx; ++x)
				{
					const uint32_t want = img_render_at(&original.pages[0], x, y);
					const uint32_t got = img_render_at(&converted.pages[0], x, y);

					/* 555 drops three bits per channel. */
					IW_TEST_CHECK(ctx, img_abs(iw_b0(want) - iw_b0(got)) < 8);
					IW_TEST_CHECK(ctx, img_abs(iw_b1(want) - iw_b1(got)) < 8);
					IW_TEST_CHECK(ctx, img_abs(iw_b2(want) - iw_b2(got)) < 8);
				}
			}
		}
		iw_image_free(&converted);
		iw_image_free(&original);
	}
}

/* The 565 conversion: green keeps six bits, so its tolerance is tighter than red's and blue's. */
static void SixteenBit565ConversionKeepsEveryPixel(iw_check_ctx* ctx)
{
	const int32_t cx = 33;
	iw_image original;
	iw_image converted;
	iw_status made;
	iw_status status;

	iw_image_init(&original);
	iw_image_init(&converted);
	made = img_make(&original, IW_PF_32, cx, 4, img_gradient_word, 0);
	status = made == IW_OK ? img_convert_image(&converted, &original, IW_PF_565) : made;
	IW_TEST_CHECK(ctx, status == IW_OK);
	if (status == IW_OK)
	{
		int32_t x;
		int32_t y;

		IW_TEST_CHECK_EQ(ctx, converted.pages[0].width, cx);
		for (y = 0; y < 4; ++y)
		{
			for (x = 0; x < cx; ++x)
			{
				const uint32_t want = img_render_at(&original.pages[0], x, y);
				const uint32_t got = img_render_at(&converted.pages[0], x, y);

				IW_TEST_CHECK(ctx, img_abs(iw_b0(want) - iw_b0(got)) < 8);
				IW_TEST_CHECK(ctx, img_abs(iw_b1(want) - iw_b1(got)) < 4);
				IW_TEST_CHECK(ctx, img_abs(iw_b2(want) - iw_b2(got)) < 8);
			}
		}
	}
	iw_image_free(&converted);
	iw_image_free(&original);
}

/* The legacy streamed seven passes of rows through SetBitmap, and the last of them is this colour on every row. A whole
   picture has no passes, so this checks the thumbnail of the picture those passes end as: the stream's multi-pass
   overflow has no C form. */
static void ThumbnailWritesItsBottomRow(iw_check_ctx* ctx)
{
	const iw_thumb_request request = {20, 20, true};
	iw_image source;
	iw_arena arena;
	iw_arena scratch;
	iw_status made;

	iw_image_init(&source);
	iw_arena_init_growable(&arena, 64u * 1024u);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	made = img_make(&source, IW_PF_32, 40, 41, img_uniform_word, iw_word(80u, 160u, 240u, 255u));
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		iw_thumb_shape shape;
		iw_error error;
		const iw_status planned = iw_thumb_plan(&source, &request, &shape, &error);

		IW_TEST_CHECK(ctx, planned == IW_OK);
		if (planned == IW_OK)
		{
			const iw_slice_u8 slot = iw_arena_bytes(&arena, (size_t)shape.stride * (size_t)shape.height);
			const iw_status rendered = slot.p != NULL
			                               ? iw_thumb_render(&source, &request, &shape, slot, &scratch, &error)
			                               : IW_RESOURCE_LIMIT;

			IW_TEST_CHECK(ctx, rendered == IW_OK);
			if (rendered == IW_OK)
			{
				const iw_page thumb = iw_thumb_page(&shape, slot);
				const uint32_t bottom = img_render_at(&thumb, 10, thumb.height - 1);

				IW_TEST_CHECK_EQ(ctx, thumb.width, 20);
				IW_TEST_CHECK_EQ(ctx, thumb.height, 20);
				IW_TEST_CHECK_EQ(ctx, iw_b0(bottom), 80);
				IW_TEST_CHECK_EQ(ctx, iw_b1(bottom), 160);
				IW_TEST_CHECK_EQ(ctx, iw_b2(bottom), 240);
			}
		}
	}
	iw_image_free(&source);
	iw_arena_free(&arena);
	iw_arena_free(&scratch);
}

/* ---- Suite ------------------------------------------------------------------------------------------------------- */

/* The loader's format is metadata, not the page's: an 8-bit RLE BMP decodes to 32-bit pages and still reads as 8. A copy
   and an edit keep it, and a picture no loader has touched reads as 24-bit. */
static void OriginalFormatSurvivesCopyAndEdit(iw_check_ctx* ctx)
{
	iw_image image;
	iw_image copied;
	iw_image cropped;
	iw_edits edits;
	iw_arena scratch;
	iw_error error;
	iw_status made;

	iw_image_init(&image);
	iw_image_init(&copied);
	iw_image_init(&cropped);
	iw_arena_init_growable(&scratch, 64u * 1024u);
	IW_TEST_CHECK_EQ(ctx, image.original_format, IW_PF_24);
	made = img_make(&image, IW_PF_32, 50, 30, img_gradient_word, 0);
	IW_TEST_CHECK(ctx, made == IW_OK);
	if (made == IW_OK)
	{
		image.original_format = IW_PF_PALETTE8;
		IW_TEST_CHECK(ctx, iw_image_copy(&copied, &image) == IW_OK);
		IW_TEST_CHECK_EQ(ctx, copied.original_format, IW_PF_PALETTE8);
		img_edits_neutral(&edits);
		edits.crop.left = 10;
		edits.crop.top = 5;
		edits.crop.right = 30;
		edits.crop.bottom = 20;
		IW_TEST_CHECK(ctx, iw_apply_edits(&image, &edits, &scratch, &cropped, &error) == IW_OK);
		IW_TEST_CHECK_EQ(ctx, cropped.original_format, IW_PF_PALETTE8);
	}
	iw_image_free(&cropped);
	iw_image_free(&copied);
	iw_image_free(&image);
	iw_arena_free(&scratch);
}

static const iw_test_case cases[] = {
	{"MinifyingAnAlphaPageLeavesTheCanvasWhereItIsTransparent",
     MinifyingAnAlphaPageLeavesTheCanvasWhereItIsTransparent},
	{"ImagePagesRoundTripThroughASurfaceLock", ImagePagesRoundTripThroughASurfaceLock},
	{"AThumbnailNeverOverrunsItsBox", AThumbnailNeverOverrunsItsBox},
	{"ScaleProducesTheRequestedSize", ScaleProducesTheRequestedSize},
	{"FourRotationsReturnTheOriginal", FourRotationsReturnTheOriginal},
	{"RotateLeftTurnsAPage", RotateLeftTurnsAPage},
	{"CropTakesTheRequestedRectangle", CropTakesTheRequestedRectangle},
	{"FitToRectShrinksAPhotoLargerThanThePane", FitToRectShrinksAPhotoLargerThanThePane},
	{"FitToRectNeverMagnifiesAndStaysCentred", FitToRectNeverMagnifiesAndStaysCentred},
	{"FitToRectKeepsTheAspectRatioOfATallImage", FitToRectKeepsTheAspectRatioOfATallImage},
	{"ColourAdjustmentKeepsTheAlphaChannel", ColourAdjustmentKeepsTheAlphaChannel},
	{"StraightenKeepsTheAlphaChannel", StraightenKeepsTheAlphaChannel},
	{"StraightenLeavesAnOpaqueImageOpaque", StraightenLeavesAnOpaqueImageOpaque},
	{"StraightenLeavesARampAtTheEdgeNotAFringe", StraightenLeavesARampAtTheEdgeNotAFringe},
	{"StraightenDoesNotBleedTransparentColour", StraightenDoesNotBleedTransparentColour},
	{"CropBoundsShrinkWhenStraightened", CropBoundsShrinkWhenStraightened},
	{"AutoStraightenRecoversAKnownTilt", AutoStraightenRecoversAKnownTilt},
	{"CropBoundsFollowAQuarterTurn", CropBoundsFollowAQuarterTurn},
	{"CropBoundsStayInsideTheStraightenedPicture", CropBoundsStayInsideTheStraightenedPicture},
	{"CropBoundsStayInsideThePerspectivePicture", CropBoundsStayInsideThePerspectivePicture},
	{"FreeRotationKeepsEveryPage", FreeRotationKeepsEveryPage},
	{"ResamplingScalerKeepsTheImageForEveryFilter", ResamplingScalerKeepsTheImageForEveryFilter},
	{"TheResamplingScalerKeepsTheAlphaChannel", TheResamplingScalerKeepsTheAlphaChannel},
	{"SubByteIndicesRoundTripForEveryPixel", SubByteIndicesRoundTripForEveryPixel},
	{"CropPreservesPaletteIndices", CropPreservesPaletteIndices},
	{"RotationPreservesPaletteIndices", RotationPreservesPaletteIndices},
	{"RotationIsExactAcrossTileBoundaries", RotationIsExactAcrossTileBoundaries},
	{"MirrorReversesEveryRow", MirrorReversesEveryRow},
	{"MirrorPreservesPaletteIndices", MirrorPreservesPaletteIndices},
	{"NeutralEditsLeaveEveryPixelAlone", NeutralEditsLeaveEveryPixelAlone},
	{"BrightnessMovesEveryChannelAndClamps", BrightnessMovesEveryChannelAndClamps},
	{"AutoColorLiftsAnUnderexposedPicture", AutoColorLiftsAnUnderexposedPicture},
	{"FullDesaturationLeavesAGreyImage", FullDesaturationLeavesAGreyImage},
	{"CropEditProducesTheRequestedExtent", CropEditProducesTheRequestedExtent},
	{"RotateEditSwapsTheExtentWithoutResampling", RotateEditSwapsTheExtentWithoutResampling},
	{"AWarpKeepsTheFrameItWasGiven", AWarpKeepsTheFrameItWasGiven},
	{"SixteenBitConversionKeepsEveryPixel", SixteenBitConversionKeepsEveryPixel},
	{"SixteenBit565ConversionKeepsEveryPixel", SixteenBit565ConversionKeepsEveryPixel},
	{"ThumbnailWritesItsBottomRow", ThumbnailWritesItsBottomRow},
	{"OriginalFormatSurvivesCopyAndEdit", OriginalFormatSurvivesCopyAndEdit},
};

const iw_test_suite iw2x_wp4_imaging = IW_TEST_SUITE("imaging", cases);
