/* WP8 checks: the items pane's cell geometry at five window sizes for the four layouts, the splitter's proportion arithmetic, and
   the size text of the folder's annotations and tool tips.

   The expected cells are ViewFolderLayout.h's formulas: the
   normal cell is the picture box plus eight pixels, with one text line of the annotation overlapping its foot; the grid's columns
   fill the client width and its rows follow; the matrix cell is at least 18 pixels and at most one and a half times its start; the
   film strip shows pictures only, and a folder sits four cells below the strip; the detail rows are uniform in 2.3. No dump of
   the legacy FolderLayout templates backs them, so these checks are the formulas' own, and the report says so. */

#include "iw_folder_pane.h"
#include "iw_splitter.h"
#include "iw_status.h"
#include "iw_test.h"

#include <stdint.h>
#include <string.h>
#include <wchar.h>

#define WP8_SIZES 5
#define WP8_BOX 200
#define WP8_TEXT_EXTENT 16
#define WP8_COUNT 37
/* The normal cell's padding: four paddings, as the legacy FolderLayout::Init adds them. */
#define WP8_CELL_PAD 8
/* The matrix's start: the larger box side plus its padding, and the least cell it shrinks to. */
#define WP8_MATRIX_START (WP8_BOX + 2)
#define WP8_MATRIX_MIN 18

static const SIZE wp8_client[WP8_SIZES] = {{320, 240}, {640, 480}, {800, 600}, {1024, 768}, {1280, 1024}};

static void wp8_input(iw_layout_input* in, iw_folder_view view, size_t count, int size)
{
	memset(in, 0, sizeof *in);
	in->view = view;
	in->box.cx = WP8_BOX;
	in->box.cy = WP8_BOX;
	in->annotations = 1;
	in->text_extent = WP8_TEXT_EXTENT;
	in->client = wp8_client[size];
	in->count = count;
}

/* The normal grid: every cell is the box plus eight, the columns are the client width's share, each item sits at its row and column,
   and the scroll extent is the grid's. */
static void wp8_normal_cells_at_five_sizes(iw_check_ctx* ctx)
{
	for (int size = 0; size < WP8_SIZES; ++size)
	{
		iw_arena arena;
		iw_arena_init_growable(&arena, 16 * 1024);
		iw_layout_input in;
		wp8_input(&in, IW_FOLDER_VIEW_NORMAL, WP8_COUNT, size);
		iw_layout layout;
		IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
		IW_TEST_CHECK(ctx, layout.cell.cx == WP8_BOX + WP8_CELL_PAD);
		IW_TEST_CHECK(ctx, layout.cell.cy == WP8_BOX + WP8_CELL_PAD);

		const int32_t columns = wp8_client[size].cx / layout.cell.cx > 0 ? wp8_client[size].cx / layout.cell.cx : 1;
		const int32_t rows = (WP8_COUNT + columns - 1) / columns;
		IW_TEST_CHECK(ctx, layout.columns == columns);
		IW_TEST_CHECK(ctx, layout.scroll_all.cx == columns * layout.cell.cx);
		IW_TEST_CHECK(ctx, layout.scroll_all.cy == rows * layout.cell.cy);
		for (int32_t i = 0; i < WP8_COUNT; ++i)
		{
			const POINT at = iw_layout_point(&layout, (size_t)i);
			IW_TEST_CHECK(ctx, at.x == (i % columns) * layout.cell.cx);
			IW_TEST_CHECK(ctx, at.y == (i / columns) * layout.cell.cy);
		}
		iw_arena_free(&arena);
	}
}

/* The focus item's rectangle takes its text in: a name wider than the cell widens the rectangle, and the rectangle still holds the
   cell. */
static void wp8_focus_rectangle_takes_its_text(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena_init_growable(&arena, 16 * 1024);
	iw_layout_input in;
	wp8_input(&in, IW_FOLDER_VIEW_NORMAL, WP8_COUNT, 2);
	iw_layout layout;
	IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
	const SIZE wide = {layout.cell.cx + 92, WP8_TEXT_EXTENT};
	const RECT plain = iw_layout_item_rect(&layout, 0, false, wide);
	const RECT focus = iw_layout_item_rect(&layout, 0, true, wide);
	IW_TEST_CHECK(ctx, plain.right - plain.left == layout.cell.cx);
	IW_TEST_CHECK(ctx, focus.right - focus.left > layout.cell.cx);
	IW_TEST_CHECK(ctx, focus.left <= plain.left && focus.right >= plain.right);
	iw_arena_free(&arena);
}

/* The matrix's cells fit the window: at least the minimum, at most one and a half times the start, and the grid fits the client
   area's width whenever the cells are larger than the minimum. */
static void wp8_matrix_cells_fit_the_window(iw_check_ctx* ctx)
{
	for (int size = 0; size < WP8_SIZES; ++size)
	{
		iw_arena arena;
		iw_arena_init_growable(&arena, 16 * 1024);
		iw_layout_input in;
		wp8_input(&in, IW_FOLDER_VIEW_MATRIX, WP8_COUNT, size);
		iw_layout layout;
		IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
		IW_TEST_CHECK(ctx, layout.cell.cx >= WP8_MATRIX_MIN);
		IW_TEST_CHECK(ctx, layout.cell.cy >= WP8_MATRIX_MIN);
		IW_TEST_CHECK(ctx, layout.cell.cy <= (WP8_MATRIX_START * 3) / 2);
		if (layout.cell.cx > WP8_MATRIX_MIN)
		{
			IW_TEST_CHECK(ctx, layout.columns * layout.cell.cx <= wp8_client[size].cx);
		}
		iw_arena_free(&arena);
	}
}

static void wp8_matrix_thumbnails_crop_and_zoom_cached_pixels(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena_init_growable(&arena, 16 * 1024);
	iw_layout_input in;
	wp8_input(&in, IW_FOLDER_VIEW_MATRIX, 400, 0);
	iw_layout layout;
	IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
	const SIZE thumbnails[] = {{200, 100}, {100, 200}, {200, 200}, {10, 100}, {100, 10}, {8, 8}};
	for (size_t i = 0; i < sizeof thumbnails / sizeof thumbnails[0]; i++)
	{
		int32_t previous_width = 0;
		int32_t previous_height = 0;
		for (int32_t zoom = 0; zoom <= 100; zoom += 20)
		{
			RECT crop;
			const RECT destination = iw_layout_thumbnail_rect(&layout, 17, thumbnails[i], zoom, &crop);
			const int32_t width = destination.right - destination.left;
			const int32_t height = destination.bottom - destination.top;
			IW_TEST_CHECK(ctx, width <= thumbnails[i].cx && height <= thumbnails[i].cy);
			IW_TEST_CHECK(ctx, width >= previous_width && height >= previous_height);
			IW_TEST_CHECK(ctx, crop.left >= destination.left && crop.right <= destination.right);
			IW_TEST_CHECK(ctx, crop.top >= destination.top && crop.bottom <= destination.bottom);
			if (zoom == 0)
			{
				const RECT cell = iw_layout_item_rect(&layout, 17, false, (SIZE){0, 0});
				IW_TEST_CHECK(ctx, crop.left >= cell.left && crop.right <= cell.right);
				IW_TEST_CHECK(ctx, crop.top >= cell.top && crop.bottom <= cell.bottom);
				if (i < 3)
				{
					IW_TEST_CHECK(ctx, crop.right - crop.left == crop.bottom - crop.top);
				}
			}
			if (zoom == 100)
			{
				IW_TEST_CHECK(ctx, width == thumbnails[i].cx && height == thumbnails[i].cy);
				IW_TEST_CHECK(ctx, EqualRect(&destination, &crop));
			}
			previous_width = width;
			previous_height = height;
		}
	}
	in.view = IW_FOLDER_VIEW_NORMAL;
	in.box = (SIZE){64, 64};
	IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
	RECT crop;
	const RECT fitted = iw_layout_thumbnail_rect(&layout, 0, (SIZE){200, 100}, 0, &crop);
	IW_TEST_CHECK(ctx, fitted.right - fitted.left == 64 && fitted.bottom - fitted.top == 32);
	IW_TEST_CHECK(ctx, EqualRect(&fitted, &crop));
	iw_arena_free(&arena);
}

/* The film strip: pictures only, one slot each in order; a folder that is not a picture is parked four cells down. */
static void wp8_film_strip_shows_pictures_only(iw_check_ctx* ctx)
{
	for (int size = 0; size < WP8_SIZES; ++size)
	{
		iw_arena arena;
		iw_arena_init_growable(&arena, 16 * 1024);
		iw_layout_input in;
		wp8_input(&in, IW_FOLDER_VIEW_NORMAL, WP8_COUNT, size);
		in.strip = true;
		uint8_t picture[WP8_COUNT];
		int32_t slot = 0;
		for (int32_t i = 0; i < WP8_COUNT; ++i)
		{
			picture[i] = (uint8_t)(i % 3 != 0);
			if (picture[i] != 0) slot++;
		}
		in.picture = picture;
		iw_layout layout;
		IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
		IW_TEST_CHECK(ctx, layout.cell.cx == WP8_BOX + WP8_CELL_PAD);
		IW_TEST_CHECK(ctx, layout.columns == slot);

		int32_t next = 0;
		for (int32_t i = 0; i < WP8_COUNT; ++i)
		{
			const POINT at = iw_layout_point(&layout, (size_t)i);
			if (picture[i] != 0)
			{
				IW_TEST_CHECK(ctx, at.x == next * layout.cell.cx);
				IW_TEST_CHECK(ctx, at.y == 0);
				next++;
			}
			else
			{
				IW_TEST_CHECK(ctx, at.y == layout.cell.cy * 4);
			}
		}
		iw_arena_free(&arena);
	}
}

/* 2.3's detail rows are uniform: one cell's height each, and the scroll extent is the rows'. */
static void wp8_detail_rows_are_uniform(iw_check_ctx* ctx)
{
	for (int size = 0; size < WP8_SIZES; ++size)
	{
		iw_arena arena;
		iw_arena_init_growable(&arena, 16 * 1024);
		iw_layout_input in;
		wp8_input(&in, IW_FOLDER_VIEW_DETAIL, WP8_COUNT, size);
		iw_layout layout;
		IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
		IW_TEST_CHECK(ctx, layout.cell.cy == WP8_BOX + WP8_CELL_PAD);
		for (int32_t i = 0; i < WP8_COUNT; ++i)
		{
			const POINT at = iw_layout_point(&layout, (size_t)i);
			IW_TEST_CHECK(ctx, at.x == 0);
			IW_TEST_CHECK(ctx, at.y == i * layout.cell.cy);
		}
		IW_TEST_CHECK(ctx, layout.scroll_all.cy == WP8_COUNT * layout.cell.cy);
		iw_arena_free(&arena);
	}
}

/* The splitter's scale: a bar at 0 is saved as the middle (the legacy's GetProportionalPos), and a position round-trips through the
   proportion of the extent less the bar. */
static void wp8_splitter_proportions(iw_check_ctx* ctx)
{
	const int32_t bar = 4;
	IW_TEST_CHECK(ctx, iw_splitter_proportion(0, 1000, bar) == 5000);
	IW_TEST_CHECK(ctx, iw_splitter_proportion(996, 1000, bar) == 10000);
	IW_TEST_CHECK(ctx, iw_splitter_bar_position(5000, 1000, bar) == 498);
	IW_TEST_CHECK(ctx, iw_splitter_proportion(498, 1000, bar) == 5000);
	IW_TEST_CHECK(ctx, iw_splitter_bar_position(0, 1000, bar) == 0);
	IW_TEST_CHECK(ctx, iw_splitter_bar_position(10000, 1000, bar) == 996);
}

/* FileSize::ToString: kilobytes up to one megabyte, megabytes above it, and the unit always follows the number. */
static void wp8_size_text_units(iw_check_ctx* ctx)
{
	wchar_t text[128];
	size_t length = iw_folder_pane_size_text(0, text, 128);
	IW_TEST_CHECK(ctx, length > 3 && wcscmp(text + length - 3, L" kb") == 0);
	length = iw_folder_pane_size_text(1024u * 1024u, text, 128);
	IW_TEST_CHECK(ctx, length > 3 && wcscmp(text + length - 3, L" kb") == 0);
	length = iw_folder_pane_size_text(1024u * 1024u + 1, text, 128);
	IW_TEST_CHECK(ctx, length > 3 && wcscmp(text + length - 3, L" mb") == 0);
	length = iw_folder_pane_size_text(5000, text, 128);
	IW_TEST_CHECK(ctx, length > 3 && wcscmp(text + length - 3, L" kb") == 0);
	IW_TEST_CHECK(ctx, wcsstr(text, L"4") != NULL);
}

static void wp8_physical_thumbnail_cells(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena_init_growable(&arena, 16 * 1024);
	iw_layout_input in;
	wp8_input(&in, IW_FOLDER_VIEW_NORMAL, 1, 2);
	in.dpi = 144;
	in.box = (SIZE){192, 144};
	in.text_extent = 24;
	iw_layout layout;
	IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
	IW_TEST_CHECK(ctx, layout.cell.cx == 204 && layout.cell.cy == 156);
	RECT crop;
	const RECT draw = iw_layout_thumbnail_rect(&layout, 0, (SIZE){192, 96}, 0, &crop);
	IW_TEST_CHECK(ctx, draw.right - draw.left == 192 && draw.bottom - draw.top == 96);
	IW_TEST_CHECK(ctx, EqualRect(&draw, &crop));
	in.view = IW_FOLDER_VIEW_MATRIX;
	in.client = (SIZE){160, 120};
	IW_TEST_CHECK(ctx, iw_layout_build(&layout, &in, &arena) == IW_OK);
	IW_TEST_CHECK(ctx, layout.picture.cx == 157 && layout.picture.cy == 117);
	iw_arena_free(&arena);
}

static void wp8_thumbnail_resize_rejects_old_job(iw_check_ctx* ctx)
{
	iw_folder_state folder = {0};
	iw_folder_init(&folder);
	iw_item item = {.path = IW_WSTR("image.jpg"), .hash_code = 1, .thumb_slot = IW_SLOT_NONE};
	folder.items = &item;
	folder.item_count = 1;
	iw_arena arena;
	iw_arena_init_growable(&arena, 4096);
	iw_folder_set_thumbnail_box(&folder, 10, 10);
	iw_folder_job old;
	IW_TEST_CHECK(ctx, iw_folder_next_job(&folder, iw_folder_pass_begin(&folder), &arena, &old));
	IW_TEST_CHECK(ctx, old.box_width == 10 && old.box_height == 10);
	iw_folder_set_thumbnail_box(&folder, 15, 15);
	iw_folder_job fresh;
	IW_TEST_CHECK(ctx, iw_folder_next_job(&folder, iw_folder_pass_begin(&folder), &arena, &fresh));
	IW_TEST_CHECK(ctx, fresh.box_width == 15 && fresh.box_height == 15);
	iw_folder_picture result = {.loaded = true};
	iw_folder_job_end(&folder, &old, &result);
	IW_TEST_CHECK(ctx, (item.flags & (IW_ITEM_LOADING | IW_ITEM_LOADED)) == IW_ITEM_LOADING);
	IW_TEST_CHECK(ctx, folder.loaded_count == 0);
	iw_folder_job_end(&folder, &fresh, &result);
	IW_TEST_CHECK(ctx, (item.flags & (IW_ITEM_LOADING | IW_ITEM_LOADED)) == IW_ITEM_LOADED);
	IW_TEST_CHECK(ctx, folder.loaded_count == 1);
	iw_arena_free(&arena);
	iw_folder_close(&folder);
}

static const iw_test_case wp8_layout_cases[] = {
	{"normal cells at five window sizes", wp8_normal_cells_at_five_sizes},
	{"focus rectangle takes its text in", wp8_focus_rectangle_takes_its_text},
	{"matrix cells fit the window", wp8_matrix_cells_fit_the_window},
	{"matrix thumbnails crop and zoom cached pixels", wp8_matrix_thumbnails_crop_and_zoom_cached_pixels},
	{"film strip shows pictures only", wp8_film_strip_shows_pictures_only},
	{"detail rows are uniform", wp8_detail_rows_are_uniform},
	{"thumbnail cells use physical pixels", wp8_physical_thumbnail_cells},
	{"thumbnail resize rejects old jobs", wp8_thumbnail_resize_rejects_old_job},
};

static void wp8_folder_status_uses_legacy_counts_and_time_thresholds(iw_check_ctx* ctx)
{
	wchar_t text[256];
	const iw_wslice buffer = {text, sizeof text / sizeof text[0]};
	iw_status_counts stats = {.files = 14, .images = 5, .selected = 2, .selected_images = 1, .selected_bytes = 2048,
	                          .sort_key = IW_SORT_NAME, .searching = true};
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_status_format_folder(&stats, buffer), IW_WSTR("Found 5 Images, 14 Files")));
	stats.searching = false;
	const iw_wstring prefix = IW_WSTR("Selected 1 Images, 2 Files or Folders, ");
	const iw_wstring selected = iw_status_format_folder(&stats, buffer);
	IW_TEST_CHECK(ctx, selected.len > prefix.len && iw_wstring_eq(iw_wstring_sub(selected, 0, prefix.len), prefix));
	stats.selected = 1;
	stats.thumbnailing = true;
	stats.remaining = 19;
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_status_format_folder(&stats, buffer),
	                                IW_WSTR("5 Images, 14 Files (1 Seconds Remaining)")));
	stats.remaining = 0;
	stats.taken = 49;
#ifdef _DEBUG
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_status_format_folder(&stats, buffer),
	                                IW_WSTR("5 Images, 14 Files by File Name (4 Seconds)")));
#else
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_status_format_folder(&stats, buffer), IW_WSTR("5 Images, 14 Files by File Name")));
#endif
	stats.taken = 50;
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_status_format_folder(&stats, buffer),
	                                IW_WSTR("5 Images, 14 Files by File Name (5 Seconds)")));
}

static const iw_test_case wp8_utility_cases[] = {
	{"FolderStatusUsesLegacyCountsAndTimeThresholds", wp8_folder_status_uses_legacy_counts_and_time_thresholds},
	{"splitter proportions", wp8_splitter_proportions},
	{"size text units", wp8_size_text_units},
};

const iw_test_suite iw2x_wp8_layout = IW_TEST_SUITE("layout", wp8_layout_cases);
const iw_test_suite iw2x_wp8_utilities = IW_TEST_SUITE("utilities", wp8_utility_cases);
