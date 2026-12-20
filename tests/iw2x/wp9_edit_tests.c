/* WP9 edit view checks: the panel's values, ranges and labels; the readout and the canvas's fit; the hit tests, drags and keys on
   the crop; and the save and discard flows through the document, on copies the run made in its own folder. The rules are the
   pure functions of iw_edit_view.h, and the saves go through iw_edit_write, the core Save and Save As share. No dialog or message
   is shown here: the prompts are the view's, and they are not run by the tests. */

#include "iw_codec.h"
#include "iw_doc.h"
#include "iw_edit_view.h"
#include "iw_file.h"
#include "iw_rect.h"
#include "iw_test.h"

#include "resource.h"

#include <string.h>
#include <wchar.h>
#include <windows.h>

static RECT wp9_rect(LONG left, LONG top, LONG right, LONG bottom)
{
	RECT rc = {left, top, right, bottom};

	return rc;
}

static POINT wp9_point(LONG x, LONG y)
{
	POINT pt = {x, y};

	return pt;
}

static bool wp9_same_rect(RECT a, RECT b)
{
	return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

/* Whether a text is the wide string expected, unit by unit. */
static bool wp9_wide_equal(iw_wstring text, const wchar_t* expected)
{
	const size_t n = wcslen(expected);

	return text.len == n && (n == 0 || memcmp(text.p, expected, n * sizeof(wchar_t)) == 0);
}

static iw_progress wp9_progress(void)
{
	iw_progress progress;

	memset(&progress, 0, sizeof progress);
	return progress;
}

static iw_codec_settings wp9_settings(void)
{
	iw_codec_settings settings;

	memset(&settings, 0, sizeof settings);
	settings.quality = 75;
	return settings;
}

/* A picture of width by height, whose pixels carry value, so a save can be told from the picture it replaced. */
static iw_status wp9_picture(iw_image* image, int32_t width, int32_t height, uint32_t value)
{
	iw_page page;
	uint32_t line[64];
	int32_t x;
	int32_t y;
	iw_status status;

	iw_image_init(image);
	status = iw_page_alloc(&image->arena, IW_PF_32_ALPHA, 0, 0, width, height, &page);
	if (status != IW_OK) return status;
	for (y = 0; y < height; ++y)
	{
		for (x = 0; x < width && x < 64; ++x) line[x] = iw_word(value, (uint32_t)(y * 3), (uint32_t)(x * 4), 255);
		iw_page_set_line(&page, y, 0, width < 64 ? width : 64, line);
	}
	image->width = width;
	image->height = height;
	image->original_width = width;
	image->original_height = height;
	image->x_pels_per_meter = 2834;
	image->y_pels_per_meter = 2834;
	return iw_image_append_page(image, &page);
}

/* Saves image as a new PNG at path, through a temporary that is committed under the name. */
static bool wp9_save_new(const iw_image* image, iw_wstring path)
{
	const iw_loader* loader = iw_loader_find(IW_WSTR("png"));
	iw_codec_settings settings = wp9_settings();
	iw_file_temp temp;
	iw_error error;
	iw_progress progress = wp9_progress();

	memset(&temp, 0, sizeof temp);
	memset(&error, 0, sizeof error);
	if (loader == NULL || iw_file_temp_create(&temp, path, IW_WSTR(".iw-output-"), true) != IW_OK) return false;
	if (iw_save_image(image, loader, &settings, &temp, progress, &error) != IW_OK)
	{
		iw_file_temp_abort(&temp);
		return false;
	}
	return iw_file_temp_commit(&temp, progress) == IW_OK;
}

/* Reads the size of the picture at path. */
static bool wp9_dimensions(iw_wstring path, int32_t* width, int32_t* height)
{
	iw_image image;
	iw_error error;
	bool ok = false;

	iw_image_init(&image);
	memset(&error, 0, sizeof error);
	if (iw_load_file(path, NULL, wp9_progress(), &image, &error) == IW_OK && image.page_count != 0)
	{
		*width = image.pages[0].width;
		*height = image.pages[0].height;
		ok = true;
	}
	iw_image_free(&image);
	return ok;
}

/* Appends bytes to a file, so that its stamp no longer matches the one taken when it was read. */
static bool wp9_append(iw_wstring path)
{
	HANDLE file = CreateFileW(path.p, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	DWORD written = 0;
	const char tail[] = "changed";
	bool ok = false;

	if (file == INVALID_HANDLE_VALUE) return false;
	if (SetFilePointer(file, 0, NULL, FILE_END) != INVALID_SET_FILE_POINTER)
		ok = WriteFile(file, tail, (DWORD)sizeof tail, &written, NULL) && written == sizeof tail;
	CloseHandle(file);
	return ok;
}

/* Makes a picture of width by height at path, reads it back as the document's picture with the stamp of that read, and opens
   it in doc. */
static bool wp9_open_copy(iw_doc_state* doc, iw_arena* arena, iw_wstring folder, const wchar_t* name, iw_wstring* path)
{
	iw_image image;
	iw_file_stamp stamp;
	iw_error error;
	bool ok = false;

	*path = iw_path_join(arena, folder, iw_wstring_cstr(name));
	if (wp9_picture(&image, 64, 48, 40) != IW_OK) return false;
	if (wp9_save_new(&image, *path))
	{
		iw_image_free(&image);
		iw_image_init(&image);
		if (iw_load_file(*path, NULL, wp9_progress(), &image, &error) == IW_OK &&
		    iw_file_stamp_take(&stamp, *path, true) == IW_OK &&
		    iw_doc_open(doc, *path, &stamp, &image, &error) == IW_OK)
		{
			ok = true;
		}
	}
	iw_image_free(&image);
	return ok;
}

static bool wp9_open_fixture(iw_check_ctx* ctx, iw_doc_state* doc, iw_arena* arena, const wchar_t* name,
                             iw_wstring* folder, iw_wstring* path)
{
	const bool has_folder = iw_test_temp_folder(folder) == IW_OK;
	IW_TEST_CHECK(ctx, has_folder);
	if (!has_folder)
	{
		return false;
	}
	const bool opened = wp9_open_copy(doc, arena, *folder, name, path);
	IW_TEST_CHECK(ctx, opened);
	return opened;
}

static iw_wstring wp9_no_text(void)
{
	return iw_wstring_make(NULL, 0);
}

/* The slider extents and the zero every new edit starts at. */
static void wp9_edit_slider_ranges_and_defaults(iw_check_ctx* ctx)
{
	/* ImagingEdits.h:28-33 and the legacy's ColorMin, StraightenMin and PerspectiveMin extents. */
	static const int32_t expected[IW_EDIT_SLIDER_COUNT][2] = {
		{-450, 450}, {-100, 100}, {-100, 100}, {-100, 100}, {-100, 100}, {-100, 100},
		{-100, 100}, {-100, 100}, {-100, 100}, {-100, 100}, {-100, 100}, {-100, 100},
	};
	iw_edits edits;
	size_t i;

	iw_edit_values_reset(&edits);
	for (i = 0; i < IW_EDIT_SLIDER_COUNT; ++i)
	{
		int32_t min = 0;
		int32_t max = 0;
		const int32_t value = iw_edit_slider_value(&edits, (iw_edit_slider)i);

		iw_edit_slider_range((iw_edit_slider)i, &min, &max);
		IW_TEST_CHECK(ctx, min == expected[i][0] && max == expected[i][1]);
		IW_TEST_CHECK(ctx, value == 0 && value >= min && value <= max);
	}
	IW_TEST_CHECK(ctx, edits.rotate == 0 && iw_rect_is_empty(edits.crop));
	IW_TEST_CHECK(ctx, !iw_edit_has_changes(&edits, (iw_size){64, 48}));
}

/* The readouts: "0", the straighten row in degrees with one decimal and the degree sign, and the other rows as integers. */
static void wp9_edit_slider_labels_format_as_the_legacy(iw_check_ctx* ctx)
{
	wchar_t text[32];
	size_t n;

	n = iw_edit_slider_text(IW_EDIT_SLIDER_STRAIGHTEN, 0, text, 32);
	IW_TEST_CHECK(ctx, wp9_wide_equal(iw_wstring_make(text, n), L"0"));
	n = iw_edit_slider_text(IW_EDIT_SLIDER_STRAIGHTEN, 37, text, 32);
	IW_TEST_CHECK(ctx, wp9_wide_equal(iw_wstring_make(text, n), L"+3.7\u00B0"));
	n = iw_edit_slider_text(IW_EDIT_SLIDER_STRAIGHTEN, -450, text, 32);
	IW_TEST_CHECK(ctx, wp9_wide_equal(iw_wstring_make(text, n), L"-45.0\u00B0"));
	n = iw_edit_slider_text(IW_EDIT_SLIDER_STRAIGHTEN, 5, text, 32);
	IW_TEST_CHECK(ctx, wp9_wide_equal(iw_wstring_make(text, n), L"+0.5\u00B0"));
	n = iw_edit_slider_text(IW_EDIT_SLIDER_PERSPECTIVE_H, 30, text, 32);
	IW_TEST_CHECK(ctx, wp9_wide_equal(iw_wstring_make(text, n), L"+30"));
	n = iw_edit_slider_text(IW_EDIT_SLIDER_PERSPECTIVE_V, -20, text, 32);
	IW_TEST_CHECK(ctx, wp9_wide_equal(iw_wstring_make(text, n), L"-20"));
	n = iw_edit_slider_text(IW_EDIT_SLIDER_VIBRANCE, 100, text, 32);
	IW_TEST_CHECK(ctx, wp9_wide_equal(iw_wstring_make(text, n), L"+100"));
	n = iw_edit_slider_text(IW_EDIT_SLIDER_TINT, -7, text, 32);
	IW_TEST_CHECK(ctx, wp9_wide_equal(iw_wstring_make(text, n), L"-7"));
}

/* "W x H", a line break, the release's "Showing at" and the percentage, for a picture above the canvas, one that fits, and one
   between. */
static void wp9_edit_readout_gives_the_size_and_percent(iw_check_ctx* ctx)
{
	static const struct
	{
		iw_size size;
		int32_t percent;
	} cases[] = {
		{{1568, 1168}, 50},
		{{200, 100}, 100},
		{{1000, 333}, 78},
	};
	const RECT client = wp9_rect(0, 0, 800, 600);
	iw_arena arena;
	wchar_t zoom[64];
	size_t c;

	iw_arena_init_growable(&arena, 1024);
	IW_TEST_CHECK(ctx, LoadStringW(GetModuleHandleW(NULL), IDS_EDIT_ZOOM, zoom, 64) > 0);
	for (c = 0; c < sizeof cases / sizeof cases[0]; ++c)
	{
		const iw_edit_frame frame = iw_edit_frame_layout(client, cases[c].size, cases[c].size, IW_EDIT_COMPARE_OFF);
		const iw_wstring text = iw_edit_readout(&arena, cases[c].size, frame.scale);
		wchar_t expected[256];
		const int n = swprintf(expected, 256, L"%d x %d\r\n%ls %d%%", (int)cases[c].size.cx, (int)cases[c].size.cy,
		                       zoom, (int)cases[c].percent);

		IW_TEST_CHECK(ctx, n > 0 && wp9_wide_equal(text, expected));
	}
	iw_arena_free(&arena);
}

/* The canvas is the client less an 8-pixel margin, a picture is fitted into it and never enlarged, and a canvas under 32 pixels
   on an axis shows none. */
static void wp9_edit_canvas_fits_the_client_less_a_margin(iw_check_ctx* ctx)
{
	const RECT client = wp9_rect(0, 0, 800, 600);
	const iw_size big = {1568, 1168};
	const iw_size compact = {200, 100};
	iw_edit_frame frame;

	frame = iw_edit_frame_layout(client, big, big, IW_EDIT_COMPARE_OFF);
	IW_TEST_CHECK(ctx, wp9_same_rect(frame.preview, wp9_rect(8, 8, 792, 592)));
	IW_TEST_CHECK(ctx, frame.scale == 0.5);

	frame = iw_edit_frame_layout(client, compact, compact, IW_EDIT_COMPARE_OFF);
	IW_TEST_CHECK(ctx, wp9_same_rect(frame.preview, wp9_rect(300, 250, 500, 350)));
	IW_TEST_CHECK(ctx, frame.scale == 1.0);

	/* A quarter turn is fitted by its transformed size, and a picture that would fit is still not enlarged. */
	frame = iw_edit_frame_layout(client, (iw_size){300, 200}, (iw_size){200, 300}, IW_EDIT_COMPARE_OFF);
	IW_TEST_CHECK(ctx, wp9_same_rect(frame.preview, wp9_rect(300, 150, 500, 450)));
	IW_TEST_CHECK(ctx, frame.scale == 1.0);

	frame = iw_edit_frame_layout(wp9_rect(0, 0, 40, 40), compact, compact, IW_EDIT_COMPARE_OFF);
	IW_TEST_CHECK(ctx, iw_rect_is_empty(frame.preview));
}

/* Side by side halves the canvas, less a 4-pixel gap on each side of the centre, and each half holds its own picture. */
static void wp9_edit_side_by_side_splits_the_canvas(iw_check_ctx* ctx)
{
	const iw_edit_frame frame = iw_edit_frame_layout(wp9_rect(0, 0, 800, 600), (iw_size){200, 100}, (iw_size){200, 100},
	                                                 IW_EDIT_COMPARE_SIDE);

	IW_TEST_CHECK(ctx, wp9_same_rect(frame.before, wp9_rect(102, 250, 302, 350)));
	IW_TEST_CHECK(ctx, wp9_same_rect(frame.preview, wp9_rect(498, 250, 698, 350)));
}

/* A geometry with a split at the middle of a 400 by 300 preview, whose divider is at x 300. */
static iw_edit_geometry wp9_split_geometry(void)
{
	iw_edit_geometry g;

	memset(&g, 0, sizeof g);
	g.frame.preview = wp9_rect(100, 100, 500, 400);
	g.frame.scale = 1.0;
	g.transformed.cx = 400;
	g.transformed.cy = 300;
	g.bounds = wp9_rect(0, 0, 400, 300);
	g.divider = 50;
	g.compare = IW_EDIT_COMPARE_SPLIT;
	g.has_preview = true;
	g.has_before = true;
	return g;
}

/* The divider answers within 10 pixels on its line, and only over the picture. */
static void wp9_edit_divider_is_grabbed_within_ten_pixels(iw_check_ctx* ctx)
{
	iw_edit_geometry g = wp9_split_geometry();

	IW_TEST_CHECK(ctx, iw_edit_divider_x(&g) == 300);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(310, 200)) == IW_EDIT_GRAB_DIVIDER);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(290, 200)) == IW_EDIT_GRAB_DIVIDER);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(311, 200)) == IW_EDIT_GRAB_MOVE);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(289, 200)) == IW_EDIT_GRAB_MOVE);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(300, 500)) == IW_EDIT_GRAB_NONE);
	g.compare = IW_EDIT_COMPARE_OFF;
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(300, 200)) == IW_EDIT_GRAB_MOVE);
}

/* A handle answers within 11 pixels, an edge takes the points beside it, and a corner is taken before an edge it overlaps. */
static void wp9_edit_handles_are_grabbed_within_eleven_pixels(iw_check_ctx* ctx)
{
	iw_edit_geometry g;

	memset(&g, 0, sizeof g);
	g.frame.preview = wp9_rect(0, 0, 400, 300);
	g.frame.scale = 1.0;
	g.transformed.cx = 400;
	g.transformed.cy = 300;
	g.bounds = wp9_rect(0, 0, 400, 300);
	g.crop = wp9_rect(100, 100, 200, 200);
	g.has_preview = true;

	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(111, 111)) == IW_EDIT_GRAB_TOP_LEFT);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(100, 100)) == IW_EDIT_GRAB_TOP_LEFT);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(200, 200)) == IW_EDIT_GRAB_BOTTOM_RIGHT);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(112, 111)) == IW_EDIT_GRAB_TOP);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(89, 150)) == IW_EDIT_GRAB_LEFT);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(88, 150)) == IW_EDIT_GRAB_NONE);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(150, 150)) == IW_EDIT_GRAB_MOVE);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(150, 300)) == IW_EDIT_GRAB_NONE);

	/* A crop of 20 pixels: the point is within 11 of the corner and of the top edge's middle, and the corner wins. */
	g.crop = wp9_rect(100, 100, 120, 120);
	IW_TEST_CHECK(ctx, iw_edit_hit_test(&g, wp9_point(105, 100)) == IW_EDIT_GRAB_TOP_LEFT);
}

/* A press becomes a drag after 3 pixels on either axis, and not before. */
static void wp9_edit_drag_starts_after_three_pixels(iw_check_ctx* ctx)
{
	IW_TEST_CHECK(ctx, !iw_edit_drag_begins(wp9_point(0, 0), wp9_point(2, 2)));
	IW_TEST_CHECK(ctx, iw_edit_drag_begins(wp9_point(0, 0), wp9_point(3, 0)));
	IW_TEST_CHECK(ctx, iw_edit_drag_begins(wp9_point(0, 0), wp9_point(0, -3)));
	IW_TEST_CHECK(ctx, !iw_edit_drag_begins(wp9_point(10, 10), wp9_point(12, 8)));
}

/* A drag that would leave a side under 8 pixels is refused and the crop is kept; a drag past the opposite edge is normalised. */
static void wp9_edit_drag_refuses_a_side_under_eight_pixels(iw_check_ctx* ctx)
{
	iw_edit_geometry g;
	const RECT start = wp9_rect(100, 100, 200, 200);
	RECT out = wp9_rect(1, 2, 3, 4);

	memset(&g, 0, sizeof g);
	g.frame.preview = wp9_rect(0, 0, 400, 300);
	g.frame.scale = 1.0;
	g.transformed.cx = 400;
	g.transformed.cy = 300;
	g.bounds = wp9_rect(0, 0, 400, 300);
	g.has_preview = true;

	IW_TEST_CHECK(ctx,
	              !iw_edit_drag_crop(&g, IW_EDIT_GRAB_RIGHT, start, wp9_point(200, 150), wp9_point(107, 150), &out));
	IW_TEST_CHECK(ctx, wp9_same_rect(out, wp9_rect(1, 2, 3, 4)));
	IW_TEST_CHECK(ctx,
	              iw_edit_drag_crop(&g, IW_EDIT_GRAB_RIGHT, start, wp9_point(200, 150), wp9_point(108, 150), &out));
	IW_TEST_CHECK(ctx, wp9_same_rect(out, wp9_rect(100, 100, 108, 200)));

	IW_TEST_CHECK(ctx, iw_edit_drag_crop(&g, IW_EDIT_GRAB_LEFT, start, wp9_point(100, 150), wp9_point(250, 150), &out));
	IW_TEST_CHECK(ctx, wp9_same_rect(out, wp9_rect(200, 100, 250, 200)));

	IW_TEST_CHECK(ctx, iw_edit_drag_crop(&g, IW_EDIT_GRAB_MOVE, start, wp9_point(150, 150), wp9_point(160, 150), &out));
	IW_TEST_CHECK(ctx, wp9_same_rect(out, wp9_rect(110, 100, 210, 200)));
}

/* The arrows move the crop by one pixel, by ten with Ctrl, and stop at the bounds. */
static void wp9_edit_arrow_keys_move_one_pixel_and_ten_with_ctrl(iw_check_ctx* ctx)
{
	const RECT bounds = wp9_rect(0, 0, 200, 200);
	RECT crop = wp9_rect(10, 10, 50, 50);

	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_RIGHT, false, false));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(11, 10, 51, 50)));
	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_LEFT, false, false));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(10, 10, 50, 50)));
	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_DOWN, false, true));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(10, 20, 50, 60)));
	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_UP, false, true));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(10, 10, 50, 50)));
	IW_TEST_CHECK(ctx, !iw_edit_key_crop(&crop, bounds, VK_SPACE, false, false));

	crop = wp9_rect(3, 10, 43, 50);
	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_LEFT, false, true));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(0, 10, 40, 50)));
}

/* With Shift the arrows move the right and bottom edges, and a side keeps its 8-pixel minimum. */
static void wp9_edit_shift_arrows_move_the_right_and_bottom_edges(iw_check_ctx* ctx)
{
	const RECT bounds = wp9_rect(0, 0, 200, 200);
	RECT crop = wp9_rect(10, 10, 50, 50);

	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_RIGHT, true, false));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(10, 10, 51, 50)));
	crop = wp9_rect(10, 10, 50, 50);
	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_DOWN, true, true));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(10, 10, 50, 60)));
	crop = wp9_rect(10, 10, 50, 50);
	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_LEFT, true, false));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(10, 10, 49, 50)));
	crop = wp9_rect(10, 10, 18, 18);
	IW_TEST_CHECK(ctx, iw_edit_key_crop(&crop, bounds, VK_LEFT, true, false));
	IW_TEST_CHECK(ctx, wp9_same_rect(crop, wp9_rect(10, 10, 18, 18)));
}

/* A quarter turn with no crop of its own is saved at the crop bounds: the turned picture's size. */
static void wp9_edit_unset_crop_result_is_the_crop_bounds(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena scratch;
	iw_image source;
	iw_image result;
	iw_edits edits;
	iw_error error;

	iw_arena_init_growable(&arena, 4096);
	iw_arena_init_growable(&scratch, 64 * 1024);
	memset(&error, 0, sizeof error);
	IW_TEST_CHECK(ctx, wp9_picture(&source, 64, 48, 9) == IW_OK);
	iw_edit_values_reset(&edits);
	edits.rotate = 1;
	iw_image_init(&result);
	IW_TEST_CHECK(ctx, iw_edit_result(&source, &edits, &scratch, &result, &error) == IW_OK);
	IW_TEST_CHECK(ctx, result.page_count == 1 && result.pages[0].width == 48 && result.pages[0].height == 64);

	iw_image_free(&result);
	iw_image_free(&source);
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* The Save changes test: a crop that covers the whole usable picture is not a change; any other crop, turn or colour value is. */
static void wp9_edit_changes_ignore_a_crop_of_the_whole_picture(iw_check_ctx* ctx)
{
	const iw_size size = {64, 48};
	iw_edits edits;

	iw_edit_values_reset(&edits);
	IW_TEST_CHECK(ctx, !iw_edit_has_changes(&edits, size));
	edits.crop = wp9_rect(0, 0, 64, 48);
	IW_TEST_CHECK(ctx, !iw_edit_has_changes(&edits, size));
	edits.crop = wp9_rect(4, 4, 60, 44);
	IW_TEST_CHECK(ctx, iw_edit_has_changes(&edits, size));
	iw_edit_values_reset(&edits);
	edits.rotate = 1;
	IW_TEST_CHECK(ctx, iw_edit_has_changes(&edits, size));
	iw_edit_values_reset(&edits);
	iw_edit_slider_set(&edits, IW_EDIT_SLIDER_BRIGHTNESS, 20);
	IW_TEST_CHECK(ctx, iw_edit_has_changes(&edits, size));
}

/* Save over the copy: the edited picture replaces the file, the document is clean, and the edit is one undo step. */
static void wp9_edit_save_writes_over_the_copy(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena scratch;
	iw_wstring folder;
	iw_wstring path;
	iw_doc_state doc;
	iw_image result;
	iw_edits edits;
	iw_error error;
	iw_codec_settings settings = wp9_settings();
	int32_t width = 0;
	int32_t height = 0;

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	if (!wp9_open_fixture(ctx, &doc, &arena, L"wp9-save.png", &folder, &path))
	{
		iw_arena_free(&arena);
		return;
	}
	iw_arena_init_growable(&scratch, 64 * 1024);

	iw_edit_values_reset(&edits);
	edits.rotate = 1;
	iw_image_init(&result);
	IW_TEST_CHECK(ctx, iw_edit_result(&doc.image, &edits, &scratch, &result, &error) == IW_OK);
	IW_TEST_CHECK(ctx, iw_edit_write(&doc, &result, wp9_no_text(), iw_loader_find(IW_WSTR("png")), &settings, &error) ==
	                       IW_OK);
	IW_TEST_CHECK(ctx, !doc.dirty);
	IW_TEST_CHECK(ctx, doc.undo_count == 1);
	IW_TEST_CHECK(ctx, doc.image.page_count == 1 && doc.image.pages[0].width == 48 && doc.image.pages[0].height == 64);
	IW_TEST_CHECK(ctx, wp9_dimensions(path, &width, &height) && width == 48 && height == 64);

	iw_doc_close(&doc);
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* A file that changed after it was read refuses the Save with the legacy's words. The file is left as it was, and the edit is
   taken back. */
static void wp9_edit_save_over_a_changed_file_is_refused(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena scratch;
	iw_wstring folder;
	iw_wstring path;
	iw_doc_state doc;
	iw_image result;
	iw_edits edits;
	iw_error error;
	iw_file_stamp before;
	iw_file_stamp after;
	iw_codec_settings settings = wp9_settings();

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	if (!wp9_open_fixture(ctx, &doc, &arena, L"wp9-changed.png", &folder, &path))
	{
		iw_arena_free(&arena);
		return;
	}
	iw_arena_init_growable(&scratch, 64 * 1024);
	IW_TEST_CHECK(ctx, wp9_append(path));
	IW_TEST_CHECK(ctx, iw_file_stamp_take(&before, path, true) == IW_OK);

	iw_edit_values_reset(&edits);
	edits.rotate = 1;
	iw_image_init(&result);
	IW_TEST_CHECK(ctx, iw_edit_result(&doc.image, &edits, &scratch, &result, &error) == IW_OK);
	IW_TEST_CHECK(ctx, iw_edit_write(&doc, &result, iw_wstring_make(NULL, 0), iw_loader_find(IW_WSTR("png")), &settings,
	                                 &error) == IW_CHANGED);
	IW_TEST_CHECK(ctx, strcmp(error.text,
	                          "That file changed after it was opened or approved. Save a new copy instead.") == 0);
	IW_TEST_CHECK(ctx, iw_file_stamp_take(&after, path, true) == IW_OK && iw_file_stamp_equal(&before, &after));
	IW_TEST_CHECK(ctx, doc.image.page_count == 1 && doc.image.pages[0].width == 64 && !doc.dirty && doc.undo_count == 0);

	iw_doc_close(&doc);
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* Save As writes the edit as a new file, and the original is left as it was; the document follows the new file. */
static void wp9_edit_save_as_writes_a_new_file_and_keeps_the_original(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena scratch;
	iw_wstring folder;
	iw_wstring path;
	iw_wstring copy;
	iw_doc_state doc;
	iw_image result;
	iw_edits edits;
	iw_error error;
	iw_file_stamp original;
	iw_file_stamp unchanged;
	iw_codec_settings settings = wp9_settings();
	int32_t width = 0;
	int32_t height = 0;

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	if (!wp9_open_fixture(ctx, &doc, &arena, L"wp9-saveas.png", &folder, &path))
	{
		iw_arena_free(&arena);
		return;
	}
	iw_arena_init_growable(&scratch, 64 * 1024);
	IW_TEST_CHECK(ctx, iw_file_stamp_take(&original, path, true) == IW_OK);
	copy = iw_path_join(&arena, folder, IW_WSTR("wp9-saved.png"));

	iw_edit_values_reset(&edits);
	edits.rotate = 1;
	iw_image_init(&result);
	IW_TEST_CHECK(ctx, iw_edit_result(&doc.image, &edits, &scratch, &result, &error) == IW_OK);
	IW_TEST_CHECK(ctx, iw_edit_write(&doc, &result, copy, iw_loader_find(IW_WSTR("png")), &settings, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp9_dimensions(copy, &width, &height) && width == 48 && height == 64);
	IW_TEST_CHECK(ctx, wp9_dimensions(path, &width, &height) && width == 64 && height == 48);
	IW_TEST_CHECK(ctx,
	              iw_file_stamp_take(&unchanged, path, true) == IW_OK && iw_file_stamp_equal(&original, &unchanged));
	IW_TEST_CHECK(ctx, iw_wstring_eq_ci(doc.path, copy) && !doc.dirty);

	iw_doc_close(&doc);
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* Save As never replaces a file: an existing destination is refused with the legacy's words, and neither file nor document
   changes. */
static void wp9_edit_save_as_refuses_an_existing_file(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena scratch;
	iw_wstring folder;
	iw_wstring path;
	iw_wstring other;
	iw_doc_state doc;
	iw_image result;
	iw_image picture;
	iw_edits edits;
	iw_error error;
	iw_file_stamp existing;
	iw_file_stamp taken;
	iw_codec_settings settings = wp9_settings();

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	if (!wp9_open_fixture(ctx, &doc, &arena, L"wp9-existing-source.png", &folder, &path))
	{
		iw_arena_free(&arena);
		return;
	}
	iw_arena_init_growable(&scratch, 64 * 1024);
	other = iw_path_join(&arena, folder, IW_WSTR("wp9-existing.png"));
	IW_TEST_CHECK(ctx, wp9_picture(&picture, 32, 32, 70) == IW_OK);
	IW_TEST_CHECK(ctx, wp9_save_new(&picture, other));
	iw_image_free(&picture);
	IW_TEST_CHECK(ctx, iw_file_stamp_take(&existing, other, true) == IW_OK);

	iw_edit_values_reset(&edits);
	edits.rotate = 1;
	iw_image_init(&result);
	IW_TEST_CHECK(ctx, iw_edit_result(&doc.image, &edits, &scratch, &result, &error) == IW_OK);
	IW_TEST_CHECK(ctx,
	              iw_edit_write(&doc, &result, other, iw_loader_find(IW_WSTR("png")), &settings, &error) == IW_EXISTS);
	IW_TEST_CHECK(ctx, strcmp(error.text, "Save As does not replace existing files. Choose a new filename.") == 0);
	IW_TEST_CHECK(ctx, iw_file_stamp_take(&taken, other, true) == IW_OK && iw_file_stamp_equal(&existing, &taken));
	IW_TEST_CHECK(ctx, doc.image.page_count == 1 && doc.image.pages[0].width == 64 && !doc.dirty && doc.undo_count == 0);
	IW_TEST_CHECK(ctx, iw_wstring_eq_ci(doc.path, path));

	iw_doc_close(&doc);
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* Discard writes nothing: the edits are set and replayed in memory, then reset, and the file and the document are untouched. */
static void wp9_edit_discard_writes_nothing(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena scratch;
	iw_wstring folder;
	iw_wstring path;
	iw_doc_state doc;
	iw_image preview;
	iw_edits edits;
	iw_error error;
	iw_file_stamp stamp;
	iw_file_stamp before;
	const iw_size size = {64, 48};

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	if (!wp9_open_fixture(ctx, &doc, &arena, L"wp9-discard.png", &folder, &path))
	{
		iw_arena_free(&arena);
		return;
	}
	iw_arena_init_growable(&scratch, 64 * 1024);
	IW_TEST_CHECK(ctx, iw_file_stamp_take(&before, path, true) == IW_OK);

	iw_edit_values_reset(&edits);
	edits.rotate = 1;
	iw_edit_slider_set(&edits, IW_EDIT_SLIDER_BRIGHTNESS, 20);
	IW_TEST_CHECK(ctx, iw_edit_has_changes(&edits, size));
	iw_image_init(&preview);
	IW_TEST_CHECK(ctx, iw_edit_result(&doc.image, &edits, &scratch, &preview, &error) == IW_OK);
	iw_image_free(&preview);

	iw_edit_values_reset(&edits);
	IW_TEST_CHECK(ctx, !iw_edit_has_changes(&edits, size));
	IW_TEST_CHECK(ctx, iw_file_stamp_take(&stamp, path, true) == IW_OK && iw_file_stamp_equal(&before, &stamp));
	IW_TEST_CHECK(ctx, doc.image.page_count == 1 && doc.image.pages[0].width == 64 && !doc.dirty && doc.undo_count == 0);

	iw_doc_close(&doc);
	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

static const iw_test_case iw2x_wp9_edit_cases[] = {
	{"SliderRangesAndDefaults", wp9_edit_slider_ranges_and_defaults},
	{"SliderLabelsFormatAsTheLegacy", wp9_edit_slider_labels_format_as_the_legacy},
	{"ReadoutGivesTheSizeAndPercent", wp9_edit_readout_gives_the_size_and_percent},
	{"CanvasFitsTheClientLessAMargin", wp9_edit_canvas_fits_the_client_less_a_margin},
	{"SideBySideSplitsTheCanvas", wp9_edit_side_by_side_splits_the_canvas},
	{"DividerIsGrabbedWithinTenPixels", wp9_edit_divider_is_grabbed_within_ten_pixels},
	{"HandlesAreGrabbedWithinElevenPixels", wp9_edit_handles_are_grabbed_within_eleven_pixels},
	{"DragStartsAfterThreePixels", wp9_edit_drag_starts_after_three_pixels},
	{"DragRefusesASideUnderEightPixels", wp9_edit_drag_refuses_a_side_under_eight_pixels},
	{"ArrowKeysMoveOnePixelAndTenWithCtrl", wp9_edit_arrow_keys_move_one_pixel_and_ten_with_ctrl},
	{"ShiftArrowsMoveTheRightAndBottomEdges", wp9_edit_shift_arrows_move_the_right_and_bottom_edges},
	{"UnsetCropResultIsTheCropBounds", wp9_edit_unset_crop_result_is_the_crop_bounds},
	{"ChangesIgnoreACropOfTheWholePicture", wp9_edit_changes_ignore_a_crop_of_the_whole_picture},
	{"SaveOverTheCopyWritesTheEdit", wp9_edit_save_writes_over_the_copy},
	{"SaveOverAChangedFileIsRefused", wp9_edit_save_over_a_changed_file_is_refused},
	{"SaveAsWritesANewFileAndKeepsTheOriginal", wp9_edit_save_as_writes_a_new_file_and_keeps_the_original},
	{"SaveAsRefusesAnExistingFile", wp9_edit_save_as_refuses_an_existing_file},
	{"DiscardWritesNothing", wp9_edit_discard_writes_nothing},
};

const iw_test_suite iw2x_wp9_edit = IW_TEST_SUITE("edit", iw2x_wp9_edit_cases);
