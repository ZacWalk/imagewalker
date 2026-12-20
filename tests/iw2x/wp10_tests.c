/* WP10 in-app checks: the print page geometry for the DEVMODE cases, the one-per-page and too-small layouts, and the tools' output
   names. The geometry values are the legacy's CalcLayout worked out for each page (ViewPrintFolder.cpp); the tools' names are the
   legacy's (ToolDlg.h's MakeUniqueOutputPath and its skipped message). */

#include "iw_base.h"
#include "iw_file.h"
#include "iw_folder.h"
#include "iw_print.h"
#include "iw_test.h"
#include "iw_tool.h"

#include <string.h>
#include <wchar.h>

/* The print settings the geometry checks use: the defaults of the print panel (a 1000 margin a side, three by three, with the
   header, the footer and the page numbers shown). */
static iw_print_settings wp10_defaults(void)
{
	iw_print_settings print;

	memset(&print, 0, sizeof print);
	print.margin.left = 1000;
	print.margin.top = 1000;
	print.margin.right = 1000;
	print.margin.bottom = 1000;
	print.columns = 3;
	print.rows = 3;
	print.show_header = true;
	print.show_footer = true;
	print.show_page_numbers = true;
	return print;
}

static bool wp10_rect_is(const RECT* rc, LONG left, LONG top, LONG right, LONG bottom)
{
	return rc->left == left && rc->top == top && rc->right == right && rc->bottom == bottom;
}

/* A page of 2878 by 4123 device pixels at 360 pixels per inch: the page with no printer. Its margins are 360 pixels a side, the
   padding 20, the footer band 80 and the header band 160, so the cells are 719 by 1054 for a three by three grid. */
static void wp10_print_no_printer_page(iw_check_ctx* ctx)
{
	const iw_print_settings print = wp10_defaults();
	RECT page;
	RECT body;
	RECT cell;
	uint32_t pages = 0;

	IW_TEST_CHECK(ctx, iw_print_layout(&print, 2878, 4123, 360, 360, 10, &page, &body, &pages, &cell));
	IW_TEST_CHECK(ctx, wp10_rect_is(&page, 0, 0, 2878, 4123));
	IW_TEST_CHECK(ctx, wp10_rect_is(&body, 360, 360, 2518, 3763));
	IW_TEST_CHECK(ctx, wp10_rect_is(&cell, 0, 0, 719, 1054));
	IW_TEST_CHECK(ctx, pages == 2);
}

/* 8.5 by 11 inches at 300 pixels per inch: margins 300, padding 17, bands 66 and 134, cells 650 by 833. */
static void wp10_print_letter_page(iw_check_ctx* ctx)
{
	const iw_print_settings print = wp10_defaults();
	RECT page;
	RECT body;
	RECT cell;
	uint32_t pages = 0;

	IW_TEST_CHECK(ctx, iw_print_layout(&print, 2550, 3300, 300, 300, 9, &page, &body, &pages, &cell));
	IW_TEST_CHECK(ctx, wp10_rect_is(&body, 300, 300, 2250, 3000));
	IW_TEST_CHECK(ctx, wp10_rect_is(&cell, 0, 0, 650, 833));
	IW_TEST_CHECK(ctx, pages == 1);
}

/* 11.69 by 8.27 inches (A4 landscape) at 300 pixels per inch, with the bands shown: cells 969 by 560. */
static void wp10_print_a4_landscape_page(iw_check_ctx* ctx)
{
	const iw_print_settings print = wp10_defaults();
	RECT page;
	RECT body;
	RECT cell;
	uint32_t pages = 0;

	IW_TEST_CHECK(ctx, iw_print_layout(&print, 3507, 2481, 300, 300, 10, &page, &body, &pages, &cell));
	IW_TEST_CHECK(ctx, wp10_rect_is(&body, 300, 300, 3207, 2181));
	IW_TEST_CHECK(ctx, wp10_rect_is(&cell, 0, 0, 969, 560));
	IW_TEST_CHECK(ctx, pages == 2);
}

/* The bands take room only when shown: with none, the same page's cells are the whole extents over the grid. */
static void wp10_print_bands_reserved_only_when_shown(iw_check_ctx* ctx)
{
	iw_print_settings print = wp10_defaults();
	RECT cell;

	print.show_header = false;
	print.show_footer = false;
	print.show_page_numbers = false;
	IW_TEST_CHECK(ctx, iw_print_layout(&print, 2878, 4123, 360, 360, 1, NULL, NULL, NULL, &cell));
	IW_TEST_CHECK(ctx, wp10_rect_is(&cell, 0, 0, 719, 1134));
}

/* One per page is a single cell over the whole extents, with a page for each picture. */
static void wp10_print_one_per_page(iw_check_ctx* ctx)
{
	iw_print_settings print = wp10_defaults();
	RECT cell;
	uint32_t pages = 0;

	print.one_per_page = true;
	IW_TEST_CHECK(ctx, iw_print_layout(&print, 2878, 4123, 360, 360, 5, NULL, NULL, &pages, &cell));
	IW_TEST_CHECK(ctx, wp10_rect_is(&cell, 0, 0, 2158, 3163));
	IW_TEST_CHECK(ctx, pages == 5);
}

/* A page whose cells would be under 10 pixels cannot hold a picture: the layout refuses it, as the legacy's CalcLayout does. */
static void wp10_print_too_small_page_is_refused(iw_check_ctx* ctx)
{
	const iw_print_settings print = wp10_defaults();

	IW_TEST_CHECK(ctx, !iw_print_layout(&print, 200, 200, 96, 96, 1, NULL, NULL, NULL, NULL));
}

static void wp10_print_cell_draws_picture_without_annotations(iw_check_ctx* ctx)
{
	const iw_print_settings print = {.background = RGB(255, 255, 255)};
	iw_print_page page = {.print = &print,
	                      .width = 100,
	                      .height = 100,
	                      .columns = 1,
	                      .cell_cx = 100,
	                      .cell_cy = 100,
	                      .thumb_cx = 80,
	                      .thumb_cy = 80,
	                      .padding = 10,
	                      .body = GetStockObject(DEFAULT_GUI_FONT)};
	iw_image image;
	iw_page pixels = {0};
	BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
	                                 .biWidth = 100,
	                                 .biHeight = -100,
	                                 .biPlanes = 1,
	                                 .biBitCount = 32,
	                                 .biCompression = BI_RGB}};
	void* bits = NULL;
	HDC dc = CreateCompatibleDC(NULL);
	HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	iw_image_init(&image);
	iw_arena_init_growable(&page.scratch, 0);
	const bool ready = dc != NULL && bitmap != NULL &&
	                   iw_page_alloc(&image.arena, IW_PF_32, 0, 0, 2, 2, &pixels) == IW_OK;
	IW_TEST_CHECK(ctx, ready);
	if (ready)
	{
		for (int32_t y = 0; y < pixels.height; ++y)
		{
			uint8_t* row = iw_page_row(&pixels, y);
			row[2] = row[6] = 255;
		}
		if (iw_image_append_page(&image, &pixels) != IW_OK)
			iw_test_fail(ctx, "the picture could not be created", __FILE__, __LINE__);
		else
		{
			HGDIOBJ old = SelectObject(dc, bitmap);
			iw_print_page_background(dc, &page);
			iw_print_page_cell(dc, &page, 0, &(iw_item){0}, &image, (iw_progress){0});
			IW_TEST_CHECK_EQ(ctx, GetPixel(dc, 0, 0), RGB(255, 255, 255));
			IW_TEST_CHECK_EQ(ctx, GetPixel(dc, 50, 50), RGB(255, 0, 0));
			SelectObject(dc, old);
		}
	}
	iw_arena_free(&page.scratch);
	iw_image_free(&image);
	if (bitmap != NULL) DeleteObject(bitmap);
	if (dc != NULL) DeleteDC(dc);
}

/* The tools' names: a picture's output takes its loader's extension, as the legacy's SetExtension does. */
static void wp10_tool_output_name_takes_the_loader_extension(iw_check_ctx* ctx)
{
	iw_arena a;
	iw_wstring name;

	iw_arena_init_growable(&a, 1024);
	name = iw_tool_file_name(&a, IW_WSTR("photo.png"), IW_WSTR("JPG"));
	IW_TEST_CHECK(ctx, name.len == 9 && wcsncmp(name.p, L"photo.JPG", 9) == 0);
	iw_arena_free(&a);
}

/* A destination that is the source is reported as skipped, with the legacy's words. */
static void wp10_tool_skipped_text_is_the_legacy_text(iw_check_ctx* ctx)
{
	iw_arena a;
	iw_wstring text;
	const wchar_t* expected = L"Skipped 'a.jpg': the destination is that file itself.";

	iw_arena_init_growable(&a, 1024);
	text = iw_tool_skipped_text(&a, IW_WSTR("a.jpg"));
	IW_TEST_CHECK(ctx, text.len == wcslen(expected) && wcsncmp(text.p, expected, text.len) == 0);
	iw_arena_free(&a);
}

/* When the name is taken, the next free "name (2).ext" is the output, as the legacy's MakeUniqueOutputPath gives it. */
static void wp10_tool_output_path_is_made_unique(iw_check_ctx* ctx)
{
	iw_arena a;
	iw_wstring folder;
	iw_wstring taken;
	iw_wstring path;
	HANDLE file;

	iw_arena_init_growable(&a, 4096);
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	taken = iw_path_join(&a, folder, IW_WSTR("photo.JPG"));
	file = CreateFileW(taken.p, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	IW_TEST_CHECK(ctx, file != INVALID_HANDLE_VALUE);
	if (file != INVALID_HANDLE_VALUE) CloseHandle(file);

	IW_TEST_CHECK(ctx, iw_tool_output_path(&a, folder, IW_WSTR("photo.JPG"), &path));
	IW_TEST_CHECK(ctx, path.len > 13 && wcscmp(path.p + path.len - 13, L"photo (2).JPG") == 0);
	iw_arena_free(&a);
}

static const iw_test_case iw2x_wp10_print_cases[] = {
	{"PrintCellDrawsPictureWithoutAnnotations", wp10_print_cell_draws_picture_without_annotations},
	{"print: the page with no printer", wp10_print_no_printer_page},
	{"print: a letter page at 300 dpi", wp10_print_letter_page},
	{"print: an A4 landscape page at 300 dpi", wp10_print_a4_landscape_page},
	{"print: the bands take room only when shown", wp10_print_bands_reserved_only_when_shown},
	{"print: one per page is one cell and a page per picture", wp10_print_one_per_page},
	{"print: a page too small for a picture is refused", wp10_print_too_small_page_is_refused},
};

static const iw_test_case iw2x_wp10_tool_cases[] = {
	{"tools: an output takes the loader's extension", wp10_tool_output_name_takes_the_loader_extension},
	{"tools: a destination that is the source is skipped with the legacy text",
     wp10_tool_skipped_text_is_the_legacy_text},
	{"tools: a taken output name gets the next free number", wp10_tool_output_path_is_made_unique},
};

const iw_test_suite iw2x_wp10_print = IW_TEST_SUITE("print", iw2x_wp10_print_cases);
const iw_test_suite iw2x_wp10_tool = IW_TEST_SUITE("tool", iw2x_wp10_tool_cases);
