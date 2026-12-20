/* ImageWalker 2.0, 2.2 and 2.3 in C: print mode, the page renderer and the print job (WP10).

   The page geometry is the legacy's (ViewPrintFolder.cpp, CalcLayout): the margins in thousandths of an inch become device
   pixels, the header and footer bands are reserved only when shown, and the grid is one cell per picture for one per page, else
   rows by columns. The pictures are the folder's (only the selected ones when Print Selected is set), numbered in the folder's
   order. Under each picture its annotations are drawn, as the legacy's DrawImage draws them: the values of the print's list, an
   empty value taking no room. A printed picture is loaded whole, and a load failure ends the job with the legacy's message. The
   preview draws the same page at the canvas's scale, each picture from the folder's thumbnail.

   The print view is a splitter: the preview on the left and, on the right, a scroller that holds the print panel (IDD_PRINT_PANEL,
   the legacy's CPrintPanelDlg). The panel's controls are bound to app.settings.print: a change writes the settings and refreshes
   the preview, as the legacy's OnChange does. */

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_dlg.h"
#include "iw_file.h"
#include "iw_folder.h"
#include "iw_folder_pane.h"
#include "iw_meta.h"
#include "iw_print.h"
#include "iw_shell.h"
#include "iw_splitter.h"
#include "iw_style.h"
#include "iw_tool.h"
#include "iw_ui.h"

#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <math.h>
#include <string.h>
#include <wchar.h>
#include <windowsx.h>
#include <windows.h>

/* ---- Constants ----------------------------------------------------------------------------------------------------------------- */

/* The paper with no printer: the legacy's m_rcOutput and the 360 pixels an inch its CPrintFolder starts with. */
#define IW_PRINT_DEFAULT_CX 2878
#define IW_PRINT_DEFAULT_CY 4123
#define IW_PRINT_DEFAULT_DPI 360
/* The canvas's inset, the legacy's PrintCanvas m_cxOffset and m_cyOffset. */
#define IW_PRINT_CANVAS_INSET 10
/* The panel's rhythm (CPrintPanelDlg::Layout) and the width it is first measured at (PrintView::OnCreate). */
#define IW_PRINT_PAD 6
#define IW_PRINT_PAD_Y 10
#define IW_PRINT_PAD_SECTION 18
#define IW_PRINT_PANEL_WIDTH 200
/* The scroller's line step and the lines a wheel notch scrolls, as the edit view's panel scrolls. */
#define IW_PRINT_LINE_STEP 10
#define IW_PRINT_WHEEL_LINES 3
/* The columns and rows the panel's drop-downs offer: 1 to 16 (CPrintPanelDlg::OnInitDialog). */
#define IW_PRINT_GRID_MAX 16

#define IW_PRINT_ROOT_CLASS L"ImageWalkerPrintView"
#define IW_PRINT_CANVAS_CLASS L"ImageWalkerPrintCanvas"
#define IW_PRINT_PANEL_CLASS L"ImageWalkerPrintPanel"

/* The property numbers the settings file stores (ViewModelItems.h's ePropertyX). */
enum
{
	IW_PROP_NAME = 0,
	IW_PROP_TYPE = 1,
	IW_PROP_SIZE = 2,
	IW_PROP_MODIFIED_DATE = 3,
	IW_PROP_CREATED_DATE = 4,
	IW_PROP_PATH = 5,
	IW_PROP_MODIFIED_TIME = 6,
	IW_PROP_CREATED_TIME = 7,
	IW_PROP_WIDTH = 8,
	IW_PROP_HEIGHT = 9,
	IW_PROP_DEPTH = 10,
	IW_PROP_TITLE = 11,
	IW_PROP_APERTURE = 12,
	IW_PROP_ISO_SPEED = 13,
	IW_PROP_WHITE_BALANCE = 14,
	IW_PROP_EXPOSURE_TIME = 15,
	IW_PROP_FOCAL_LENGTH = 16,
	IW_PROP_DATE_TAKEN = 17,
	IW_PROP_DESCRIPTION = 18,
	IW_PROP_OBJECT_NAME = 19
};

/* The paper a page is laid out on: the printable area of the printer in device pixels at its dpi, or the default paper. */
typedef struct iw_print_paper
{
	bool printer;
	int32_t width;
	int32_t height;
	int32_t dpi_x;
	int32_t dpi_y;
} iw_print_paper;

static int32_t iw_print_clamp(int32_t value, int32_t low, int32_t high)
{
	return value < low ? low : (value > high ? high : value);
}

static iw_wstring iw_print_text(iw_arena* a, const wchar_t* text, size_t len)
{
	return iw_arena_wstring(a, iw_wstring_make(text, len));
}

/* ---- Geometry ------------------------------------------------------------------------------------------------------------------ */

bool iw_print_layout(const iw_print_settings* print, int32_t page_width, int32_t page_height, int32_t dpi_x,
                     int32_t dpi_y, int32_t item_count, RECT* page, RECT* body, uint32_t* pages, RECT* cell)
{
	RECT out = {0, 0, page_width, page_height};
	RECT extents;
	int32_t padding;
	int32_t footer_height;
	int32_t header_height;
	int32_t reserved = 0;
	int32_t columns;
	int32_t rows;
	int32_t section_cx;
	int32_t section_cy;
	int32_t per_page;
	int32_t total;

	extents.left = out.left + iw_mul_div(print->margin.left, dpi_x, 1000);
	extents.right = out.right - iw_mul_div(print->margin.right, dpi_x, 1000);
	extents.top = out.top + iw_mul_div(print->margin.top, dpi_y, 1000);
	extents.bottom = out.bottom - iw_mul_div(print->margin.bottom, dpi_y, 1000);

	padding = iw_mul_div(dpi_y, 4, 72);
	footer_height = iw_mul_div(dpi_y, 8, 72) * 2;
	header_height = iw_mul_div(dpi_y, 16, 72) * 2;

	if (print->show_footer || print->show_page_numbers) reserved += footer_height;
	if (print->show_header) reserved += header_height;

	columns = print->one_per_page ? 1 : (print->columns < 1 ? 1 : print->columns);
	rows = print->one_per_page ? 1 : (print->rows < 1 ? 1 : print->rows);

	section_cx = (extents.right - extents.left) / columns;
	section_cy = ((extents.bottom - extents.top) - reserved) / rows;
	if (section_cx < 10 || section_cy < 10) return false;
	if (section_cy - padding * 2 < 10) return false;

	per_page = columns * rows;
	total = item_count < 0 ? 0 : item_count;
	if (page != NULL) *page = out;
	if (body != NULL) *body = extents;
	if (cell != NULL) SetRect(cell, 0, 0, section_cx, section_cy);
	if (pages != NULL) *pages = total == 0 ? 1u : (uint32_t)((total + per_page - 1) / per_page);
	return true;
}

/* ---- Pictures of the folder ---------------------------------------------------------------------------------------------------- */

/* A cached picture is known to decode. A supported file need not wait for the thumbnail pass before showing in Print. */
static bool iw_print_is_picture(const iw_item* item)
{
	if ((item->shell_attributes & SFGAO_FOLDER) != 0) return false;
	if ((item->flags & IW_ITEM_IMAGE) != 0) return true;
	if ((item->flags & IW_ITEM_LOADED) != 0 || (item->file_attributes & FILE_ATTRIBUTE_OFFLINE) != 0) return false;
	const iw_loader* loader = iw_loader_for_extension(iw_path_extension(item->path));
	return loader != NULL && (loader->flags & IW_LOADER_THUMBONLY) == 0;
}

/* Whether the item takes part in the print: a picture, and selected when only the selection prints. */
static bool iw_print_takes(const iw_item* item, bool selected_only)
{
	if (!iw_print_is_picture(item)) return false;
	return !selected_only || (item->flags & IW_ITEM_SELECTED) != 0;
}

/* The index of the n-th picture of the folder that the print takes, or false when there is no such picture. */
static bool iw_print_nth(bool selected_only, size_t n, size_t* index)
{
	const size_t count = iw_folder_count(&app.folder);
	size_t i;
	size_t seen = 0;

	for (i = 0; i < count; ++i)
	{
		iw_item item;

		if (!iw_folder_item(&app.folder, i, &item) || !iw_print_takes(&item, selected_only)) continue;
		if (seen == n)
		{
			*index = i;
			return true;
		}
		seen++;
	}
	return false;
}

uint32_t iw_print_picture_count(bool selected_only)
{
	const size_t count = iw_folder_count(&app.folder);
	size_t i;
	uint32_t total = 0;

	for (i = 0; i < count; ++i)
	{
		iw_item item;

		if (iw_folder_item(&app.folder, i, &item) && iw_print_takes(&item, selected_only)) total++;
	}
	return total;
}

uint32_t iw_print_page_count(const iw_print_settings* print, bool selected_only, int32_t width, int32_t height,
                             int32_t dpi_x, int32_t dpi_y)
{
	uint32_t pages = 0;

	if (!iw_print_layout(print, width, height, dpi_x, dpi_y, (int32_t)iw_print_picture_count(selected_only), NULL, NULL,
	                     &pages, NULL))
		return 0;
	return pages;
}

/* ---- Annotations --------------------------------------------------------------------------------------------------------------- */

/* A FILETIME as the local date or time the setting asks for: FileTime::GetDateFormat (short or long) and GetTimeFormat. */
static iw_wstring iw_print_time_text(iw_arena* a, uint64_t file_time, bool date, bool short_dates)
{
	FILETIME utc;
	SYSTEMTIME utc_time;
	SYSTEMTIME local;
	wchar_t text[128];
	int n;

	utc.dwLowDateTime = (DWORD)(file_time & 0xffffffffu);
	utc.dwHighDateTime = (DWORD)(file_time >> 32);
	if (!FileTimeToSystemTime(&utc, &utc_time) || !SystemTimeToTzSpecificLocalTime(NULL, &utc_time, &local))
		return iw_wstring_make(L"", 0);
	if (date)
	{
		n = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, short_dates ? DATE_SHORTDATE : DATE_LONGDATE, &local, NULL, text,
		                    128, NULL);
	}
	else
	{
		n = GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &local, NULL, text, 128);
	}
	if (n <= 0) return iw_wstring_make(L"", 0);
	return iw_print_text(a, text, (size_t)n - 1);
}

static uint64_t iw_print_file_time_value(FILETIME ft)
{
	return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

/* The two texts joined: the first, then the second, in a. */
static iw_wstring iw_print_concat(iw_arena* a, iw_wstring first, iw_wstring second)
{
	const size_t len = first.len + second.len;
	wchar_t* buffer = (wchar_t*)iw_arena_array(a, len + 1, sizeof(wchar_t), _Alignof(wchar_t));

	if (buffer == NULL) return iw_wstring_make(L"", 0);
	if (first.len > 0) memcpy(buffer, first.p, first.len * sizeof(wchar_t));
	if (second.len > 0) memcpy(buffer + first.len, second.p, second.len * sizeof(wchar_t));
	buffer[len] = L'\0';
	return iw_wstring_make(buffer, len);
}

/* The metadata a picture's values come from: read once for a text, and only when the list asks for it. */
typedef struct iw_print_meta
{
	bool general;
	bool camera;
	iw_meta_general text;
	iw_meta_camera values;
} iw_print_meta;

static void iw_print_read_meta(iw_arena* a, const iw_image* image, const iw_dword_list* list, iw_print_meta* meta)
{
	bool need_general = false;
	bool need_camera = false;
	iw_error error;
	size_t i;

	memset(meta, 0, sizeof *meta);
	if (image == NULL) return;
	for (i = 0; i < list->count; ++i)
	{
		const uint32_t id = list->p[i];

		if (id == IW_PROP_TITLE || id == IW_PROP_DESCRIPTION || id == IW_PROP_OBJECT_NAME) need_general = true;
		if ((id >= IW_PROP_WIDTH && id <= IW_PROP_DEPTH) || (id >= IW_PROP_APERTURE && id <= IW_PROP_DATE_TAKEN))
			need_camera = true;
	}
	memset(&error, 0, sizeof error);
	if (need_general && iw_meta_read_general(image, a, &meta->text, &error) == IW_OK) meta->general = true;
	if (need_camera && iw_meta_read_camera(image, a, &meta->values, &error) == IW_OK) meta->camera = true;
}

/* The text of one property of a picture, in a (FolderItem::GetFormatText, ViewModelItems.cpp:789-900). Empty when the picture
   has no value for it; the title falls back to the display name, as the legacy's does. */
static iw_wstring iw_print_property(iw_arena* a, const iw_item* item, const iw_print_meta* meta, uint32_t property)
{
	wchar_t text[128];
	const bool short_dates = app.settings.defaults.short_dates;

	switch (property)
	{
	case IW_PROP_NAME:
		if (item->display_path.len > 0) return iw_arena_wstring(a, item->display_path);
		return iw_dlg_string(a, IDS_UNKNOWNFILENAME);

	case IW_PROP_TYPE:
	{
		/* The legacy shows the loader's statistics line for a decoded picture; this build keeps none, so the shell's type name. */
		const iw_wstring type = iw_shell_type_name(a, item->path, false);
		return type.len > 0 ? type : iw_dlg_string(a, IDS_UNKNOWNTYPE);
	}

	case IW_PROP_SIZE:
	{
		const size_t n = iw_folder_pane_size_text(item->size, text, sizeof text / sizeof text[0]);
		return iw_print_text(a, text, n);
	}

	case IW_PROP_MODIFIED_DATE: return iw_print_time_text(a, item->last_write_time, true, short_dates);
	case IW_PROP_MODIFIED_TIME: return iw_print_time_text(a, item->last_write_time, false, short_dates);
	case IW_PROP_CREATED_DATE: return iw_print_time_text(a, item->creation_time, true, short_dates);
	case IW_PROP_CREATED_TIME: return iw_print_time_text(a, item->creation_time, false, short_dates);

	case IW_PROP_PATH:
		if (item->path.len > 0) return iw_arena_wstring(a, item->path);
		return iw_dlg_string(a, IDS_UNKNOWNFILEPATH);

	case IW_PROP_WIDTH:
	case IW_PROP_HEIGHT:
	{
		int32_t value;

		if (meta->camera)
			value = property == IW_PROP_WIDTH ? meta->values.original_width : meta->values.original_height;
		else value = property == IW_PROP_WIDTH ? item->width : item->height;
		if (!meta->camera && value <= 0) return iw_wstring_make(L"", 0);
		swprintf_s(text, sizeof text / sizeof text[0], L"%d", (int)value);
		return iw_print_text(a, text, wcslen(text));
	}

	case IW_PROP_DEPTH:
		if (!meta->camera) return iw_wstring_make(L"", 0);
		return iw_arena_wstring(a, meta->values.original_bpp);

	case IW_PROP_TITLE:
		if (meta->general && meta->text.title.len > 0) return iw_arena_wstring(a, meta->text.title);
		return iw_arena_wstring(a, item->display_name);

	case IW_PROP_APERTURE:
	case IW_PROP_ISO_SPEED:
	case IW_PROP_EXPOSURE_TIME:
	case IW_PROP_FOCAL_LENGTH:
	{
		if (!meta->camera) return iw_wstring_make(L"", 0);
		iw_camera_field field = IW_CAMERA_FOCAL_LENGTH;
		if (property == IW_PROP_APERTURE) field = IW_CAMERA_APERTURE;
		else if (property == IW_PROP_ISO_SPEED) field = IW_CAMERA_ISO;
		else if (property == IW_PROP_EXPOSURE_TIME) field = IW_CAMERA_EXPOSURE;
		const iw_wstring value = iw_meta_format_camera(&meta->values, field, (iw_wslice){text, sizeof text / sizeof text[0]});
		return value.len != 0 ? iw_arena_wstring(a, value) : iw_wstring_make(L"", 0);
	}

	case IW_PROP_WHITE_BALANCE:
		if (!meta->camera || !meta->values.has_white_balance) return iw_wstring_make(L"", 0);
		swprintf_s(text, sizeof text / sizeof text[0], L"%u", (unsigned)meta->values.white_balance);
		return iw_print_text(a, text, wcslen(text));

	case IW_PROP_DATE_TAKEN:
	{
		uint64_t taken = item->date_taken != 0 ? item->date_taken : item->creation_time;
		iw_wstring date;
		iw_wstring clock;

		if (meta->camera && meta->values.has_date_taken) taken = iw_print_file_time_value(meta->values.date_taken);
		date = iw_print_time_text(a, taken, true, short_dates);
		clock = iw_print_time_text(a, taken, false, short_dates);
		return iw_print_concat(a, iw_print_concat(a, date, IW_WSTR(" ")), clock);
	}

	case IW_PROP_DESCRIPTION:
		if (meta->general && meta->text.description.len > 0) return iw_arena_wstring(a, meta->text.description);
		return iw_wstring_make(L"", 0);

	case IW_PROP_OBJECT_NAME:
		if (meta->general && meta->text.object_name.len > 0) return iw_arena_wstring(a, meta->text.object_name);
		return iw_wstring_make(L"", 0);

	default: return iw_wstring_make(L"", 0);
	}
}

/* The values of a list for a picture, in order, the empty ones left out: out holds one entry per list item at most. Returns the
   count written. Each value is NUL-terminated, so it can be drawn with a count of -1. */
static size_t iw_print_collect(iw_arena* a, const iw_item* item, const iw_image* image, const iw_dword_list* list,
                               iw_wstring* out)
{
	iw_print_meta meta;
	size_t n = 0;
	size_t i;

	iw_print_read_meta(a, image, list, &meta);
	for (i = 0; i < list->count; ++i)
	{
		const iw_wstring value = iw_print_property(a, item, &meta, list->p[i]);

		if (value.len > 0) out[n++] = iw_arena_wstring(a, value);
	}
	return n;
}

bool iw_print_item_text(iw_arena* a, size_t item_index, const iw_image* image, const iw_dword_list* list,
                        iw_wstring* out)
{
	iw_item item;
	iw_wstring* values;
	wchar_t* joined;
	size_t count;
	size_t total = 0;
	size_t at = 0;
	size_t i;

	*out = iw_wstring_make(L"", 0);
	if (!iw_folder_item(&app.folder, item_index, &item)) return false;
	values = (iw_wstring*)iw_arena_array(a, list->count, sizeof *values, _Alignof(iw_wstring));
	if (values == NULL && list->count > 0) return false;
	count = iw_print_collect(a, &item, image, list, values);
	for (i = 0; i < count; ++i) total += values[i].len + 2;
	joined = (wchar_t*)iw_arena_array(a, total + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (joined == NULL) return false;
	for (i = 0; i < count; ++i)
	{
		if (i > 0)
		{
			joined[at++] = L'\r';
			joined[at++] = L'\n';
		}
		memcpy(joined + at, values[i].p, values[i].len * sizeof(wchar_t));
		at += values[i].len;
	}
	joined[at] = L'\0';
	*out = iw_wstring_make(joined, at);
	return true;
}

/* ---- Page drawing -------------------------------------------------------------------------------------------------------------- */

/* The message font at points, as the legacy's CalcLayout builds it: the face of the message font, its height in device pixels. */
static HFONT iw_print_font(int32_t dpi_y, int32_t points)
{
	NONCLIENTMETRICSW ncm;
	LOGFONTW lf;

	memset(&ncm, 0, sizeof ncm);
	ncm.cbSize = sizeof ncm;
	if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0)) lf = ncm.lfMessageFont;
	else GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof lf, &lf);
	lf.lfHeight = -iw_mul_div(dpi_y, points, 72);
	return CreateFontIndirectW(&lf);
}

/* Replaces each %d of format with the next of the numbers, in a: the string table's "Page %d of %d". */
static iw_wstring iw_print_numbers(iw_arena* a, iw_wstring format, const uint32_t* numbers, size_t count)
{
	iw_wbuf b;
	size_t i;
	size_t next = 0;
	size_t cap = format.len + 32 * count + 1;
	wchar_t* buffer = (wchar_t*)iw_arena_array(a, cap, sizeof(wchar_t), sizeof(wchar_t));

	b = iw_wbuf_make((iw_wslice){buffer, cap});
	for (i = 0; i < format.len; ++i)
	{
		if (format.p[i] == L'%' && i + 1 < format.len && format.p[i + 1] == L'd' && next < count)
		{
			iw_wbuf_add_u64(&b, numbers[next++]);
			++i;
		}
		else
		{
			const iw_wstring one = iw_wstring_make(&format.p[i], 1);
			iw_wbuf_add(&b, one);
		}
	}
	return iw_arena_wstring(a, iw_wbuf_text(&b));
}

/* DrawText of a text of the print settings, which may be empty and not NUL-terminated. */
static void iw_print_draw_text(HDC dc, iw_wstring text, RECT* rect, UINT style)
{
	if (text.len > 0) DrawTextW(dc, text.p, (int)text.len, rect, style);
}

void iw_print_page_background(HDC dc, const iw_print_page* page)
{
	RECT all = {0, 0, page->width, page->height};

	FillRect(dc, &all, iw_style_brush(RGB(255, 255, 255)));
	if (page->print->background != RGB(255, 255, 255))
		FillRect(dc, &page->extents, iw_style_brush(page->print->background));
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, RGB(0, 0, 0));
}

void iw_print_page_bands(HDC dc, const iw_print_page* page, uint32_t page_index, uint32_t page_count)
{
	const iw_print_settings* print = page->print;
	const RECT extents = page->extents;
	const int32_t padding = page->padding;
	HGDIOBJ old;

	if (print->show_footer || print->show_page_numbers)
	{
		const int32_t cy = extents.bottom - (page->footer_height - padding);
		RECT r = {extents.left, cy, extents.right, extents.bottom};
		const UINT base = DT_NOCLIP | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;

		old = SelectObject(dc, page->body);
		MoveToEx(dc, extents.left + padding, cy, NULL);
		LineTo(dc, extents.right - padding, cy);
		if (print->show_footer)
		{
			const UINT style = base | (print->show_page_numbers ? DT_LEFT : DT_CENTER);
			iw_print_draw_text(dc, print->footer, &r, style);
		}
		if (print->show_page_numbers)
		{
			const UINT style = base | (print->show_footer ? DT_RIGHT : DT_CENTER);
			const uint32_t numbers[2] = {page_index + 1, page_count};
			iw_arena scratch;
			iw_wstring text;

			iw_arena_init_growable(&scratch, 256);
			text = iw_print_numbers(&scratch, iw_dlg_string(&scratch, IDS_PRINT_PAGE_FMT), numbers, 2);
			iw_print_draw_text(dc, text, &r, style);
			iw_arena_free(&scratch);
		}
		SelectObject(dc, old);
	}

	if (print->show_header)
	{
		const int32_t cy = (extents.top + page->header_height) - padding;
		RECT r = {extents.left, extents.top, extents.right, cy};

		old = SelectObject(dc, page->title);
		MoveToEx(dc, extents.left + padding, cy, NULL);
		LineTo(dc, extents.right - padding, cy);
		iw_print_draw_text(dc, print->header, &r,
		                   DT_NOCLIP | DT_VCENTER | DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
		SelectObject(dc, old);
	}
}

bool iw_print_page_begin(iw_print_page* page, const iw_print_settings* print, int32_t width, int32_t height,
                         int32_t dpi_x, int32_t dpi_y, bool selected_only)
{
	RECT extents;
	RECT cell;
	uint32_t pages = 0;
	const uint32_t pictures = iw_print_picture_count(selected_only);

	memset(page, 0, sizeof *page);
	if (!iw_print_layout(print, width, height, dpi_x, dpi_y, (int32_t)pictures, NULL, &extents, &pages, &cell))
		return false;

	page->print = print;
	page->width = width;
	page->height = height;
	page->dpi_x = dpi_x;
	page->dpi_y = dpi_y;
	page->extents = extents;
	page->cell_cx = cell.right;
	page->cell_cy = cell.bottom;
	page->padding = iw_mul_div(dpi_y, 4, 72);
	page->header_height = iw_mul_div(dpi_y, 16, 72) * 2;
	page->footer_height = iw_mul_div(dpi_y, 8, 72) * 2;
	page->thumb_cx = page->cell_cx - page->padding * 2;
	page->thumb_cy = page->cell_cy - page->padding * 2;
	page->columns = print->one_per_page ? 1 : (print->columns < 1 ? 1 : print->columns);
	page->per_page = (uint32_t)(page->columns * (print->one_per_page ? 1 : (print->rows < 1 ? 1 : print->rows)));
	page->pages = pages;
	page->pictures = pictures;
	page->title = iw_print_font(dpi_y, 16);
	page->body = iw_print_font(dpi_y, 8);
	iw_arena_init_growable(&page->scratch, 65536);
	return true;
}

void iw_print_page_end(iw_print_page* page)
{
	if (page->title != NULL) DeleteObject(page->title);
	if (page->body != NULL) DeleteObject(page->body);
	page->title = NULL;
	page->body = NULL;
	iw_arena_free(&page->scratch);
}

/* The picture, turned, scaled and drawn into the cell's box, fitted as the legacy's DrawImage fits it. False when it cannot be
   turned or scaled: the legacy then draws neither the picture nor its text. */
static bool iw_print_fit_picture(HDC dc, iw_print_page* page, POINT point, int32_t thumb_height, const iw_image* image,
                                 iw_progress progress)
{
	const iw_print_settings* print = page->print;
	iw_page picture = image->pages[0];
	iw_error error;
	RECT target;
	int32_t s_h;
	int32_t s_w;
	int32_t scale;
	int32_t size_x;
	int32_t size_y;

	if (picture.width <= 0 || picture.height <= 0) return false;
	if (print->rotate_best > 0)
	{
		const bool rotate = ((page->thumb_cx > thumb_height) && (picture.width < picture.height)) ||
		                    ((page->thumb_cx < thumb_height) && (picture.width > picture.height));

		if (rotate)
		{
			iw_page turned;

			if (iw_rotate_page(&picture, print->rotate_best == 1 ? 3 : 1, &page->scratch, &turned) != IW_OK)
				return false;
			picture = turned;
		}
	}
	picture.flags |= IW_PAGE_HAS_BACKGROUND;
	picture.background = print->background;

	s_h = iw_mul_div(page->thumb_cx, 0x1000, picture.width);
	s_w = iw_mul_div(thumb_height, 0x1000, picture.height);
	scale = s_h < s_w ? s_h : s_w;
	size_x = iw_mul_div(picture.width, scale, 0x1000);
	size_y = iw_mul_div(picture.height, scale, 0x1000);
	SetRect(&target, point.x + ((page->thumb_cx - size_x) / 2) + page->padding,
	        point.y + ((thumb_height - size_y) / 2) + page->padding,
	        point.x + ((page->thumb_cx - size_x) / 2) + page->padding + size_x,
	        point.y + ((thumb_height - size_y) / 2) + page->padding + size_y);
	if (target.right - target.left < picture.width && target.bottom - target.top < picture.height)
	{
		iw_page scaled;

		memset(&error, 0, sizeof error);
		if (iw_scale_page(&picture, target.right - target.left, target.bottom - target.top, 0, &page->scratch, &scaled,
		                  progress, &error) != IW_OK)
			return false;
		picture = scaled;
	}
	iw_draw_page(dc, &picture, target);
	return true;
}

void iw_print_page_cell(HDC dc, iw_print_page* page, uint32_t cell, const iw_item* item, const iw_image* image,
                        iw_progress progress)
{
	const iw_print_settings* print = page->print;
	const UINT style = DT_NOPREFIX | DT_EDITCONTROL | (print->center ? DT_CENTER : 0) |
	                   (print->word_wrap ? DT_WORDBREAK : DT_WORD_ELLIPSIS);
	const iw_arena_mark mark = iw_arena_save(&page->scratch);
	const size_t list_count = print->annotations.count;
	const uint32_t columns = (uint32_t)page->columns;
	iw_wstring* lines;
	int32_t* heights;
	size_t count;
	size_t shown = 0;
	size_t i;
	int32_t text_height = 0;
	POINT point;
	HGDIOBJ old;

	lines = list_count == 0 ? NULL : iw_arena_array(&page->scratch, list_count, sizeof *lines, _Alignof(iw_wstring));
	heights = list_count == 0 ? NULL : iw_arena_array(&page->scratch, list_count, sizeof *heights, _Alignof(int32_t));
	if (list_count != 0 && (lines == NULL || heights == NULL))
	{
		iw_arena_restore(&page->scratch, mark);
		return;
	}

	point.x = page->extents.left + page->cell_cx * (LONG)(cell % columns);
	point.y = page->extents.top + page->cell_cy * (LONG)(cell / columns);
	if (print->show_header) point.y += page->header_height;

	count = list_count == 0 ? 0 : iw_print_collect(&page->scratch, item, image, &print->annotations, lines);
	old = SelectObject(dc, page->body);
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, RGB(0, 0, 0));

	/* The lines are measured at the cell's width. Those that fit within half the box are kept; the one that overflows keeps what
	   room is left, and the rest are dropped (DrawImage). */
	for (i = 0; i < count; ++i)
	{
		RECT measure;
		int32_t height;
		const int32_t limit = page->thumb_cy / 2;

		SetRect(&measure, point.x, point.y + page->cell_cy, point.x + page->cell_cx, point.y + page->cell_cy);
		DrawTextW(dc, lines[i].p, -1, &measure, style | DT_CALCRECT);
		height = measure.bottom - measure.top;
		if (text_height + height > limit)
		{
			heights[shown++] = limit - text_height;
			text_height = limit;
			break;
		}
		heights[shown++] = height;
		text_height += height;
	}

	if (image != NULL && image->page_count > 0)
	{
		const iw_arena_mark picture_mark = iw_arena_save(&page->scratch);
		const bool drawn = iw_print_fit_picture(dc, page, point, page->thumb_cy - text_height, image, progress);

		iw_arena_restore(&page->scratch, picture_mark);
		if (!drawn)
		{
			SelectObject(dc, old);
			iw_arena_restore(&page->scratch, mark);
			return;
		}
	}

	{
		RECT text;

		SetRect(&text, point.x, point.y + page->cell_cy - text_height, point.x + page->cell_cx,
		        point.y + page->cell_cy);
		for (i = 0; i < shown; ++i)
		{
			DrawTextW(dc, lines[i].p, -1, &text, style);
			text.top += heights[i];
		}
	}
	SelectObject(dc, old);
	iw_arena_restore(&page->scratch, mark);
}

iw_status iw_print_draw_page(HDC dc, const iw_print_settings* print, bool selected_only, int32_t width, int32_t height,
                             int32_t dpi_x, int32_t dpi_y, uint32_t page_index, bool preview, iw_progress progress,
                             iw_error* error)
{
	iw_print_page page;
	iw_status status = IW_OK;
	uint32_t k;

	if (!iw_print_page_begin(&page, print, width, height, dpi_x, dpi_y, selected_only))
	{
		if (error != NULL)
		{
			memset(error, 0, sizeof *error);
			error->status = IW_FAILED;
		}
		return IW_FAILED;
	}

	iw_print_page_background(dc, &page);
	for (k = 0; k < page.per_page && status == IW_OK; ++k)
	{
		const uint64_t n = (uint64_t)page_index * page.per_page + k;
		size_t index;
		iw_item item;
		iw_image image;
		bool have = false;

		if (n >= page.pictures || !iw_print_nth(selected_only, (size_t)n, &index)) break;
		if (!iw_folder_item(&app.folder, index, &item)) break;

		iw_image_init(&image);
		if (preview) have = iw_folder_thumb_image(&app.folder, index, &image) == IW_OK && image.page_count != 0;
		if (!have)
		{
			iw_image_free(&image);
			if (preview)
				have = iw_load_jpeg_preview(item.path, (iw_size){page.thumb_cx, page.thumb_cy}, progress, &image, NULL);
		}
		if (!have)
		{
			iw_error load_error = {0};
			iw_image_free(&image);
			status = iw_load_file(item.path, NULL, progress, &image, &load_error);
			if (status == IW_OK && image.page_count == 0) status = IW_FAILED;
			if (status != IW_OK)
			{
				if (error != NULL) *error = load_error;
				if (!preview)
				{
					iw_image_free(&image);
					break;
				}
				iw_log_warn(&app.log, IW_WSTR("A picture could not be decoded for print preview."));
				status = IW_OK; /* Leave this cell empty; the rest of the sheet is still useful. */
			}
			else have = true;
		}
		iw_print_page_cell(dc, &page, k, &item, have ? &image : NULL, progress);
		iw_image_free(&image);
	}

	if (status == IW_OK) iw_print_page_bands(dc, &page, page_index, page.pages);
	iw_print_page_end(&page);
	return status;
}

/* ---- The printer --------------------------------------------------------------------------------------------------------------- */

/* The DEVNAMES and DEVMODE of the printer the print view uses, held for the session as the legacy's CPrinterT and CDevModeT were:
   Page Setup and the Print dialog start from copies of them, and each returns the one it was given, which replaces these. Null
   until the default printer is looked up. */
static HGLOBAL s_devnames;
static HGLOBAL s_devmode;
static bool s_printer_looked_up;

static void iw_print_refresh(void);

/* The default printer's DEVNAMES and DEVMODE, from the Print dialog's default return, looked up once. */
static bool iw_print_look_up_printer(void)
{
	if (!s_printer_looked_up)
	{
		PRINTDLGW pd;

		s_printer_looked_up = true;
		memset(&pd, 0, sizeof pd);
		pd.lStructSize = sizeof pd;
		pd.Flags = PD_RETURNDEFAULT;
		if (PrintDlgW(&pd))
		{
			s_devmode = pd.hDevMode;
			s_devnames = pd.hDevNames;
		}
	}
	return s_devnames != NULL;
}

/* Replaces the held DEVNAMES and DEVMODE with the ones a dialog returned, which become the held ones. */
static void iw_print_store(HGLOBAL devmode, HGLOBAL devnames)
{
	if (s_devmode != NULL) GlobalFree(s_devmode);
	if (s_devnames != NULL) GlobalFree(s_devnames);
	s_devmode = devmode;
	s_devnames = devnames;
	s_printer_looked_up = true;
}

/* A copy of a global block, in a new block; null when there is none. */
static HGLOBAL iw_print_copy(HGLOBAL source)
{
	SIZE_T size;
	HGLOBAL copy;
	void* from;
	void* to;

	if (source == NULL) return NULL;
	size = GlobalSize(source);
	if (size == 0) return NULL;
	copy = GlobalAlloc(GMEM_MOVEABLE, size);
	if (copy == NULL) return NULL;
	from = GlobalLock(source);
	to = GlobalLock(copy);
	if (from == NULL || to == NULL)
	{
		if (from != NULL) GlobalUnlock(source);
		if (to != NULL) GlobalUnlock(copy);
		GlobalFree(copy);
		return NULL;
	}
	memcpy(to, from, size);
	GlobalUnlock(copy);
	GlobalUnlock(source);
	return copy;
}

/* Sets the orientation of a DEVMODE block: the legacy's CalcLayout and PageSetup set it before they use the DEVMODE. */
static void iw_print_set_orientation(HGLOBAL devmode, bool landscape)
{
	DEVMODEW* mode;

	if (devmode == NULL) return;
	mode = (DEVMODEW*)GlobalLock(devmode);
	if (mode == NULL) return;
	mode->dmFields |= DM_ORIENTATION;
	mode->dmOrientation = landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
	GlobalUnlock(devmode);
}

/* The DC of the held printer, with the orientation the settings ask for. Null when there is no printer. */
static HDC iw_print_printer_dc(bool landscape)
{
	const DEVNAMES* names;
	DEVMODEW* mode = NULL;
	HDC dc;

	if (!iw_print_look_up_printer()) return NULL;
	names = (const DEVNAMES*)GlobalLock(s_devnames);
	if (names == NULL) return NULL;
	if (s_devmode != NULL) mode = (DEVMODEW*)GlobalLock(s_devmode);
	if (mode != NULL)
	{
		mode->dmFields |= DM_ORIENTATION;
		mode->dmOrientation = landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
	}
	dc = CreateDCW((const wchar_t*)((const BYTE*)names + names->wDriverOffset),
	               (const wchar_t*)((const BYTE*)names + names->wDeviceOffset), NULL, mode);
	if (mode != NULL) GlobalUnlock(s_devmode);
	GlobalUnlock(s_devnames);
	return dc;
}

/* The paper of a printer's DC: its printable area, as the legacy's CalcLayout(dcPrinter) measures it. */
static void iw_print_dc_paper(HDC dc, iw_print_paper* paper)
{
	const int32_t physical_width = GetDeviceCaps(dc, PHYSICALWIDTH) - 2 * GetDeviceCaps(dc, PHYSICALOFFSETX);
	const int32_t physical_height = GetDeviceCaps(dc, PHYSICALHEIGHT) - 2 * GetDeviceCaps(dc, PHYSICALOFFSETY);

	paper->printer = true;
	paper->width = physical_width <= 0 ? GetDeviceCaps(dc, HORZRES) : physical_width;
	paper->height = physical_height <= 0 ? GetDeviceCaps(dc, VERTRES) : physical_height;
	paper->dpi_x = GetDeviceCaps(dc, LOGPIXELSX);
	paper->dpi_y = GetDeviceCaps(dc, LOGPIXELSY);
}

/* The paper the preview and the page count use: the held printer's, or the default paper when there is none. */
static void iw_print_current_paper(bool landscape, iw_print_paper* paper)
{
	HDC dc = iw_print_printer_dc(landscape);

	if (dc == NULL)
	{
		paper->printer = false;
		paper->width = landscape ? IW_PRINT_DEFAULT_CY : IW_PRINT_DEFAULT_CX;
		paper->height = landscape ? IW_PRINT_DEFAULT_CX : IW_PRINT_DEFAULT_CY;
		paper->dpi_x = IW_PRINT_DEFAULT_DPI;
		paper->dpi_y = IW_PRINT_DEFAULT_DPI;
		return;
	}
	iw_print_dc_paper(dc, paper);
	DeleteDC(dc);
}

static bool iw_print_has_printer(bool landscape)
{
	HDC dc = iw_print_printer_dc(landscape);

	if (dc == NULL) return false;
	DeleteDC(dc);
	return true;
}

/* The pages the Print dialog chose, as the legacy's GetPrintJobPageRange gives them: All, or the From and To of Pages. */
static bool iw_print_range(const PRINTDLGW* pd, uint32_t pages, uint32_t* first, uint32_t* last)
{
	const bool numbered = (pd->Flags & PD_PAGENUMS) != 0;

	*first = numbered ? pd->nFromPage : 1u;
	*last = numbered ? pd->nToPage : pages;
	return pages > 0 && *first >= 1 && *first <= *last && *last <= pages;
}

/* Prints pages first to last (1-based) of the folder's pictures on dc, with the progress dialog titled "Printing". A load failure is
   reported and ends the job, and a cancel aborts it. */
static void iw_print_run(HWND owner, HDC dc, const iw_print_settings* print, uint32_t first, uint32_t last)
{
	iw_print_paper paper;
	iw_dlg_progress progress;
	iw_arena a;
	iw_wstring name;
	DOCINFOW info;
	uint32_t page;
	bool cancelled = false;

	iw_print_dc_paper(dc, &paper);
	iw_arena_init_growable(&a, 1024);
	name = iw_dlg_string(&a, IDS_PRINT_JOB_NAME);
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.lpszDocName = name.p;
	if (StartDocW(dc, &info) <= 0)
	{
		iw_ui_message(owner, iw_dlg_string(&a, IDS_PRINTFAILED), IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK);
		iw_arena_free(&a);
		return;
	}

	memset(&progress, 0, sizeof progress);
	iw_dlg_progress_open(&progress, owner, IDS_PRINTING, true);
	for (page = first - 1; page < last && !cancelled; ++page)
	{
		iw_error error;
		iw_status status;

		StartPage(dc);
		status = iw_print_draw_page(dc, print, print->selected, paper.width, paper.height, paper.dpi_x, paper.dpi_y,
		                            page, false, iw_dlg_progress_callbacks(&progress), &error);
		EndPage(dc);
		if (status == IW_CANCELLED || progress.cancelled)
		{
			cancelled = true;
		}
		else if (status != IW_OK)
		{
			iw_ui_message(owner, iw_dlg_string(&a, IDS_FAILEDTOLOAD), IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK);
			cancelled = true;
		}
	}
	iw_dlg_progress_close(&progress);

	if (cancelled) AbortDoc(dc);
	else EndDoc(dc);
	iw_arena_free(&a);
}

void iw_print_job_run(HWND owner)
{
	const iw_print_settings* print = &app.settings.print;
	iw_print_paper paper;
	PRINTDLGW pd;
	uint32_t pages;
	uint32_t first;
	uint32_t last;

	if (!iw_print_has_printer(print->landscape))
	{
		iw_arena a;

		iw_arena_init_growable(&a, 256);
		iw_ui_message(owner, iw_dlg_string(&a, IDS_PRINTFAILED), IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK);
		iw_arena_free(&a);
		return;
	}
	iw_print_current_paper(print->landscape, &paper);
	pages = iw_print_page_count(print, print->selected, paper.width, paper.height, paper.dpi_x, paper.dpi_y);
	if (pages == 0) return;

	memset(&pd, 0, sizeof pd);
	pd.lStructSize = sizeof pd;
	pd.hwndOwner = owner;
	pd.Flags = PD_RETURNDC | PD_ALLPAGES | PD_USEDEVMODECOPIES | PD_NOSELECTION | PD_HIDEPRINTTOFILE |
	           PD_DISABLEPRINTTOFILE;
	pd.nCopies = 1;
	pd.nMinPage = 1;
	pd.nFromPage = 1;
	pd.nMaxPage = (WORD)(pages > 0xffffu ? 0xffffu : pages);
	pd.nToPage = pd.nMaxPage;
	pd.hDevMode = iw_print_copy(s_devmode);
	pd.hDevNames = iw_print_copy(s_devnames);
	iw_print_set_orientation(pd.hDevMode, print->landscape);
	if (!PrintDlgW(&pd))
	{
		if (pd.hDevMode != NULL) GlobalFree(pd.hDevMode);
		if (pd.hDevNames != NULL) GlobalFree(pd.hDevNames);
		if (CommDlgExtendedError() != 0)
		{
			iw_arena a;

			iw_arena_init_growable(&a, 256);
			iw_ui_message(owner, iw_dlg_string(&a, IDS_PRINTFAILED), IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK);
			iw_arena_free(&a);
		}
		return;
	}

	/* The printer the dialog chose is the one the print view holds from now on, as the legacy's OpenPrinter does. */
	iw_print_store(pd.hDevMode, pd.hDevNames);
	if (pd.hDC == NULL) return;

	iw_print_dc_paper(pd.hDC, &paper);
	pages = iw_print_page_count(print, print->selected, paper.width, paper.height, paper.dpi_x, paper.dpi_y);
	if (iw_print_range(&pd, pages, &first, &last)) iw_print_run(owner, pd.hDC, print, first, last);
	DeleteDC(pd.hDC);
	iw_print_refresh();
}

void iw_print_page_setup(HWND owner)
{
	iw_print_settings* print = &app.settings.print;
	PAGESETUPDLGW psd;
	const DEVMODEW* mode;

	if (!iw_print_has_printer(print->landscape))
	{
		iw_arena a;

		iw_arena_init_growable(&a, 256);
		iw_ui_message(owner, iw_dlg_string(&a, IDS_PRINTFAILED), IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK);
		iw_arena_free(&a);
		return;
	}

	memset(&psd, 0, sizeof psd);
	psd.lStructSize = sizeof psd;
	psd.hwndOwner = owner;
	psd.Flags = PSD_INTHOUSANDTHSOFINCHES | PSD_MARGINS | PSD_INWININIINTLMEASURE;
	psd.rtMargin = print->margin;
	psd.hDevMode = iw_print_copy(s_devmode);
	psd.hDevNames = iw_print_copy(s_devnames);
	iw_print_set_orientation(psd.hDevMode, print->landscape);
	if (!PageSetupDlgW(&psd))
	{
		if (psd.hDevMode != NULL) GlobalFree(psd.hDevMode);
		if (psd.hDevNames != NULL) GlobalFree(psd.hDevNames);
		return;
	}

	print->margin = psd.rtMargin;
	iw_print_store(psd.hDevMode, psd.hDevNames);
	if (s_devmode != NULL)
	{
		mode = (const DEVMODEW*)GlobalLock(s_devmode);
		if (mode != NULL)
		{
			print->landscape = mode->dmOrientation == DMORIENT_LANDSCAPE;
			GlobalUnlock(s_devmode);
		}
	}
	iw_print_refresh();
}

/* ---- The print view ------------------------------------------------------------------------------------------------------------ */

/* The state of the print view: its windows, the canvas's share of the width, the page the preview shows (1-based, the legacy's
   m_nCurPage) and the pages there are, and the panel's list of properties. */
typedef struct iw_print_state
{
	iw_view view; /* first: the frame's handle to the view */
	bool attached;
	HWND root;
	HWND canvas;
	HWND splitter;
	HWND panel;  /* the scroller: its client is the window the dialog scrolls in */
	HWND dialog; /* IDD_PRINT_PANEL, a child of the scroller */
	int32_t split;
	int32_t panel_height;
	int32_t panel_offset;
	int32_t page;
	int32_t page_count;
	iw_print_paper paper; /* the paper of the last refresh, which the preview draws on */
	bool setting;         /* the panel writes its controls: their notifications are not read back */
	bool types_ready;
	iw_arena types_arena;
	iw_metadata_type types[IW_METADATA_TYPE_MAX];
	size_t type_count;
	uint32_t annotation_last; /* the property the Add dialog of the annotations opens on */
} iw_print_state;

static iw_print_state s_print;

/* The page's rectangle in area, by the paper's aspect (CPrintFolder::GetPageRect): the width or the height fills the area, and
   the page is centred across the other. */
static void iw_print_fit_page(const RECT* area, const iw_print_paper* paper, RECT* page)
{
	const int32_t x1 = area->right - area->left;
	const int32_t y1 = area->bottom - area->top;
	const int32_t x2 = paper->width;
	const int32_t y2 = paper->height;
	const int32_t y1p = iw_mul_div(x1, y2, x2);
	const int32_t x1p = iw_mul_div(y1, x2, y2);

	if (x1 < 0 || y1 < 0)
	{
		SetRectEmpty(page);
		return;
	}
	if (x1p <= x1)
	{
		page->left = area->left + (x1 - x1p) / 2;
		page->right = page->left + x1p;
		page->top = area->top;
		page->bottom = area->bottom;
	}
	else
	{
		page->left = area->left;
		page->right = area->right;
		page->top = area->top + (y1 - y1p) / 2;
		page->bottom = page->top + y1p;
	}
}

/* The page of the preview: the canvas's area inset by 10 pixels, with the page fitted to it and drawn at the scale of the page
   rectangle. The page is drawn on a bitmap of its own size, from the paper's dpi scaled to that size, so the drawing needs no
   transform. */
static void iw_print_draw_canvas(HDC dc, const RECT* client)
{
	const iw_print_paper* paper = &s_print.paper;
	RECT area = *client;
	RECT page;
	int32_t page_cx;
	int32_t page_cy;
	int32_t dpi_x;
	int32_t dpi_y;
	HDC memory;
	HBITMAP bitmap;

	FillRect(dc, client, iw_style_brush(iw_style_colours()->window));
	InflateRect(&area, -IW_PRINT_CANVAS_INSET, -IW_PRINT_CANVAS_INSET);
	if (area.left > area.right) area.right = area.left;
	if (area.top > area.bottom) area.bottom = area.top;
	iw_print_fit_page(&area, paper, &page);
	page_cx = page.right - page.left;
	page_cy = page.bottom - page.top;
	if (page_cx <= 0 || page_cy <= 0 || paper->width <= 0 || paper->height <= 0) return;

	dpi_x = iw_mul_div(paper->dpi_x, page_cx, paper->width);
	dpi_y = iw_mul_div(paper->dpi_y, page_cy, paper->height);
	memory = CreateCompatibleDC(dc);
	bitmap = CreateCompatibleBitmap(dc, page_cx, page_cy);
	if (memory != NULL && bitmap != NULL)
	{
		HGDIOBJ old = SelectObject(memory, bitmap);
		const RECT sheet = {0, 0, page_cx, page_cy};

		FillRect(memory, &sheet, GetStockObject(WHITE_BRUSH));
		(void)iw_print_draw_page(memory, &app.settings.print, app.settings.print.selected, page_cx, page_cy, dpi_x,
		                         dpi_y, (uint32_t)(s_print.page - 1), true, (iw_progress){0}, NULL);
		BitBlt(dc, page.left, page.top, page_cx, page_cy, memory, 0, 0, SRCCOPY);
		SelectObject(memory, old);
	}
	if (bitmap != NULL) DeleteObject(bitmap);
	if (memory != NULL) DeleteDC(memory);
}

static LRESULT CALLBACK iw_print_canvas_proc(HWND canvas, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_ERASEBKGND: return 1;
	case WM_PAINT:
	{
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(canvas, &ps);
		RECT client;

		GetClientRect(canvas, &client);
		if (!IsRectEmpty(&client)) iw_print_draw_canvas(dc, &client);
		EndPaint(canvas, &ps);
		return 0;
	}
	case WM_PRINTCLIENT:
	{
		RECT client;
		if (wparam != 0 && GetClientRect(canvas, &client) && !IsRectEmpty(&client))
			iw_print_draw_canvas((HDC)wparam, &client);
		return 0;
	}
	default: break;
	}
	return DefWindowProcW(canvas, message, wparam, lparam);
}

/* ---- The print panel (CPrintPanelDlg) ---------------------------------------------------------------------------------------- */

/* The text of a control, copied into a. */
static iw_wstring iw_print_control_text(HWND dialog, int id, iw_arena* a)
{
	HWND control = GetDlgItem(dialog, id);
	int copied;
	int length;
	wchar_t* buffer;

	if (control == NULL) return iw_wstring_make(L"", 0);
	length = GetWindowTextLengthW(control);
	buffer = (wchar_t*)iw_arena_array(a, (size_t)length + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (buffer == NULL) return iw_wstring_make(L"", 0);
	copied = GetWindowTextW(control, buffer, length + 1);
	return iw_wstring_make(buffer, copied > 0 ? (size_t)copied : 0);
}

static void iw_print_types_init(void)
{
	if (s_print.types_ready) return;
	iw_arena_init_growable(&s_print.types_arena, 4096);
	s_print.type_count = iw_dlg_metadata_types(&s_print.types_arena, s_print.types, IW_METADATA_TYPE_MAX);
	s_print.types_ready = true;
}

/* The entries of the drop-downs: the rotations, and the columns and the rows. */
static void iw_print_panel_fill(HWND dialog)
{
	static const wchar_t* const rotations[] = {L"Don't rotate", L"Rotate left", L"Rotate right"};
	const HWND rotate = GetDlgItem(dialog, IDC_ROTATE_BEST_FIT);
	const HWND width = GetDlgItem(dialog, IDC_WIDTH);
	const HWND height = GetDlgItem(dialog, IDC_HEIGHT);
	size_t i;
	int n;

	for (i = 0; i < sizeof rotations / sizeof rotations[0]; ++i)
		SendMessageW(rotate, CB_ADDSTRING, 0, (LPARAM)rotations[i]);
	for (n = 1; n <= IW_PRINT_GRID_MAX; ++n)
	{
		wchar_t text[16];

		swprintf_s(text, sizeof text / sizeof text[0], L"%d", n);
		SendMessageW(width, CB_ADDSTRING, 0, (LPARAM)text);
		SendMessageW(height, CB_ADDSTRING, 0, (LPARAM)text);
	}
}

/* Sets the panel's controls from the print settings (CPrintPanelDlg::ReadFrom). */
static void iw_print_panel_read(void)
{
	const iw_print_settings* print = &app.settings.print;
	HWND dialog = s_print.dialog;
	iw_arena a;

	if (dialog == NULL) return;
	s_print.setting = true;
	SendMessageW(GetDlgItem(dialog, IDC_WIDTH), CB_SETCURSEL, (WPARAM)(print->columns - 1), 0);
	SendMessageW(GetDlgItem(dialog, IDC_HEIGHT), CB_SETCURSEL, (WPARAM)(print->rows - 1), 0);
	SendMessageW(GetDlgItem(dialog, IDC_ROTATE_BEST_FIT), CB_SETCURSEL, (WPARAM)print->rotate_best, 0);

	CheckDlgButton(dialog, IDC_ONE_PER_PAGE, print->one_per_page ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(dialog, IDC_SELECTED, print->selected ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(dialog, IDC_PRINT_CENTER, print->center ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(dialog, IDC_PRINT_FRAME, print->frame ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(dialog, IDC_PRINT_SHADOW, print->shadow ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(dialog, IDC_SHOW_HEADERS, print->show_header ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(dialog, IDC_SHOW_FOOTERS, print->show_footer ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(dialog, IDC_SHOW_PAGENUMBERS, print->show_page_numbers ? BST_CHECKED : BST_UNCHECKED);

	iw_arena_init_growable(&a, 256);
	iw_dlg_set_item_text(dialog, IDC_HEADER, iw_arena_wstring(&a, print->header));
	iw_dlg_set_item_text(dialog, IDC_FOOTER, iw_arena_wstring(&a, print->footer));
	iw_arena_free(&a);

	iw_print_types_init();
	iw_dlg_property_list_fill(GetDlgItem(dialog, IDC_LIST), s_print.types, s_print.type_count, print->annotations.p,
	                          print->annotations.count);
	s_print.setting = false;
}

/* Writes the panel's controls into the print settings (CPrintPanelDlg::WriteTo). A drop-down with no selection keeps its value. */
static void iw_print_panel_write(void)
{
	iw_print_settings* print = &app.settings.print;
	HWND dialog = s_print.dialog;
	iw_arena a;
	iw_wstring text;
	LRESULT sel;

	sel = SendMessageW(GetDlgItem(dialog, IDC_WIDTH), CB_GETCURSEL, 0, 0);
	if (sel != CB_ERR) print->columns = (int32_t)sel + 1;
	sel = SendMessageW(GetDlgItem(dialog, IDC_HEIGHT), CB_GETCURSEL, 0, 0);
	if (sel != CB_ERR) print->rows = (int32_t)sel + 1;
	sel = SendMessageW(GetDlgItem(dialog, IDC_ROTATE_BEST_FIT), CB_GETCURSEL, 0, 0);
	if (sel != CB_ERR) print->rotate_best = (int32_t)sel;

	print->one_per_page = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_ONE_PER_PAGE);
	print->selected = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_SELECTED);
	print->center = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_PRINT_CENTER);
	print->frame = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_PRINT_FRAME);
	print->shadow = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_PRINT_SHADOW);
	print->show_header = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_SHOW_HEADERS);
	print->show_footer = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_SHOW_FOOTERS);
	print->show_page_numbers = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_SHOW_PAGENUMBERS);

	iw_arena_init_growable(&a, 256);
	text = iw_print_control_text(dialog, IDC_HEADER, &a);
	if (!iw_wstring_eq(text, print->header)) print->header = iw_arena_wstring(&app.settings.strings, text);
	text = iw_print_control_text(dialog, IDC_FOOTER, &a);
	if (!iw_wstring_eq(text, print->footer)) print->footer = iw_arena_wstring(&app.settings.strings, text);
	iw_arena_free(&a);
}

/* Stores the annotation list the panel shows as the print's annotations (CPropertyDlgImpl::OnApplyProperties). */
static void iw_print_panel_list_apply(void)
{
	iw_dword_list* annotations = &app.settings.print.annotations;
	HWND list = GetDlgItem(s_print.dialog, IDC_LIST);
	const size_t count = (size_t)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
	uint32_t* values = NULL;

	if (count > 0)
	{
		values = (uint32_t*)iw_arena_array(&app.settings.strings, count, sizeof *values, _Alignof(uint32_t));
		if (values == NULL) return;
	}
	annotations->count = iw_dlg_property_list_read(list, values, count);
	annotations->p = values;
}

static void iw_print_set_info(void)
{
	const uint32_t numbers[2] = {(uint32_t)s_print.page, (uint32_t)s_print.page_count};
	iw_arena a;
	iw_wstring text;

	if (s_print.dialog == NULL) return;
	iw_arena_init_growable(&a, 256);
	text = iw_print_numbers(&a, IW_WSTR("Page %d of %d"), numbers, 2);
	iw_dlg_set_item_text(s_print.dialog, IDC_PRINT_INFO, text);
	iw_arena_free(&a);
}

/* UpdatePrintPreview: the paper and the page count are measured again, the current page is kept within them, and the preview and
   the info text are refreshed. */
static void iw_print_recount(void)
{
	const iw_print_settings* print = &app.settings.print;
	uint32_t pages;

	pages = iw_print_page_count(print, print->selected, s_print.paper.width, s_print.paper.height, s_print.paper.dpi_x,
	                            s_print.paper.dpi_y);
	s_print.page_count = pages == 0 ? 1 : (int32_t)pages;
	s_print.page = iw_print_clamp(s_print.page, 1, s_print.page_count);
	if (s_print.canvas != NULL) InvalidateRect(s_print.canvas, NULL, FALSE);
	iw_print_set_info();
}

static void iw_print_refresh(void)
{
	iw_print_current_paper(app.settings.print.landscape, &s_print.paper);
	iw_print_recount();
}

/* A change of the panel: its controls are written to the settings and the preview refreshed (CPrintPanelDlg::OnChange). */
static void iw_print_panel_changed(void)
{
	if (s_print.setting || s_print.dialog == NULL) return;
	iw_print_panel_write();
	iw_print_refresh();
}

static void iw_print_panel_list_changed(void)
{
	if (s_print.setting || s_print.dialog == NULL) return;
	iw_print_panel_list_apply();
	iw_print_refresh();
}

/* The print view's commands, which the frame, the toolbar and the panel's buttons all send. True when carried out. */
static bool iw_print_command(uint32_t id)
{
	switch (id)
	{
	case ID_FILE_PRINT: iw_print_job_run(app.ui.main); return true;
	case ID_FILE_PAGE_SETUP:
	case ID_FILE_PRINT_SETUP: iw_print_page_setup(app.ui.main); return true;
	case ID_FILE_PRINTING_SAVECONTACTSHEET: iw_tool_contact_sheet_run(app.ui.main, &app.settings.print); return true;
	case ID_FILE_PRINTING_PRINTONEIMAGEPERPAGE:
		app.settings.print.one_per_page = !app.settings.print.one_per_page;
		iw_print_panel_read();
		iw_print_refresh();
		return true;
	case ID_PP_BACK:
		if (s_print.page > 1)
		{
			s_print.page--;
			iw_print_refresh();
		}
		return true;
	case ID_PP_FORWARD:
		if (s_print.page < s_print.page_count)
		{
			s_print.page++;
			iw_print_refresh();
		}
		return true;
	case ID_OK: iw_print_refresh(); return true;
	default: break;
	}
	return false;
}

/* The panel's own commands: the list's buttons, and the controls that ask the view for a command. False for any other control. */
static bool iw_print_dialog_command(int id, int code)
{
	HWND list = GetDlgItem(s_print.dialog, IDC_LIST);

	switch (id)
	{
	case IDC_WIDTH:
	case IDC_HEIGHT:
	case IDC_ROTATE_BEST_FIT:
		if (code != CBN_SELCHANGE) return false;
		iw_print_panel_changed();
		return true;
	case IDC_HEADER:
	case IDC_FOOTER:
		if (code != EN_CHANGE) return false;
		iw_print_panel_changed();
		return true;
	case IDC_ONE_PER_PAGE:
	case IDC_SELECTED:
	case IDC_PRINT_CENTER:
	case IDC_PRINT_FRAME:
	case IDC_PRINT_SHADOW:
	case IDC_SHOW_HEADERS:
	case IDC_SHOW_FOOTERS:
	case IDC_SHOW_PAGENUMBERS:
		if (code != BN_CLICKED) return false;
		iw_print_panel_changed();
		return true;
	case IDC_ADD:
		if (code != BN_CLICKED) return false;
		iw_print_types_init();
		iw_dlg_property_list_add(s_print.dialog, list, s_print.types, s_print.type_count, &s_print.annotation_last);
		iw_print_panel_list_changed();
		return true;
	case IDC_REMOVE:
		if (code != BN_CLICKED) return false;
		iw_dlg_property_list_remove(list);
		iw_print_panel_list_changed();
		return true;
	case IDC_MOVE_UP:
	case IDC_MOVE_DOWN:
		if (code != BN_CLICKED) return false;
		iw_dlg_property_list_move(list, id == IDC_MOVE_UP ? -1 : 1);
		iw_print_panel_list_changed();
		return true;
	case ID_PP_BACK:
	case ID_PP_FORWARD:
	case ID_FILE_PAGE_SETUP:
	case ID_FILE_PRINT:
	case ID_FILE_PRINTING_SAVECONTACTSHEET:
		if (code != BN_CLICKED) return false;
		return iw_print_command((uint32_t)id);
	case IDOK:
	case IDCANCEL: return true;
	default: break;
	}
	return false;
}

/* ---- The panel's layout (CPrintPanelDlg::Layout) -------------------------------------------------------------------------------- */

/* The state of one layout: the dialog's device context in its font, the rhythm of its rows and the row it is placing. */
typedef struct iw_print_layout_state
{
	HWND dialog;
	HDC dc;
	bool apply;
	int32_t left;
	int32_t width;
	int32_t y;
	int32_t cy_text;
	int32_t cy_row;
	int32_t cy_button;
	int32_t cy_check;
} iw_print_layout_state;

static int32_t iw_print_measure(const iw_print_layout_state* l, int id)
{
	wchar_t text[256];
	SIZE size = {0, 0};
	const int n = GetWindowTextW(GetDlgItem(l->dialog, id), text, 256);

	GetTextExtentPoint32W(l->dc, text, n, &size);
	return (int32_t)size.cx;
}

static void iw_print_place(const iw_print_layout_state* l, int id, int32_t x, int32_t y, int32_t cx, int32_t cy)
{
	HWND control;

	if (!l->apply) return;
	control = GetDlgItem(l->dialog, id);
	if (control != NULL) SetWindowPos(control, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void iw_print_full_row(iw_print_layout_state* l, int id, int32_t cy)
{
	iw_print_place(l, id, l->left, l->y, l->width, cy);
	l->y += cy + IW_PRINT_PAD_Y;
}

/* A title opens a section, so the air belongs above it, not below. */
static void iw_print_title_row(iw_print_layout_state* l, int id)
{
	l->y += IW_PRINT_PAD_SECTION - IW_PRINT_PAD_Y;
	iw_print_place(l, id, l->left, l->y, l->width, l->cy_text);
	l->y += l->cy_text + IW_PRINT_PAD_Y;
}

/* A drop-down's window height is what its list drops into, so it asks for far more than the closed control shows. */
static void iw_print_combo_row(iw_print_layout_state* l, int label, int combo, int32_t cx_label)
{
	const int32_t dy = (l->cy_row - l->cy_text) / 2;

	iw_print_place(l, label, l->left, l->y + dy, cx_label - IW_PRINT_PAD, l->cy_text);
	iw_print_place(l, combo, l->left + cx_label, l->y, l->width - cx_label, l->cy_row + 160);
	l->y += l->cy_row + IW_PRINT_PAD_Y / 2;
}

static void iw_print_check_row(iw_print_layout_state* l, int id)
{
	iw_print_place(l, id, l->left, l->y, l->width, l->cy_check);
	l->y += l->cy_check + IW_PRINT_PAD_Y / 2;
}

/* Buttons share a row while their captions still fit; below that they take fewer per row rather than being clipped. */
static void iw_print_button_row(iw_print_layout_state* l, const int* ids, int count)
{
	int32_t cx_caption = 0;
	int32_t per_row = count;
	int i;

	for (i = 0; i < count; ++i)
	{
		const int32_t measured = iw_print_measure(l, ids[i]);

		if (measured > cx_caption) cx_caption = measured;
	}
	while (per_row > 1 && (l->width - IW_PRINT_PAD * (per_row - 1)) / per_row < cx_caption + 10) per_row--;

	for (i = 0; i < count; i += per_row)
	{
		const int32_t this_count = (per_row < count - i) ? per_row : (count - i);
		const int32_t cx_one = (l->width - IW_PRINT_PAD * (this_count - 1)) / this_count;
		int32_t j;

		for (j = 0; j < this_count; ++j)
		{
			const int32_t x = l->left + (cx_one + IW_PRINT_PAD) * j;
			const int32_t cx = j == this_count - 1 ? l->width - (cx_one + IW_PRINT_PAD) * j : cx_one;

			iw_print_place(l, ids[i + j], x, l->y, cx, l->cy_button);
		}
		l->y += l->cy_button + IW_PRINT_PAD_Y;
	}
}

/* Positions every control for the width the panel has and returns the height it needs. The template says which controls exist. */
static int32_t iw_print_panel_layout(HWND dialog, int32_t cx, bool apply)
{
	static const int buttons_add[] = {IDC_ADD, IDC_REMOVE, IDC_MOVE_UP, IDC_MOVE_DOWN};
	static const int buttons_pages[] = {ID_PP_BACK, ID_PP_FORWARD};
	static const int buttons_print[] = {ID_FILE_PRINT, ID_FILE_PRINTING_SAVECONTACTSHEET};
	iw_print_layout_state l;
	TEXTMETRICW tm;
	HFONT font;
	HGDIOBJ old;
	int32_t cx_label;
	int32_t measured;

	if (dialog == NULL) return 0;
	memset(&l, 0, sizeof l);
	l.dialog = dialog;
	l.apply = apply;
	l.dc = GetDC(dialog);
	if (l.dc == NULL) return 0;

	font = (HFONT)SendMessageW(dialog, WM_GETFONT, 0, 0);
	old = SelectObject(l.dc, font != NULL ? (HGDIOBJ)font : GetStockObject(DEFAULT_GUI_FONT));
	GetTextMetricsW(l.dc, &tm);
	l.cy_text = tm.tmHeight;
	l.cy_row = (l.cy_text + 10 > 24) ? l.cy_text + 10 : 24;
	l.cy_button = (l.cy_text + 14 > 28) ? l.cy_text + 14 : 28;
	l.cy_check = (l.cy_text + 6 > 18) ? l.cy_text + 6 : 18;
	l.left = IW_PRINT_PAD;
	l.width = (cx - IW_PRINT_PAD * 2 > 60) ? cx - IW_PRINT_PAD * 2 : 60;

	cx_label = iw_print_measure(&l, IDC_PRINT_COLUMNS_LBL);
	measured = iw_print_measure(&l, IDC_PRINT_ROWS_LBL);
	if (measured > cx_label) cx_label = measured;
	measured = iw_print_measure(&l, IDC_PRINT_ROTATE_LBL);
	if (measured > cx_label) cx_label = measured;
	cx_label += IW_PRINT_PAD;
	if (cx_label > l.width / 2) cx_label = l.width / 2;

	l.y = IW_PRINT_PAD;
	iw_print_title_row(&l, IDC_PRINT_TITLE_LAYOUT);
	iw_print_combo_row(&l, IDC_PRINT_COLUMNS_LBL, IDC_WIDTH, cx_label);
	iw_print_combo_row(&l, IDC_PRINT_ROWS_LBL, IDC_HEIGHT, cx_label);
	iw_print_combo_row(&l, IDC_PRINT_ROTATE_LBL, IDC_ROTATE_BEST_FIT, cx_label);

	l.y += IW_PRINT_PAD_SECTION - IW_PRINT_PAD_Y;
	iw_print_check_row(&l, IDC_ONE_PER_PAGE);
	iw_print_check_row(&l, IDC_SELECTED);
	iw_print_check_row(&l, IDC_PRINT_CENTER);
	iw_print_check_row(&l, IDC_PRINT_FRAME);
	iw_print_check_row(&l, IDC_PRINT_SHADOW);

	iw_print_title_row(&l, IDC_PRINT_TITLE_HEADER);
	iw_print_check_row(&l, IDC_SHOW_HEADERS);
	iw_print_full_row(&l, IDC_HEADER, l.cy_row);
	iw_print_check_row(&l, IDC_SHOW_FOOTERS);
	iw_print_full_row(&l, IDC_FOOTER, l.cy_row);
	iw_print_check_row(&l, IDC_SHOW_PAGENUMBERS);

	iw_print_title_row(&l, IDC_PRINT_TITLE_ANNOTATIONS);
	iw_print_full_row(&l, IDC_LIST, l.cy_row * 5);
	iw_print_button_row(&l, buttons_add, 4);

	l.y += IW_PRINT_PAD_SECTION - IW_PRINT_PAD_Y;
	iw_print_full_row(&l, IDC_PRINT_INFO, l.cy_text);
	iw_print_button_row(&l, buttons_pages, 2);
	iw_print_full_row(&l, ID_FILE_PAGE_SETUP, l.cy_button);
	iw_print_button_row(&l, buttons_print, 2);

	SelectObject(l.dc, old);
	ReleaseDC(dialog, l.dc);
	if (apply) InvalidateRect(dialog, NULL, TRUE);
	return l.y + IW_PRINT_PAD_Y;
}

/* ---- The scroller ------------------------------------------------------------------------------------------------------------- */

static void iw_print_panel_do_size(void);

/* The panel's height changed: the scroller lays the dialog out at the new height (PrintView::PanelHeightChanged). */
static void iw_print_panel_height_changed(int32_t height)
{
	if (s_print.panel == NULL || s_print.panel_height == height) return;
	s_print.panel_height = height;
	iw_print_panel_do_size();
}

/* The scroller's offset: the dialog moves up by it, and is kept inside the content (CDialogScroll::SetScrollOffset). */
static void iw_print_panel_scroll_to(int32_t offset)
{
	RECT rc;
	int32_t cy;
	int32_t content;

	if (s_print.panel == NULL || s_print.dialog == NULL) return;
	GetClientRect(s_print.panel, &rc);
	cy = rc.bottom - rc.top;
	content = s_print.panel_height > cy ? s_print.panel_height : cy;
	offset = iw_print_clamp(offset, 0, content - cy);
	if (offset == s_print.panel_offset) return;
	s_print.panel_offset = offset;
	SetScrollPos(s_print.panel, SB_VERT, offset, TRUE);
	SetWindowPos(s_print.dialog, NULL, 0, -offset, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The scroll bar shows when the content is taller than the viewport, and the dialog takes the width the bar leaves
   (CDialogScroll::DoSize). */
static void iw_print_panel_do_size(void)
{
	RECT rc;
	SCROLLINFO info;
	int32_t cy;
	int32_t content;

	if (s_print.panel == NULL || s_print.dialog == NULL) return;
	GetClientRect(s_print.panel, &rc);
	cy = rc.bottom - rc.top;
	if (cy <= 0) return;

	content = s_print.panel_height;
	if (content < cy)
	{
		content = cy;
		s_print.panel_offset = 0;
	}
	else if (content - s_print.panel_offset < cy)
	{
		s_print.panel_offset = content - cy;
	}

	ShowScrollBar(s_print.panel, SB_VERT, content > cy ? TRUE : FALSE);
	GetClientRect(s_print.panel, &rc);
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
	info.nMin = 0;
	info.nMax = content - 1;
	info.nPage = (UINT)cy;
	info.nPos = s_print.panel_offset;
	SetScrollInfo(s_print.panel, SB_VERT, &info, TRUE);
	SetWindowPos(s_print.dialog, NULL, 0, -s_print.panel_offset, rc.right - rc.left, content,
	             SWP_NOZORDER | SWP_NOACTIVATE);
}

static void iw_print_panel_vscroll(WPARAM wparam)
{
	RECT rc;
	SCROLLINFO info;
	int32_t position = s_print.panel_offset;
	int32_t cy;

	GetClientRect(s_print.panel, &rc);
	cy = rc.bottom - rc.top;
	switch (LOWORD(wparam))
	{
	case SB_LINEUP: position -= IW_PRINT_LINE_STEP; break;
	case SB_LINEDOWN: position += IW_PRINT_LINE_STEP; break;
	case SB_PAGEUP: position -= cy; break;
	case SB_PAGEDOWN: position += cy; break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION:
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.fMask = SIF_TRACKPOS;
		GetScrollInfo(s_print.panel, SB_VERT, &info);
		position = info.nTrackPos;
		break;
	case SB_TOP: position = 0; break;
	case SB_BOTTOM: position = s_print.panel_height; break;
	default: return;
	}
	iw_print_panel_scroll_to(position);
}

static void iw_print_panel_wheel(WPARAM wparam)
{
	const int32_t delta = GET_WHEEL_DELTA_WPARAM(wparam);

	iw_print_panel_scroll_to(s_print.panel_offset - delta * IW_PRINT_LINE_STEP * IW_PRINT_WHEEL_LINES / WHEEL_DELTA);
}

/* Keeps the control with the focus in view, for the keys that move it (CDialogScroll::MakeItemVisible). */
static void iw_print_panel_show_focus(void)
{
	const HWND focus = GetFocus();
	RECT item;
	RECT client;
	int32_t y = 0;

	if (focus == NULL || s_print.panel == NULL || s_print.dialog == NULL || !IsChild(s_print.dialog, focus)) return;
	GetWindowRect(focus, &item);
	MapWindowPoints(NULL, s_print.panel, (POINT*)&item, 2);
	GetClientRect(s_print.panel, &client);
	if (item.top < 0 || item.bottom - item.top >= client.bottom - client.top) y = item.top;
	else if (item.bottom > client.bottom) y = item.bottom - client.bottom;
	if (y != 0) iw_print_panel_scroll_to(s_print.panel_offset + y);
}

/* The dialog's messages. The panel is a child of the scroller, so the wheel is passed up to it. */
static BOOL CALLBACK iw_print_panel_font(HWND control, LPARAM font)
{
	SendMessageW(control, WM_SETFONT, (WPARAM)font, FALSE);
	return TRUE;
}

static INT_PTR CALLBACK iw_print_dialog_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_INITDIALOG:
	{
		s_print.dialog = dialog;
		const HFONT font = iw_style_font(IW_FONT_STANDARD);
		iw_print_panel_font(dialog, (LPARAM)font);
		EnumChildWindows(dialog, iw_print_panel_font, (LPARAM)font);
		iw_print_panel_fill(dialog);
		iw_print_panel_read();
		return FALSE;
	}
	case WM_SIZE:
		iw_print_panel_height_changed(iw_print_panel_layout(dialog, (int32_t)LOWORD(lparam), true));
		return FALSE;
	case WM_COMMAND: return iw_print_dialog_command((int)LOWORD(wparam), (int)HIWORD(wparam)) ? TRUE : FALSE;
	case WM_MOUSEWHEEL:
		if (s_print.panel != NULL) SendMessageW(s_print.panel, WM_MOUSEWHEEL, wparam, lparam);
		return TRUE;
	default: break;
	}
	return FALSE;
}

static LRESULT CALLBACK iw_print_panel_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE:
		s_print.panel = hwnd;
		s_print.dialog = CreateDialogParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_PRINT_PANEL), hwnd,
		                                    iw_print_dialog_proc, 0);
		if (s_print.dialog == NULL)
		{
			s_print.panel = NULL;
			return -1;
		}
		ShowWindow(s_print.dialog, SW_SHOW);
		return 0;
	case WM_SIZE: iw_print_panel_do_size(); return 0;
	case WM_VSCROLL: iw_print_panel_vscroll(wparam); return 0;
	case WM_MOUSEWHEEL: iw_print_panel_wheel(wparam); return 0;
	case WM_ERASEBKGND:
	{
		RECT rc;

		GetClientRect(hwnd, &rc);
		FillRect((HDC)wparam, &rc, GetSysColorBrush(COLOR_BTNFACE));
		return 1;
	}
	default: break;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

/* ---- The view's windows -------------------------------------------------------------------------------------------------------- */

/* Positions the canvas, the splitter bar and the scroller: the canvas takes the split's share of the width, less the bar. */
static void iw_print_arrange(HWND root)
{
	RECT rc;
	const int32_t bar = iw_splitter_bar_size(true);
	int32_t width;
	int32_t height;
	int32_t left;
	int32_t right;

	GetClientRect(root, &rc);
	width = rc.right - rc.left;
	height = rc.bottom - rc.top;
	left = iw_splitter_bar_position(s_print.split, width, bar);
	right = width - left - bar;
	if (right < 0) right = 0;

	if (s_print.canvas != NULL) SetWindowPos(s_print.canvas, NULL, 0, 0, left, height, SWP_NOZORDER | SWP_NOACTIVATE);
	if (s_print.splitter != NULL)
		SetWindowPos(s_print.splitter, NULL, left, 0, bar, height, SWP_NOZORDER | SWP_NOACTIVATE);
	if (s_print.panel != NULL)
		SetWindowPos(s_print.panel, NULL, left + bar, 0, right, height, SWP_NOZORDER | SWP_NOACTIVATE);
}

static bool iw_print_create_children(HWND root)
{
	const bool framed = app.rel != NULL && app.rel->pane_style == IW_PANE_STYLE_FRAMED;
	const DWORD edge = framed ? WS_EX_CLIENTEDGE : 0;

	s_print.canvas = CreateWindowExW(edge, IW_PRINT_CANVAS_CLASS, L"",
	                                 WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0, root, NULL,
	                                 app.ui.instance, NULL);
	if (s_print.canvas == NULL) return false;
	s_print.panel = CreateWindowExW(edge | WS_EX_CONTROLPARENT, IW_PRINT_PANEL_CLASS, L"",
	                                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_VSCROLL, 0, 0, 0, 0,
	                                root, NULL, app.ui.instance, NULL);
	if (s_print.panel == NULL) return false;

	/* The scroller scrolls the height the panel lays itself out to at the width the pane starts with. */
	s_print.panel_height = iw_print_panel_layout(s_print.dialog, IW_PRINT_PANEL_WIDTH, false);
	s_print.split = iw_print_clamp(app.settings.print_splitter_pos, 0, IW_SPLITTER_MAX);
	s_print.splitter = iw_splitter_create(root);
	return true;
}

static void iw_print_forget_children(void)
{
	s_print.canvas = NULL;
	s_print.panel = NULL;
	s_print.dialog = NULL;
	s_print.splitter = NULL;
}

static LRESULT CALLBACK iw_print_root_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE:
		if (iw_print_create_children(hwnd)) return 0;
		iw_print_forget_children();
		return -1;
	case WM_NCDESTROY:
		if (s_print.root == hwnd)
		{
			s_print.root = NULL;
			iw_print_forget_children();
		}
		break;
	case WM_ERASEBKGND: return 1;
	case WM_SIZE:
		if (wparam != SIZE_MINIMIZED) iw_print_arrange(hwnd);
		return 0;
	case IW_WM_SPLIT_DRAG:
		/* The splitter reports the canvas's share of the width, which the layout keeps. */
		s_print.split = iw_print_clamp((int32_t)wparam, 0, IW_SPLITTER_MAX);
		iw_print_arrange(hwnd);
		return 0;
	case IW_WM_FOLDER_CHANGED: iw_print_refresh(); return 0;
	default: break;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

static bool iw_print_register(const wchar_t* name, WNDPROC proc, UINT style)
{
	WNDCLASSEXW wc;

	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = style;
	wc.lpfnWndProc = proc;
	wc.hInstance = app.ui.instance;
	wc.lpszClassName = name;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
	return true;
}

static bool iw_print_register_classes(void)
{
	return iw_print_register(IW_PRINT_ROOT_CLASS, iw_print_root_proc, CS_HREDRAW | CS_VREDRAW) &&
	       iw_print_register(IW_PRINT_CANVAS_CLASS, iw_print_canvas_proc, CS_HREDRAW | CS_VREDRAW) &&
	       iw_print_register(IW_PRINT_PANEL_CLASS, iw_print_panel_proc, CS_HREDRAW);
}

/* ---- The view interface -------------------------------------------------------------------------------------------------------- */

static HWND iw_print_activate(iw_view* view, HWND parent)
{
	(void)view;
	if (s_print.root == NULL)
	{
		s_print.root = CreateWindowExW(0, IW_PRINT_ROOT_CLASS, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0,
		                               0, 0, parent, NULL, app.ui.instance, NULL);
		if (s_print.root == NULL)
		{
			iw_log_error(&app.log, IW_WSTR("The print view could not be created."));
			return NULL;
		}
	}
	iw_print_panel_read();
	iw_print_refresh();
	ShowWindow(s_print.root, SW_SHOW);
	return s_print.root;
}

static void iw_print_deactivate(iw_view* view)
{
	(void)view;
	if (s_print.root != NULL) ShowWindow(s_print.root, SW_HIDE);
}

static bool iw_print_can_show_toolbar(const iw_view* view, iw_chrome_item item)
{
	(void)view;
	return item == IW_CHROME_TOOLBAR_PRINT || item == IW_CHROME_COMMAND_BAR || item == IW_CHROME_LOGO;
}

static bool iw_print_can_edit(const iw_view* view)
{
	(void)view;
	return true;
}

static bool iw_print_true(iw_view* view)
{
	(void)view;
	return true;
}

static bool iw_print_false(iw_view* view)
{
	(void)view;
	return false;
}

static void iw_print_nothing(iw_view* view)
{
	(void)view;
}

static bool iw_print_pre_translate(iw_view* view, MSG* msg)
{
	HWND focus;

	(void)view;
	if (s_print.dialog == NULL || s_print.root == NULL || !IsWindowVisible(s_print.root)) return false;
	focus = GetFocus();
	if (focus != s_print.dialog && !IsChild(s_print.dialog, focus)) return false;
	if (!IsDialogMessageW(s_print.dialog, msg)) return false;
	if (msg->message == WM_KEYDOWN) iw_print_panel_show_focus();
	return true;
}

static bool iw_print_invoke(iw_view* view, uint32_t id)
{
	(void)view;
	return iw_print_command(id);
}

static bool iw_print_command_state(iw_view* view, uint32_t id, bool* enabled, bool* checked)
{
	(void)view;
	switch (id)
	{
	case ID_FILE_PRINT:
	case ID_FILE_PAGE_SETUP:
	case ID_FILE_PRINTING_SAVECONTACTSHEET:
	case ID_OK: return true;
	case ID_PP_BACK: *enabled = s_print.page > 1; return true;
	case ID_PP_FORWARD: *enabled = s_print.page < s_print.page_count; return true;
	case ID_FILE_PRINTING_PRINTONEIMAGEPERPAGE:
		*enabled = true;
		*checked = app.settings.print.one_per_page;
		return true;
	default: break;
	}
	return false;
}

static HWND iw_print_image_window(const iw_view* view)
{
	(void)view;
	return s_print.canvas;
}

static iw_status iw_print_selected_paths(iw_view* view, iw_arena* a, iw_wstring* out)
{
	(void)view;
	(void)a;
	*out = iw_wstring_make(L"", 0);
	return IW_OK;
}

static void iw_print_full_screen(iw_view* view, bool full_screen)
{
	(void)view;
	(void)full_screen;
}

static bool iw_print_thumbnail_mode(const iw_view* view)
{
	(void)view;
	return false;
}

static void iw_print_begin_fade(iw_view* view, int32_t steps)
{
	(void)view;
	(void)steps;
}

static bool iw_print_save_new_image(iw_view* view, const iw_image* image)
{
	(void)view;
	(void)image;
	return false;
}

static void iw_print_image_loaded(iw_view* view, iw_load_request* request)
{
	(void)view;
	(void)request;
}

static void iw_print_on_new_image(iw_view* view, bool scroll_to_centre)
{
	(void)view;
	(void)scroll_to_centre;
}

static void iw_print_after_copy(iw_view* view, bool move)
{
	(void)view;
	(void)move;
}

static void iw_print_options_changed(iw_view* view)
{
	(void)view;
	iw_print_refresh();
}

static void iw_print_thumbs_changed(iw_view* view)
{
	(void)view;
	if (s_print.canvas != NULL) iw_print_recount();
}

static void iw_print_open_focus(iw_view* view)
{
	(void)view;
}

/* The splitter's share of the width, which the preference keeps: loaded at start-up and saved at exit (LoadDefaultSettings and
   SaveDefaultSettings). */
static void iw_print_load_settings(iw_view* view)
{
	(void)view;
	s_print.split = iw_print_clamp(app.settings.print_splitter_pos, 0, IW_SPLITTER_MAX);
}

static void iw_print_save_settings(iw_view* view)
{
	(void)view;
	if (s_print.root != NULL)
	{
		RECT rc;
		const int32_t bar = iw_splitter_bar_size(true);
		int32_t width;
		int32_t left;

		GetClientRect(s_print.root, &rc);
		width = rc.right - rc.left;
		left = iw_splitter_bar_position(s_print.split, width, bar);
		app.settings.print_splitter_pos = iw_splitter_proportion(left, width, bar);
	}
	else
	{
		app.settings.print_splitter_pos = s_print.split;
	}
}

static void iw_print_thumbnail_size_changed(iw_view* view)
{
	(void)view;
	if (s_print.canvas != NULL) InvalidateRect(s_print.canvas, NULL, FALSE);
}

static const iw_view_ops s_print_ops = {
	.activate = iw_print_activate,
	.deactivate = iw_print_deactivate,
	.can_show_toolbar = iw_print_can_show_toolbar,
	.can_edit_images = iw_print_can_edit,
	.query_leave = iw_print_true,
	.escape = iw_print_false,
	.on_timer = iw_print_nothing,
	.pre_translate = iw_print_pre_translate,
	.invoke = iw_print_invoke,
	.command_state = iw_print_command_state,
	.on_options_changed = iw_print_options_changed,
	.on_new_image = iw_print_on_new_image,
	.image_window = iw_print_image_window,
	.after_copy = iw_print_after_copy,
	.selected_paths = iw_print_selected_paths,
	.load_settings = iw_print_load_settings,
	.save_settings = iw_print_save_settings,
	.full_screen_changed = iw_print_full_screen,
	.thumbnails_changed = iw_print_thumbs_changed,
	.thumbnail_size_changed = iw_print_thumbnail_size_changed,
	.start_searching = iw_print_nothing,
	.begin_fade = iw_print_begin_fade,
	.save_new_image = iw_print_save_new_image,
	.image_loaded = iw_print_image_loaded,
	.thumbnail_mode = iw_print_thumbnail_mode,
	.control_key = iw_print_nothing,
	.open_focus_item = iw_print_open_focus,
};

iw_status iw_print_attach(HWND frame)
{
	(void)frame;
	if (!s_print.attached)
	{
		if (!iw_print_register_classes()) return IW_FAILED;
		s_print.view.ops = &s_print_ops;
		s_print.page = 1;
		s_print.attached = true;
	}
	iw_ui_register_view(IW_VIEW_PRINT, &s_print.view);
	return IW_OK;
}
