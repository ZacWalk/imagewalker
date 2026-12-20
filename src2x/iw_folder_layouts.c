/* ImageWalker 2.0, 2.2 and 2.3 in C: the cells of the items pane's layouts (iw_folder_pane.h).

   The arithmetic is the legacy's, under the names of ViewFolderLayout.h: FolderLayout::Init and SetScrollSizeList for the
   thumbnail cells, FolderLayoutMatrix::CalcThumbSize and FindThumbSize for the matrix, FolderLayoutStrip's slot map for the
   film strip, and FolderLayoutDetail's rows (2.2 wraps a description into its row; 2.3's rows are all the cell's height,
   which is the same computation with no row text). The functions are pure, so the paint, the hit tests, the scroll sizes
   and the golden of the legacy cells use one set of numbers. */

#include "iw_folder_pane.h"

#include "iw_base.h"
#include "iw_dpi.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <windows.h>

/* The detail row's scroll width beyond the cell (FolderLayoutDetail::SetScrollSizeList: "+ 200"). */
#define IW_DETAIL_EXTRA 200
/* A folder that is not a picture is parked this many cells down, out of the film strip (FolderLayoutStrip::GetThumbPoint). */
#define IW_STRIP_PARK 4

static int32_t iw_layout_max(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static int32_t iw_layout_min(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

/* IW::LowerLimit<1>: at least one. */
static int32_t iw_layout_at_least_one(int32_t value)
{
	return value < 1 ? 1 : value;
}

/* IW::Clamp: the value held between lo and hi. A range that is empty answers lo. */
static int32_t iw_layout_clamp(int32_t value, int32_t lo, int32_t hi)
{
	if (hi < lo)
	{
		return lo;
	}
	return value < lo ? lo : (value > hi ? hi : value);
}

/* Normal tiles can overlap a text line. The film strip reserves the full caption height below the picture. */
static void iw_layout_normal_cell(iw_layout* layout, SIZE box, int32_t annotations, int32_t text_extent)
{
	const int32_t text = annotations * text_extent;
	layout->cell.cx = box.cx + 4 * layout->padding;
	layout->cell.cy = box.cy + 4 * layout->padding + text;
	layout->picture = box;
	layout->centre.cx = layout->cell.cx / 2;
	layout->centre.cy = (layout->cell.cy - text) / 2;
	layout->text_height = text;
	if (text > 0 && !layout->strip)
	{
		layout->cell.cy -= text_extent;
	}
}

/* FolderLayoutMatrix::FindThumbSize: the largest cell, from current down, whose rows fit the canvas. */
static SIZE iw_layout_matrix_find(SIZE canvas, size_t count, int32_t current, int32_t min_size)
{
	const int32_t max_height = MulDiv(current, 3, 2);

	while (current > min_size)
	{
		int32_t columns = canvas.cx / current;
		columns = columns < 1 ? 1 : columns;
		size_t rows = (count + (size_t)columns - 1) / (size_t)columns;
		rows = rows < 1 ? 1 : rows;

		if ((int64_t)rows * current <= canvas.cy)
		{
			SIZE thumb = {canvas.cx / columns, canvas.cy / (int32_t)rows};
			if (thumb.cy > max_height)
			{
				thumb.cy = max_height;
			}
			return thumb;
		}
		current -= 1;
	}

	SIZE minimum = {min_size, min_size};
	return minimum;
}

/* The matrix's cell for the window: the largest box the larger side of the picture, plus its padding, allows. */
static void iw_layout_matrix_cell(iw_layout* layout, const iw_layout_input* in)
{
	const SIZE canvas = {iw_layout_at_least_one(in->client.cx), iw_layout_at_least_one(in->client.cy)};
	const int32_t largest = iw_layout_max(in->box.cx, in->box.cy) + layout->padding;
	const int32_t minimum = iw_dpi_scale(16, in->dpi) + layout->padding;
	layout->cell = iw_layout_matrix_find(canvas, in->count, largest, minimum);
	layout->picture.cx = layout->cell.cx - layout->padding;
	layout->picture.cy = layout->cell.cy - layout->padding;
	layout->centre.cx = layout->cell.cx / 2;
	layout->centre.cy = layout->cell.cy / 2;
	layout->text_height = 0;
}

/* FolderLayout::SetScrollSizeList for a grid of cells: the columns that fit the client width, the rows they need, and the
   offset that centres the grid horizontally. */
static void iw_layout_grid_scroll(iw_layout* layout, POINT offset)
{
	const SIZE client = layout->client;
	int32_t cx = client.cx;
	int32_t cy = client.cy;
	int32_t x = offset.x;
	const int32_t y = offset.y;

	if (layout->count > 0)
	{
		const int32_t columns = client.cx < layout->cell.cx ? 1 : client.cx / layout->cell.cx;
		const int32_t rows = (int32_t)(((layout->count - 1) / (size_t)columns) + 1);

		x = ((columns * layout->cell.cx) - client.cx) / 2;
		cx = (columns * layout->cell.cx) + layout->origin.x;
		cy = (rows * layout->cell.cy) + layout->origin.y;
		layout->columns = columns;
		layout->rows = rows;
	}

	layout->scroll_all.cx = iw_layout_at_least_one(cx);
	layout->scroll_all.cy = iw_layout_at_least_one(cy);
	layout->scroll_line.cx = 0;
	layout->scroll_line.cy = layout->cell.cy;
	layout->scroll_page.cx = 0;
	layout->scroll_page.cy = iw_layout_at_least_one(client.cy - layout->cell.cy);
	layout->offset.x = x;
	layout->offset.y = y;
}

/* FolderLayoutDetail: the row tops, when rows differ in height. Each row is at least the cell's height, and a row with a
   description takes the height its text block needs, with its padding. */
static iw_status iw_layout_detail_rows(iw_layout* layout, const iw_layout_input* in, iw_arena* arena)
{
	if (in->row_text == NULL || in->count == 0)
	{
		return IW_OK;
	}
	int32_t* tops = (int32_t*)iw_arena_array(arena, in->count + 1, sizeof(int32_t), _Alignof(int32_t));
	if (tops == NULL)
	{
		return IW_RESOURCE_LIMIT;
	}
	tops[0] = 0;
	for (size_t i = 0; i < in->count; i++)
	{
		const int32_t need = in->row_text[i] + (IW_THUMB_PADDING * 2);
		const int32_t height = iw_layout_max(layout->cell.cy, need);
		tops[i + 1] = tops[i] + height;
	}
	layout->row_top = tops;
	return IW_OK;
}

/* The film strip's slot map: the pictures in order, one slot each (FolderLayoutStrip::BuildSlots). */
static iw_status iw_layout_strip_slots(iw_layout* layout, const iw_layout_input* in, iw_arena* arena)
{
	if (in->count == 0)
	{
		return IW_OK;
	}
	int32_t* slot_of = (int32_t*)iw_arena_array(arena, in->count, sizeof(int32_t), _Alignof(int32_t));
	int32_t* item_of = (int32_t*)iw_arena_array(arena, in->count, sizeof(int32_t), _Alignof(int32_t));
	if (slot_of == NULL || item_of == NULL)
	{
		return IW_RESOURCE_LIMIT;
	}
	size_t slots = 0;
	for (size_t i = 0; i < in->count; i++)
	{
		if (in->picture == NULL || in->picture[i] != 0)
		{
			slot_of[i] = (int32_t)slots;
			item_of[slots] = (int32_t)i;
			slots++;
		}
		else
		{
			slot_of[i] = -1;
		}
	}
	layout->slot_of = slot_of;
	layout->item_of = item_of;
	layout->slots = slots;
	return IW_OK;
}

iw_status iw_layout_build(iw_layout* layout, const iw_layout_input* in, iw_arena* arena)
{
	memset(layout, 0, sizeof *layout);
	layout->view = in->view;
	layout->strip = in->strip;
	layout->text_extent = in->text_extent;
	layout->client = in->client;
	layout->origin.x = 0;
	layout->origin.y = in->origin_y;
	layout->count = in->count;
	layout->padding = iw_dpi_scale(IW_THUMB_PADDING, in->dpi);
	layout->columns = 1;
	layout->rows = 1;

	if (in->strip)
	{
		iw_layout_normal_cell(layout, in->box, in->annotations, in->text_extent);
		iw_status status = iw_layout_strip_slots(layout, in, arena);
		if (status != IW_OK)
		{
			return status;
		}
		layout->columns = iw_layout_at_least_one((int32_t)layout->slots);
		layout->rows = 1;
		layout->scroll_all.cx = iw_layout_at_least_one(layout->columns * layout->cell.cx + layout->origin.x);
		layout->scroll_all.cy = 1;
		layout->scroll_line.cx = layout->cell.cx;
		layout->scroll_line.cy = 1;
		layout->scroll_page.cx = iw_layout_at_least_one(in->client.cx - layout->cell.cx);
		layout->scroll_page.cy = 1;
		layout->offset = in->offset;
		return IW_OK;
	}

	switch (in->view)
	{
	case IW_FOLDER_VIEW_DETAIL:
	{
		layout->cell.cx = in->box.cx + 4 * layout->padding;
		layout->cell.cy = in->box.cy + 4 * layout->padding;
		layout->picture = in->box;
		layout->centre.cx = layout->cell.cx / 2;
		layout->centre.cy = layout->cell.cy / 2;
		layout->text_height = 0;

		iw_status status = iw_layout_detail_rows(layout, in, arena);
		if (status != IW_OK)
		{
			return status;
		}
		const int64_t total = layout->row_top != NULL ? layout->row_top[in->count]
		                                              : (int64_t)in->count * layout->cell.cy;
		int32_t cx = in->client.cx;
		int32_t cy = in->client.cy;
		if (in->count > 0)
		{
			cx = iw_layout_max(layout->cell.cx + iw_dpi_scale(IW_DETAIL_EXTRA, in->dpi) + layout->origin.x,
			                   in->client.cx);
			cy = (int32_t)total + layout->origin.y;
		}
		layout->scroll_all.cx = iw_layout_at_least_one(cx);
		layout->scroll_all.cy = iw_layout_at_least_one(cy);
		layout->scroll_line.cx = 0;
		layout->scroll_line.cy = layout->cell.cy;
		layout->scroll_page.cx = 0;
		layout->scroll_page.cy = iw_layout_at_least_one(in->client.cy - layout->cell.cy);
		layout->offset = in->offset;
		return IW_OK;
	}

	case IW_FOLDER_VIEW_MATRIX:
		iw_layout_matrix_cell(layout, in);
		iw_layout_grid_scroll(layout, in->offset);
		return IW_OK;

	case IW_FOLDER_VIEW_NORMAL:
	default:
		iw_layout_normal_cell(layout, in->box, in->annotations, in->text_extent);
		iw_layout_grid_scroll(layout, in->offset);
		return IW_OK;
	}
}

/* The row top of a detail item, clamped as the legacy RowTop clamps it. */
static int32_t iw_layout_row_top(const iw_layout* layout, size_t item)
{
	if (layout->row_top == NULL)
	{
		return (int32_t)item * layout->cell.cy;
	}
	const size_t last = layout->count;
	const size_t index = item > last ? last : item;
	return layout->row_top[index];
}

static int32_t iw_layout_row_height(const iw_layout* layout, size_t item)
{
	if (layout->row_top == NULL || item >= layout->count)
	{
		return layout->cell.cy;
	}
	return layout->row_top[item + 1] - layout->row_top[item];
}

POINT iw_layout_point(const iw_layout* layout, size_t item)
{
	POINT at = {layout->origin.x, layout->origin.y};

	if (layout->strip)
	{
		const int32_t slot = (item < layout->count && layout->slot_of != NULL) ? layout->slot_of[item] : -1;
		if (slot < 0)
		{
			at.y += layout->cell.cy * IW_STRIP_PARK;
			return at;
		}
		at.x += slot * layout->cell.cx;
		return at;
	}

	if (layout->view == IW_FOLDER_VIEW_DETAIL)
	{
		at.y += iw_layout_row_top(layout, item);
		return at;
	}

	const int32_t columns = layout->columns > 0 ? layout->columns : 1;
	at.x += ((int32_t)item % columns) * layout->cell.cx;
	at.y += ((int32_t)item / columns) * layout->cell.cy;
	return at;
}

SIZE iw_layout_item_size(const iw_layout* layout, size_t item)
{
	SIZE size = layout->cell;
	if (!layout->strip && layout->view == IW_FOLDER_VIEW_DETAIL)
	{
		size.cy = iw_layout_row_height(layout, item);
	}
	return size;
}

RECT iw_layout_thumbnail_rect(const iw_layout* layout, size_t item, SIZE thumbnail, int32_t zoom, RECT* crop)
{
	const POINT at = iw_layout_point(layout, item);
	const POINT centre = {at.x + layout->centre.cx, at.y + layout->centre.cy};
	SIZE available = layout->picture;
	SIZE drawn = thumbnail;
	if (!layout->strip && layout->view == IW_FOLDER_VIEW_MATRIX)
	{
		zoom = iw_layout_clamp(zoom, 0, 100);
		available.cx += (int32_t)(((int64_t)thumbnail.cx - available.cx) * zoom / 100);
		available.cy += (int32_t)(((int64_t)thumbnail.cy - available.cy) * zoom / 100);
		if (thumbnail.cx > available.cx && thumbnail.cy > available.cy)
		{
			const int32_t source_side = iw_layout_min(thumbnail.cx, thumbnail.cy);
			const int32_t target_side = iw_layout_min(available.cx, available.cy);
			drawn.cx = MulDiv(thumbnail.cx, target_side, source_side);
			drawn.cy = MulDiv(thumbnail.cy, target_side, source_side);
			available.cx = target_side;
			available.cy = target_side;
		}
	}
	else
	{
		double scale;
		const RECT bounds = {0, 0, available.cx, available.cy};
		const RECT fitted = iw_fit_to_rect((iw_size){thumbnail.cx, thumbnail.cy}, bounds, &scale);
		drawn.cx = fitted.right - fitted.left;
		drawn.cy = fitted.bottom - fitted.top;
	}
	drawn.cx = iw_layout_at_least_one(drawn.cx);
	drawn.cy = iw_layout_at_least_one(drawn.cy);
	const RECT destination = {centre.x - drawn.cx / 2, centre.y - drawn.cy / 2, centre.x - drawn.cx / 2 + drawn.cx,
	                          centre.y - drawn.cy / 2 + drawn.cy};
	const RECT bounds = {centre.x - available.cx / 2, centre.y - available.cy / 2,
	                     centre.x - available.cx / 2 + available.cx, centre.y - available.cy / 2 + available.cy};
	IntersectRect(crop, &destination, &bounds);
	return destination;
}

int32_t iw_layout_text_width(const iw_layout* layout)
{
	return layout->cell.cx - layout->padding * 2;
}

/* The focus item's text, where GetTextRect puts it: centred in the cell, its last line overlapping the picture's padding. */
static RECT iw_layout_text_rect(const iw_layout* layout, POINT at, SIZE text)
{
	RECT rect;
	rect.left = at.x + (layout->cell.cx - text.cx) / 2;
	rect.top = at.y + layout->cell.cy - (layout->text_height + IW_THUMB_PADDING);
	rect.right = rect.left + text.cx;
	rect.bottom = rect.top + text.cy;
	return rect;
}

/* UnionRect as Windows defines it: an empty rectangle takes no part in the union. */
static void iw_layout_union(RECT* into, RECT other)
{
	if (other.left >= other.right || other.top >= other.bottom)
	{
		return;
	}
	if (into->left >= into->right || into->top >= into->bottom)
	{
		*into = other;
		return;
	}
	into->left = iw_layout_min(into->left, other.left);
	into->top = iw_layout_min(into->top, other.top);
	into->right = iw_layout_max(into->right, other.right);
	into->bottom = iw_layout_max(into->bottom, other.bottom);
}

RECT iw_layout_item_rect(const iw_layout* layout, size_t item, bool focus, SIZE text)
{
	const POINT at = iw_layout_point(layout, item);

	if (!layout->strip && layout->view == IW_FOLDER_VIEW_DETAIL)
	{
		const int32_t width = iw_layout_max(layout->scroll_all.cx, layout->client.cx);
		RECT row = {at.x, at.y, at.x + width, at.y + iw_layout_row_height(layout, item)};
		return row;
	}

	RECT rect = {at.x, at.y, at.x + layout->cell.cx, at.y + layout->cell.cy};
	if (focus && (layout->strip || layout->view == IW_FOLDER_VIEW_NORMAL))
	{
		iw_layout_union(&rect, iw_layout_text_rect(layout, at, text));
	}
	return rect;
}

/* The row of a y in the detail layout, found by search over the tops, or -1 outside the rows. */
static int32_t iw_layout_row_from_y(const iw_layout* layout, int32_t y)
{
	if (layout->count == 0 || y < 0)
	{
		return -1;
	}
	const int64_t total = layout->row_top != NULL ? layout->row_top[layout->count]
	                                              : (int64_t)layout->count * layout->cell.cy;
	if (y >= total)
	{
		return -1;
	}
	if (layout->row_top == NULL)
	{
		return y / layout->cell.cy;
	}
	/* The row whose top is the last at or above y: the first top beyond y, less one. */
	size_t lo = 0;
	size_t hi = layout->count + 1;
	while (lo < hi)
	{
		const size_t mid = lo + (hi - lo) / 2;
		if (layout->row_top[mid] <= y)
		{
			lo = mid + 1;
		}
		else
		{
			hi = mid;
		}
	}
	const size_t row = lo == 0 ? 0 : lo - 1;
	return (int32_t)(row < layout->count ? row : layout->count - 1);
}

int32_t iw_layout_item_at(const iw_layout* layout, int32_t x, int32_t y)
{
	x -= layout->origin.x;
	y -= layout->origin.y;

	if (layout->strip)
	{
		if (x < 0 || y < 0 || y >= layout->cell.cy)
		{
			return -1;
		}
		const int32_t slot = x / layout->cell.cx;
		if (slot < 0 || (size_t)slot >= layout->slots)
		{
			return -1;
		}
		return layout->item_of[slot];
	}

	if (layout->view == IW_FOLDER_VIEW_DETAIL)
	{
		if (x < 0 || x >= iw_layout_max(layout->scroll_all.cx, layout->client.cx))
		{
			return -1;
		}
		return iw_layout_row_from_y(layout, y);
	}

	const int32_t columns = layout->columns > 0 ? layout->columns : 1;
	if (x < 0 || x >= columns * layout->cell.cx)
	{
		return -1;
	}
	const int64_t i = (x / layout->cell.cx) + ((int64_t)(y / layout->cell.cy) * columns);
	return (i < 0 || i >= (int64_t)layout->count) ? -1 : (int32_t)i;
}

int32_t iw_layout_closest(const iw_layout* layout, int32_t x, int32_t y)
{
	x -= layout->origin.x;
	y -= layout->origin.y;
	const int32_t last = (int32_t)layout->count - 1;

	if (layout->strip)
	{
		if (layout->slots == 0)
		{
			return 0;
		}
		const int32_t slot = iw_layout_clamp(x / layout->cell.cx, 0, (int32_t)layout->slots - 1);
		return layout->item_of[slot];
	}

	if (layout->view == IW_FOLDER_VIEW_DETAIL)
	{
		if (last < 0 || y < 0)
		{
			return 0;
		}
		const int32_t row = iw_layout_row_from_y(layout, y);
		return row == -1 ? last : row;
	}

	const int32_t columns = layout->columns > 0 ? layout->columns : 1;
	int32_t i = iw_layout_clamp(x / layout->cell.cx, 0, columns - 1);
	i += (y / layout->cell.cy) * columns;
	return iw_layout_clamp(i, 0, last < 0 ? 0 : last);
}

int32_t iw_layout_nearest(const iw_layout* layout, int32_t item)
{
	if (!layout->strip)
	{
		return item;
	}
	if (layout->slots == 0)
	{
		return item;
	}
	if (item >= 0 && (size_t)item < layout->count && layout->slot_of[item] >= 0)
	{
		return item;
	}
	for (size_t i = 0; i < layout->slots; i++)
	{
		if (layout->item_of[i] >= item)
		{
			return layout->item_of[i];
		}
	}
	return layout->item_of[layout->slots - 1];
}

int32_t iw_layout_step(const iw_layout* layout, int32_t item, int32_t step)
{
	if (!layout->strip)
	{
		return item + step;
	}
	const int32_t slot = (item >= 0 && (size_t)item < layout->count) ? layout->slot_of[item] : -1;
	if (slot < 0)
	{
		return iw_layout_nearest(layout, item);
	}
	const int64_t next = (int64_t)slot + step;
	if (next < 0 || next >= (int64_t)layout->slots)
	{
		return item;
	}
	return layout->item_of[next];
}

bool iw_layout_single_row(const iw_layout* layout)
{
	return layout->strip;
}

int32_t iw_layout_row_width(const iw_layout* layout)
{
	return iw_layout_max(layout->scroll_all.cx, layout->client.cx);
}
