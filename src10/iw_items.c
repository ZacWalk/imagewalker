/* The items pane (ItemsView.cpp): one folder as a thumbnail grid or detail rows, with the view-mode strip in the gutter. */

#include "iw_app.h"

#include "iw_legacy_drag_badge.h"
#include "resource.h"

#include <libfiles/decode.h>
#include <libfiles/document.h>
#include <libfiles/identify.h>

#include <inttypes.h>
#include <limits.h>
#include <stdio.h>

enum
{
	ITEMS_THUMB_MIN = 64,
	ITEMS_THUMB_MAX = 256,
	ITEMS_ROW_DEFAULT = 18,
	ITEMS_ROW_MIN = 20,
	ITEMS_ROW_EXTRA = 6,
	ITEMS_GRID_ROW_DEFAULT = IW_IMAGE_EDGE + 4 * IW_THUMB_PADDING + 18, /* CThumbnailGrid::rowHeight before a layout */
	ITEMS_ICON_EDGE = 32,
	ITEMS_ICON_DETAIL = 16,
	ITEMS_DECODE_BUDGET = 32 * 1024 * 1024,
	ITEMS_HISTORY_FIRST = 16,
	ITEMS_ARENA_CHUNK = 64 * 1024,
	ITEMS_COL_NAME = 200,
	ITEMS_COL_TYPE = 120,
	ITEMS_COL_SIZE = 80,
	ITEMS_COL_GAP = 8,
	ITEMS_COL_INDENT = 40,
	ITEMS_TOOLTIP_DELAY = 200,
	ITEMS_BUTTONS = 3,
	ITEMS_GLYPH_THUMBNAILS = 0,
	ITEMS_GLYPH_DETAILS = 1,
	ITEMS_GLYPH_OPTIONS = 4,
	ITEMS_GLYPH_EDGE = 8,
};

static const uint32_t items_tint_selected = 0x40006acfu;
static const uint32_t items_tint_row = 0x30000000u;
static const uint32_t items_tint_caption = 0x40000000u;
static const uint32_t items_tint_hidden = 0x60000000u;

static const wchar_t items_class[] = L"IWItemsView";
static const char items_section[] = "Default";
static const char items_key_folder[] = "Folder";
static const char items_key_sort[] = "Sort By";
static const char items_key_detail[] = "Detail View";
static const char items_key_thumbnail[] = "Thumbnail Size";

/* The shell headers no longer define this flag: this is its value (StdAfx.h). */
#define ITEMS_SHGDN_INCLUDE_NONFILESYS 0x2000

/* The tooltip keeps the pointer it is handed until it asks again, so the text it shows lives here. */
static wchar_t items_tool_wide[IW_TEXT_CAP];

/* The entries and the selection's flags are one group in the items arena. A rebuild gives back the group it replaces
   when nothing was allocated after it, so a refresh does not grow the arena. */
static iw_arena_mark items_list_start;
static iw_arena_mark items_list_end;
static bool items_list_valid;

static bool items_valid(int32_t n);
static iw_item items_view_item(const iw_thumb* thumb);
static void items_full_item(const iw_thumb* thumb, iw_item* out);
static iw_string items_display_name(iw_arena* a, int32_t n, DWORD flags);
static iw_string items_focus_name(iw_arena* a);
static int32_t items_max(int32_t a, int32_t b);
static int32_t items_min(int32_t a, int32_t b);
static int32_t items_clamp(int32_t value, int32_t low, int32_t high);
static size_t items_min_size(size_t a, size_t b);
static bool items_same_size(SIZE a, SIZE b);
static SIZE items_rect_size(RECT r);
static POINT items_point(int32_t x, int32_t y);
static POINT items_point_plus(POINT a, POINT b);
static HGDIOBJ items_text_font(void);
static HIMAGELIST items_load_images(void);
static void items_track_view_menu(POINT position, HWND owner, UINT flags);
static void items_text(iw_ddc* ddc, iw_string text, RECT* rect, UINT flags);
static void items_draw_name(iw_ddc* ddc, int32_t n, RECT* rect, UINT flags);
static void items_icon(iw_ddc* ddc, const iw_thumb* thumb, const iw_item* full, POINT point, bool use_small);
static void items_draw_thumb_icon(iw_ddc* ddc, const iw_thumb* thumb, POINT point, bool use_small);
static void items_draw_thumbnail(iw_ddc* ddc, int32_t i);
static void items_draw_detail_row(iw_ddc* ddc, int32_t i);
static iw_string items_format_date(iw_arena* a, FILETIME time);
static void items_draw_hook(iw_view_base* view, iw_ddc* ddc);
static void items_layout_hook(iw_view_base* view, RECT client);
static RECT items_item_rect(int32_t n);
static int32_t items_item_from_point(POINT point);
static void items_invalidate_item(int32_t n);
static void items_ensure_visible(int32_t n);
static void items_selection_changed(void);
static void items_layout_items(bool top, int32_t first);
static void items_update_bars(void);
static void items_set_view_mode(bool detail);
static void items_list_begin(void);
static void items_list_mark(void);
static void items_list_check(void);
static bool items_arena_at(iw_arena_mark mark);
static void items_rebuild(void);
static void items_sort(void);
static void items_merge_sort(iw_view_entry* entries, iw_view_entry* spare, size_t count, iw_compare_fn compare,
                             const iw_shell_folder* folder);
static void items_count_loaded(void);
static void items_update_decode_size(void);
static void items_set_sort_command(int32_t id);
static bool items_reselect(iw_string focus, bool top);
static void items_populate(iw_string focus, bool top);
static void items_start_watch(void);
static void items_adopt_folder(iw_folder next);
static bool items_push_history(const iw_item* item);
static void items_free_history(iw_items_state* items);
static bool items_navigate(const iw_item* item);
static bool items_open_callback(void* context, const iw_item* item);
static void items_browse_parent(void);
static void items_browse_back(void);
static void items_browse_forward(void);
static void items_refresh(void);
static bool items_open_item(int32_t n);
static bool items_can_preview(int32_t index);
static size_t items_first_on_screen(void);
static void items_prime_thumb_chain(void);
static void items_thumb_loaded(iw_dib* dib, uint32_t key, int32_t edge);
static void items_thumb_job_complete(iw_dib* dib, uint32_t key, int32_t edge);
static int items_post_thumb(size_t j);
static void items_select(int32_t n, bool control, bool shift);
static void items_activate_focus(void);
static void items_on_options(void);
static void items_view_sort(int32_t id);
static void items_copy(void);
static void items_copy_paths(const iw_wslice* paths, size_t count, size_t units);
static void items_tooltip_text(NMTTDISPINFOW* info);
static void items_on_lbuttondown(HWND window, UINT flags, POINT point);
static void items_on_dblclk(HWND window, POINT point);
static void items_on_mousemove(POINT point);
static void items_end_press(bool cancel);

enum { ITEMS_DRAG_PX = 5, ITEMS_SCROLL_EDGE = 40, ITEMS_BAND_TIMER = 1 };
static struct
{
	POINT client_start;
	POINT origin;
	POINT pointer;
	POINT band_scroll;
	RECT band;
	int32_t target;
	int32_t last_hit;
	UINT mods;
	bool pending;
	bool marquee;
	bool was_selected;
	bool checkbox_click;
} items_gesture;

static RECT items_checkbox(RECT item)
{
	const LONG side = item.bottom - item.top >= 18 ? 14 : item.bottom - item.top - 4;
	return (RECT){item.left + 2, item.top + 2, item.left + 2 + side, item.top + 2 + side};
}
static bool items_on_keydown(UINT key);
static LRESULT items_on_create(HWND window);
static void items_on_destroy(void);
static bool items_open_command_line(HWND window);
static void items_open_startup(HWND window);
static LRESULT CALLBACK items_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

static bool items_valid(int32_t n)
{
	return n >= 0 && (size_t)n < iw_app.items.entry_count;
}

/* A borrowed view of a listing's PIDL, relative to the folder: it is never freed. */
static iw_item items_view_item(const iw_thumb* thumb)
{
	iw_item item;
	item.pidl = (LPITEMIDLIST)thumb->pidl;
	return item;
}

static void items_full_item(const iw_thumb* thumb, iw_item* out)
{
	iw_item child = items_view_item(thumb);
	iw_item_cat(out, &iw_app.items.folder.item, &child);
}

static iw_string items_file_path(iw_arena* arena, int32_t index)
{
	const iw_items_state* items = &iw_app.items;
	iw_string path = {0};
	if (items->has_folder && items_valid(index) && (items->entries[index].thumb->attribs & SFGAO_FILESYSTEM))
	{
		iw_item full = {0};
		items_full_item(items->entries[index].thumb, &full);
		(void)iw_item_path(arena, &full, &path);
		iw_item_free(&full);
	}
	return path;
}

iw_string iw_items_focused_path(iw_arena* arena)
{
	return items_file_path(arena, iw_app.items.selection.focus);
}

static iw_string items_display_name(iw_arena* a, int32_t n, DWORD flags)
{
	const iw_items_state* items = &iw_app.items;
	iw_item item;
	iw_string name;
	if (!items->has_folder || !items_valid(n)) return IW_STR("");
	item = items_view_item(items->entries[n].thumb);
	name = iw_shell_folder_name(a, &items->folder.shell, &item, flags);
	return name.p != NULL ? name : IW_STR("");
}

static iw_string items_focus_name(iw_arena* a)
{
	return items_display_name(a, iw_app.items.selection.focus, SHGDN_FORPARSING | ITEMS_SHGDN_INCLUDE_NONFILESYS);
}

static int32_t items_max(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static int32_t items_min(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

static int32_t items_clamp(int32_t value, int32_t low, int32_t high)
{
	return value < low ? low : (value > high ? high : value);
}

static size_t items_min_size(size_t a, size_t b)
{
	return a < b ? a : b;
}

static bool items_same_size(SIZE a, SIZE b)
{
	return a.cx == b.cx && a.cy == b.cy;
}

static SIZE items_rect_size(RECT r)
{
	SIZE size;
	size.cx = r.right - r.left;
	size.cy = r.bottom - r.top;
	return size;
}

static POINT items_point(int32_t x, int32_t y)
{
	POINT point;
	point.x = x;
	point.y = y;
	return point;
}

static POINT items_point_plus(POINT a, POINT b)
{
	return items_point(a.x + b.x, a.y + b.y);
}

/* The pane's font, or the GUI font until the pane has one. */
static HGDIOBJ items_text_font(void)
{
	const iw_items_state* items = &iw_app.items;
	return items->font != NULL ? (HGDIOBJ)items->font : GetStockObject(DEFAULT_GUI_FONT);
}

static HIMAGELIST items_load_images(void)
{
	return iw_dpi_glyph_strip(GetModuleHandleW(NULL), IDB_VIEWS, ITEMS_GLYPH_EDGE, iw_ui_px(ITEMS_GLYPH_EDGE),
	                          RGB(255, 0, 255));
}

/* The frame's View menu, tracked at a point. */
static void items_track_view_menu(POINT position, HWND owner, UINT flags)
{
	const HMENU menu = LoadMenuW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDR_MAINFRAME));
	HMENU popup;
	if (menu == NULL) return;
	popup = GetSubMenu(menu, IW_MENU_VIEW);
	if (popup != NULL) TrackPopupMenu(popup, flags, position.x, position.y, 0, owner, NULL);
	DestroyMenu(menu);
}

static void items_text(iw_ddc* ddc, iw_string text, RECT* rect, UINT flags)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice wide = iw_text_wide_arena(&iw_app.scratch, text);
	if (wide.p != NULL) DrawTextW(ddc->dc, wide.p, -1, rect, flags);
	iw_arena_restore(&iw_app.scratch, mark);
}

static void items_draw_name(iw_ddc* ddc, int32_t n, RECT* rect, UINT flags)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	items_text(ddc, items_display_name(&iw_app.scratch, n, SHGDN_NORMAL), rect, flags);
	iw_arena_restore(&iw_app.scratch, mark);
}

static void items_icon(iw_ddc* ddc, const iw_thumb* thumb, const iw_item* full, POINT point, bool use_small)
{
	SHFILEINFOW info;
	UINT style = ILD_TRANSPARENT;
	HIMAGELIST images;
	memset(&info, 0, sizeof info);
	images = (HIMAGELIST)SHGetFileInfoW((LPCWSTR)full->pidl, 0, &info, (UINT)sizeof info,
	                                    SHGFI_PIDL | SHGFI_SYSICONINDEX |
	                                        (use_small ? SHGFI_SMALLICON : SHGFI_LARGEICON));
	if (images == NULL) return;
	if (thumb->attribs & SFGAO_LINK) style |= INDEXTOOVERLAYMASK(2);
	ImageList_Draw(images, info.iIcon, ddc->dc, point.x, point.y, style);
}

static void items_draw_thumb_icon(iw_ddc* ddc, const iw_thumb* thumb, POINT point, bool use_small)
{
	iw_item full = {NULL};
	items_full_item(thumb, &full);
	items_icon(ddc, thumb, &full, point, use_small);
	iw_item_free(&full);
}

static void items_draw_thumbnail(iw_ddc* ddc, int32_t i)
{
	iw_items_state* items = &iw_app.items;
	iw_thumb* thumb = items->entries[i].thumb;
	const RECT cell = items_item_rect(i);
	const bool focused = i == items->selection.focus;
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	RECT caption;

	if (iw_dib_is_open(&thumb->dib))
	{
		const RECT bounds = iw_thumb_image_rect(cell, iw_dib_original_size(&thumb->dib), items->grid.edge);
		if (items_same_size(items_rect_size(bounds), iw_dib_size(&thumb->dib)))
			iw_ddc_draw_dib(ddc, &thumb->dib, items_point(bounds.left, bounds.top));
		else iw_ddc_draw_filtered(ddc, &thumb->dib, bounds, &iw_app.scratch);
	}
	else
	{
		const int32_t pixels = iw_ui_px(ITEMS_ICON_EDGE);
		const SIZE edge = {pixels, pixels};
		const RECT icon = iw_thumb_image_rect(cell, edge, items->grid.edge);
		if (icon.right - icon.left == pixels)
			items_draw_thumb_icon(ddc, thumb, items_point(icon.left, icon.top), false);
	}

	if (thumb->attribs & SFGAO_GHOSTED)
	{
		RECT hidden = {0, 0, 1, 1};
		DrawTextW(ddc->dc, L"Hidden", -1, &hidden, DT_CALCRECT | DT_SINGLELINE);
		hidden = iw_thumb_image_rect(cell, items_rect_size(hidden), items->grid.edge);
		iw_ddc_fill(ddc, hidden, items_tint_hidden);
		DrawTextW(ddc->dc, L"Hidden", -1, &hidden, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	}

	const int32_t padding = iw_ui_px(IW_THUMB_PADDING);
	caption.left = cell.left + padding;
	caption.top = cell.top + iw_grid_cell_width(&items->grid);
	caption.right = cell.right - padding;
	caption.bottom = cell.bottom - padding;
	iw_ddc_fill(ddc, caption, items_tint_caption);
	items_draw_name(ddc, i, &caption, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

	if (iw_selection_contains(&items->selection, i)) iw_ddc_fill(ddc, cell, items_tint_selected);
	if (focused) iw_ddc_frame_focus(ddc, cell);
	iw_arena_restore(&iw_app.scratch, mark);
}

static void items_draw_detail_row(iw_ddc* ddc, int32_t i)
{
	iw_items_state* items = &iw_app.items;
	iw_thumb* thumb = items->entries[i].thumb;
	const RECT row = items_item_rect(i);
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_item full = {NULL};
	iw_text_buf size_text;
	RECT r;

	iw_ddc_fill(ddc, row, iw_selection_contains(&items->selection, i) ? items_tint_selected : items_tint_row);
	if (i == items->selection.focus) iw_ddc_frame_focus(ddc, row);

	items_full_item(thumb, &full);
	items_icon(ddc, thumb, &full, items_point(row.left + 19, row.top + (row.bottom - row.top - ITEMS_ICON_DETAIL) / 2),
	           true);

	r = row;
	r.left += ITEMS_COL_INDENT;
	r.right = r.left + ITEMS_COL_NAME;
	items_draw_name(ddc, i, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

	r.left = r.right + ITEMS_COL_GAP;
	r.right = r.left + ITEMS_COL_TYPE;
	items_text(ddc, iw_item_type_name(&iw_app.scratch, &full), &r,
	           DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
	iw_item_free(&full);

	r.left = r.right + ITEMS_COL_GAP;
	r.right = r.left + ITEMS_COL_SIZE;
	if (!iw_thumb_is_folder(thumb))
	{
		iw_text_file_size(&size_text, thumb->size_file);
		items_text(ddc, iw_text_view(&size_text), &r, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
	}

	r.left = r.right + ITEMS_COL_GAP;
	r.right = row.right;
	if (r.right > r.left)
		items_text(ddc, items_format_date(&iw_app.scratch, thumb->time_file), &r,
		           DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
	iw_arena_restore(&iw_app.scratch, mark);
}

/* Local date and time, to the minute. */
static iw_string items_format_date(iw_arena* a, FILETIME time)
{
	SYSTEMTIME local_time;
	FILETIME local;
	wchar_t date[64];
	wchar_t clock[64];
	iw_string date_text;
	iw_string clock_text;
	char text[160];

	if (time.dwLowDateTime == 0 && time.dwHighDateTime == 0) return IW_STR("");
	memset(&local_time, 0, sizeof local_time);
	memset(&local, 0, sizeof local);
	if (!FileTimeToLocalFileTime(&time, &local) || !FileTimeToSystemTime(&local, &local_time)) return IW_STR("");

	date[0] = L'\0';
	clock[0] = L'\0';
	GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &local_time, NULL, date, (int)(sizeof date / sizeof date[0]));
	GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &local_time, NULL, clock,
	               (int)(sizeof clock / sizeof clock[0]));
	date_text = iw_text_utf8_arena(a, date, (size_t)lstrlenW(date));
	clock_text = iw_text_utf8_arena(a, clock, (size_t)lstrlenW(clock));
	if (date_text.p == NULL || clock_text.p == NULL) return IW_STR("");
	snprintf(text, sizeof text, "%s %s", (const char*)date_text.p, (const char*)clock_text.p);
	return iw_arena_string(a, iw_string_cstr(text));
}

static void items_draw_hook(iw_view_base* view, iw_ddc* ddc)
{
	(void)view;
	iw_items_draw(ddc);
}

static void items_layout_hook(iw_view_base* view, RECT client)
{
	(void)view;
	iw_items_layout_controls(client);
}

static RECT items_item_rect(int32_t n)
{
	const iw_items_state* items = &iw_app.items;
	if (items->detail)
	{
		const RECT view = iw_view_rect(&items->view);
		RECT r;
		r.left = 0;
		r.top = n * items->row_height;
		r.right = items_max(view.right - view.left, items->view.scroll_size.cx);
		r.bottom = (n + 1) * items->row_height;
		return r;
	}
	return iw_grid_cell(&items->grid, n);
}

static int32_t items_item_from_point(POINT point)
{
	const iw_items_state* items = &iw_app.items;
	const int32_t count = (int32_t)items->entry_count;
	int32_t n;
	if (point.x < 0 || point.y < 0) return -1;
	if (!items->detail) return iw_grid_hit(&items->grid, point, count);
	n = point.y / items->row_height;
	return n < count ? n : -1;
}

static void items_invalidate_item(int32_t n)
{
	iw_view_base* view = &iw_app.items.view;
	RECT r;
	if (!items_valid(n)) return;
	r = items_item_rect(n);
	OffsetRect(&r, -view->scroll.x, -view->scroll.y);
	InvalidateRect(view->hwnd, &r, FALSE);
}

static void items_ensure_visible(int32_t n)
{
	iw_view_base* view = &iw_app.items.view;
	RECT view_rect;
	RECT r;
	if (n < 0) return;
	view_rect = iw_view_rect(view);
	r = items_item_rect(n);
	if (r.top < view->scroll.y) iw_view_scroll_to(view, view->scroll.x, r.top);
	else if ((r.bottom - view->scroll.y) > view_rect.bottom - view_rect.top)
		iw_view_scroll_to(view, view->scroll.x, r.bottom - (view_rect.bottom - view_rect.top));
}

/* Always sent: a control-click that only adds an item still changes what the picture pane shows. */
static void items_selection_changed(void)
{
	SendMessageW(GetAncestor(iw_app.items.view.hwnd, GA_ROOT), IW_WM_SELECTION_CHANGED, 0, 0);
}

static void items_select(int32_t n, bool control, bool shift)
{
	iw_items_state* items = &iw_app.items;
	if (!items_valid(n)) return;
	iw_selection_click(&items->selection, n, control, shift);
	items_ensure_visible(items->selection.focus);
	InvalidateRect(items->view.hwnd, NULL, TRUE);
	items_selection_changed();
}

static void items_layout_items(bool top, int32_t first)
{
	iw_items_state* items = &iw_app.items;
	const int32_t count = (int32_t)items->entry_count;
	const iw_view_just just = top ? IW_JUST_TOP : IW_JUST_NONE;
	if (items->detail)
	{
		items->view.line_y = items->row_height;
		iw_view_set_scroll_size(&items->view, 0, count * items->row_height, just);
	}
	else
	{
		RECT client;
		int32_t cy = 0;
		GetClientRect(items->view.hwnd, &client);
		iw_grid_layout(&items->grid, items_max((client.right - client.left) - items->view.gutter_min.cx, 0), count,
		               iw_ui_px(items->thumbnail_size), items->row_height);
		items->view.line_y = items->grid.row_height;
		if (first >= 0 && first < count) items->view.scroll.y = iw_grid_cell(&items->grid, first).top;
		if (count > 0) cy = iw_grid_cell(&items->grid, count - 1).bottom;
		iw_view_set_scroll_size(&items->view, 0, cy, just);
	}
	items_update_decode_size();
	items_prime_thumb_chain();
}

static void items_update_bars(void)
{
	const iw_items_state* items = &iw_app.items;
	if (!IsWindow(items->tool_bar)) return;
	SendMessageW(items->tool_bar, TB_CHECKBUTTON, ID_ITEMS_THUMBNAILS, MAKELPARAM(!items->detail, 0));
	SendMessageW(items->tool_bar, TB_CHECKBUTTON, ID_ITEMS_DETAILS, MAKELPARAM(items->detail, 0));
}

static void items_set_view_mode(bool detail)
{
	iw_items_state* items = &iw_app.items;
	if (items->detail == detail) return;
	items->detail = detail;
	items_update_bars();
	items_layout_items(true, -1);
	items_ensure_visible(items->selection.focus);
	InvalidateRect(items->view.hwnd, NULL, TRUE);
}

void iw_items_layout_controls(RECT client)
{
	iw_items_state* items = &iw_app.items;
	const int32_t cx = items->view.bar_cx;
	RECT last = {0, 0, cx, cx};
	const int32_t buttons = (int32_t)SendMessageW(items->tool_bar, TB_BUTTONCOUNT, 0, 0);
	int32_t tool_height;
	int32_t y_end;
	int32_t y;
	if (buttons > 0) SendMessageW(items->tool_bar, TB_GETITEMRECT, (WPARAM)(buttons - 1), (LPARAM)&last);
	tool_height = last.bottom;
	y_end = items_max(client.bottom - items->view.gutter.cy, 0);
	y = items_max(y_end - tool_height, 0);
	iw_view_place_control(items->tool_bar, (RECT){client.right - cx, y, client.right, y + tool_height});
	items->view.reserved_bottom = tool_height;
}

static bool items_arena_at(iw_arena_mark mark)
{
	const iw_arena* arena = &iw_app.items.arena;
	return arena->chunks == mark.chunks && arena->base == mark.base && arena->cap == mark.cap &&
	       arena->used == mark.used;
}

static void items_list_begin(void)
{
	items_end_press(true);
	iw_arena* arena = &iw_app.items.arena;
	if (items_list_valid && items_arena_at(items_list_end)) iw_arena_restore(arena, items_list_start);
	items_list_start = iw_arena_save(arena);
	items_list_end = items_list_start;
	items_list_valid = true;
}

static void items_list_mark(void)
{
	items_list_end = iw_arena_save(&iw_app.items.arena);
}

/* Something allocated outside the group since its last allocation keeps the group from being given back. */
static void items_list_check(void)
{
	items_list_valid = items_list_valid && items_arena_at(items_list_end);
}

static void items_rebuild(void)
{
	iw_items_state* items = &iw_app.items;
	size_t count = items->has_folder ? items->folder.count : 0;
	iw_view_entry* entries = NULL;
	items->tool_item = -1;
	items_list_begin();
	if (count != 0)
	{
		entries = iw_arena_array(&items->arena, count, sizeof *entries, _Alignof(iw_view_entry));
		if (entries == NULL)
		{
			count = 0;
			iw_log_write(IW_LOG_ERROR, IW_STR("Out of memory for the item list"));
		}
	}
	items_list_mark();
	/* The listing is kept in key order, which is the order the stable sort starts from. */
	for (size_t i = 0; i < count; ++i)
	{
		entries[i].thumb = &items->folder.thumbs[i];
		entries[i].key = items->folder.thumbs[i].key;
		entries[i].attempted_edge = 0;
	}
	items->entries = entries;
	items->entry_count = count;
	items->entry_capacity = count;
	items_sort();
	items_count_loaded();
	items->cache_dirty = true;
}

/* A bottom-up merge sort: stable, so equal items keep their order as std::stable_sort kept it. */
static void items_merge_sort(iw_view_entry* entries, iw_view_entry* spare, size_t count, iw_compare_fn compare,
                             const iw_shell_folder* folder)
{
	iw_view_entry* from = entries;
	iw_view_entry* to = spare;
	for (size_t width = 1; width < count; width *= 2)
	{
		for (size_t lo = 0; lo < count; lo += 2 * width)
		{
			const size_t mid = items_min_size(lo + width, count);
			const size_t hi = items_min_size(mid + width, count);
			size_t i = lo;
			size_t j = mid;
			size_t k = lo;
			while (i < mid && j < hi)
			{
				if (compare(folder, from[j].thumb, from[i].thumb) < 0) to[k++] = from[j++];
				else to[k++] = from[i++];
			}
			while (i < mid) to[k++] = from[i++];
			while (j < hi) to[k++] = from[j++];
		}
		{
			iw_view_entry* swap = from;
			from = to;
			to = swap;
		}
	}
	if (from != entries) memcpy(entries, from, count * sizeof *entries);
}

static void items_sort(void)
{
	iw_items_state* items = &iw_app.items;
	const size_t count = items->entry_count;
	iw_arena_mark mark;
	iw_view_entry* spare;
	if (!items->has_folder || items->compare == NULL || count < 2) return;
	mark = iw_arena_save(&iw_app.scratch);
	spare = iw_arena_array(&iw_app.scratch, count, sizeof *spare, _Alignof(iw_view_entry));
	if (spare != NULL)
	{
		items_merge_sort(items->entries, spare, count, items->compare, &items->folder.shell);
		items->cache_dirty = true;
	}
	else iw_log_write(IW_LOG_ERROR, IW_STR("Out of memory for sorting the items"));
	iw_arena_restore(&iw_app.scratch, mark);
}

static void items_count_loaded(void)
{
	iw_items_state* items = &iw_app.items;
	items->loaded = 0;
	for (size_t i = 0; i < items->entry_count; ++i)
		if (iw_dib_is_open(&items->entries[i].thumb->dib)) items->loaded += 1;
}

/* Load the actual grid edge. Details show icons, but still need thumbnails for the picture pane. */
static void items_update_decode_size(void)
{
	iw_items_state* items = &iw_app.items;
	const int32_t edge = items->detail ? iw_ui_px(items->thumbnail_size) : items->grid.edge;
	if (!items->thumb_tracking && edge > 0 && edge != items->decode_size)
	{
		items->decode_size = edge;
		for (size_t i = 0; i < items->entry_count; ++i) items->entries[i].attempted_edge = 0;
		InterlockedIncrement(&items->thumb_order);
	}
}

static void items_set_sort_command(int32_t id)
{
	iw_items_state* items = &iw_app.items;
	switch (id)
	{
	case ID_VIEW_SORT_TYPE: items->compare = iw_thumb_compare_type; break;
	case ID_VIEW_SORT_DATE: items->compare = iw_thumb_compare_date; break;
	case ID_VIEW_SORT_SIZE: items->compare = iw_thumb_compare_size; break;
	default:
		id = ID_VIEW_SORT_NAME;
		items->compare = iw_thumb_compare_name;
		break;
	}
	items->sort_command = id;
}

/* Falls back to the first loadable item when the focus is gone, so a new folder shows something. */
static bool items_reselect(iw_string focus, bool top)
{
	iw_items_state* items = &iw_app.items;
	items_end_press(true);
	const int32_t count = (int32_t)items->entry_count;
	items_list_check();
	iw_selection_reset(&items->selection, &items->arena, count);
	items_list_mark();
	for (int32_t i = 0; i < count && focus.len != 0; ++i)
	{
		const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
		const bool same = iw_string_eq(items_display_name(&iw_app.scratch, i,
		                                                  SHGDN_FORPARSING | ITEMS_SHGDN_INCLUDE_NONFILESYS),
		                               focus);
		iw_arena_restore(&iw_app.scratch, mark);
		if (same)
		{
			iw_selection_select_only(&items->selection, i);
			break;
		}
	}
	const bool matched = items->selection.focus >= 0;
	if (!matched)
	{
		for (int32_t i = 0; i < count; ++i)
		{
			if (!iw_thumb_loadable(items->entries[i].thumb)) continue;
			iw_selection_select_only(&items->selection, i);
			break;
		}
	}
	items_layout_items(top, -1);
	items_ensure_visible(items->selection.focus);
	InvalidateRect(items->view.hwnd, NULL, TRUE);
	items_selection_changed();
	items_prime_thumb_chain();
	return matched;
}

static void items_populate(iw_string focus, bool top)
{
	InterlockedIncrement(&iw_app.items.thumb_order);
	items_rebuild();
	items_reselect(focus, top);
	items_start_watch();
}

/* Queueing the watch wakes the previous one, which stops. A folder with no path still queues one. */
static void items_start_watch(void)
{
	iw_items_state* items = &iw_app.items;
	const LONG generation = InterlockedIncrement(&items->watch_generation);
	const iw_status status = {&items->watch_generation, generation};
	iw_job* job = iw_job_acquire(IW_JOB_WATCH, &items->alive, &status);
	iw_string path = IW_STR("");
	if (job == NULL)
	{
		iw_log_write(IW_LOG_WARN, IW_STR("No job slot for the folder watch"));
		return;
	}
	if (!items->has_folder || !iw_folder_path(&items->folder, &path)) path = IW_STR("");
	job->wake = iw_worker_wake(&items->directory);
	job->path = iw_text_wide_arena(&job->arena, path);
	if (!iw_worker_post(&items->directory, job)) iw_job_release(job);
}

/* The list still names the old folder's thumbs, so it is cleared here before the caller rebuilds it. */
static void items_adopt_folder(iw_folder next)
{
	iw_items_state* items = &iw_app.items;
	items->entries = NULL;
	items->entry_count = 0;
	items->entry_capacity = 0;
	items->tool_item = -1;
	if (items->has_folder) iw_folder_close(&items->folder);
	items->folder = next;
	items->has_folder = true;
}

/* A new destination discards the forward history. */
static bool items_push_history(const iw_item* item)
{
	iw_items_state* items = &iw_app.items;
	const size_t keep = items->history_count != 0 ? items->history_index + 1 : 0;
	iw_item copy = iw_item_clone(item->pidl);
	if (iw_item_is_null(&copy)) return false;
	if (keep + 1 > items->history_capacity)
	{
		const size_t capacity = items->history_capacity != 0 ? items->history_capacity * 2 : ITEMS_HISTORY_FIRST;
		iw_item* grown = iw_arena_grow(&items->arena, items->history, items->history_capacity * sizeof(iw_item),
		                               capacity * sizeof(iw_item), _Alignof(iw_item));
		if (grown == NULL)
		{
			iw_item_free(&copy);
			return false;
		}
		items->history = grown;
		items->history_capacity = capacity;
	}
	for (size_t i = keep; i < items->history_count; ++i) iw_item_free(&items->history[i]);
	items->history_count = keep;
	items->history[items->history_count++] = copy;
	items->history_index = items->history_count - 1;
	return true;
}

static void items_free_history(iw_items_state* items)
{
	for (size_t i = 0; i < items->history_count; ++i) iw_item_free(&items->history[i]);
	items->history = NULL;
	items->history_count = 0;
	items->history_index = 0;
	items->history_capacity = 0;
}

/* False, with nothing changed, when item cannot be opened. */
static bool items_navigate(const iw_item* item)
{
	iw_items_state* items = &iw_app.items;
	iw_folder next = {0};
	if (iw_item_is_null(item) || !iw_folder_open(&next, items->view.hwnd, item)) return false;
	if (!items_push_history(item))
	{
		iw_folder_close(&next);
		return false;
	}
	items_adopt_folder(next);
	items_populate(IW_STR(""), true);
	return true;
}

static bool items_open_callback(void* context, const iw_item* item)
{
	(void)context;
	return items_navigate(item);
}

static void items_browse_parent(void)
{
	iw_items_state* items = &iw_app.items;
	iw_item parent;
	HCURSOR previous;
	if (!iw_items_can_go_parent()) return;
	previous = iw_cursor_wait_begin();
	parent = iw_item_clone(items->folder.item.pidl);
	if (!iw_item_is_null(&parent)) iw_item_strip_to_parent(&parent);
	(void)items_navigate(&parent);
	iw_item_free(&parent);
	SetCursor(previous);
}

static void items_browse_back(void)
{
	iw_items_state* items = &iw_app.items;
	HCURSOR previous;
	if (!iw_items_can_go_back()) return;
	previous = iw_cursor_wait_begin();
	{
		iw_folder next = {0};
		if (iw_folder_open(&next, items->view.hwnd, &items->history[items->history_index - 1]))
		{
			items->history_index -= 1;
			items_adopt_folder(next);
			items_populate(IW_STR(""), true);
		}
	}
	SetCursor(previous);
}

static void items_browse_forward(void)
{
	iw_items_state* items = &iw_app.items;
	HCURSOR previous;
	if (!iw_items_can_go_forward()) return;
	previous = iw_cursor_wait_begin();
	{
		iw_folder next = {0};
		if (iw_folder_open(&next, items->view.hwnd, &items->history[items->history_index + 1]))
		{
			items->history_index += 1;
			items_adopt_folder(next);
			items_populate(IW_STR(""), true);
		}
	}
	SetCursor(previous);
}

/* F5 reads the folder afresh, so its thumbnails are decoded again even when the shell returns the same PIDLs. */
static void items_refresh(void)
{
	iw_items_state* items = &iw_app.items;
	iw_folder next = {0};
	HCURSOR previous;
	iw_arena_mark mark;
	iw_string focus;
	if (!items->has_folder) return;
	previous = iw_cursor_wait_begin();
	mark = iw_arena_save(&iw_app.scratch);
	focus = items_focus_name(&iw_app.scratch);
	if (iw_folder_open(&next, items->view.hwnd, &items->folder.item))
	{
		items_adopt_folder(next);
		items_populate(focus, false);
	}
	else
	{
		iw_log_write(IW_LOG_WARN, IW_STR("Refresh folder: cannot open or read the folder"));
		MessageBeep(MB_OK);
	}
	iw_arena_restore(&iw_app.scratch, mark);
	SetCursor(previous);
}

void iw_items_navigate(const iw_item* item)
{
	if (items_navigate(item)) return;
	iw_log_write(IW_LOG_WARN, IW_STR("Open address: cannot open or read the folder"));
	MessageBeep(MB_OK);
}

/* A superseded watch's change is dropped: its status has moved on. */
void iw_items_on_dir_changed(iw_job* job)
{
	iw_items_state* items = &iw_app.items;
	iw_arena_mark mark;
	HCURSOR previous;
	iw_string focus;
	if (iw_status_stale(&job->status) || !items->has_folder) return;
	previous = iw_cursor_wait_begin();
	mark = iw_arena_save(&iw_app.scratch);
	focus = items_focus_name(&iw_app.scratch);
	if (iw_folder_refresh(&items->folder))
	{
		InterlockedIncrement(&items->thumb_order);
		items_rebuild();
		items_reselect(focus, false);
	}
	else
	{
		iw_log_write(IW_LOG_WARN, IW_STR("Could not read the changed folder"));
	}
	iw_arena_restore(&iw_app.scratch, mark);
	SetCursor(previous);
}

static size_t items_first_on_screen(void)
{
	const iw_items_state* items = &iw_app.items;
	const int32_t y = items->view.scroll.y;
	if (items->detail) return (size_t)(y / items->row_height);
	return (size_t)((y / items->grid.row_height) * items->grid.columns);
}

/* The chain carries one thumbnail job at a time: each completion posts the next. */
static void items_prime_thumb_chain(void)
{
	if (!iw_app.items.thumb_tracking && iw_app.items.thumb_jobs == 0) items_thumb_loaded(NULL, 0, 0);
}

static void items_evict_thumb(iw_items_state* items, size_t index)
{
	iw_view_entry* entry = &items->entries[index];
	if (!iw_dib_is_open(&entry->thumb->dib)) return;
	iw_dib_close(&entry->thumb->dib);
	entry->thumb->decoded_edge = 0;
	entry->attempted_edge = 0;
	items->loaded -= 1;
}

/* Attaches a finished thumbnail, then posts the next decode, starting from the top of the view. */
static void items_thumb_loaded(iw_dib* dib, uint32_t key, int32_t edge)
{
	iw_items_state* items = &iw_app.items;
	const size_t count = items->entry_count;
	if (!items->alive || !items->has_folder || count == 0 || items->thumb_tracking) return;
	const size_t first = items_first_on_screen();
	if (first >= count) return;
	const RECT view = iw_view_rect(&items->view);
	if (view.right <= 0 || view.bottom <= 0) return;
	const int32_t row = items->detail ? items->row_height : items->grid.row_height;
	const size_t columns = items->detail ? 1u : (size_t)items->grid.columns;
	const size_t visible = ((size_t)view.bottom / (size_t)row + 2u) * columns;
	const size_t decode = (size_t)items->decode_size;
	const size_t budget = ITEMS_DECODE_BUDGET / (decode * decode * 4u);
	const size_t span = visible > budget ? visible : budget;
	const size_t end = span < count - first ? first + span : count;
	const size_t start = end >= span ? end - span : 0;
	const int32_t focused = items->selection.focus;

	if (items->cache_dirty || start != items->cache_first || end != items->cache_end)
	{
		const size_t old_start = items->cache_dirty ? 0 : items->cache_first;
		const size_t old_end = items->cache_dirty ? count : items->cache_end;
		for (size_t i = old_start; i < old_end; ++i)
		{
			if (i < start || i >= end) items_evict_thumb(items, i);
		}
		items->cache_first = start;
		items->cache_end = end;
		items->cache_dirty = false;
	}
	if (edge == items->decode_size)
	{
		for (size_t i = start; i < end; ++i)
		{
			if (items->entries[i].key != key) continue;
			items->entries[i].attempted_edge = edge;
			if (dib == NULL || !iw_dib_is_open(dib)) break;
			iw_thumb* thumb = items->entries[i].thumb;
			if (!iw_dib_is_open(&thumb->dib)) items->loaded += 1;
			iw_dib_attach(&thumb->dib, dib);
			thumb->decoded_edge = edge;
			items_invalidate_item((int32_t)i);
			break;
		}
	}
	for (size_t i = 0; i < end - start + 1u; ++i)
	{
		if (i == 0 && (focused < 0 || (size_t)focused < start || (size_t)focused >= end)) continue;
		const size_t j = i == 0 ? (size_t)focused : start + (first - start + i - 1u) % (end - start);
		iw_view_entry* entry = &items->entries[j];
		int posted;
		if (entry->attempted_edge == items->decode_size) continue;
		posted = items_post_thumb(j);
		if (posted < 0) return;
		if (posted > 0)
		{
			items->thumb_jobs += 1;
			return;
		}
		entry->attempted_edge = items->decode_size;
	}
}

static void items_thumb_job_complete(iw_dib* dib, uint32_t key, int32_t edge)
{
	if (iw_app.items.thumb_jobs > 0) iw_app.items.thumb_jobs -= 1;
	items_thumb_loaded(dib, key, edge);
}

/* 1 when queued, 0 when entry j wants no decode, -1 when no job could be taken. */
static int items_post_thumb(size_t j)
{
	iw_items_state* items = &iw_app.items;
	iw_thumb* thumb = items->entries[j].thumb;
	iw_arena_mark mark;
	iw_string name;
	iw_status status;
	iw_job* job;
	if (thumb->decoded_edge == items->decode_size || !iw_thumb_loadable(thumb)) return 0;
	if (iw_dib_is_open(&thumb->dib))
	{
		const SIZE original = iw_dib_original_size(&thumb->dib);
		if (original.cx <= items->decode_size && original.cy <= items->decode_size &&
		    items_same_size(original, iw_dib_size(&thumb->dib)))
			return 0;
	}
	mark = iw_arena_save(&iw_app.scratch);
	name = items_display_name(&iw_app.scratch, (int32_t)j, SHGDN_FORPARSING | ITEMS_SHGDN_INCLUDE_NONFILESYS);
	if (name.len == 0)
	{
		iw_arena_restore(&iw_app.scratch, mark);
		return 0;
	}
	status.order = &items->thumb_order;
	status.expected = InterlockedCompareExchange(&items->thumb_order, 0, 0);
	job = iw_job_acquire(IW_JOB_THUMB, &items->alive, &status);
	if (job == NULL)
	{
		iw_arena_restore(&iw_app.scratch, mark);
		return -1;
	}
	job->key = items->entries[j].key;
	job->edge = items->decode_size;
	job->path = iw_text_wide_arena(&job->arena, name);
	iw_arena_restore(&iw_app.scratch, mark);
	if (job->path.p == NULL || !iw_worker_post(&items->loader, job))
	{
		iw_job_release(job);
		return -1;
	}
	return 1;
}

void iw_items_on_thumb_complete(iw_job* job)
{
	const bool current = !iw_status_stale(&job->status);
	items_thumb_job_complete(current ? &job->dib : NULL, job->key, current ? job->edge : 0);
}

/* The chain stops when a full pool refuses its next decode. Once no decode is in flight, the drain starts it again. */
void iw_items_retry_refused(void)
{
	items_prime_thumb_chain();
}

static bool items_open_item(int32_t n)
{
	iw_items_state* items = &iw_app.items;
	iw_thumb* thumb;
	iw_item item = {NULL};
	bool folder;
	if (!items_valid(n)) return false;
	thumb = items->entries[n].thumb;
	items_full_item(thumb, &item);
	folder = iw_thumb_is_folder(thumb);
	if (thumb->attribs & SFGAO_LINK)
	{
		iw_shell_resolve_link(&item);
		folder = (iw_item_attributes(&item, SFGAO_FOLDER) & SFGAO_FOLDER) != 0;
	}
	if (folder && !items_navigate(&item))
	{
		iw_log_write(IW_LOG_WARN, IW_STR("Open focused folder: cannot open or read the folder"));
		MessageBeep(MB_OK);
	}
	iw_item_free(&item);
	return folder;
}

static bool items_can_preview(int32_t index)
{
	iw_items_state* items = &iw_app.items;
	iw_thumb* thumb;
	iw_arena_mark mark;
	iw_string name;
	iw_wslice wide;
	const wchar_t* extension;
	iw_string extension_text;
	dd_string extension_view;
	const lf_file_type_info* info;
	bool can;
	if (!items_valid(index)) return false;
	thumb = items->entries[index].thumb;
	if (!iw_thumb_loadable(thumb)) return false;
	if (iw_dib_is_open(&thumb->dib)) return true;
	mark = iw_arena_save(&iw_app.scratch);
	name = items_display_name(&iw_app.scratch, index, SHGDN_FORPARSING | ITEMS_SHGDN_INCLUDE_NONFILESYS);
	wide = iw_text_wide_arena(&iw_app.scratch, name);
	extension = wide.p != NULL ? PathFindExtensionW(wide.p) : L"";
	extension_text = iw_text_utf8_arena(&iw_app.scratch, extension, (size_t)lstrlenW(extension));
	extension_view.p = extension_text.p != NULL ? extension_text.p : (const uint8_t*)"";
	extension_view.len = extension_text.len;
	info = lf_file_type_info_of(lf_file_type_from_extension(extension_view));
	can = lf_can_decode(info->image) || lf_can_decode_document(info->image);
	iw_arena_restore(&iw_app.scratch, mark);
	return can;
}

static void items_activate_focus(void)
{
	const int32_t focus = iw_app.items.selection.focus;
	if (focus >= 0 && !items_open_item(focus) && items_can_preview(focus))
		SendMessageW(GetAncestor(iw_app.items.view.hwnd, GA_ROOT), WM_COMMAND, ID_MODE_FULLSCREEN, 0);
}

void iw_items_activate_focus(void)
{
	items_activate_focus();
}

bool iw_items_focus_photo(void)
{
	const iw_items_state* items = &iw_app.items;
	const int32_t focus = items->selection.focus;
	if (focus < 0 || !items_can_preview(focus)) return false;
	if (items->selection.selected != 1 || !iw_selection_contains(&items->selection, focus))
		items_select(focus, false, false);
	return true;
}

void iw_items_step_photo(int32_t direction)
{
	const int32_t count = (int32_t)iw_app.items.entry_count;
	const int32_t focus = iw_app.items.selection.focus;
	const int32_t start = focus >= 0 ? focus + direction : (direction > 0 ? 0 : count - 1);
	for (int32_t i = start; i >= 0 && i < count; i += direction)
	{
		if (!items_can_preview(i)) continue;
		items_select(i, false, false);
		return;
	}
}

static void items_on_lbuttondown(HWND window, UINT flags, POINT point)
{
	items_end_press(true);
	iw_items_state* items = &iw_app.items;
	const POINT at = items_point_plus(point, items->view.scroll);
	const int32_t n = items_item_from_point(at);
	SetFocus(window);
	items_gesture.checkbox_click = false;
	if (n >= 0 && items->selection.selected > 1)
	{
		const RECT box = items_checkbox(items_item_rect(n));
		if (PtInRect(&box, at))
		{
			items_gesture.checkbox_click = true;
			items_select(n, true, false);
			return;
		}
	}
	items_gesture.client_start = point;
	items_gesture.origin = at;
	items_gesture.pointer = point;
	items_gesture.target = n;
	items_gesture.mods = flags & (MK_CONTROL | MK_SHIFT);
	items_gesture.was_selected = iw_selection_contains(&items->selection, n);
	items_gesture.pending = true;
	SetCapture(window);
}

static void items_band_update(POINT point)
{
	iw_items_state* items = &iw_app.items;
	const POINT a = items_gesture.origin;
	const POINT b = items_point_plus(point, items->view.scroll);
	const RECT band = {items_min(a.x, b.x), items_min(a.y, b.y), items_max(a.x, b.x) + 1, items_max(a.y, b.y) + 1};
	items_gesture.last_hit = -1;
	items_gesture.pointer = point;
	items_gesture.band_scroll = items->view.scroll;
	items_gesture.band = band;
	for (int32_t i = 0; i < items->selection.size; ++i)
	{
		const RECT cell = items_item_rect(i);
		RECT overlap;
		const bool hit = IntersectRect(&overlap, &cell, &band) != 0;
		if (hit) items_gesture.last_hit = i;
		iw_selection_band_hit(&items->selection, i, hit, items_gesture.mods);
	}
	InvalidateRect(items->view.hwnd, NULL, FALSE);
}

static void items_end_press(bool cancel)
{
	iw_items_state* items = &iw_app.items;
	const bool marquee = items_gesture.marquee;
	if (!items_gesture.pending && !marquee) return;
	items_gesture.pending = items_gesture.marquee = false;
	if (marquee)
	{
		KillTimer(items->view.hwnd, ITEMS_BAND_TIMER);
		iw_selection_band_end(&items->selection, items_gesture.last_hit, cancel);
		InvalidateRect(items->view.hwnd, NULL, FALSE);
	}
	if (GetCapture() == items->view.hwnd) ReleaseCapture();
	if (marquee && !cancel) items_selection_changed();
}

static void items_on_lbuttonup(POINT point)
{
	if (items_gesture.marquee)
	{
		items_band_update(point);
		items_end_press(false);
	}
	else if (items_gesture.pending)
	{
		const int32_t n = items_gesture.target;
		const UINT mods = items_gesture.mods;
		items_end_press(false);
		if (n >= 0) items_select(n, (mods & MK_CONTROL) != 0, (mods & MK_SHIFT) != 0);
	}
}

typedef struct items_drag_source
{
	IDropSource iface;
	HWND badge;
} items_drag_source;

static HRESULT STDMETHODCALLTYPE items_drag_query(IDropSource* self, REFIID iid, void** out)
{
	if (out == NULL) return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IDropSource)) return E_NOINTERFACE;
	*out = self;
	return S_OK;
}

static ULONG STDMETHODCALLTYPE items_drag_ref(IDropSource* self)
{
	(void)self;
	return 1;
}

static HRESULT STDMETHODCALLTYPE items_drag_continue(IDropSource* self, BOOL escape, DWORD keys)
{
	(void)self;
	if (escape || (keys & MK_RBUTTON) != 0) return DRAGDROP_S_CANCEL;
	return (keys & MK_LBUTTON) != 0 ? S_OK : DRAGDROP_S_DROP;
}

static HRESULT STDMETHODCALLTYPE items_drag_feedback(IDropSource* self, DWORD effect)
{
	(void)effect;
	iw_legacy_drag_badge_follow(((const items_drag_source*)self)->badge);
	return DRAGDROP_S_USEDEFAULTCURSORS;
}

static IDropSourceVtbl items_drag_vtbl = {items_drag_query, items_drag_ref, items_drag_ref,
                                          items_drag_continue, items_drag_feedback};

static void items_drag_selection(int32_t target)
{
	iw_items_state* items = &iw_app.items;
	IShellFolder* folder = items->folder.shell.folder;
	if (folder == NULL || items->selection.selected == 0) return;
	iw_arena arena;
	iw_arena_init_growable(&arena, ITEMS_ARENA_CHUNK);
	LPCITEMIDLIST* pidls = iw_arena_array(&arena, (size_t)items->selection.selected, sizeof(LPCITEMIDLIST),
	                                    _Alignof(LPCITEMIDLIST));
	if (pidls == NULL)
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Out of memory for dragging the selection"));
		iw_arena_free(&arena);
		return;
	}
	UINT n = 0;
	for (int32_t i = 0; i < items->selection.size; ++i)
		if (iw_selection_contains(&items->selection, i)) pidls[n++] = items->entries[i].thumb->pidl;
	const HRESULT ole = OleInitialize(NULL);
	if (SUCCEEDED(ole))
	{
		IDataObject* data = NULL;
		HRESULT hr = folder->lpVtbl->GetUIObjectOf(folder, items->view.hwnd, n, pidls, &IID_IDataObject, NULL, (void**)&data);
		if (SUCCEEDED(hr) && data != NULL)
		{
			wchar_t label[IW_TEXT_CAP];
			label[0] = L'\0';
			if (n == 1 && items_valid(target))
			{
				const iw_string name = items_display_name(&arena, target, SHGDN_NORMAL);
				if (name.len > 0 && name.len < IW_TEXT_CAP)
				{
					const int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)name.p,
					                                    (int)name.len, label, IW_TEXT_CAP - 1);
					label[len] = L'\0';
				}
			}
			items_drag_source source = {{&items_drag_vtbl}, iw_legacy_drag_badge(items->view.hwnd, label, n)};
			DWORD effect = DROPEFFECT_NONE;
			hr = SHDoDragDrop(items->view.hwnd, data, &source.iface, DROPEFFECT_COPY, &effect);
			if (source.badge != NULL) DestroyWindow(source.badge);
			data->lpVtbl->Release(data);
		}
		if (FAILED(hr)) iw_log_write(IW_LOG_WARN, IW_STR("Could not drag the selection"));
		OleUninitialize();
	}
	else iw_log_write(IW_LOG_WARN, IW_STR("Could not initialise drag and drop"));
	iw_arena_free(&arena);
}

static void items_on_dblclk(HWND window, POINT point)
{
	const HCURSOR previous = iw_cursor_wait_begin();
	const iw_items_state* items = &iw_app.items;
	const bool first_on_checkbox = items_gesture.checkbox_click;
	int32_t n;
	items_gesture.checkbox_click = false;
	SetFocus(window);
	n = items_item_from_point(items_point_plus(point, items->view.scroll));
	if (n >= 0)
	{
		const RECT box = items_checkbox(items_item_rect(n));
		if (first_on_checkbox && PtInRect(&box, items_point_plus(point, items->view.scroll)))
		{
			SetCursor(previous);
			return;
		}
		items_select(n, false, false);
		items_activate_focus();
	}
	SetCursor(previous);
}

static void items_on_mousemove(POINT point)
{
	iw_items_state* items = &iw_app.items;
	if (items_gesture.pending)
	{
		const LONG dx = point.x - items_gesture.client_start.x;
		const LONG dy = point.y - items_gesture.client_start.y;
		if ((int64_t)dx * dx + (int64_t)dy * dy < ITEMS_DRAG_PX * ITEMS_DRAG_PX) return;
		if (items_gesture.was_selected && items_gesture.mods == 0)
		{
			const int32_t target = items_gesture.target;
			items_end_press(false);
			items_drag_selection(target);
			return;
		}
		items_gesture.pending = false;
		items_gesture.marquee = true;
		iw_selection_band_begin(&items->selection);
		if (SetTimer(items->view.hwnd, ITEMS_BAND_TIMER, 16, NULL) == 0)
			iw_log_last_error(IW_STR("SetTimer (selection band)"));
	}
	if (items_gesture.marquee)
	{
		SetCursor(LoadCursorW(NULL, IDC_CROSS));
		items_band_update(point);
		return;
	}
	int32_t n;
	n = items_item_from_point(items_point_plus(point, items->view.scroll));
	if (items->tool_item == n) return;
	TRACKMOUSEEVENT leave = {sizeof leave, TME_LEAVE, items->view.hwnd, 0};
	TrackMouseEvent(&leave);
	if (IsWindow(items->tool_tip)) SendMessageW(items->tool_tip, TTM_ACTIVATE, FALSE, 0);
	items->tool_item = n;
	if (n != -1 && IsWindow(items->tool_tip)) SendMessageW(items->tool_tip, TTM_ACTIVATE, TRUE, 0);
	InvalidateRect(items->view.hwnd, NULL, FALSE);
}

static void items_key_select(int32_t n, bool control, bool shift)
{
	if (!items_valid(n)) return;
	if (control && !shift)
	{
		iw_app.items.selection.focus = n;
		items_ensure_visible(n);
		InvalidateRect(iw_app.items.view.hwnd, NULL, FALSE);
		items_selection_changed();
	}
	else items_select(n, false, shift);
}

static bool items_on_keydown(UINT key)
{
	const iw_items_state* items = &iw_app.items;
	const int32_t count = (int32_t)items->entry_count;
	const int32_t focus = items->selection.focus;
	const bool control = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
	const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
	RECT view_rect;
	int32_t row;
	int32_t columns;
	int32_t page;
	if (key == VK_ESCAPE && (items_gesture.pending || items_gesture.marquee))
	{
		items_end_press(true);
		return true;
	}
	if (items_gesture.pending || items_gesture.marquee) return true;
	if (key == VK_ESCAPE && items->selection.selected != 0)
	{
		const int32_t anchor = items->selection.anchor;
		iw_selection_clear(&iw_app.items.selection);
		iw_app.items.selection.focus = focus;
		iw_app.items.selection.anchor = anchor;
		InvalidateRect(items->view.hwnd, NULL, FALSE);
		items_selection_changed();
		return true;
	}
	if (count == 0) return false;
	if (focus == -1)
	{
		switch (key)
		{
		case VK_LEFT:
		case VK_UP:
		case VK_RIGHT:
		case VK_DOWN:
		case VK_PRIOR:
		case VK_NEXT: items_key_select(0, control, shift); return true;
		default: break;
		}
	}
	view_rect = iw_view_rect(&items->view);
	row = items->detail ? items->row_height : items->grid.row_height;
	columns = items->detail ? 1 : items->grid.columns;
	page = items_max((view_rect.bottom - view_rect.top) / row, 1) * columns;
	switch (key)
	{
	case VK_RETURN:
		if (!control && !shift) items_activate_focus();
		break;
	case VK_SPACE: items_select(focus, true, false); break;
	case VK_END: items_key_select(count - 1, control, shift); break;
	case VK_HOME: items_key_select(0, control, shift); break;
	case VK_LEFT: items_key_select(focus - 1, control, shift); break;
	case VK_UP: items_key_select(focus - columns, control, shift); break;
	case VK_RIGHT: items_key_select(focus + 1, control, shift); break;
	case VK_DOWN:
		/* Reaches a short final row from a column past its end. */
		items_key_select(items_min(focus + columns, count - 1), control, shift);
		break;
	case VK_PRIOR: items_key_select(items_max(focus - page, 0), control, shift); break;
	case VK_NEXT: items_key_select(items_min(focus + page, count - 1), control, shift); break;
	default: return false;
	}
	return true;
}

/* Built here rather than by IContextMenu's copy verb, which would load every context-menu handler into this process. */
static void items_copy_paths(const iw_wslice* paths, size_t count, size_t units)
{
	const HWND owner = iw_app.items.view.hwnd;
	const size_t total = units + 1;
	size_t bytes = 0;
	size_t pos = 0;
	HGLOBAL memory;
	DROPFILES* drop;
	wchar_t* out;
	if (!iw_mul_size(total, sizeof(wchar_t), &bytes) || !iw_add_size(sizeof(DROPFILES), bytes, &bytes)) return;
	memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
	if (memory == NULL)
	{
		iw_log_last_error(IW_STR("GlobalAlloc (clipboard)"));
		return;
	}
	drop = (DROPFILES*)GlobalLock(memory);
	if (drop == NULL)
	{
		iw_log_last_error(IW_STR("GlobalLock (clipboard)"));
		GlobalFree(memory);
		return;
	}
	/* The zeroed block ends the list with its second NUL. */
	memset(drop, 0, bytes);
	drop->pFiles = (DWORD)sizeof(DROPFILES);
	drop->fWide = TRUE;
	out = (wchar_t*)((uint8_t*)drop + sizeof(DROPFILES));
	for (size_t i = 0; i < count; ++i)
	{
		memcpy(out + pos, paths[i].p, (paths[i].len + 1) * sizeof(wchar_t));
		pos += paths[i].len + 1;
	}
	GlobalUnlock(memory);

	if (!OpenClipboard(owner))
	{
		iw_log_last_error(IW_STR("OpenClipboard"));
		GlobalFree(memory);
		return;
	}
	if (!EmptyClipboard())
	{
		iw_log_last_error(IW_STR("EmptyClipboard"));
		GlobalFree(memory);
		CloseClipboard();
		return;
	}
	/* The clipboard owns the block on success, and only on success. */
	if (SetClipboardData(CF_HDROP, memory) == NULL)
	{
		iw_log_last_error(IW_STR("SetClipboardData"));
		GlobalFree(memory);
	}
	CloseClipboard();
}

static void items_copy(void)
{
	iw_items_state* items = &iw_app.items;
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const int32_t selected = items->selection.selected;
	int32_t* list = NULL;
	iw_wslice* paths = NULL;
	size_t kept = 0;
	size_t units = 0;
	if (selected > 0)
	{
		list = iw_arena_array(&iw_app.scratch, (size_t)selected, sizeof *list, _Alignof(int32_t));
		paths = iw_arena_array(&iw_app.scratch, (size_t)selected, sizeof *paths, _Alignof(iw_wslice));
	}
	if (list != NULL && paths != NULL)
	{
		const int32_t listed = iw_selection_list(&items->selection, list, (size_t)selected);
		for (int32_t k = 0; k < listed; ++k)
		{
			const iw_string name = items_display_name(&iw_app.scratch, list[k],
			                                          SHGDN_FORPARSING | ITEMS_SHGDN_INCLUDE_NONFILESYS);
			const iw_wslice path = iw_text_wide_arena(&iw_app.scratch, name);
			if (path.p == NULL || path.len == 0 || !PathFileExistsW(path.p)) continue;
			paths[kept++] = path;
			units += path.len + 1;
		}
		if (kept != 0) items_copy_paths(paths, kept, units);
	}
	iw_arena_restore(&iw_app.scratch, mark);
}

static void items_view_sort(int32_t id)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const HCURSOR previous = iw_cursor_wait_begin();
	const iw_string focus = items_focus_name(&iw_app.scratch);
	items_set_sort_command(id);
	items_sort();
	items_reselect(focus, true);
	SetCursor(previous);
	iw_arena_restore(&iw_app.scratch, mark);
}

/* Opened from the command, not TBN_DROPDOWN, so the button needs no arrow to be clickable. */
static void items_on_options(void)
{
	const iw_items_state* items = &iw_app.items;
	RECT r = {0, 0, 0, 0};
	SendMessageW(items->tool_bar, TB_GETRECT, ID_ITEMS_OPTIONS, (LPARAM)&r);
	MapWindowPoints(items->tool_bar, NULL, (POINT*)&r, 2);
	items_track_view_menu(items_point(r.left, r.top), GetAncestor(items->view.hwnd, GA_ROOT),
	                      TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON);
}

static void items_tooltip_text(NMTTDISPINFOW* info)
{
	iw_items_state* items = &iw_app.items;
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_item full = {NULL};
	iw_string_buf text;
	const iw_thumb* thumb;
	char size_text[64];

	if ((info->uFlags & TTF_IDISHWND) == 0)
	{
		switch ((UINT)info->hdr.idFrom)
		{
		case ID_ITEMS_THUMBNAILS: info->lpszText = L"Thumbnails"; break;
		case ID_ITEMS_DETAILS: info->lpszText = L"Details"; break;
		case ID_ITEMS_OPTIONS: info->lpszText = L"View"; break;
		default: return;
		}
		info->hinst = NULL;
		return;
	}
	if (!items_valid(items->tool_item)) return;
	thumb = items->entries[items->tool_item].thumb;
	text = iw_string_buf_make(iw_slice_u8_make((uint8_t*)items->tool_text.text, IW_TEXT_CAP));
	iw_string_buf_add(&text, items_display_name(&iw_app.scratch, items->tool_item, SHGDN_NORMAL));
	items_full_item(thumb, &full);
	iw_string_buf_add(&text, IW_STR("\n"));
	iw_string_buf_add(&text, iw_item_type_name(&iw_app.scratch, &full));
	if (iw_thumb_loadable(thumb))
	{
		if (thumb->size_file != 0)
		{
			snprintf(size_text, sizeof size_text, "File Size %" PRId64 " bytes", thumb->size_file);
			iw_string_buf_add(&text, IW_STR("\n"));
			iw_string_buf_add(&text, iw_string_cstr(size_text));
		}
		if (iw_dib_is_open(&thumb->dib) && thumb->dib.info_text.len != 0)
		{
			iw_string_buf_add(&text, IW_STR("\n"));
			iw_string_buf_add(&text,
			                  iw_string_make((const uint8_t*)thumb->dib.info_text.text, thumb->dib.info_text.len));
		}
	}
	iw_item_free(&full);
	items->tool_text.len = text.len;
	items->tool_text.truncated = text.truncated;
	iw_text_wide_into(iw_text_view(&items->tool_text), items_tool_wide, IW_TEXT_CAP);
	info->lpszText = items_tool_wide;
	info->hinst = NULL;
	iw_arena_restore(&iw_app.scratch, mark);
}

bool iw_items_command(int32_t id)
{
	iw_items_state* items = &iw_app.items;
	switch (id)
	{
	case ID_ITEMS_OPTIONS: items_on_options(); return true;
	case ID_BROWSE_PARENT: items_browse_parent(); return true;
	case ID_BROWSE_BACK: items_browse_back(); return true;
	case ID_BROWSE_FORWARD: items_browse_forward(); return true;
	case ID_EDIT_COPY: items_copy(); return true;
	case ID_EDIT_SELECT_ALL:
		iw_selection_select_all(&items->selection);
		InvalidateRect(items->view.hwnd, NULL, TRUE);
		items_selection_changed();
		return true;
	case ID_EDIT_INVERTSELECTION:
		iw_selection_invert(&items->selection);
		InvalidateRect(items->view.hwnd, NULL, TRUE);
		items_selection_changed();
		return true;
	case ID_EDIT_TOGGLE_FOCUS: items_select(items->selection.focus, true, false); return true;
	case ID_VIEW_REFRESH: items_refresh(); return true;
	case ID_VIEW_SORT_NAME:
	case ID_VIEW_SORT_TYPE:
	case ID_VIEW_SORT_SIZE:
	case ID_VIEW_SORT_DATE: items_view_sort(id); return true;
	case ID_ITEMS_THUMBNAILS:
	case ID_ITEMS_DETAILS:
		items_set_view_mode(id == ID_ITEMS_DETAILS);
		items_selection_changed();
		return true;
	case ID_VIEW_NEXTIMAGE: iw_items_step_photo(1); return true;
	case ID_VIEW_PREVIOUSIMAGE: iw_items_step_photo(-1); return true;
	default: return false;
	}
}

void iw_items_status_text(iw_text_buf* out)
{
	const iw_items_state* items = &iw_app.items;
	char text[96];
	if (items->selection.selected > 1)
		snprintf(text, sizeof text, "%" PRId32 " of %zu selected", items->selection.selected, items->entry_count);
	else snprintf(text, sizeof text, "%zu items, %" PRId32 " thumbnails", items->entry_count, items->loaded);
	iw_text_set(out, iw_string_cstr(text));
}

void iw_items_selected(iw_arena* scratch, iw_preview_selection* out)
{
	const iw_items_state* items = &iw_app.items;
	const int32_t focus = items->selection.focus;
	const int32_t selected = items->selection.selected;
	int32_t* list;
	iw_preview_item* picked;
	int32_t listed;
	out->items = NULL;
	out->count = 0;
	out->selected = 0;
	out->bytes = 0;
	if (selected <= 0) return;
	list = iw_arena_array(scratch, (size_t)selected, sizeof *list, _Alignof(int32_t));
	picked = iw_arena_array(scratch, IW_MAX_CELLS, sizeof *picked, _Alignof(iw_preview_item));
	if (list == NULL || picked == NULL)
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Out of memory for the selection"));
		return;
	}
	listed = iw_selection_list(&items->selection, list, (size_t)selected);
	for (int32_t k = 0; k < listed; ++k)
	{
		const int32_t n = list[k];
		iw_thumb* thumb;
		iw_preview_item item;
		if (!items_valid(n)) continue;
		thumb = items->entries[n].thumb;
		/* Counted even without a cell: the picture pane still reports the whole selection. */
		out->selected += 1;
		out->bytes += thumb->size_file;
		if (out->count >= IW_MAX_CELLS) continue;
		item.name = items_display_name(scratch, n, SHGDN_FORPARSING | ITEMS_SHGDN_INCLUDE_NONFILESYS);
		if (item.name.len == 0) continue;
		item.thumb = iw_dib_is_open(&thumb->dib) ? &thumb->dib : NULL;
		item.bytes = thumb->size_file;
		item.image = iw_thumb_loadable(thumb);
		item.focus = n == focus;
		picked[out->count++] = item;
	}
	out->items = picked;
}

iw_item iw_items_folder_item(void)
{
	const iw_items_state* items = &iw_app.items;
	if (items->has_folder) return iw_item_clone(items->folder.item.pidl);
	return iw_item_desktop();
}

void iw_items_draw(iw_ddc* ddc)
{
	const iw_items_state* items = &iw_app.items;
	RECT view_rect = iw_view_rect(&items->view);
	const HGDIOBJ old_font = SelectObject(ddc->dc, items_text_font());
	const int32_t count = (int32_t)items->entry_count;
	SetTextColor(ddc->dc, RGB(255, 255, 255));
	if (count == 0)
	{
		OffsetRect(&view_rect, items->view.scroll.x, items->view.scroll.y);
		DrawTextW(ddc->dc, L"Empty Folder", -1, &view_rect, DT_NOCLIP | DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	}
	else
	{
		RECT clip = ddc->clip;
		const int32_t row = items->detail ? items->row_height : items->grid.row_height;
		const int32_t per_row = items->detail ? 1 : items->grid.columns;
		int32_t first;
		int32_t last;
		OffsetRect(&clip, items->view.scroll.x, items->view.scroll.y);
		first = items_max((clip.top / row) * per_row, 0);
		last = items_min(((clip.bottom - 1) / row + 1) * per_row - 1, count - 1);
		for (int32_t i = first; i <= last; ++i)
		{
			if (items->detail) items_draw_detail_row(ddc, i);
			else items_draw_thumbnail(ddc, i);
			if (items->selection.selected > 1)
			{
				RECT box = items_checkbox(items_item_rect(i));
				DrawFrameControl(ddc->dc, &box, DFC_BUTTON,
				                 DFCS_BUTTONCHECK | (iw_selection_contains(&items->selection, i) ? DFCS_CHECKED : 0));
			}
		}
	}
	if (items_gesture.marquee)
	{
		iw_ddc_fill(ddc, items_gesture.band, 0x400078d7u);
		FrameRect(ddc->dc, &items_gesture.band, GetSysColorBrush(COLOR_HIGHLIGHT));
	}
	if (old_font != NULL) SelectObject(ddc->dc, old_font);
}

bool iw_items_can_go_back(void)
{
	return iw_app.items.history_index > 0;
}

bool iw_items_can_go_forward(void)
{
	const iw_items_state* items = &iw_app.items;
	return items->history_index + 1 < items->history_count;
}

bool iw_items_can_go_parent(void)
{
	return iw_app.items.has_folder && !iw_item_is_desktop(&iw_app.items.folder.item);
}

bool iw_items_is_detail(void)
{
	return iw_app.items.detail;
}

int32_t iw_items_thumbnail_size(void)
{
	return iw_app.items.thumbnail_size;
}

void iw_items_set_thumbnail_size(int32_t size, bool tracking)
{
	iw_items_state* items = &iw_app.items;
	if (!items->thumb_tracking)
		items->thumb_anchor = items_valid(0) && items->grid.row_height > 0 ? (int32_t)items_first_on_screen() : -1;
	items->thumb_tracking = tracking;
	const int32_t value = items_clamp(size, ITEMS_THUMB_MIN, ITEMS_THUMB_MAX);
	if (value != items->thumbnail_size)
	{
		items->thumbnail_size = value;
		if (!items->detail)
		{
			items_layout_items(false, items->thumb_anchor);
			InvalidateRect(items->view.hwnd, NULL, FALSE);
		}
	}
	if (!tracking)
	{
		items_update_decode_size();
		items_prime_thumb_chain();
	}
}

int32_t iw_items_sort_command(void)
{
	return iw_app.items.sort_command;
}

/* Detaches the strip's image list from the toolbar, then destroys it. */
static void items_destroy_images(HWND tool_bar)
{
	HIMAGELIST images;
	if (!IsWindow(tool_bar)) return;
	images = (HIMAGELIST)SendMessageW(tool_bar, TB_SETIMAGELIST, 0, 0);
	if (images != NULL) ImageList_Destroy(images);
}

void iw_items_set_dpi(void)
{
	iw_items_state* items = &iw_app.items;
	iw_view_set_dpi(&items->view);
	items->view.gutter_min.cx = items->view.bar_cx;
	const LOGFONTW logfont = iw_dpi_logfont(iw_app.frame.dpi, SPI_GETICONTITLELOGFONT);
	HFONT font = CreateFontIndirectW(&logfont);
	if (font != NULL)
	{
		if (items->font != NULL) DeleteObject(items->font);
		items->font = font;
	}
	HDC dc = GetDC(items->view.hwnd);
	TEXTMETRICW metrics = {0};
	if (dc != NULL)
	{
		HGDIOBJ old = SelectObject(dc, items_text_font());
		GetTextMetricsW(dc, &metrics);
		SelectObject(dc, old);
		ReleaseDC(items->view.hwnd, dc);
	}
	items->row_height = items_max(metrics.tmHeight + iw_ui_px(ITEMS_ROW_EXTRA), iw_ui_px(ITEMS_ROW_MIN));
	if (items->tool_bar != NULL)
	{
		HIMAGELIST images = items_load_images();
		if (images != NULL)
		{
			items_destroy_images(items->tool_bar);
			SendMessageW(items->tool_bar, TB_SETIMAGELIST, 0, (LPARAM)images);
		}
		const int32_t glyph = iw_ui_px(ITEMS_GLYPH_EDGE);
		SendMessageW(items->tool_bar, TB_SETBITMAPSIZE, 0, MAKELPARAM(glyph, glyph));
		SendMessageW(items->tool_bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(items->view.bar_cx, items->view.bar_cx));
	}
}

static LRESULT items_on_create(HWND window)
{
	iw_items_state* items = &iw_app.items;
	const HINSTANCE instance = GetModuleHandleW(NULL);
	TBBUTTON buttons[ITEMS_BUTTONS] = {
		{.iBitmap = ITEMS_GLYPH_THUMBNAILS,
	     .idCommand = ID_ITEMS_THUMBNAILS,
	     .fsState = TBSTATE_ENABLED,
	     .fsStyle = BTNS_CHECKGROUP},
		{.iBitmap = ITEMS_GLYPH_DETAILS,
	     .idCommand = ID_ITEMS_DETAILS,
	     .fsState = TBSTATE_ENABLED,
	     .fsStyle = BTNS_CHECKGROUP},
		{.iBitmap = ITEMS_GLYPH_OPTIONS,
	     .idCommand = ID_ITEMS_OPTIONS,
	     .fsState = TBSTATE_ENABLED,
	     .fsStyle = BTNS_BUTTON},
	};
	TOOLINFOW info;
	HWND tool_tip;
	bool opened;

	iw_view_init(&items->view, window);
	items->view.draw = items_draw_hook;
	items->view.layout = items_layout_hook;
	items->view.scrolled = items_prime_thumb_chain;
	items->alive = true;
	if (!iw_view_create_bars(&items->view)) return -1;

	items->tool_bar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
	                                  WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | CCS_VERT | CCS_NORESIZE |
	                                      CCS_NOPARENTALIGN | CCS_NODIVIDER | TBSTYLE_TOOLTIPS | TBSTYLE_WRAPABLE,
	                                  0, 0, 0, 0, window, (HMENU)(UINT_PTR)IW_ID_ITEMS_TOOLBAR, instance, NULL);
	if (items->tool_bar == NULL) return -1;
	SendMessageW(items->tool_bar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	SendMessageW(items->tool_bar, TB_ADDBUTTONSW, ITEMS_BUTTONS, (LPARAM)buttons);
	iw_items_set_dpi();

	/* The pane is the tool; the strip's buttons ask for their text by command id. */
	tool_tip = CreateWindowExW(0, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP, 0, 0, 0, 0, window, NULL, instance,
	                           NULL);
	items->tool_tip = tool_tip;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
	info.hwnd = window;
	info.uId = (UINT_PTR)window;
	info.lpszText = LPSTR_TEXTCALLBACKW;
	if (tool_tip != NULL && SendMessageW(tool_tip, TTM_ADDTOOLW, 0, (LPARAM)&info))
	{
		SendMessageW(tool_tip, TTM_SETMAXTIPWIDTH, 0, SHRT_MAX);
		SendMessageW(tool_tip, TTM_SETDELAYTIME, TTDT_AUTOPOP, MAKELPARAM(SHRT_MAX, 0));
		SendMessageW(tool_tip, TTM_SETDELAYTIME, TTDT_INITIAL, MAKELPARAM(ITEMS_TOOLTIP_DELAY, 0));
		SendMessageW(tool_tip, TTM_SETDELAYTIME, TTDT_RESHOW, MAKELPARAM(ITEMS_TOOLTIP_DELAY, 0));
	}

	/* A worker that failed to start would take posts and never run them: fail the pane. */
	if (!iw_worker_start(&items->directory) || !iw_worker_start(&items->loader))
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Failed to start the items worker threads"));
		return -1;
	}

	opened = iw_app.command_line.len != 0 && items_open_command_line(window);
	if (!opened && iw_app.shot.request.input.len != 0)
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Could not open the requested screenshot input"));
		return -1;
	}
	if (!opened) items_open_startup(window);
	items_update_bars();
	return 0;
}

static bool items_open_command_line(HWND window)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice name = iw_text_wide_arena(&iw_app.scratch, iw_app.command_line);
	iw_shell_folder desktop = iw_shell_desktop_folder();
	iw_item item = {NULL};
	iw_string selected = {NULL, 0};
	bool opened = false;
	if (name.p != NULL && SUCCEEDED(iw_shell_parse(&desktop, window, name, &item)))
	{
		if (iw_item_attributes(&item, SFGAO_LINK) & SFGAO_LINK) iw_shell_resolve_link(&item);
		const bool folder = (iw_item_attributes(&item, SFGAO_FOLDER) & SFGAO_FOLDER) != 0;
		if (!folder)
		{
			iw_string path = {NULL, 0};
			if (iw_item_path(&iw_app.scratch, &item, &path)) selected = path;
			iw_item_strip_to_parent(&item);
		}
		opened = items_navigate(&item);
		if (opened && !folder)
		{
			const bool matched = selected.len != 0 && items_reselect(selected, true);
			if (iw_app.shot.request.enabled) opened = matched;
		}
	}
	iw_item_free(&item);
	iw_shell_folder_close(&desktop);
	iw_arena_restore(&iw_app.scratch, mark);
	return opened;
}

static void items_open_startup(HWND window)
{
	iw_item remembered = {NULL};
	iw_item opened;
	(void)iw_item_from_settings(&remembered, items_section, items_key_folder);
	opened = iw_shell_startup_folder(window, &remembered, items_open_callback, NULL);
	iw_item_free(&remembered);
	if (iw_item_is_null(&opened)) iw_log_write(IW_LOG_ERROR, IW_STR("Failed to open a startup folder"));
	else iw_item_free(&opened);
}

void iw_items_save_settings(void)
{
	const iw_items_state* items = &iw_app.items;
	if (items->has_folder) iw_item_to_settings(&items->folder.item, items_section, items_key_folder);
	iw_settings_put_int(items_section, items_key_sort, items->sort_command);
	iw_settings_put_int(items_section, items_key_detail, items->detail ? 1 : 0);
	iw_settings_put_int(items_section, items_key_thumbnail, items->thumbnail_size);
}

static void items_context_menu(HWND window, POINT screen)
{
	const iw_items_state* items = &iw_app.items;
	const RECT view = iw_view_rect(&items->view);
	int32_t index = items->selection.focus;
	if (screen.x == -1 && screen.y == -1)
	{
		if (!items_valid(index)) return;
		const RECT cell = items_item_rect(index);
		screen = (POINT){items_clamp(cell.left - items->view.scroll.x, 0, view.right),
		                 items_clamp(cell.top - items->view.scroll.y, 0, view.bottom)};
		if (!ClientToScreen(window, &screen)) return;
	}
	else
	{
		POINT point = screen;
		if (!ScreenToClient(window, &point) || !PtInRect(&view, point)) return;
		index = items_item_from_point(items_point_plus(point, items->view.scroll));
	}
	iw_arena arena;
	iw_arena_init_growable(&arena, 0);
	iw_frame_file_menu(screen, items_file_path(&arena, index), false);
	iw_arena_free(&arena);
}

static void items_on_destroy(void)
{
	iw_items_state* items = &iw_app.items;
	items->alive = false;
	InterlockedIncrement(&items->thumb_order);
	iw_worker_stop(&items->directory);
	iw_worker_stop(&items->loader);
	if (items->font != NULL) DeleteObject((HGDIOBJ)items->font);
	items->font = NULL;
	/* The folder is saved before it is closed, so the next run starts in it. */
	iw_items_save_settings();
	items_destroy_images(items->tool_bar);
	iw_ddc_close(&items->view.ddc);
	if (items->has_folder)
	{
		iw_folder_close(&items->folder);
		items->has_folder = false;
	}
	items->entries = NULL;
	items->entry_count = 0;
	items->entry_capacity = 0;
	items->tool_item = -1;
	items_free_history(items);
	iw_selection_reset(&items->selection, &items->arena, 0);
	iw_arena_free(&items->arena);
	items_list_valid = false;
	items->tool_bar = NULL;
	items->tool_tip = NULL;
}

static LRESULT CALLBACK items_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	LRESULT result = 0;
	switch (message)
	{
	case WM_CREATE: return items_on_create(window);
	case WM_DESTROY: items_end_press(true); items_on_destroy(); break;
	case WM_SIZE:
		items_end_press(true);
		items_layout_items(false, -1);
		InvalidateRect(window, NULL, FALSE);
		return 0;
	case WM_LBUTTONDOWN: items_on_lbuttondown(window, (UINT)wparam, iw_message_point(lparam)); return 0;
	case WM_LBUTTONUP: items_on_lbuttonup(iw_message_point(lparam)); return 0;
	case WM_LBUTTONDBLCLK: items_on_dblclk(window, iw_message_point(lparam)); return 0;
	case WM_CONTEXTMENU:
		if ((HWND)wparam != window) break;
		items_context_menu(window, iw_message_point(lparam));
		return 0;
	case WM_MOUSEMOVE: items_on_mousemove(iw_message_point(lparam)); break;
	case WM_MOUSELEAVE:
		iw_app.items.tool_item = -1;
		InvalidateRect(window, NULL, FALSE);
		return 0;
	case WM_CANCELMODE:
	case WM_CAPTURECHANGED: items_end_press(true); break;
	case WM_TIMER:
		if (wparam == ITEMS_BAND_TIMER && items_gesture.marquee)
		{
			iw_view_base* view = &iw_app.items.view;
			const RECT client = iw_view_rect(view);
			const LONG edge = items_min(ITEMS_SCROLL_EDGE, client.bottom / 2);
			const LONG y = items_gesture.pointer.y;
			const LONG bottom = client.bottom - edge;
			const LONG by = y < edge ? y - edge : y > bottom ? y - bottom : 0;
			const POINT before = view->scroll;
			iw_view_scroll_to(view, before.x, before.y + items_clamp(by / 4, -16, 16));
			if (view->scroll.x != items_gesture.band_scroll.x || view->scroll.y != items_gesture.band_scroll.y)
				items_band_update(items_gesture.pointer);
			return 0;
		}
		break;
	case WM_SETCURSOR:
		if (items_gesture.marquee)
		{
			SetCursor(LoadCursorW(NULL, IDC_CROSS));
			return TRUE;
		}
		break;
	case WM_KEYDOWN:
		if (items_on_keydown((UINT)wparam)) return 0;
		break;
	case WM_COMMAND:
		if (iw_items_command((int32_t)LOWORD(wparam))) return 0;
		break;
	case WM_NOTIFY:
		if (lparam != 0 && ((const NMHDR*)lparam)->code == TTN_GETDISPINFOW)
		{
			items_tooltip_text((NMTTDISPINFOW*)lparam);
			return 0;
		}
		break;
	default: break;
	}
	if (iw_view_message(&iw_app.items.view, message, wparam, lparam, &result)) return result;
	return DefWindowProcW(window, message, wparam, lparam);
}

/* Registers the pane's class, sets its settings and state, then creates the window. */
bool iw_items_create(HWND parent, RECT bounds, DWORD style)
{
	iw_items_state* items = &iw_app.items;
	const HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSEXW klass;
	int width;
	int height;
	HWND window;

	memset(&klass, 0, sizeof klass);
	klass.cbSize = sizeof klass;
	klass.style = CS_DBLCLKS;
	klass.lpfnWndProc = items_window_proc;
	klass.hInstance = instance;
	klass.hCursor = LoadCursorW(NULL, IDC_ARROW);
	klass.lpszClassName = items_class;
	if (!RegisterClassExW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

	iw_arena_init_growable(&items->arena, ITEMS_ARENA_CHUNK);
	items->detail = iw_settings_get_int(items_section, items_key_detail, 0) != 0;
	items->thumbnail_size = items_clamp(iw_settings_get_int(items_section, items_key_thumbnail, IW_IMAGE_EDGE),
	                                    ITEMS_THUMB_MIN, ITEMS_THUMB_MAX);
	items_set_sort_command(iw_settings_get_int(items_section, items_key_sort, ID_VIEW_SORT_NAME));
	items->row_height = ITEMS_ROW_DEFAULT;
	items->decode_size = IW_IMAGE_EDGE;
	items->tool_item = -1;
	items->grid.edge = IW_IMAGE_EDGE;
	items->grid.columns = 1;
	items->grid.left = 0;
	items->grid.row_height = ITEMS_GRID_ROW_DEFAULT;
	iw_selection_reset(&items->selection, &items->arena, 0);

	width = bounds.right == CW_USEDEFAULT ? CW_USEDEFAULT : bounds.right - bounds.left;
	height = bounds.bottom == CW_USEDEFAULT ? CW_USEDEFAULT : bounds.bottom - bounds.top;
	window = CreateWindowExW(0, items_class, NULL, style, bounds.left, bounds.top, width, height, parent, NULL,
	                         instance, NULL);
	return window != NULL;
}
