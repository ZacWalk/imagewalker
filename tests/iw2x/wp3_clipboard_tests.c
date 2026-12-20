/* WP3 in-app tests: the clipboard's device-independent bitmaps. A picture's CF_DIB keeps its layout, a DIB decodes back to the
   same picture when its layout is one the program keeps, and a DIB that is not one is refused. The reference is Legacy.h
   (CImageBitmapInfoHeader and Image::Copy(HGLOBAL)). The system clipboard is not touched: the cases use the DIB functions only. */

#include "iw_shell.h"
#include "iw_test.h"
#include "wp3_test_support.h"

#include <string.h>

/* The bytes of row y (0 at the top) of a page. */
static uint8_t* wp3_clip_row(const iw_page* page, int32_t y)
{
	return iw_page_row(page, y);
}

/* The DIB's header fields a case reads. */
static bool wp3_clip_header(HGLOBAL dib, BITMAPINFOHEADER* header)
{
	if (GlobalSize(dib) < sizeof *header) return false;
	const BITMAPINFOHEADER* locked = (const BITMAPINFOHEADER*)GlobalLock(dib);
	if (locked == NULL) return false;
	*header = *locked;
	GlobalUnlock(dib);
	return true;
}

static void wp3_clip_24_bit_picture_round_trips(iw_check_ctx* ctx)
{
	iw_image source;
	IW_TEST_CHECK(ctx, wp3_make_picture(&source, IW_PF_24, 3, 2));
	if (source.pages == NULL) return;
	for (int32_t y = 0; y < 2; ++y)
	{
		uint8_t* row = wp3_clip_row(source.pages, y);
		for (int32_t x = 0; x < 3; ++x)
		{
			row[x * 3 + 0] = (uint8_t)(x * 10); /* blue */
			row[x * 3 + 1] = (uint8_t)(y * 20); /* green */
			row[x * 3 + 2] = 100;               /* red */
		}
	}

	HGLOBAL dib = NULL;
	IW_TEST_CHECK(ctx, iw_dib_from_image(&source, &dib) == IW_OK && dib != NULL);
	if (dib != NULL)
	{
		BITMAPINFOHEADER header;
		const bool has_header = wp3_clip_header(dib, &header);
		IW_TEST_CHECK(ctx, has_header);
		if (has_header)
		{
			IW_TEST_CHECK(ctx, header.biSize == sizeof(BITMAPINFOHEADER) && header.biWidth == 3 && header.biHeight == 2);
			IW_TEST_CHECK(ctx, header.biBitCount == 24 && header.biCompression == BI_RGB);
		}

		iw_image decoded;
		iw_image_init(&decoded);
		iw_error error;
		memset(&error, 0, sizeof error);
		IW_TEST_CHECK(ctx, iw_image_from_dib(dib, &decoded, &error) == IW_OK);
		IW_TEST_CHECK(ctx, decoded.page_count == 1 && decoded.pages != NULL);
		if (decoded.page_count == 1 && decoded.pages != NULL)
		{
			const iw_page* page = decoded.pages;
			IW_TEST_CHECK(ctx, page->format == IW_PF_24 && page->width == 3 && page->height == 2);
			bool same = true;
			for (int32_t y = 0; y < 2; ++y)
			{
				const uint8_t* got = wp3_clip_row(page, y);
				const uint8_t* want = wp3_clip_row(source.pages, y);
				same = same && memcmp(got, want, 3 * 3) == 0;
			}
			IW_TEST_CHECK(ctx, same);
		}
		iw_image_free(&decoded);
		GlobalFree(dib);
	}
	iw_image_free(&source);
}

static void wp3_clip_32_bit_picture_comes_back_with_its_colours(iw_check_ctx* ctx)
{
	iw_image source;
	IW_TEST_CHECK(ctx, wp3_make_picture(&source, IW_PF_32, 2, 1));
	if (source.pages == NULL) return;
	uint8_t* row = wp3_clip_row(source.pages, 0);
	const uint8_t pixels[8] = {1, 2, 3, 0, 4, 5, 6, 0};
	memcpy(row, pixels, sizeof pixels);

	HGLOBAL dib = NULL;
	IW_TEST_CHECK(ctx, iw_dib_from_image(&source, &dib) == IW_OK && dib != NULL);
	if (dib != NULL)
	{
		/* A 32-bit DIB is written with BITFIELDS masks, which the program does not read directly: GDI draws it into a 24-bit
		   picture of the same colours. */
		BITMAPINFOHEADER header;
		IW_TEST_CHECK(ctx,
		              wp3_clip_header(dib, &header) && header.biCompression == BI_BITFIELDS && header.biBitCount == 32);
		iw_image decoded;
		iw_image_init(&decoded);
		iw_error error;
		memset(&error, 0, sizeof error);
		IW_TEST_CHECK(ctx, iw_image_from_dib(dib, &decoded, &error) == IW_OK && decoded.page_count == 1);
		if (decoded.page_count == 1 && decoded.pages != NULL)
		{
			IW_TEST_CHECK(ctx,
			              decoded.pages->format == IW_PF_24 && decoded.pages->width == 2 && decoded.pages->height == 1);
			const uint8_t* got = wp3_clip_row(decoded.pages, 0);
			IW_TEST_CHECK(ctx, memcmp(got, pixels, 3) == 0 && memcmp(got + 3, pixels + 4, 3) == 0);
		}
		iw_image_free(&decoded);
		GlobalFree(dib);
	}
	iw_image_free(&source);
}

static void wp3_clip_palette_picture_keeps_its_colours(iw_check_ctx* ctx)
{
	iw_image source;
	IW_TEST_CHECK(ctx, wp3_make_picture(&source, IW_PF_PALETTE8, 2, 2));
	if (source.pages == NULL) return;
	source.pages->palette[1] = 0x00ff0000u;
	source.pages->palette[2] = 0x0000ff00u;
	uint8_t* bottom = wp3_clip_row(source.pages, 1);
	uint8_t* top = wp3_clip_row(source.pages, 0);
	bottom[0] = 1;
	bottom[1] = 2;
	top[0] = 2;
	top[1] = 1;

	HGLOBAL dib = NULL;
	IW_TEST_CHECK(ctx, iw_dib_from_image(&source, &dib) == IW_OK && dib != NULL);
	if (dib != NULL)
	{
		iw_image decoded;
		iw_image_init(&decoded);
		iw_error error;
		memset(&error, 0, sizeof error);
		IW_TEST_CHECK(ctx, iw_image_from_dib(dib, &decoded, &error) == IW_OK && decoded.page_count == 1);
		if (decoded.page_count == 1 && decoded.pages != NULL)
		{
			const iw_page* page = decoded.pages;
			IW_TEST_CHECK(ctx, page->format == IW_PF_PALETTE8 && page->width == 2 && page->height == 2);
			IW_TEST_CHECK(ctx,
			              page->palette != NULL && page->palette[1] == 0x00ff0000u && page->palette[2] == 0x0000ff00u);
			IW_TEST_CHECK(ctx, wp3_clip_row(page, 0)[0] == 2 && wp3_clip_row(page, 1)[1] == 2);
		}
		iw_image_free(&decoded);
		GlobalFree(dib);
	}
	iw_image_free(&source);
}

static void wp3_clip_555_dib_carries_the_legacy_masks(iw_check_ctx* ctx)
{
	iw_image source;
	IW_TEST_CHECK(ctx, wp3_make_picture(&source, IW_PF_555, 2, 1));
	if (source.pages == NULL) return;

	HGLOBAL dib = NULL;
	IW_TEST_CHECK(ctx, iw_dib_from_image(&source, &dib) == IW_OK && dib != NULL);
	if (dib != NULL)
	{
		BITMAPINFOHEADER header;
		IW_TEST_CHECK(ctx,
		              wp3_clip_header(dib, &header) && header.biBitCount == 16 && header.biCompression == BI_BITFIELDS);

		/* The three masks follow the header, as CImageBitmapInfoHeader wrote them: 5-5-5 in the RGB layout. */
		const uint8_t* bytes = (const uint8_t*)GlobalLock(dib);
		const bool has_masks = bytes != NULL && GlobalSize(dib) >= sizeof(BITMAPINFOHEADER) + 3 * sizeof(DWORD);
		IW_TEST_CHECK(ctx, has_masks);
		if (has_masks)
		{
			const DWORD* masks = (const DWORD*)(bytes + sizeof(BITMAPINFOHEADER));
			IW_TEST_CHECK(ctx, masks[0] == 0x7c00u && masks[1] == 0x03e0u && masks[2] == 0x001fu);
		}
		if (bytes != NULL) GlobalUnlock(dib);

		/* A layout that is not kept is drawn by GDI into a 24-bit picture of the same size. */
		iw_image decoded;
		iw_image_init(&decoded);
		iw_error error;
		memset(&error, 0, sizeof error);
		IW_TEST_CHECK(ctx, iw_image_from_dib(dib, &decoded, &error) == IW_OK && decoded.page_count == 1);
		if (decoded.page_count == 1 && decoded.pages != NULL)
		{
			IW_TEST_CHECK(ctx,
			              decoded.pages->format == IW_PF_24 && decoded.pages->width == 2 && decoded.pages->height == 1);
		}
		iw_image_free(&decoded);
		GlobalFree(dib);
	}
	iw_image_free(&source);
}

static void wp3_clip_refuses_a_dib_that_is_not_one(iw_check_ctx* ctx)
{
	HGLOBAL dib = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(BITMAPINFOHEADER));
	IW_TEST_CHECK(ctx, dib != NULL);
	if (dib == NULL) return;
	BITMAPINFOHEADER* header = (BITMAPINFOHEADER*)GlobalLock(dib);
	if (header != NULL)
	{
		header->biSize = 12; /* an OS/2 header: not one the program reads */
		header->biWidth = 2;
		header->biHeight = 2;
		header->biPlanes = 1;
		header->biBitCount = 24;
		GlobalUnlock(dib);
	}

	iw_image out;
	iw_image_init(&out);
	iw_error error;
	memset(&error, 0, sizeof error);
	IW_TEST_CHECK(ctx, iw_image_from_dib(dib, &out, &error) != IW_OK);
	IW_TEST_CHECK(ctx, out.page_count == 0 && out.pages == NULL);
	iw_image_free(&out);
	GlobalFree(dib);
}

static const iw_test_case wp3_clipboard_cases[] = {
	{"TwentyFourBitPictureRoundTripsThroughADib", wp3_clip_24_bit_picture_round_trips},
	{"ThirtyTwoBitPictureComesBackWithItsColours", wp3_clip_32_bit_picture_comes_back_with_its_colours},
	{"PalettePictureKeepsItsColoursThroughADib", wp3_clip_palette_picture_keeps_its_colours},
	{"FifteenBitDibCarriesTheLegacyMasks", wp3_clip_555_dib_carries_the_legacy_masks},
	{"ADibThatIsNotOneIsRefused", wp3_clip_refuses_a_dib_that_is_not_one},
};

const iw_test_suite iw2x_wp3_clipboard = IW_TEST_SUITE("wp3 clipboard", wp3_clipboard_cases);
