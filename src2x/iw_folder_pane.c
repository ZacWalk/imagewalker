/* ImageWalker 2.0, 2.2 and 2.3 in C: the items pane (iw_folder_pane.h).

   The legacy CFolderCtrl (ViewFolderCtrl.h) with its window's keys and mouse (ViewFolderWindow.h), its drag source and drop
   target (ViewFolderDrop.h) and its tool tips (ViewToolTip.h). The cells are iw_folder_layouts.c's; the paint follows the
   legacy DrawFolder and DrawThumb (ViewFolderLayout.h). The pane's state is one static block. The layout's arrays live in
   the pane's arena, which is restored, not freed, for each rebuild; the paint and the tool tip text use a second arena that
   is restored at the start of each call. */

#include "iw_folder_pane.h"

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_dlg.h"
#include "iw_file.h"
#include "iw_codec.h"
#include "iw_frames.h"
#include "iw_image_pane.h"
#include "iw_nav.h"
#include "..\src10\iw_legacy_drag_badge.h"
#include "iw_settings.h"
#include "iw_shell.h"
#include "iw_status.h"
#include "iw_style.h"
#include "iw_ui.h"

#include "resource.h"

#include <commctrl.h>
#include <limits.h>
#include <objbase.h>
#include <shlobj.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <windows.h>
#include <windowsx.h>

/* The smallest thumbnail the slider offers, or the largest box when that is smaller (AppMainFrame.cpp:1571-1573). */
#define IW_FOLDER_PANE_SMALLEST 64
#define IW_FOLDER_PANE_ARENA_CHUNK (64u * 1024u)
#define IW_FOLDER_PANE_TIP_CHARS 2048u
#define IW_FOLDER_PANE_TEXT_CHARS 2048u
enum { PANE_DRAG_PX = 5, PANE_SCROLL_EDGE = 40, PANE_BAND_TIMER = 1 };
/* The hover zoom's animation: ScalarAnimation(0, 100, 20) (ViewFolderLayout.h). */
#define IW_FOLDER_PANE_ZOOM_STEP 20
#define IW_FOLDER_PANE_ZOOM_MAX 100
/* The small mode of a thumbnail: its smaller side under 40 pixels (ViewFolderLayout.h's bSmallMode). */
#define IW_FOLDER_PANE_SMALL_SIDE 40
#define IW_FOLDER_PANE_ICON_LARGE 32
#define IW_FOLDER_PANE_ICON_SMALL 16
/* The gutter's view strip: four buttons of the scroll bar's width, the last a drop-down (ViewFolderCtrl.h). */
#define IW_FOLDER_PANE_GUTTER_BUTTONS 4
/* The tool tip's delays, as ViewToolTip.h sets them, and its width. */
#define IW_FOLDER_PANE_TIP_INITIAL_MS 2000
#define IW_FOLDER_PANE_TIP_WIDTH 400
#define IW_FOLDER_PANE_WHEEL_LINES_DEFAULT 3

typedef struct iw_folder_pane_state
{
	HWND window;
	HWND tooltip;
	HWND scroll;   /* the gutter's scroll bar (2.0 and 2.2) */
	HWND view_bar; /* the gutter's view strip (2.0 and 2.2) */
	bool gutter;   /* the release has the gutter: 2.0 and 2.2 */
	bool framed;   /* the release's panes have client edges: 2.0 and 2.2 */
	bool registered;
	iw_folder_view view;
	bool film_strip;
	bool strip_resizing;
	iw_arena arena; /* the layout's arrays: restored to arena_mark for each rebuild */
	iw_arena_mark arena_mark;
	bool arena_ready;
	iw_arena text; /* the paint's and the tool tip's text: restored at the start of each call */
	iw_arena_mark text_mark;
	bool text_ready;
	iw_layout layout;
	bool layout_valid;
	POINT offset;      /* the scroll position in the layout's coordinates */
	SIZE client;       /* the cells' client size, without the gutter */
	int32_t hover;     /* the item under the pointer, or -1 */
	int32_t drag_over; /* the item a drag from outside is over, or -1 */
	int32_t zoom_pos;  /* the hover zoom, 0 to 100 (ScalarAnimation._grow) */
	int32_t zoom_step;
	bool tip_shown;
	bool tracking; /* TrackMouseEvent is asked for: the pointer may leave */
	iw_drag_session drag;
	struct
	{
		POINT client_start;
		POINT origin;
		POINT pointer;
		RECT band;
		int32_t target;
		int32_t last_hit;
		uint32_t mods;
		bool pending;
		bool marquee;
		bool was_selected;
		bool checkbox_click;
	} gesture;
	IDropTarget* drop;
	wchar_t tip[IW_FOLDER_PANE_TIP_CHARS];
	wchar_t created[256]; /* the name of the folder or image this pane made, selected when the listing shows it */
	bool has_created;
	HDC back_dc;
	HBITMAP back_bitmap;
	HGDIOBJ back_old;
	SIZE back_size;
} iw_folder_pane_state;

static iw_folder_pane_state pane = {.hover = -1, .drag_over = -1};

static void iw_folder_pane_selection_changed(bool focus_changed);
static void pane_end_press(bool cancel);
static void pane_band_update(POINT point);

/* ---- The view, the box and the film strip --------------------------------------------------------------------------------- */

HWND iw_folder_pane_window(void)
{
	return pane.window;
}

/* The mode a setting names: the three the user can pick, and matrix for anything else (CFolderCtrl::ValidateViewMode). */
static iw_folder_view iw_folder_pane_valid_view(int32_t view)
{
	switch (view)
	{
	case IW_FOLDER_VIEW_NORMAL:
	case IW_FOLDER_VIEW_DETAIL:
	case IW_FOLDER_VIEW_MATRIX: return (iw_folder_view)view;
	default: return IW_FOLDER_VIEW_MATRIX;
	}
}

static void iw_folder_pane_relayout(void)
{
	pane_end_press(true);
	pane.layout_valid = false;
	if (pane.window != NULL)
	{
		InvalidateRect(pane.window, NULL, FALSE);
	}
}

static bool thumb_tracking;

void iw_folder_pane_set_view(iw_folder_view view)
{
	pane.view = iw_folder_pane_valid_view((int32_t)view);
	pane.offset.x = 0;
	pane.offset.y = 0;
	iw_folder_pane_relayout();
}

iw_folder_view iw_folder_pane_view(void)
{
	return pane.view;
}

void iw_folder_pane_set_film_strip(bool film_strip)
{
	pane.film_strip = film_strip;
	pane.strip_resizing = false;
	pane.offset.x = 0;
	pane.offset.y = 0;
	iw_folder_pane_relayout();
}

void iw_folder_pane_set_strip_resizing(bool resizing)
{
	if (pane.strip_resizing == resizing) return;
	pane.strip_resizing = resizing;
	if (!resizing) iw_folder_pane_relayout();
}

bool iw_folder_pane_film_strip(void)
{
	return pane.film_strip;
}

/* GetThumbnailSize (AppMainFrame.cpp:1569-1577): the largest box scaled to the slider's size, at least one pixel a side. */
SIZE iw_folder_pane_thumbnail_box(void)
{
	const int32_t cx = app.settings.defaults.thumb_cx;
	const int32_t cy = app.settings.defaults.thumb_cy;
	int32_t largest = cx > cy ? cx : cy;
	largest = largest < 1 ? 1 : largest;
	const int32_t smallest = IW_FOLDER_PANE_SMALLEST < largest ? IW_FOLDER_PANE_SMALLEST : largest;

	int32_t size = app.settings.thumbnail_size;
	size = size < smallest ? smallest : (size > largest ? largest : size);

	SIZE box;
	box.cx = MulDiv(cx, iw_ui_px(size), largest);
	box.cy = MulDiv(cy, iw_ui_px(size), largest);
	box.cx = box.cx < 1 ? 1 : box.cx;
	box.cy = box.cy < 1 ? 1 : box.cy;
	return box;
}

/* FileSize::ToString: the size in kilobytes, or megabytes above one megabyte, with two decimals grouped as the user's locale
   groups them, and the unit. out is NUL-terminated; the length without the NUL is returned. */
size_t iw_folder_pane_size_text(uint64_t bytes, wchar_t* out, size_t capacity)
{
	const uint64_t mb = 1024u * 1024u;
	const uint64_t kb = 1024u;
	const wchar_t* unit = L" kb";
	uint64_t divisor = kb;
	if (bytes > mb)
	{
		divisor = mb;
		unit = L" mb";
	}

	wchar_t plain[64];
	swprintf(plain, sizeof plain / sizeof plain[0], L"%I64u.%02I64u", bytes / divisor,
	         ((bytes % divisor) * 100) / divisor);

	wchar_t grouped[128];
	const int n = GetNumberFormatW(LOCALE_USER_DEFAULT, 0, plain, NULL, grouped, 128);
	const wchar_t* number = n > 0 ? grouped : plain;

	if (capacity == 0)
	{
		return 0;
	}
	const size_t number_len = wcslen(number);
	const size_t unit_len = wcslen(unit);
	const size_t total = number_len + unit_len < capacity ? number_len + unit_len : capacity - 1;
	const size_t copy_number = number_len < total ? number_len : total;
	memcpy(out, number, copy_number * sizeof(wchar_t));
	if (copy_number < total)
	{
		memcpy(out + copy_number, unit, (total - copy_number) * sizeof(wchar_t));
	}
	out[total] = L'\0';
	return total;
}

/* ---- Text: the annotations, the detail columns and the tool tip -------------------------------------------------------------- */

/* The arena the paint and the tool tip use: restored at the start of each call, so no call allocates for the next. */
static iw_arena* pane_text_begin(void)
{
	if (!pane.text_ready)
	{
		iw_arena_init_growable(&pane.text, IW_FOLDER_PANE_ARENA_CHUNK);
		pane.text_mark = iw_arena_save(&pane.text);
		pane.text_ready = true;
	}
	iw_arena_restore(&pane.text, pane.text_mark);
	return &pane.text;
}

/* The name of a folder or image the pane made: the listing selects it when the shell's change shows it. */
static void pane_remember_created(const wchar_t* name)
{
	wcscpy_s(pane.created, sizeof pane.created / sizeof pane.created[0], name);
	pane.has_created = true;
}

/* A file time as the shell's local date or time, with the short or long date the setting asks for (FileTime::GetDateFormat and
   GetTimeFormat). Returns the text's length. */
static size_t pane_format_time(uint64_t file_time, bool date, bool short_dates, wchar_t* out, size_t capacity)
{
	FILETIME utc;
	SYSTEMTIME utc_st, st;
	utc.dwLowDateTime = (DWORD)(file_time & 0xffffffffu);
	utc.dwHighDateTime = (DWORD)(file_time >> 32);
	if (!FileTimeToSystemTime(&utc, &utc_st) || !SystemTimeToTzSpecificLocalTime(NULL, &utc_st, &st))
	{
		if (capacity > 0) out[0] = L'\0';
		return 0;
	}
	int n;
	if (date)
	{
		n = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, short_dates ? DATE_SHORTDATE : DATE_LONGDATE, &st, NULL, out,
		                    (int)capacity, NULL);
	}
	else
	{
		n = GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, NULL, out, (int)capacity);
	}
	if (n <= 0)
	{
		if (capacity > 0) out[0] = L'\0';
		return 0;
	}
	return (size_t)(n - 1);
}

/* The text of one property of an item, as FolderItem::GetFormatText gives it (ViewModelItems.cpp:789-900). Properties the
   program reads from a picture's metadata (title, object name, camera values, description) are empty here: the metadata
   readers are not called for an annotation. */
static iw_wstring pane_property_text(const iw_item* item, uint32_t property, iw_arena* a)
{
	wchar_t buffer[IW_FOLDER_PANE_TEXT_CHARS];
	size_t length = 0;
	const bool short_dates = app.settings.defaults.short_dates;
	switch (property)
	{
	case 0: /* ePropertyName */
		if (item->display_path.len > 0) return iw_arena_wstring(a, item->display_path);
		if (item->display_name.len > 0) return iw_arena_wstring(a, item->display_name);
		{
			wchar_t text[256];
			const int n = LoadStringW(app.ui.instance, IDS_UNKNOWNFILENAME, text, 256);
			return iw_arena_wstring(a, iw_wstring_make(text, n > 0 ? (size_t)n : 0));
		}
	case 1: /* ePropertyType: the shell's type name, which the listing does not hold */
	{
		wchar_t text[256];
		const int n = LoadStringW(app.ui.instance, IDS_UNKNOWNTYPE, text, 256);
		return iw_arena_wstring(a, iw_wstring_make(text, n > 0 ? (size_t)n : 0));
	}
	case 2: /* ePropertySize */
		length = iw_folder_pane_size_text(item->size, buffer, IW_FOLDER_PANE_TEXT_CHARS);
		return iw_arena_wstring(a, iw_wstring_make(buffer, length));
	case 3: /* ePropertyModifiedDate */
	case 6: /* ePropertyModifiedTime */
		length = pane_format_time(item->last_write_time, property == 3, short_dates, buffer, IW_FOLDER_PANE_TEXT_CHARS);
		return iw_arena_wstring(a, iw_wstring_make(buffer, length));
	case 4: /* ePropertyCreatedDate */
	case 7: /* ePropertyCreatedTime */
		length = pane_format_time(item->creation_time, property == 4, short_dates, buffer, IW_FOLDER_PANE_TEXT_CHARS);
		return iw_arena_wstring(a, iw_wstring_make(buffer, length));
	case 5: /* ePropertyPath */
		if (item->path.len > 0) return iw_arena_wstring(a, item->path);
		{
			wchar_t text[256];
			const int n = LoadStringW(app.ui.instance, IDS_UNKNOWNFILEPATH, text, 256);
			return iw_arena_wstring(a, iw_wstring_make(text, n > 0 ? (size_t)n : 0));
		}
	case 8: /* ePropertyWidth */
	case 9: /* ePropertyHeight */
	{
		const int32_t value = property == 8 ? item->width : item->height;
		length = (size_t)swprintf(buffer, IW_FOLDER_PANE_TEXT_CHARS, L"%d", (int)value);
		return iw_arena_wstring(a, iw_wstring_make(buffer, length));
	}
	case 10: /* ePropertyDepth */
		length = (size_t)swprintf(buffer, IW_FOLDER_PANE_TEXT_CHARS, L"%u", (unsigned)item->depth);
		return iw_arena_wstring(a, iw_wstring_make(buffer, length));
	case 17: /* ePropertyDateTaken: the picture's date, else the creation date */
	{
		const uint64_t taken = item->date_taken != 0 ? item->date_taken : item->creation_time;
		size_t d = pane_format_time(taken, true, short_dates, buffer, IW_FOLDER_PANE_TEXT_CHARS);
		if (d < IW_FOLDER_PANE_TEXT_CHARS - 2)
		{
			buffer[d++] = L' ';
			d += pane_format_time(taken, false, short_dates, buffer + d, IW_FOLDER_PANE_TEXT_CHARS - d);
		}
		return iw_arena_wstring(a, iw_wstring_make(buffer, d));
	}
	default: /* title, object name, camera values and description: from the metadata, not read here */
		return iw_wstring_make(L"", 0);
	}
}

/* The annotation text of an item: its values joined with CRLF, empties skipped (FolderItem::GetFormatText(CString&)). */
static bool pane_join_values(iw_arena* a, const iw_item* item, const iw_dword_list* list, iw_wstring* out)
{
	wchar_t joined[IW_FOLDER_PANE_TEXT_CHARS];
	size_t length = 0;
	for (size_t i = 0; i < list->count; ++i)
	{
		const iw_wstring value = pane_property_text(item, list->p[i], a);
		if (value.len == 0) continue;
		if (length > 0 && length + 2 < IW_FOLDER_PANE_TEXT_CHARS)
		{
			joined[length++] = L'\r';
			joined[length++] = L'\n';
		}
		const size_t room = IW_FOLDER_PANE_TEXT_CHARS - length - 1;
		const size_t take = value.len < room ? value.len : room;
		memcpy(joined + length, value.p, take * sizeof(wchar_t));
		length += take;
	}
	*out = iw_arena_wstring(a, iw_wstring_make(joined, length));
	return true;
}

bool iw_folder_pane_item_text(iw_arena* a, size_t item_index, iw_wstring* out)
{
	iw_item item;
	if (!iw_folder_item(&app.folder, item_index, &item))
	{
		*out = iw_wstring_make(L"", 0);
		return false;
	}
	return pane_join_values(a, &item, &app.settings.defaults.view_annotations, out);
}

/* The metadata title of a property, as App.cpp's BuildMetaDataTypes gives it (its table of Title strings). */
static iw_wstring pane_property_title(uint32_t property, iw_arena* a)
{
	wchar_t text[256];
	uint32_t id = 0;
	const wchar_t* literal = NULL;
	switch (property)
	{
	case 0: id = IDS_FILENAME; break;
	case 1: id = IDS_FILETYPE; break;
	case 2: id = IDS_FILESIZE; break;
	case 3: id = IDS_FILEMODIFIED; break;
	case 4: id = IDS_FILECREATED; break;
	case 5: id = IDS_FILEPATH; break;
	case 6: id = IDS_FILEMODIFIED_TIME; break;
	case 7: id = IDS_FILECREATED_TIME; break;
	case 8: id = IDS_WIDTH; break;
	case 9: id = IDS_HEIGHT; break;
	case 10: id = IDS_DEPTH; break;
	case 11: id = IDS_TITLE; break;
	case 12: literal = L"Aperture"; break;
	case 13: literal = L"Iso Speed"; break;
	case 14: literal = L"White Balance"; break;
	case 15: literal = L"Exposure Time"; break;
	case 16: literal = L"Focal Length"; break;
	case 17: literal = L"Date Taken"; break;
	case 18: literal = L"Description"; break;
	case 19: literal = L"Object Name"; break;
	default: literal = L""; break;
	}
	if (literal != NULL)
	{
		return iw_arena_wstring(a, iw_wstring_make(literal, wcslen(literal)));
	}
	const int n = LoadStringW(app.ui.instance, id, text, 256);
	return iw_arena_wstring(a, iw_wstring_make(text, n > 0 ? (size_t)n : 0));
}

/* GetToolTip (ViewModelItems.cpp:374-441): the picture's properties as "Title: value" lines, or the shell's info tip for a file
   that is not a picture. Empty values are skipped; the description is not titled. */
bool iw_folder_pane_tooltip_text(iw_arena* a, size_t item_index, iw_wstring* out)
{
	static const uint32_t tip_properties[] = {11, 19, 1, 17, 3, 2, 12, 13, 14, 15, 16, 18};
	iw_item item;
	*out = iw_wstring_make(L"", 0);
	if (!iw_folder_item(&app.folder, item_index, &item))
	{
		return false;
	}

	wchar_t joined[IW_FOLDER_PANE_TIP_CHARS];
	size_t length = 0;
	const bool picture = (item.flags & IW_ITEM_IMAGE) != 0;
	if (!picture)
	{
		/* The shell's IQueryInfo::GetInfoTip of the item, which the shell gives for a file that is not a picture. */
		IQueryInfo* info = NULL;
		LPCITEMIDLIST child = item.pidl;
		if (item.parent != NULL && child != NULL &&
		    SUCCEEDED(item.parent->lpVtbl->GetUIObjectOf(item.parent, pane.window, 1, &child, &IID_IQueryInfo, NULL,
		                                                 (void**)&info)) &&
		    info != NULL)
		{
			WCHAR* wsz = NULL;
			if (SUCCEEDED(info->lpVtbl->GetInfoTip(info, 0, &wsz)) && wsz != NULL)
			{
				const size_t n = wcslen(wsz);
				length = n < IW_FOLDER_PANE_TIP_CHARS - 1 ? n : IW_FOLDER_PANE_TIP_CHARS - 1;
				memcpy(joined, wsz, length * sizeof(wchar_t));
				CoTaskMemFree(wsz);
			}
			((IUnknown*)info)->lpVtbl->Release((IUnknown*)info);
		}
		*out = iw_arena_wstring(a, iw_wstring_make(joined, length));
		return true;
	}

	for (size_t i = 0; i < sizeof tip_properties / sizeof tip_properties[0]; ++i)
	{
		const uint32_t property = tip_properties[i];
		const iw_wstring value = (property == 11 && pane_property_text(&item, 11, a).len == 0)
		                             ? pane_property_text(&item, 0, a)
		                             : pane_property_text(&item, property, a);
		if (value.len == 0) continue;
		if (length > 0 && length + 2 < IW_FOLDER_PANE_TIP_CHARS)
		{
			joined[length++] = L'\r';
			joined[length++] = L'\n';
		}
		if (property != 18)
		{
			const iw_wstring title = pane_property_title(property, a);
			const size_t room = IW_FOLDER_PANE_TIP_CHARS - length - 3;
			const size_t take = title.len < room ? title.len : room;
			memcpy(joined + length, title.p, take * sizeof(wchar_t));
			length += take;
			if (length + 2 < IW_FOLDER_PANE_TIP_CHARS)
			{
				joined[length++] = L':';
				joined[length++] = L' ';
			}
		}
		const size_t room = IW_FOLDER_PANE_TIP_CHARS - length - 1;
		const size_t take = value.len < room ? value.len : room;
		memcpy(joined + length, value.p, take * sizeof(wchar_t));
		length += take;
	}
	*out = iw_arena_wstring(a, iw_wstring_make(joined, length));
	return true;
}

/* ---- Layout -------------------------------------------------------------------------------------------------------------------- */

static size_t pane_count(void)
{
	return iw_folder_count(&app.folder);
}

/* The gutter's width: the scroll bar's, in 2.0 and 2.2 windowed, and none in the film strip or in full screen. */
static int32_t pane_gutter_width(void)
{
	if (!pane.gutter || pane.film_strip || app.ui.full_screen) return 0;
	return iw_ui_metric(SM_CXVSCROLL);
}

static void pane_clamp_offset(void)
{
	const int32_t max_x = pane.layout.scroll_all.cx > pane.client.cx ? pane.layout.scroll_all.cx - pane.client.cx : 0;
	const int32_t max_y = pane.layout.scroll_all.cy > pane.client.cy ? pane.layout.scroll_all.cy - pane.client.cy : 0;
	if (pane.offset.x < 0) pane.offset.x = 0;
	if (pane.offset.y < 0) pane.offset.y = 0;
	if (pane.offset.x > max_x) pane.offset.x = max_x;
	if (pane.offset.y > max_y) pane.offset.y = max_y;
}

/* Places the gutter at the window's right: the scroll bar above, the view strip below it, four buttons tall. */
static void pane_place_gutter(void)
{
	if (pane.scroll == NULL || pane.view_bar == NULL) return;
	RECT rc;
	GetClientRect(pane.window, &rc);
	const int32_t width = pane_gutter_width();
	const int32_t strip = iw_ui_metric(SM_CXVSCROLL) * IW_FOLDER_PANE_GUTTER_BUTTONS;
	const int32_t height = rc.bottom - rc.top;
	const int32_t bar_height = height - strip > 0 ? height - strip : 0;
	const int32_t left = rc.right - rc.left - width;
	ShowWindow(pane.scroll, width > 0 ? SW_SHOW : SW_HIDE);
	ShowWindow(pane.view_bar, width > 0 ? SW_SHOW : SW_HIDE);
	if (width > 0)
	{
		SendMessageW(pane.view_bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(width, width));
		SetWindowPos(pane.scroll, NULL, left, 0, width, bar_height, SWP_NOZORDER | SWP_NOACTIVATE);
		SetWindowPos(pane.view_bar, NULL, left, bar_height, width, strip, SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

static void pane_update_bars(void)
{
	if (pane.scroll == NULL) return;
	SCROLLINFO info;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.fMask = SIF_ALL | SIF_DISABLENOSCROLL;
	info.nMin = 0;
	info.nMax = pane.layout.scroll_all.cy > 0 ? pane.layout.scroll_all.cy - 1 : 0;
	info.nPage = pane.client.cy > 0 ? (UINT)pane.client.cy : 1;
	info.nPos = pane.offset.y;
	SetScrollInfo(pane.scroll, SB_CTL, &info, TRUE);
}

/* Builds the layout when anything it depends on has changed: the folder's items, the view, the box, the window's size. */
static bool pane_layout_ensure(void)
{
	if (pane.layout_valid) return true;
	if (!pane.arena_ready)
	{
		iw_arena_init_growable(&pane.arena, IW_FOLDER_PANE_ARENA_CHUNK);
		pane.arena_mark = iw_arena_save(&pane.arena);
		pane.arena_ready = true;
	}
	iw_arena_restore(&pane.arena, pane.arena_mark);

	RECT rc;
	GetClientRect(pane.window, &rc);
	const int32_t width = rc.right - rc.left - pane_gutter_width();
	const size_t count = pane_count();

	iw_layout_input in;
	memset(&in, 0, sizeof in);
	in.view = pane.view;
	in.strip = pane.film_strip;
	in.box = iw_folder_pane_thumbnail_box();
	in.dpi = app.ui.dpi;
	in.annotations = (int32_t)app.settings.defaults.view_annotations.count;
	in.text_extent = app.text_extent;
	in.client.cx = width > 0 ? width : 0;
	in.client.cy = rc.bottom - rc.top > 0 ? rc.bottom - rc.top : 0;
	in.offset = pane.offset;
	in.origin_y = 0;
	in.count = count;
	if (in.strip)
	{
		const int32_t padding = 4 * iw_ui_px(IW_THUMB_PADDING);
		const int32_t text = in.annotations * in.text_extent;
		const int32_t height = in.client.cy - padding;
		if (height - text < iw_ui_px(16)) in.annotations = 0;
		int32_t picture_height = height - (in.annotations > 0 ? text : 0);
		if (picture_height < 1) picture_height = 1;
		int32_t picture_width = MulDiv(in.box.cx, picture_height, in.box.cy);
		if (picture_width > in.client.cx - padding)
		{
			picture_width = in.client.cx - padding;
			picture_height = MulDiv(in.box.cy, picture_width, in.box.cx);
		}
		in.box = (SIZE){picture_width > 0 ? picture_width : 1, picture_height > 0 ? picture_height : 1};
	}
	if (in.strip && count > 0)
	{
		uint8_t* picture = (uint8_t*)iw_arena_array(&pane.arena, count, sizeof(uint8_t), _Alignof(uint8_t));
		if (picture != NULL)
		{
			for (size_t i = 0; i < count; ++i)
			{
				picture[i] = (iw_folder_item_flags(&app.folder, i) & IW_ITEM_IMAGE) != 0 ? 1 : 0;
			}
			in.picture = picture;
		}
	}
	if (iw_layout_build(&pane.layout, &in, &pane.arena) != IW_OK)
	{
		memset(&pane.layout, 0, sizeof pane.layout);
		pane.layout.count = 0;
		pane.layout.columns = 1;
		pane.layout.rows = 1;
		pane.layout.cell = (SIZE){1, 1};
		return false;
	}
	pane.client = in.client;
	pane.offset = pane.layout.offset;
	pane_clamp_offset();
	pane.layout_valid = true;
	pane_update_bars();
	if (!thumb_tracking && !pane.strip_resizing && in.client.cx > 0 && in.client.cy > 0)
	{
		SIZE decode = pane.layout.picture;
		/* Matrix hover grows to the cached pixels. Retain its slider-sized source even in smaller cells. */
		if (!in.strip && in.view == IW_FOLDER_VIEW_MATRIX)
		{
			if (decode.cx < in.box.cx) decode.cx = in.box.cx;
			if (decode.cy < in.box.cy) decode.cy = in.box.cy;
		}
		iw_folder_set_thumbnail_box(&app.folder, decode.cx, decode.cy);
	}
	return true;
}

/* MakeItemVisible: scrolls the least that brings the item's rectangle into the client area. */
static void pane_make_visible(int32_t item)
{
	if (item < 0 || !pane_layout_ensure()) return;
	const RECT rc = iw_layout_item_rect(&pane.layout, (size_t)item, false, (SIZE){0, 0});
	POINT off = pane.offset;
	if (rc.top < off.y) off.y = rc.top;
	else if (rc.bottom > off.y + pane.client.cy) off.y = rc.bottom - pane.client.cy;
	if (rc.left < off.x) off.x = rc.left;
	else if (rc.right > off.x + pane.client.cx) off.x = rc.right - pane.client.cx;
	if (off.x != pane.offset.x || off.y != pane.offset.y)
	{
		pane.offset = off;
		pane_clamp_offset();
		pane_update_bars();
		InvalidateRect(pane.window, NULL, FALSE);
	}
}

/* The item under a point of the client area (ThumbFromPoint with the scroll offset added), or -1. */
static int32_t pane_item_at(int32_t x, int32_t y)
{
	if (!pane_layout_ensure()) return -1;
	return iw_layout_item_at(&pane.layout, x + pane.offset.x, y + pane.offset.y);
}

/* ---- Selection and focus -------------------------------------------------------------------------------------------------------- */

static void pane_select(int32_t item, uint32_t modifiers)
{
	if (item < 0) return;
	const bool focus_changed = iw_folder_select(&app.folder, item, modifiers);
	pane_make_visible(item);
	InvalidateRect(pane.window, NULL, FALSE);
	iw_folder_pane_selection_changed(focus_changed);
}

static uint32_t pane_key_flags(void)
{
	uint32_t flags = 0;
	if (GetAsyncKeyState(VK_CONTROL) < 0) flags |= MK_CONTROL;
	if (GetAsyncKeyState(VK_SHIFT) < 0) flags |= MK_SHIFT;
	return flags;
}

static int32_t pane_focus(void)
{
	return iw_folder_focus(&app.folder);
}

static void pane_key_select(int32_t item, uint32_t flags)
{
	if (item < 0 || (size_t)item >= pane_count()) return;
	if ((flags & (MK_CONTROL | MK_SHIFT)) == MK_CONTROL)
	{
		const bool changed = pane_focus() != item;
		iw_folder_set_focus(&app.folder, item);
		pane_make_visible(item);
		InvalidateRect(pane.window, NULL, FALSE);
		iw_folder_pane_selection_changed(changed);
	}
	else pane_select(item, flags & MK_SHIFT);
}

static void pane_step_page_single_row(int32_t direction)
{
	const int32_t cells = pane.client.cx / (pane.layout.cell.cx > 0 ? pane.layout.cell.cx : 1);
	const int32_t steps = cells > 1 ? cells : 1;
	int32_t item = pane_focus();
	for (int32_t i = 0; i < steps; ++i)
	{
		item = iw_layout_step(&pane.layout, item, direction);
	}
	pane_key_select(item, pane_key_flags());
}

static int32_t pane_columns(void)
{
	return pane.layout.columns > 0 ? pane.layout.columns : 1;
}

static int32_t pane_rows_visible(void)
{
	const int32_t cell_cy = pane.layout.cell.cy > 0 ? pane.layout.cell.cy : 1;
	const int32_t rows = pane.client.cy / cell_cy;
	return rows > 1 ? rows : 1;
}

/* Keys as the legacy's OnKeyDown took them (ViewFolderWindow.h:1150-1215). The VK codes come from WM_KEYDOWN. */
static void pane_key_down(uint32_t key)
{
	const uint32_t flags = pane_key_flags();
	const bool control = (flags & MK_CONTROL) != 0;
	const bool shift = (flags & MK_SHIFT) != 0;
	const size_t count = pane_count();
	if (key == VK_ESCAPE)
	{
		if (pane.gesture.pending || pane.gesture.marquee) pane_end_press(true);
		else if (!control && !shift)
		{
			iw_folder_select_none(&app.folder, false);
			InvalidateRect(pane.window, NULL, FALSE);
			iw_folder_pane_selection_changed(false);
		}
		return;
	}
	if (pane.gesture.pending || pane.gesture.marquee) return;
	if (!pane_layout_ensure()) return;

	switch (key)
	{
	case VK_RETURN:
		if (!control && !shift) iw_folder_pane_open_focus(true, true);
		return;

	case VK_SPACE:
		if (!shift)
		{
			const int32_t focus = pane_focus();
			if (focus >= 0) pane_select(focus, MK_CONTROL);
		}
		return;

	case VK_PRIOR: /* PageUp */
		if (pane.layout.strip || iw_layout_single_row(&pane.layout))
		{
			pane_step_page_single_row(-1);
			return;
		}
		{
			const int32_t focus = pane_focus();
			int32_t item = focus - pane_columns() * pane_rows_visible();
			if (item < 0) item = 0;
			pane_key_select(item, flags);
		}
		return;

	case VK_NEXT: /* PageDown */
		if (pane.layout.strip || iw_layout_single_row(&pane.layout))
		{
			pane_step_page_single_row(1);
			return;
		}
		{
			const int32_t focus = pane_focus();
			int32_t item = focus + pane_columns() * pane_rows_visible();
			if (count > 0 && item > (int32_t)count - 1) item = (int32_t)count - 1;
			pane_key_select(item, flags);
		}
		return;

	case VK_END: pane_key_select(iw_layout_nearest(&pane.layout, (int32_t)count - 1), flags); return;

	case VK_HOME: pane_key_select(iw_layout_nearest(&pane.layout, 0), flags); return;

	case VK_LEFT: pane_key_select(iw_layout_step(&pane.layout, pane_focus(), -1), flags); return;

	case VK_UP:
		if (iw_layout_single_row(&pane.layout))
		{
			pane_key_select(iw_layout_step(&pane.layout, pane_focus(), -1), flags);
			return;
		}
		pane_key_select(pane_focus() < 0 ? 0 : pane_focus() - pane_columns(), flags);
		return;

	case VK_RIGHT: pane_key_select(iw_layout_step(&pane.layout, pane_focus(), 1), flags); return;

	case VK_DOWN:
		if (iw_layout_single_row(&pane.layout))
		{
			pane_key_select(iw_layout_step(&pane.layout, pane_focus(), 1), flags);
			return;
		}
		{
			const int32_t focus = pane_focus();
			int32_t item = focus < 0 ? 0 : focus + pane_columns();
			const int32_t last = count > 0 ? (int32_t)count - 1 : 0;
			if (item > last && focus < last) item = last;
			pane_key_select(item, flags);
		}
		return;

	default: break;
	}

	/* A letter or digit selects the next item whose name starts with it, and wraps (the type-ahead of OnKeyDown). Control
	   characters are not typed: they are probably accelerators. */
	if (!control && ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z')))
	{
		const int32_t focus = pane_focus();
		const size_t first = focus == -1 ? 0 : (size_t)focus + 1;
		iw_arena* text = pane_text_begin();
		for (int pass = 0; pass < 2; ++pass)
		{
			const size_t from = pass == 0 ? first : 0;
			const size_t to = pass == 0 ? count : (first < count ? first : count);
			for (size_t i = from; i < to; ++i)
			{
				iw_item item;
				if (!iw_folder_item(&app.folder, i, &item)) continue;
				iw_wstring name = pane_property_text(&item, 0, text);
				if (name.len > 0 && (uint32_t)towupper(name.p[0]) == key)
				{
					pane_select((int32_t)i, 0);
					return;
				}
			}
		}
	}
}

void iw_folder_pane_key(uint32_t key)
{
	pane_key_down(key);
}

void iw_folder_pane_home(void)
{
	if (!pane_layout_ensure()) return;
	pane_select(iw_layout_nearest(&pane.layout, 0), pane_key_flags());
}

void iw_folder_pane_end(void)
{
	if (!pane_layout_ensure()) return;
	const size_t count = pane_count();
	if (count == 0) return;
	pane_select(iw_layout_nearest(&pane.layout, (int32_t)count - 1), pane_key_flags());
}

void iw_folder_pane_left(void)
{
	if (!pane_layout_ensure()) return;
	pane_select(iw_layout_step(&pane.layout, pane_focus(), -1), pane_key_flags());
}

void iw_folder_pane_right(void)
{
	if (!pane_layout_ensure()) return;
	pane_select(iw_layout_step(&pane.layout, pane_focus(), 1), pane_key_flags());
}

void iw_folder_pane_select(int32_t item, uint32_t modifiers)
{
	pane_select(item, modifiers);
}

/* ---- Opening ----------------------------------------------------------------------------------------------------------------------- */

/* OpenFocusItem (ViewFolderWindow.h:756-781): a picture that is not a link goes full screen when asked and the setting allows,
   anything else opens with its default verb. */
void iw_folder_pane_open_focus(bool can_full_screen, bool always_full_screen)
{
	const int32_t focus = pane_focus();
	if (focus < 0) return;
	const uint32_t flags = iw_folder_item_flags(&app.folder, (size_t)focus);
	iw_item item;
	if (!iw_folder_item(&app.folder, (size_t)focus, &item)) return;
	const bool link = (item.shell_attributes & SFGAO_LINK) != 0;
	const bool picture = (flags & IW_ITEM_IMAGE) != 0;
	if (can_full_screen && (always_full_screen || app.settings.defaults.double_click_shows_full_screen) && picture &&
	    !link)
	{
		iw_frame_set_full_screen(true);
		return;
	}
	/* A folder is browsed into; a file opens with its default verb (the legacy's OnFileDefault). */
	if ((item.shell_attributes & SFGAO_FOLDER) != 0)
	{
		if (item.path.len > 0) iw_frame_open_folder(item.path);
		return;
	}
	if (item.path.len > 0)
	{
		iw_arena* text = pane_text_begin();
		iw_shell_open(pane.window, text, item.path);
	}
}

/* ---- Hover, the zoom and the tool tip ---------------------------------------------------------------------------------------------- */

int32_t iw_folder_pane_hover_item(void)
{
	return pane.hover;
}

static void pane_invalidate_item(int32_t item)
{
	if (item < 0 || pane.window == NULL || !pane_layout_ensure()) return;
	if (pane.view == IW_FOLDER_VIEW_MATRIX && app.settings.defaults.zoom_thumbnails)
	{
		/* A hover preview covers neighbouring cells, including when the pointer leaves it. */
		InvalidateRect(pane.window, NULL, FALSE);
		return;
	}
	const RECT rc = iw_layout_item_rect(&pane.layout, (size_t)item, item == pane_focus(), (SIZE){0, 0});
	RECT screen = {rc.left - pane.offset.x, rc.top - pane.offset.y, rc.right - pane.offset.x,
	               rc.bottom - pane.offset.y};
	InvalidateRect(pane.window, &screen, FALSE);
}

static void pane_activate_tip(bool show)
{
	if (pane.tooltip == NULL || pane.tip_shown == show) return;
	pane.tip_shown = show;
	SendMessageW(pane.tooltip, TTM_ACTIVATE, show ? TRUE : FALSE, 0);
}

/* SetHoverItem: the item under the pointer changes. The tool tip is hidden and shown again for the new item, and the matrix's
   hover zoom starts over (HoverChanged). */
static void pane_set_hover(int32_t item)
{
	if (pane.hover == item) return;
	pane_invalidate_item(pane.hover);
	pane_activate_tip(false);
	pane.hover = item;
	if (pane.view == IW_FOLDER_VIEW_MATRIX && app.settings.defaults.zoom_thumbnails)
	{
		pane.zoom_pos = 0;
		pane.zoom_step = IW_FOLDER_PANE_ZOOM_STEP;
		if (pane.zoom_pos < IW_FOLDER_PANE_ZOOM_MAX)
		{
			pane.zoom_pos += pane.zoom_step;
			if (pane.zoom_pos >= IW_FOLDER_PANE_ZOOM_MAX)
			{
				pane.zoom_pos = IW_FOLDER_PANE_ZOOM_MAX;
				pane.zoom_step = 0;
			}
		}
	}
	if (item != -1)
	{
		pane_invalidate_item(item);
		pane_activate_tip(app.settings.defaults.tool_tips);
	}
}

void iw_folder_pane_on_timer(void)
{
	if (pane.window == NULL) return;
	if (pane.hover >= 0 && pane.zoom_step > 0 && pane.zoom_pos < IW_FOLDER_PANE_ZOOM_MAX)
	{
		pane.zoom_pos += pane.zoom_step;
		if (pane.zoom_pos >= IW_FOLDER_PANE_ZOOM_MAX)
		{
			pane.zoom_pos = IW_FOLDER_PANE_ZOOM_MAX;
			pane.zoom_step = 0;
		}
		pane_invalidate_item(pane.hover);
	}
	if (iw_folder_refresh_due(&app.folder))
	{
		iw_error error;
		memset(&error, 0, sizeof error);
		if (iw_folder_refresh(&app.folder, false, &error) == IW_OK)
		{
			iw_folder_pane_on_folder_refreshed();
			iw_frame_update_select_status();
		}
	}
}

/* ---- Paint ------------------------------------------------------------------------------------------------------------------------ */

/* The colour for an item's background, in the legacy's order: a drag over the item, a selection (focus or not), else window. */
typedef struct pane_item_colours
{
	COLORREF background;
	COLORREF text;
} pane_item_colours;

static COLORREF pane_swap_rb(COLORREF c)
{
	return ((c & 0xffu) << 16) | (c & 0xff00u) | ((c >> 16) & 0xffu);
}

static pane_item_colours pane_colours_for(bool drag_over, bool selected, bool focus)
{
	const iw_colours* colours = iw_style_colours();
	pane_item_colours c;
	if (drag_over)
	{
		c.background = iw_style_emphasize(pane_swap_rb(colours->highlight), 32);
		c.text = colours->highlight_text;
	}
	else if (selected)
	{
		c.background = focus ? colours->highlight : iw_style_average(colours->highlight, colours->window);
		c.text = colours->highlight_text;
	}
	else
	{
		c.background = colours->window;
		c.text = colours->window_text;
	}
	return c;
}

static RECT pane_checkbox(size_t index)
{
	const POINT at = iw_layout_point(&pane.layout, index);
	const LONG side = pane.layout.cell.cy >= 18 ? 14 : pane.layout.cell.cy - 4;
	return (RECT){at.x + 2, at.y + 2, at.x + 2 + side, at.y + 2 + side};
}

/* The text rectangle the annotations are drawn in: the cell less its padding, at its foot (DrawItemText). */
static RECT pane_text_rect(const RECT* cell, int32_t text_height, bool focus)
{
	RECT rc;
	rc.left = cell->left + pane.layout.padding;
	rc.top = cell->bottom - (text_height + pane.layout.padding);
	rc.right = cell->right - pane.layout.padding;
	rc.bottom = cell->bottom;
	if (focus) rc.bottom = rc.top + 10000;
	return rc;
}

/* DrawThumb (ViewFolderLayout.h): the cell's background, the picture or the icon, the annotations, then the markers. The cell is
   drawn at the item's position less the scroll offset. */
static void pane_draw_item(HDC dc, size_t index, bool focus, bool drag_over, bool show_checkboxes)
{
	iw_item item;
	if (!iw_folder_item(&app.folder, index, &item)) return;

	const bool selected = (item.flags & IW_ITEM_SELECTED) != 0;
	const bool picture = (item.flags & (IW_ITEM_IMAGE | IW_ITEM_IMAGE_ICON)) != 0;
	const bool folder = (item.shell_attributes & SFGAO_FOLDER) != 0;

	iw_arena* text = pane_text_begin();
	iw_wstring annotations = {L"", 0};
	iw_folder_pane_item_text(text, index, &annotations);

	SIZE text_size = {0, 0};
	if (focus && !pane.film_strip && annotations.len > 0)
	{
		const RECT measured = iw_style_measure(IW_FONT_STANDARD, IW_TEXT_SELECTED_THUMBNAIL, annotations,
		                                       (RECT){0, 0, iw_layout_text_width(&pane.layout), 0});
		text_size.cx = measured.right - measured.left;
		text_size.cy = measured.bottom - measured.top;
	}

	const POINT at = iw_layout_point(&pane.layout, index);
	const RECT logical_back = iw_layout_item_rect(&pane.layout, index, focus, text_size);
	const RECT back = {logical_back.left - pane.offset.x, logical_back.top - pane.offset.y,
	                   logical_back.right - pane.offset.x, logical_back.bottom - pane.offset.y};
	const RECT cell = {at.x - pane.offset.x, at.y - pane.offset.y, at.x - pane.offset.x + pane.layout.cell.cx,
	                   at.y - pane.offset.y + pane.layout.cell.cy};

	const pane_item_colours paint = pane_colours_for(drag_over, selected, focus);
	HBRUSH fill = CreateSolidBrush(paint.background);
	FillRect(dc, &back, fill);
	DeleteObject(fill);

	/* The picture: the thumbnail, centred in the picture box. A folder draws its icon as well as its picture, and a file
	   without a picture draws its icon (DrawThumbnail). */
	const POINT centre = {cell.left + pane.layout.centre.cx, cell.top + pane.layout.centre.cy};
	const bool zoomed = !pane.film_strip && pane.view == IW_FOLDER_VIEW_MATRIX && (int32_t)index == pane.hover &&
	                    pane.zoom_pos > 0 && app.settings.defaults.zoom_thumbnails;
	bool drawn = false;
	if (picture && item.thumb.width > 0 && item.thumb.height > 0)
	{
		iw_layout picture_layout = pane.layout;
		if (folder && !pane.film_strip && pane.view == IW_FOLDER_VIEW_MATRIX)
			picture_layout.view = IW_FOLDER_VIEW_NORMAL;
		SIZE source = {item.thumb.width, item.thumb.height};
		/* Show the new size immediately while the cache still holds thumbnails from the old box. */
		if (thumb_tracking && !pane.film_strip && pane.view == IW_FOLDER_VIEW_NORMAL && !folder && item.width > 0 &&
		    item.height > 0)
			source = (SIZE){item.width, item.height};
		RECT crop;
		RECT where = iw_layout_thumbnail_rect(&picture_layout, index, source, zoomed && !folder ? pane.zoom_pos : 0,
		                                      &crop);
		OffsetRect(&where, -pane.offset.x, -pane.offset.y);
		OffsetRect(&crop, -pane.offset.x, -pane.offset.y);
		if (zoomed && !folder)
		{
			const RECT screen = {1, 1, pane.client.cx - 1, pane.client.cy - 1};
			const RECT clamped = iw_frames_clamp_rect(crop, screen);
			OffsetRect(&where, clamped.left - crop.left, clamped.top - crop.top);
			crop = clamped;
		}
		const int saved = SaveDC(dc);
		if (saved != 0)
		{
			IntersectClipRect(dc, crop.left, crop.top, crop.right, crop.bottom);
			drawn = iw_folder_thumb_draw(&app.folder, index, dc, where);
			RestoreDC(dc, saved);
		}
		else
		{
			iw_log_last_error(&app.log, IW_WSTR("SaveDC (thumbnail crop)"));
		}
	}
	if (!drawn || folder)
	{
		const int32_t compact_edge = iw_ui_px(IW_FOLDER_PANE_SMALL_SIDE);
		const bool compact = pane.layout.cell.cx < compact_edge || pane.layout.cell.cy < compact_edge;
		const int32_t icon = iw_ui_px(compact ? IW_FOLDER_PANE_ICON_SMALL : IW_FOLDER_PANE_ICON_LARGE);
		const int32_t x = centre.x - icon / 2;
		const int32_t y = centre.y - icon / 2;
		if (item.image_index >= 0)
		{
			HIMAGELIST list = iw_shell_image_list(!compact);
			if (list != NULL)
			{
				IMAGELISTDRAWPARAMS image = {.cbSize = sizeof image,
				                             .himl = list,
				                             .i = item.image_index,
				                             .hdcDst = dc,
				                             .x = x,
				                             .y = y,
				                             .cx = icon,
				                             .cy = icon,
				                             .rgbBk = CLR_NONE,
				                             .rgbFg = CLR_NONE,
				                             .fStyle = ILD_SCALE};
				ImageList_DrawIndirect(&image);
			}
		}
		else
		{
			DrawIconEx(dc, x, y, iw_style_icon(folder ? IW_ICON_FOLDER : IW_ICON_DEFAULT_FILE), icon, icon, 0, NULL,
			           DI_NORMAL);
		}
	}

	/* The annotations, in the cell's foot (DrawItemText). */
	if (annotations.len > 0 && (pane.film_strip ? pane.layout.text_height > 0 : pane.view != IW_FOLDER_VIEW_MATRIX))
	{
		RECT text_rc = pane_text_rect(&cell, pane.layout.text_height, focus && !pane.film_strip);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, paint.text);
		HGDIOBJ previous = SelectObject(dc, iw_style_font(IW_FONT_STANDARD));
		const iw_text_style style = focus ? IW_TEXT_SELECTED_THUMBNAIL : IW_TEXT_THUMBNAIL;
		DrawTextW(dc, annotations.p, (int)annotations.len, &text_rc, iw_style_text_flags(style));
		SelectObject(dc, previous);
	}
	else if (pane.view == IW_FOLDER_VIEW_MATRIX && !picture &&
	         pane.layout.cell.cx >= iw_ui_px(IW_FOLDER_PANE_SMALL_SIDE) &&
	         pane.layout.cell.cy >= iw_ui_px(IW_FOLDER_PANE_SMALL_SIDE))
	{
		RECT text_rc = cell;
		HGDIOBJ previous = SelectObject(dc, iw_style_font(IW_FONT_STANDARD));
		const UINT flags = iw_style_text_flags(IW_TEXT_THUMBNAIL);
		DrawTextW(dc, item.name.p, (int)item.name.len, &text_rc, flags | DT_CALCRECT);
		OffsetRect(&text_rc, (cell.right - cell.left - (text_rc.right - text_rc.left)) / 2,
		           cell.bottom - text_rc.bottom);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, paint.text);
		DrawTextW(dc, item.name.p, (int)item.name.len, &text_rc, flags);
		SelectObject(dc, previous);
	}
	if (focus && GetFocus() == pane.window) DrawFocusRect(dc, &back);
	if (show_checkboxes)
	{
		RECT box = pane_checkbox(index);
		OffsetRect(&box, -pane.offset.x, -pane.offset.y);
		DrawFrameControl(dc, &box, DFC_BUTTON, DFCS_BUTTONCHECK | (selected ? DFCS_CHECKED : 0));
	}
}

static void pane_paint_band(HDC dc)
{
	if (!pane.gesture.marquee) return;
	RECT r = pane.gesture.band;
	OffsetRect(&r, -pane.offset.x, -pane.offset.y);
	const HDC colour = CreateCompatibleDC(dc);
	if (colour != NULL)
	{
		const HBITMAP pixel = CreateCompatibleBitmap(dc, 1, 1);
		if (pixel != NULL)
		{
			const HGDIOBJ old = SelectObject(colour, pixel);
			const RECT one = {0, 0, 1, 1};
			FillRect(colour, &one, GetSysColorBrush(COLOR_HIGHLIGHT));
			AlphaBlend(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, colour, 0, 0, 1, 1,
			           (BLENDFUNCTION){AC_SRC_OVER, 0, 64, 0});
			SelectObject(colour, old);
			DeleteObject(pixel);
		}
		DeleteDC(colour);
	}
	FrameRect(dc, &r, GetSysColorBrush(COLOR_HIGHLIGHT));
}

/* The paint: the window's background, then each visible item in the legacy's order (the others, the focus item, the hover
   item last), or the empty folder's text. */
static void pane_paint_cells(HDC dc, const RECT* client)
{
	const iw_colours* colours = iw_style_colours();
	HBRUSH background = CreateSolidBrush(colours->window);
	FillRect(dc, client, background);
	DeleteObject(background);

	const size_t count = pane_count();
	if (count == 0)
	{
		RECT rc = *client;
		wchar_t text[256];
		const bool searching = iw_folder_is_search_mode(&app.folder);
		const int n = LoadStringW(app.ui.instance, searching ? IDS_NO_MATCH : IDS_EMPTYFOLDER, text, 256);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, colours->window_text);
		HGDIOBJ previous = SelectObject(dc, iw_style_font(IW_FONT_STANDARD));
		DrawTextW(dc, text, n > 0 ? n : 0, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		SelectObject(dc, previous);
		pane_paint_band(dc);
		return;
	}

	if (!pane_layout_ensure()) return;

	const int32_t focus = pane_focus();
	const bool show_checkboxes = iw_folder_has_multiple_selection(&app.folder);
	RECT logical = {pane.offset.x, pane.offset.y, pane.offset.x + (client->right - client->left),
	                pane.offset.y + (client->bottom - client->top)};
	int32_t first = iw_layout_closest(&pane.layout, logical.left, logical.top);
	int32_t last = iw_layout_closest(&pane.layout, logical.right, logical.bottom);
	if (first < 0) first = 0;
	if (last < first) last = first;
	if ((size_t)last >= count) last = (int32_t)count - 1;
	iw_folder_set_visible_thumbs(&app.folder, (size_t)first, (size_t)last + 1);

	for (int32_t i = first; i <= last; ++i)
	{
		if (i != focus && i != pane.hover)
		{
			pane_draw_item(dc, (size_t)i, false, i == pane.drag_over, show_checkboxes);
		}
	}
	if (focus >= first && focus <= last && focus >= 0)
	{
		pane_draw_item(dc, (size_t)focus, true, focus == pane.drag_over, show_checkboxes);
	}
	if (pane.hover >= first && pane.hover <= last && pane.hover >= 0)
	{
		pane_draw_item(dc, (size_t)pane.hover, pane.hover == focus, pane.hover == pane.drag_over, show_checkboxes);
	}
	pane_paint_band(dc);
}

/* The back buffer: one bitmap, made again only when the window grows (the paint's clip is the whole client area). */
static HDC pane_back_dc(HDC window_dc, int32_t cx, int32_t cy)
{
	if (pane.back_dc == NULL)
	{
		pane.back_dc = CreateCompatibleDC(window_dc);
		if (pane.back_dc == NULL) return NULL;
	}
	if (pane.back_bitmap == NULL || pane.back_size.cx < cx || pane.back_size.cy < cy)
	{
		if (pane.back_bitmap != NULL)
		{
			SelectObject(pane.back_dc, pane.back_old);
			DeleteObject(pane.back_bitmap);
		}
		pane.back_bitmap = CreateCompatibleBitmap(window_dc, cx > 0 ? cx : 1, cy > 0 ? cy : 1);
		if (pane.back_bitmap == NULL) return NULL;
		pane.back_old = SelectObject(pane.back_dc, pane.back_bitmap);
		pane.back_size.cx = cx > 0 ? cx : 1;
		pane.back_size.cy = cy > 0 ? cy : 1;
	}
	return pane.back_dc;
}

static void pane_paint(HWND window, HDC paint_dc)
{
	RECT client;
	GetClientRect(window, &client);
	const int32_t cx = client.right - client.left;
	const int32_t cy = client.bottom - client.top;
	const int32_t cells_cx = cx - pane_gutter_width();
	(void)cells_cx;
	HDC back = pane_back_dc(paint_dc, cx, cy);
	if (back == NULL)
	{
		pane_paint_cells(paint_dc, &client);
		return;
	}
	RECT cells = {0, 0, cx - pane_gutter_width(), cy};
	pane_paint_cells(back, &cells);
	BitBlt(paint_dc, 0, 0, cells.right, cy, back, 0, 0, SRCCOPY);
	if (cells.right < cx)
	{
		RECT rest = {cells.right, 0, cx, cy};
		const iw_colours* colours = iw_style_colours();
		HBRUSH face = CreateSolidBrush(colours->face);
		FillRect(paint_dc, &rest, face);
		DeleteObject(face);
	}
}

/* ---- Scrolling -------------------------------------------------------------------------------------------------------------------- */

static void pane_scroll_by(int32_t dx, int32_t dy)
{
	if (!pane_layout_ensure()) return;
	POINT off = {pane.offset.x + dx, pane.offset.y + dy};
	if (off.x == pane.offset.x && off.y == pane.offset.y) return;
	pane.offset = off;
	pane_clamp_offset();
	pane_update_bars();
	InvalidateRect(pane.window, NULL, FALSE);
}

static void pane_scroll_bar(WPARAM code)
{
	const int32_t line = pane.layout.scroll_line.cy > 0 ? pane.layout.scroll_line.cy : 1;
	const int32_t page = pane.layout.scroll_page.cy > 0 ? pane.layout.scroll_page.cy : 1;
	switch (LOWORD(code))
	{
	case SB_LINEUP: pane_scroll_by(0, -line); break;
	case SB_LINEDOWN: pane_scroll_by(0, line); break;
	case SB_PAGEUP: pane_scroll_by(0, -page); break;
	case SB_PAGEDOWN: pane_scroll_by(0, page); break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION:
	{
		SCROLLINFO info;
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.fMask = SIF_TRACKPOS;
		GetScrollInfo(pane.scroll, SB_CTL, &info);
		pane_scroll_by(0, info.nTrackPos - pane.offset.y);
	}
	break;
	default: break;
	}
}

/* ---- Drag and drop ------------------------------------------------------------------------------------------------------------------ */

/* The shell's data object for the selection: the items of one shell folder, as the legacy's GetSelectedUIObjectOf. */
static HRESULT pane_selection_object(IDataObject** out, bool complete)
{
	*out = NULL;
	const size_t count = pane_count();
	if (count == 0 || !iw_folder_has_selection(&app.folder)) return E_FAIL;
	iw_arena* text = pane_text_begin();
	LPCITEMIDLIST* children = (LPCITEMIDLIST*)iw_arena_array(text, count, sizeof(LPCITEMIDLIST),
	                                                         _Alignof(LPCITEMIDLIST));
	if (children == NULL) return E_OUTOFMEMORY;
	IShellFolder* parent = NULL;
	size_t n = 0;
	size_t selected = 0;
	bool all_filesystem = true;
	for (size_t i = 0; i < count; ++i)
	{
		iw_item item;
		if (!iw_folder_item(&app.folder, i, &item)) continue;
		if ((item.flags & IW_ITEM_SELECTED) == 0) continue;
		++selected;
		all_filesystem = all_filesystem && (item.shell_attributes & SFGAO_FILESYSTEM) != 0;
		if (item.parent == NULL || item.pidl == NULL) continue;
		if (parent == NULL) parent = item.parent;
		if (item.parent != parent) continue;
		children[n++] = item.pidl;
	}
	if (complete && n != selected) return all_filesystem ? HRESULT_FROM_WIN32(ERROR_NOT_SAME_DEVICE) : E_FAIL;
	if (parent == NULL || n == 0) return E_FAIL;
	return parent->lpVtbl->GetUIObjectOf(parent, pane.window, (UINT)n, children, &IID_IDataObject, NULL, (void**)out);
}

static HRESULT pane_selection_paths_object(IDataObject** out)
{
	iw_wstring list = {0};
	if (iw_folder_selected_paths(&app.folder, pane_text_begin(), &list) != IW_OK) return E_OUTOFMEMORY;
	return iw_drop_paths_object(list, out);
}

static void pane_left_button_down(int32_t x, int32_t y, uint32_t keys)
{
	pane_end_press(true);
	SetFocus(pane.window);
	const int32_t item = pane_item_at(x, y);
	const POINT at = {x + pane.offset.x, y + pane.offset.y};
	pane.gesture.checkbox_click = false;
	if (item >= 0 && iw_folder_has_multiple_selection(&app.folder))
	{
		const RECT box = pane_checkbox((size_t)item);
		if (PtInRect(&box, at))
		{
			pane.gesture.checkbox_click = true;
			pane_select(item, MK_CONTROL);
			return;
		}
	}
	pane.gesture.client_start = (POINT){x, y};
	pane.gesture.origin = at;
	pane.gesture.pointer = (POINT){x, y};
	pane.gesture.target = item;
	pane.gesture.mods = keys & (MK_CONTROL | MK_SHIFT);
	pane.gesture.was_selected = item >= 0 && (iw_folder_item_flags(&app.folder, (size_t)item) & IW_ITEM_SELECTED) != 0;
	pane.gesture.pending = true;
	SetCapture(pane.window);
}

static bool pane_band_hit(void* ctx, size_t index)
{
	const iw_layout* layout = ctx;
	if (index >= layout->count) return false;
	const RECT item = iw_layout_item_rect(layout, index, false, (SIZE){0, 0});
	RECT hit;
	return IntersectRect(&hit, &pane.gesture.band, &item) != 0;
}

static void pane_band_update(POINT point)
{
	if (!pane_layout_ensure()) return;
	const POINT a = pane.gesture.origin;
	const POINT b = {point.x + pane.offset.x, point.y + pane.offset.y};
	pane.gesture.band = (RECT){a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y,
	                           (a.x > b.x ? a.x : b.x) + 1, (a.y > b.y ? a.y : b.y) + 1};
	pane.gesture.pointer = point;
	pane.gesture.last_hit = iw_folder_band_update(&app.folder, pane.gesture.mods, pane_band_hit, &pane.layout);
	InvalidateRect(pane.window, NULL, FALSE);
}

static void pane_end_press(bool cancel)
{
	const bool marquee = pane.gesture.marquee;
	if (!pane.gesture.pending && !marquee) return;
	pane.gesture.pending = pane.gesture.marquee = false;
	bool focus_changed = false;
	if (marquee)
	{
		KillTimer(pane.window, PANE_BAND_TIMER);
		focus_changed = iw_folder_band_end(&app.folder, pane.gesture.last_hit, cancel);
		InvalidateRect(pane.window, NULL, FALSE);
	}
	if (GetCapture() == pane.window) ReleaseCapture();
	if (marquee && !cancel) iw_folder_pane_selection_changed(focus_changed);
}

static void pane_left_button_up(POINT point)
{
	if (pane.gesture.marquee)
	{
		pane_band_update(point);
		pane_end_press(false);
	}
	else if (pane.gesture.pending)
	{
		const int32_t item = pane.gesture.target;
		const uint32_t mods = pane.gesture.mods;
		pane_end_press(false);
		if (item >= 0) pane_select(item, mods);
	}
}

static void pane_drag_selection(int32_t target)
{
	pane.drag.started = true;
	pane.drag.button_drop = MK_LBUTTON;
	pane.drag.button_cancel = MK_RBUTTON;
	pane.drag.over_item = -1;
	IDataObject* shell = NULL;
	HRESULT hr = pane_selection_object(&shell, true);
	if (hr == HRESULT_FROM_WIN32(ERROR_NOT_SAME_DEVICE)) hr = pane_selection_paths_object(&shell);
	if (SUCCEEDED(hr) && shell != NULL)
	{
		IDataObject* data = NULL;
		if (iw_dataobject_create(shell, &data) == IW_OK && data != NULL)
		{
			const size_t count = iw_folder_selected_count(&app.folder);
			wchar_t label[260] = {0};
			iw_item item;
			if (count == 1 && target >= 0 && iw_folder_item(&app.folder, (size_t)target, &item) &&
			    item.display_name.len > 0)
			{
				const size_t cap = sizeof label / sizeof label[0] - 1;
				const size_t len = item.display_name.len <= cap ? item.display_name.len : cap;
				wmemcpy(label, item.display_name.p, len);
			}
			pane.drag.badge = iw_legacy_drag_badge(pane.window, label, count);
			DWORD effect = DROPEFFECT_NONE;
			hr = iw_drag_run(&pane.drag, data, &effect);
			if (pane.drag.badge != NULL)
			{
				DestroyWindow(pane.drag.badge);
				pane.drag.badge = NULL;
			}
			data->lpVtbl->Release(data);
		}
		else hr = E_OUTOFMEMORY;
		shell->lpVtbl->Release(shell);
	}
	pane.drag.started = false;
	if (FAILED(hr)) iw_log_warn(&app.log, IW_WSTR("Could not drag the selection"));
}

static bool pane_pointer_move(POINT point)
{
	if (pane.gesture.pending)
	{
		const LONG dx = point.x - pane.gesture.client_start.x;
		const LONG dy = point.y - pane.gesture.client_start.y;
		if ((int64_t)dx * dx + (int64_t)dy * dy < PANE_DRAG_PX * PANE_DRAG_PX) return true;
		if (pane.gesture.was_selected && pane.gesture.mods == 0)
		{
			const int32_t target = pane.gesture.target;
			pane_end_press(false);
			pane_drag_selection(target);
			return true;
		}
		pane.gesture.pending = false;
		pane.gesture.marquee = true;
		iw_folder_band_begin(&app.folder);
		if (SetTimer(pane.window, PANE_BAND_TIMER, 16, NULL) == 0)
			iw_log_last_error(&app.log, IW_WSTR("SetTimer (selection band)"));
	}
	if (!pane.gesture.marquee) return false;
	SetCursor(LoadCursorW(NULL, IDC_CROSS));
	pane_band_update(point);
	return true;
}

static int32_t pane_edge_step(int32_t point, int32_t extent)
{
	const int32_t edge = extent / 2 < PANE_SCROLL_EDGE ? extent / 2 : PANE_SCROLL_EDGE;
	const int32_t end = extent - edge;
	const int32_t by = point < edge ? point - edge : point > end ? point - end : 0;
	const int32_t step = by / 4;
	return step < -16 ? -16 : step > 16 ? 16 : step;
}

static void pane_invalidate_all(void)
{
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

/* The shell drop host of the items pane: the item under a screen point, the shell's target for it, and the selection moves for
   the window's own drop (ViewFolderDrop.h, with WP3's rules). */
static int32_t pane_host_item_at(void* ctx, POINTL at)
{
	(void)ctx;
	POINT p = {at.x, at.y};
	ScreenToClient(pane.window, &p);
	return pane_item_at(p.x, p.y);
}

static bool pane_host_no_drop(void* ctx, int32_t item)
{
	(void)ctx;
	return item < 0 ? false : iw_folder_item_refuses_drop(&app.folder, (size_t)item);
}

static bool pane_host_selected(void* ctx, int32_t item)
{
	(void)ctx;
	return item >= 0 && (iw_folder_item_flags(&app.folder, (size_t)item) & IW_ITEM_SELECTED) != 0;
}

static HRESULT pane_host_shell_target(void* ctx, int32_t item, IDropTarget** out)
{
	(void)ctx;
	*out = NULL;
	if (app.folder.shell == NULL) return E_FAIL;
	if (item < 0)
	{
		return app.folder.shell->lpVtbl->CreateViewObject(app.folder.shell, pane.window, &IID_IDropTarget, (void**)out);
	}
	iw_item picked;
	if (!iw_folder_item(&app.folder, (size_t)item, &picked) || picked.parent == NULL || picked.pidl == NULL)
	{
		return E_FAIL;
	}
	LPCITEMIDLIST child = picked.pidl;
	return picked.parent->lpVtbl->GetUIObjectOf(picked.parent, pane.window, 1, &child, &IID_IDropTarget, NULL,
	                                            (void**)out);
}

static void pane_host_over_changed(void* ctx, int32_t from, int32_t to)
{
	(void)ctx;
	(void)from;
	pane.drag_over = to;
	pane_invalidate_all();
}

/* DragSelection (ViewFolderDrop.h's internal drop): the selection moves to the item the drop is over, as WP6's
   iw_folder_drag_selection gives it. The legacy's defect at the end of the list (the selection is dropped when the insert
   position equals the count) is kept: the drop calls it as the legacy does, and the report records it. */
static void pane_host_move_selection(void* ctx, int32_t item)
{
	(void)ctx;
	iw_folder_drag_selection(&app.folder, item);
	pane_invalidate_all();
	iw_folder_pane_selection_changed(false);
}

static void pane_host_repaint(void* ctx)
{
	(void)ctx;
	pane_invalidate_all();
}

static const iw_shell_drop_host pane_drop_host = {
	.ctx = NULL,
	.item_at = pane_host_item_at,
	.no_drop = pane_host_no_drop,
	.selected = pane_host_selected,
	.shell_target = pane_host_shell_target,
	.over_changed = pane_host_over_changed,
	.move_selection = pane_host_move_selection,
	.repaint = pane_host_repaint,
};

/* ---- Tool tips ------------------------------------------------------------------------------------------------------------------ */

static void pane_tooltip_create(void)
{
	pane.tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
	                               CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, pane.window, NULL,
	                               app.ui.instance, NULL);
	if (pane.tooltip == NULL) return;
	SendMessageW(pane.tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, MAKELPARAM(IW_FOLDER_PANE_TIP_INITIAL_MS, 0));
	SendMessageW(pane.tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, MAKELPARAM(SHRT_MAX, 0));
	SendMessageW(pane.tooltip, TTM_SETDELAYTIME, TTDT_RESHOW, MAKELPARAM(0, 0));
	SendMessageW(pane.tooltip, TTM_SETMAXTIPWIDTH, 0, iw_ui_px(IW_FOLDER_PANE_TIP_WIDTH));
	TTTOOLINFOW info;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.uFlags = TTF_IDISHWND;
	info.hwnd = pane.window;
	info.uId = (UINT_PTR)pane.window;
	info.lpszText = LPSTR_TEXTCALLBACK;
	SendMessageW(pane.tooltip, TTM_ADDTOOLW, 0, (LPARAM)&info);
}

/* TTN_GETDISPINFO: the text of the item under the pointer, built into the pane's buffer until the next request. */
static void pane_tooltip_text(NMTTDISPINFOW* info)
{
	iw_arena* text = pane_text_begin();
	iw_wstring tip = {L"", 0};
	if (pane.hover >= 0 && app.settings.defaults.tool_tips)
	{
		iw_folder_pane_tooltip_text(text, (size_t)pane.hover, &tip);
	}
	const size_t n = tip.len < IW_FOLDER_PANE_TIP_CHARS - 1 ? tip.len : IW_FOLDER_PANE_TIP_CHARS - 1;
	if (n > 0) memcpy(pane.tip, tip.p, n * sizeof(wchar_t));
	pane.tip[n] = L'\0';
	info->lpszText = pane.tip;
}

/* ---- The window ------------------------------------------------------------------------------------------------------------------ */

static void pane_create_gutter(void)
{
	pane.scroll = CreateWindowExW(0, L"SCROLLBAR", NULL, WS_CHILD | WS_VISIBLE | SBS_VERT, 0, 0, 0, 0, pane.window,
	                              (HMENU)(INT_PTR)IW_FOLDER_ID_SCROLL, app.ui.instance, NULL);
	pane.view_bar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
	                                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | CCS_VERT | CCS_RIGHT | CCS_NOMOVEX |
	                                    CCS_NOMOVEY | CCS_NODIVIDER | CCS_NORESIZE | CCS_NOPARENTALIGN |
	                                    TBSTYLE_WRAPABLE | TBSTYLE_TOOLTIPS,
	                                0, 0, 0, 0, pane.window, (HMENU)(INT_PTR)IW_FOLDER_ID_VIEWBAR, app.ui.instance,
	                                NULL);
	if (pane.view_bar == NULL) return;
	SendMessageW(pane.view_bar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	const int32_t cx = iw_ui_metric(SM_CXVSCROLL);
	if (!iw_dpi_toolbar_glyphs(pane.view_bar, app.ui.instance, IDB_FOLDER_VIEW_BUTTONS, 8, app.ui.dpi))
		iw_log_warn(&app.log, IW_WSTR("Could not size the folder view glyphs"));
	TBBUTTON buttons[IW_FOLDER_PANE_GUTTER_BUTTONS];
	const UINT ids[IW_FOLDER_PANE_GUTTER_BUTTONS] = {ID_THUMBNAILS_MATRIX, ID_THUMBNAILS_THUMBNAIL,
	                                                 ID_THUMBNAILS_DETAIL, ID_VIEW_ARRANGEICONS};
	for (int i = 0; i < IW_FOLDER_PANE_GUTTER_BUTTONS; ++i)
	{
		memset(&buttons[i], 0, sizeof buttons[i]);
		buttons[i].iBitmap = i;
		buttons[i].idCommand = ids[i];
		buttons[i].fsState = TBSTATE_ENABLED;
		buttons[i].fsStyle = i == IW_FOLDER_PANE_GUTTER_BUTTONS - 1 ? BTNS_DROPDOWN : BTNS_BUTTON;
		buttons[i].iString = -1;
	}
	SendMessageW(pane.view_bar, TB_ADDBUTTONSW, IW_FOLDER_PANE_GUTTER_BUTTONS, (LPARAM)buttons);
	SendMessageW(pane.view_bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(cx, cx));
}

static LRESULT pane_create(HWND window)
{
	pane.window = window;
	pane.gutter = app.rel != NULL && app.rel->image_controls == IW_IMAGE_CONTROLS_GUTTER;
	pane.framed = app.rel != NULL && app.rel->pane_style == IW_PANE_STYLE_FRAMED;
	pane.hover = -1;
	pane.drag_over = -1;
	memset(&pane.drag, 0, sizeof pane.drag);
	pane.drag.over_item = -1;
	pane.drag.button_cancel = MK_RBUTTON;
	pane.drag.button_drop = MK_LBUTTON;
	if (pane.gutter) pane_create_gutter();
	pane_tooltip_create();
	if (iw_drop_target_shell(&pane_drop_host, &pane.drag, false, &pane.drop) == IW_OK && pane.drop != NULL)
	{
		if (!iw_drop_register(window, pane.drop, true))
		{
			pane.drop = NULL;
		}
	}
	pane.layout_valid = false;
	return 0;
}

static LRESULT CALLBACK iw_folder_pane_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE: return pane_create(window);

	case WM_DESTROY:
		pane_end_press(true);
		if (pane.drop != NULL)
		{
			iw_drop_revoke(window, pane.drop, true);
			pane.drop = NULL;
		}
		if (pane.back_bitmap != NULL)
		{
			SelectObject(pane.back_dc, pane.back_old);
			DeleteObject(pane.back_bitmap);
			pane.back_bitmap = NULL;
		}
		if (pane.back_dc != NULL)
		{
			DeleteDC(pane.back_dc);
			pane.back_dc = NULL;
		}
		pane.window = NULL;
		pane.scroll = NULL;
		pane.view_bar = NULL;
		pane.tooltip = NULL;
		return 0;

	case WM_SIZE:
		pane_end_press(true);
		pane.layout_valid = false;
		pane_place_gutter();
		InvalidateRect(window, NULL, FALSE);
		return 0;

	case WM_ERASEBKGND: return 1;

	case WM_PAINT:
	{
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(window, &ps);
		if (dc != NULL) pane_paint(window, dc);
		EndPaint(window, &ps);
	}
		return 0;

	case WM_PRINTCLIENT:
		if (wparam != 0)
		{
			pane_paint(window, (HDC)wparam);
		}
		return 0;

	case WM_KEYDOWN: pane_key_down((uint32_t)wparam); return 0;

	case WM_LBUTTONDOWN: pane_left_button_down(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam), (uint32_t)wparam); return 0;

	case WM_LBUTTONUP: pane_left_button_up((POINT){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}); return 0;

	case WM_CAPTURECHANGED:
	case WM_CANCELMODE:
		pane_end_press(true);
		return 0;

	case WM_TIMER:
		if (wparam == PANE_BAND_TIMER && pane.gesture.marquee)
		{
			const POINT before = pane.offset;
			const POINT at = pane.gesture.pointer;
			pane_scroll_by(pane_edge_step(at.x, pane.client.cx), pane_edge_step(at.y, pane.client.cy));
			if (before.x != pane.offset.x || before.y != pane.offset.y) pane_band_update(at);
			return 0;
		}
		break;

	case WM_SETCURSOR:
		if (pane.gesture.marquee)
		{
			SetCursor(LoadCursorW(NULL, IDC_CROSS));
			return TRUE;
		}
		break;

	case WM_LBUTTONDBLCLK:
	{
		const POINT at = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
		const int32_t item = pane_item_at(at.x, at.y);
		const bool first_on_checkbox = pane.gesture.checkbox_click;
		pane.gesture.checkbox_click = false;
		if (item >= 0)
		{
			const RECT box = pane_checkbox((size_t)item);
			if (first_on_checkbox && PtInRect(&box, (POINT){at.x + pane.offset.x, at.y + pane.offset.y})) return 0;
			pane_select(item, (uint32_t)wparam);
			iw_folder_pane_open_focus(true, false);
		}
	}
		return 0;

	case WM_RBUTTONUP:
	{
		const int x = GET_X_LPARAM(lparam);
		const int y = GET_Y_LPARAM(lparam);
		SetFocus(window);
		const int32_t item = pane_item_at(x, y);
		if (item >= 0 && (iw_folder_item_flags(&app.folder, (size_t)item) & IW_ITEM_SELECTED) == 0)
		{
			pane_select(item, (uint32_t)wparam);
		}
		POINT at = {x, y};
		ClientToScreen(window, &at);
		HMENU bar = LoadMenuW(app.ui.instance, MAKEINTRESOURCEW(IDR_POPUP_FOLDER));
		if (bar != NULL)
		{
			HMENU popup = GetSubMenu(bar, 0);
			if (popup != NULL)
			{
				iw_frame_track_popup(popup, TPM_LEFTALIGN | TPM_RIGHTBUTTON, at.x, at.y);
			}
			DestroyMenu(bar);
		}
	}
		return 0;

	case WM_XBUTTONUP:
		switch (GET_XBUTTON_WPARAM(wparam))
		{
		case XBUTTON1: iw_folder_pane_left(); break;
		case XBUTTON2: iw_folder_pane_right(); break;
		default: break;
		}
		return TRUE;

	case WM_MOUSEMOVE:
	{
		if (pane_pointer_move((POINT){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)})) return 0;
		if (!pane.tracking)
		{
			TRACKMOUSEEVENT track;
			memset(&track, 0, sizeof track);
			track.cbSize = sizeof track;
			track.dwFlags = TME_LEAVE;
			track.hwndTrack = window;
			TrackMouseEvent(&track);
			pane.tracking = true;
		}
		if (pane.tooltip != NULL)
		{
			MSG relay = {window, message, wparam, lparam};
			SendMessageW(pane.tooltip, TTM_RELAYEVENT, 0, (LPARAM)&relay);
		}
		pane_set_hover(pane_item_at(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)));
	}
		return 0;

	case WM_MOUSELEAVE:
		pane.tracking = false;
		pane_set_hover(-1);
		return 0;

	case WM_MOUSEWHEEL:
	{
		ULONG lines = IW_FOLDER_PANE_WHEEL_LINES_DEFAULT;
		SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
		const int32_t delta = GET_WHEEL_DELTA_WPARAM(wparam);
		const int32_t step = pane.layout.scroll_line.cy > 0 ? pane.layout.scroll_line.cy : 1;
		const int32_t amount = -(delta * (int32_t)lines * step) / WHEEL_DELTA;
		if (pane.layout.scroll_all.cy > pane.client.cy)
		{
			pane_scroll_by(0, amount);
		}
		else
		{
			pane_scroll_by(amount, 0);
		}
		if (pane.gesture.marquee) pane_band_update(pane.gesture.pointer);
	}
		return 0;

	case WM_VSCROLL:
		if ((HWND)lparam == pane.scroll)
		{
			pane_scroll_bar(wparam);
			return 0;
		}
		break;

	case WM_NOTIFY:
	{
		const NMHDR* header = (const NMHDR*)lparam;
		if (header->code == TTN_GETDISPINFOW)
		{
			pane_tooltip_text((NMTTDISPINFOW*)lparam);
			return 0;
		}
		if (header->code == TBN_DROPDOWN && header->hwndFrom == pane.view_bar)
		{
			iw_frame_command(ID_VIEW_ARRANGEICONS);
			return TBDDRET_DEFAULT;
		}
	}
	break;

	case WM_COMMAND:
		if (LOWORD(wparam) != 0 && (HWND)lparam == pane.view_bar)
		{
			iw_frame_command(LOWORD(wparam));
			return 0;
		}
		break;

	case WM_SETFOCUS:
	case WM_KILLFOCUS: InvalidateRect(window, NULL, FALSE); return 0;

	case IW_WM_FOLDER_CHANGED: iw_folder_pane_on_folder_changed(); return 0;

	default: break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

bool iw_folder_pane_register(void)
{
	if (pane.registered) return true;
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = iw_folder_pane_proc;
	wc.hInstance = app.ui.instance;
	wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
	wc.lpszClassName = IW_CLASS_FOLDER_PANE;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
	pane.registered = true;
	return true;
}

HWND iw_folder_pane_create(HWND parent)
{
	if (parent == NULL || !iw_folder_pane_register()) return NULL;
	pane.gutter = app.rel != NULL && app.rel->image_controls == IW_IMAGE_CONTROLS_GUTTER;
	pane.framed = app.rel != NULL && app.rel->pane_style == IW_PANE_STYLE_FRAMED;
	const DWORD ex = pane.framed ? WS_EX_CLIENTEDGE : 0;
	HWND window = CreateWindowExW(ex, IW_CLASS_FOLDER_PANE, NULL,
	                              WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_VISIBLE, 0, 0, 0, 0, parent, NULL,
	                              app.ui.instance, NULL);
	return window;
}

/* ---- The notifications of the folder, the thumbnails, the selection and the options --------------------------------------------- */

void iw_folder_pane_on_folder_changed(void)
{
	pane.offset.x = 0;
	pane.offset.y = 0;
	pane.hover = -1;
	pane.drag_over = -1;
	iw_folder_pane_relayout();
}

void iw_folder_pane_on_folder_refreshed(void)
{
	iw_folder_pane_relayout();
	iw_image_pane_refresh_metadata();
	if (pane.has_created)
	{
		pane.has_created = false;
		if (iw_folder_find_name(&app.folder, iw_wstring_make(pane.created, wcslen(pane.created)), true) >= 0)
		{
			iw_folder_pane_selection_changed(true);
		}
	}
}

void iw_folder_pane_on_thumbnails_changed(void)
{
	iw_folder_pane_relayout();
}

void iw_folder_pane_on_selection_changed(void)
{
	pane_invalidate_all();
}

void iw_folder_pane_on_thumbnail_size_changed(bool tracking)
{
	thumb_tracking = tracking;
	iw_folder_pane_relayout();
}

void iw_folder_pane_set_dpi(void)
{
	thumb_tracking = false;
	if (pane.view_bar != NULL &&
	    !iw_dpi_toolbar_glyphs(pane.view_bar, app.ui.instance, IDB_FOLDER_VIEW_BUTTONS, 8, app.ui.dpi))
		iw_log_warn(&app.log, IW_WSTR("Could not scale the folder view glyphs"));
	if (pane.tooltip != NULL)
		SendMessageW(pane.tooltip, TTM_SETMAXTIPWIDTH, 0, (LPARAM)iw_ui_px(IW_FOLDER_PANE_TIP_WIDTH));
	pane_place_gutter();
	iw_folder_pane_relayout();
}

void iw_folder_pane_on_options_changed(void)
{
	iw_folder_pane_relayout();
}

/* The height of one cell in the current layout: the strip's height is one row of these (ViewNormal.h's SizeStrip). */
int32_t iw_folder_pane_preferred_strip_height(void)
{
	const size_t lines = app.settings.defaults.view_annotations.count;
	const int32_t text = (int32_t)lines * app.text_extent;
	return iw_folder_pane_thumbnail_box().cy + 4 * iw_ui_px(IW_THUMB_PADDING) + text;
}

/* The shell's new-image path and the commands the normal view forwards to the pane. The tool tip and the state are the
   pane's own. */

static void pane_view_command(iw_folder_view view)
{
	iw_folder_pane_set_view(view);
	app.settings.folder_view = (int32_t)view;
	iw_status_update_visibility();
	iw_frame_update_toolbars_shown();
}

static void pane_sort(iw_sort_key key)
{
	pane_end_press(true);
	iw_folder_click_sort(&app.folder, key);
	iw_folder_pane_relayout();
	iw_frame_update_select_status();
	iw_folder_pane_selection_changed(false);
}

/* Shell verbs on the selection, or on the folder's background when nothing is selected (the legacy's Invoke). */
static void pane_verb(const char* verb, bool folder)
{
	iw_arena* text = pane_text_begin();
	const size_t count = pane_count();
	IShellFolder* parent = NULL;
	LPCITEMIDLIST* children = NULL;
	size_t n = 0;
	if (!folder && iw_folder_has_selection(&app.folder) && count > 0)
	{
		children = (LPCITEMIDLIST*)iw_arena_array(text, count, sizeof(LPCITEMIDLIST), _Alignof(LPCITEMIDLIST));
		for (size_t i = 0; children != NULL && i < count; ++i)
		{
			iw_item item;
			if (!iw_folder_item(&app.folder, i, &item)) continue;
			if ((item.flags & IW_ITEM_SELECTED) == 0 || item.parent == NULL || item.pidl == NULL) continue;
			if (parent == NULL) parent = item.parent;
			if (item.parent == parent) children[n++] = item.pidl;
		}
	}
	if (parent == NULL || n == 0)
	{
		parent = app.folder.shell;
		n = 0;
	}
	iw_shell_invoke_verb(pane.window, parent, children, n, verb);
}

/* The Copy and Cut of the selection: the shell's data object for the items, with the move flag for a cut, on the clipboard. */
void iw_folder_pane_copy(bool move)
{
	IDataObject* shell = NULL;
	if (FAILED(pane_selection_object(&shell, false)) || shell == NULL) return;
	IDataObject* data = NULL;
	if (iw_dataobject_create(shell, &data) == IW_OK && data != NULL)
	{
		iw_dataobject_set_move(data, move);
		iw_clipboard_set_object(data);
		data->lpVtbl->Release(data);
	}
	shell->lpVtbl->Release(shell);
}

/* Copy Paths: the selection's paths, one per line, as text on the clipboard (GetSelectedFileList). */
static void pane_copy_paths(void)
{
	iw_arena* text = pane_text_begin();
	iw_wstring paths = {L"", 0};
	if (iw_folder_selected_paths(&app.folder, text, &paths) == IW_OK && paths.len > 0)
	{
		iw_clipboard_set_text(pane.window, paths);
	}
}

/* Paste: a file list on the clipboard is pasted into the folder with the shell's paste verb; a picture is written as a new
   file (the legacy's SetClipboard and Paste). */
void iw_folder_pane_paste(void)
{
	if (iw_clipboard_has_format(CF_HDROP))
	{
		pane_verb("paste", true);
		return;
	}
	if (iw_clipboard_has_format(CF_DIB))
	{
		iw_image image;
		iw_image_init(&image);
		iw_error error;
		memset(&error, 0, sizeof error);
		if (iw_clipboard_read_image(pane.window, &image, &error) == IW_OK)
		{
			iw_folder_pane_save_new_image(&image);
		}
		iw_image_free(&image);
	}
}

/* New Folder (ViewFolderWindow.h:264-302): IDS_NEW_FOLDER, then the numbered names IDS_NEW_FOLDER_NUM gives, up to 99, in the open
   folder. The new folder is selected when the listing shows it (pane.created). */
bool iw_folder_pane_create_folder(void)
{
	const iw_wstring folder_path = app.folder.path;
	if (folder_path.len == 0) return false;

	wchar_t name[256];
	wchar_t format[256];
	wchar_t path[MAX_PATH];
	int i = 1;
	LoadStringW(app.ui.instance, IDS_NEW_FOLDER, name, 256);
	swprintf(path, MAX_PATH, L"%.*ls\\%ls", (int)folder_path.len, folder_path.p, name);
	while (!CreateDirectoryW(path, NULL) && i < 100)
	{
		LoadStringW(app.ui.instance, IDS_NEW_FOLDER_NUM, format, 256);
		swprintf(name, 256, format, i++);
		swprintf(path, MAX_PATH, L"%.*ls\\%ls", (int)folder_path.len, folder_path.p, name);
	}
	if (i >= 100)
	{
		LoadStringW(app.ui.instance, IDS_FAILEDTO_CREATE_FOLDER, format, 256);
		iw_ui_message(app.ui.main, iw_wstring_make(format, wcslen(format)), IW_WSTR("ImageWalker"),
		              MB_ICONHAND | MB_OK);
		return false;
	}
	pane_remember_created(name);
	SHChangeNotify(SHCNE_MKDIR, SHCNF_PATH, path, NULL);
	return true;
}

/* The picture written as a new file in the open folder, named as the legacy's SaveNewImage names it: IDS_NEW_IMAGE with the
   loader's extension, then IDS_NEW_IMAGE_NUM with 2 and on. It is written through a temporary (iw_file_temp_create refuses to
   replace a file), with the capture format of the settings. */
bool iw_folder_pane_save_new_image(const iw_image* image)
{
	const iw_wstring folder_path = app.folder.path;
	if (image == NULL || image->page_count == 0 || folder_path.len == 0) return false;
	const iw_loader* loader = iw_loader_find(app.settings.defaults.capture);
	if (loader == NULL) loader = iw_loader_find(IW_WSTR("JPG"));
	if (loader == NULL) return false;

	wchar_t format[256];
	wchar_t name[256];
	wchar_t path[MAX_PATH];
	int number = 1;
	for (;;)
	{
		if (number == 1)
		{
			LoadStringW(app.ui.instance, IDS_NEW_IMAGE, name, 256);
		}
		else
		{
			LoadStringW(app.ui.instance, IDS_NEW_IMAGE_NUM, format, 256);
			swprintf(name, 256, format, number);
		}
		swprintf(path, MAX_PATH, L"%.*ls\\%ls.%.*ls", (int)folder_path.len, folder_path.p, name,
		         (int)loader->extension_default.len, loader->extension_default.p);
		if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) break;
		if (++number > 9999) return false;
	}

	iw_file_temp file;
	memset(&file, 0, sizeof file);
	const iw_wstring destination = iw_wstring_make(path, wcslen(path));
	if (iw_file_temp_create(&file, destination, IW_WSTR(".iw-output-"), false) != IW_OK)
	{
		LoadStringW(app.ui.instance, IDS_FAILEDTO_CREATE_FILE, format, 256);
		iw_ui_message(app.ui.main, iw_wstring_make(format, wcslen(format)), IW_WSTR("ImageWalker"),
		              MB_ICONHAND | MB_OK);
		return false;
	}
	iw_progress progress;
	memset(&progress, 0, sizeof progress);
	iw_error error;
	memset(&error, 0, sizeof error);
	iw_codec_settings codec = app.settings.codec;
	iw_status status = iw_save_image(image, loader, &codec, &file, progress, &error);
	if (status == IW_OK)
	{
		status = iw_file_temp_commit(&file, progress);
	}
	else
	{
		iw_file_temp_abort(&file);
	}
	if (status != IW_OK)
	{
		LoadStringW(app.ui.instance, IDS_FAILEDTO_CREATE_FILE, format, 256);
		iw_ui_message(app.ui.main, iw_wstring_make(format, wcslen(format)), IW_WSTR("ImageWalker"),
		              MB_ICONHAND | MB_OK);
		return false;
	}
	pane_remember_created(name);
	return true;
}

/* Rename, tags, the sort dialog and the tools: the dialogs' packages run them (WP10), so the pane does not answer them. */
static bool pane_claims_elsewhere(uint32_t id)
{
	switch (id)
	{
	case ID_ARRANGEICONS_MORE:
	case ID_TAG_SELECT:
	case ID_BROWSE_RENAME:
	case ID_TOOLS_CONVERTIMAGES:
	case ID_TOOLS_LOSSLESS:
	case ID_TOOLS_RESIZE: return true;
	default: return false;
	}
}

static bool pane_selection_allows(uint32_t attribute);

/* A literal's text as an iw_wstring. */
static iw_wstring pane_literal(const wchar_t* text)
{
	return iw_wstring_make(text, wcslen(text));
}

/* A NUL-terminated copy of text in a, for the calls that take a string. */
static wchar_t* pane_cstr(iw_arena* a, iw_wstring text)
{
	wchar_t* out = iw_arena_array(a, text.len + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (out == NULL) return NULL;
	if (text.len > 0) memcpy(out, text.p, text.len * sizeof(wchar_t));
	out[text.len] = L'\0';
	return out;
}

/* The paths of the selection, one per selected item, in a (SelectedFileList: each path is followed by a newline). Null when
   nothing is selected or memory runs out. */
static iw_wstring* pane_selected_paths(iw_arena* a, size_t* count)
{
	iw_wstring list = {L"", 0};
	*count = 0;
	if (iw_folder_selected_paths(&app.folder, a, &list) != IW_OK) return NULL;
	size_t lines = 0;
	for (size_t i = 0; i < list.len; ++i)
	{
		if (list.p[i] == L'\n') ++lines;
	}
	iw_wstring* paths = lines > 0 ? iw_arena_array(a, lines, sizeof *paths, _Alignof(iw_wstring)) : NULL;
	if (paths == NULL) return NULL;
	size_t start = 0;
	for (size_t i = 0; i < list.len; ++i)
	{
		if (list.p[i] != L'\n') continue;
		if (i > start) paths[(*count)++] = iw_wstring_make(list.p + start, i - start);
		start = i + 1;
	}
	return paths;
}

/* The folder's files are read again after a copy, a move or a delete (OnAfterCopy and OnAfterDelete). */
static void pane_after_file_operation(void)
{
	iw_error error;
	memset(&error, 0, sizeof error);
	iw_folder_refresh(&app.folder, true, &error);
	iw_folder_pane_on_folder_refreshed();
}

/* Delete (DeleteSelectedItems): the question, then the selection goes to the Recycle Bin, never a permanent delete. */
static void pane_delete_selection(void)
{
	iw_arena* a = pane_text_begin();
	size_t count = 0;
	const iw_wstring* paths = pane_selected_paths(a, &count);
	if (paths == NULL || count == 0) return;
	if (iw_ui_message(app.ui.main, pane_literal(L"Move the selected items to the Recycle Bin?"), app.rel->name,
	                  MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK)
	{
		return;
	}
	/* A failure part way leaves the items before it in the bin, so the listing (or the search's matches) is read again
	   either way. */
	const iw_status status = iw_shell_recycle(a, paths, count);
	pane_after_file_operation();
	if (status != IW_OK)
	{
		iw_ui_message(app.ui.main, iw_dlg_string(a, IDS_COULD_NOT_DELETE), app.rel->name, MB_OK | MB_ICONWARNING);
	}
}

/* Copies or moves the selection into destination. a holds the destination, so it is not reset here. A refusal is reported, and a
   cancel is silent. */
static void pane_transfer_into(iw_arena* a, iw_wstring destination, bool move)
{
	size_t count = 0;
	const iw_wstring* sources = pane_selected_paths(a, &count);
	if (sources == NULL || count == 0) return;
	const iw_status status = iw_shell_transfer(app.ui.main, a, sources, count, destination, move);
	if (status == IW_OK)
	{
		pane_after_file_operation();
	}
	else if (status != IW_CANCELLED)
	{
		iw_ui_message(app.ui.main, iw_dlg_string(a, IDS_FAILEDTOCOPYORMOVE), app.rel->name, MB_OK | MB_ICONWARNING);
	}
}

/* My Pictures, the folder the picker starts at when there is no favourite (CSIDL_MYPICTURES). */
static iw_wstring pane_my_pictures(iw_arena* a)
{
	wchar_t path[MAX_PATH];
	iw_wstring none = {L"", 0};
	if (SHGetFolderPathW(NULL, CSIDL_MYPICTURES, NULL, SHGFP_TYPE_CURRENT, path) != S_OK) return none;
	const size_t len = wcslen(path);
	wchar_t* copy = iw_arena_array(a, len + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (copy == NULL) return none;
	memcpy(copy, path, (len + 1) * sizeof(wchar_t));
	return iw_wstring_make(copy, len);
}

/* The picker's start (GoToNewLocation, CopyOrMoveToNewLocation): the top favourite, else My Pictures. */
static iw_wstring pane_browse_start(iw_arena* a)
{
	const size_t count = app.settings.favourites.count;
	return count > 0 ? app.settings.favourites.p[count - 1] : pane_my_pictures(a);
}

/* A folder the user picks is remembered as a favourite, and is the result; false when the user cancels. */
static bool pane_pick_location(iw_arena* a, iw_wstring* chosen)
{
	if (!iw_shell_browse_folder(app.ui.main, a, pane_browse_start(a), chosen)) return false;
	iw_nav_favourite_add(&app.settings, *chosen);
	return true;
}

/* Copy To New Location and Move To New Location: the picked folder takes the selection (CopyOrMoveToNewLocation). */
static void pane_transfer_new_location(bool move)
{
	iw_arena* a = pane_text_begin();
	iw_wstring chosen = {L"", 0};
	if (pane_pick_location(a, &chosen)) pane_transfer_into(a, chosen, move);
}

/* A favourite of the Copy To or Move To menu: it moves to the top, and its path takes the selection (OnCopyTo, OnMoveTo). */
static void pane_transfer_favourite(size_t index, bool move)
{
	iw_wstring destination = {L"", 0};
	if (!iw_nav_favourite_use(&app.settings, index, &destination)) return;
	pane_transfer_into(pane_text_begin(), destination, move);
}

/* TrackCopyOrMoveToMenu: the favourites, newest first, then a separator, New Location and Clear Locations. It is tracked at the
   centre of the items pane, and its commands reach the frame as WM_COMMAND. */
static void pane_track_copy_move(bool move)
{
	if (!pane_selection_allows(move ? SFGAO_CANMOVE : SFGAO_CANCOPY)) return;
	HMENU menu = CreatePopupMenu();
	if (menu == NULL) return;
	iw_arena* a = pane_text_begin();
	const iw_wstring prefix = iw_dlg_string(a, move ? ID_MOVETO_PRE : ID_COPYTO_PRE);
	const iw_wstring_list* list = &app.settings.favourites;
	for (size_t i = list->count; i-- > 0;)
	{
		iw_wstring name = iw_path_file_name(list->p[i]);
		if (name.len == 0) name = list->p[i];
		wchar_t* text = iw_arena_array(a, prefix.len + name.len + 1, sizeof(wchar_t), _Alignof(wchar_t));
		if (text == NULL) break;
		memcpy(text, prefix.p, prefix.len * sizeof(wchar_t));
		memcpy(text + prefix.len, name.p, name.len * sizeof(wchar_t));
		text[prefix.len + name.len] = L'\0';
		AppendMenuW(menu, MF_STRING, (move ? IW_MOVETO_FIRST : IW_COPYTO_FIRST) + (UINT)i, text);
	}
	AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
	AppendMenuW(menu, MF_STRING, move ? ID_MOVETO_NEWLOCATION : ID_COPYTO_NEWLOCATION,
	            pane_cstr(a, iw_dlg_string(a, IDS_MOVECOPY_NEWLOCATION)));
	AppendMenuW(menu, MF_STRING, ID_MOVECOPY_CLEARLOCATIONS,
	            pane_cstr(a, iw_dlg_string(a, IDS_MOVECOPY_CLEARLOCATIONS)));

	RECT rc;
	HWND pane_window = iw_folder_pane_window();
	GetClientRect(pane_window, &rc);
	POINT centre = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
	ClientToScreen(pane_window, &centre);
	TrackPopupMenu(menu, TPM_CENTERALIGN | TPM_VCENTERALIGN, centre.x, centre.y, 0, app.ui.main, NULL);
	DestroyMenu(menu);
}

/* GoToNewLocation: the picked folder is remembered and opened. */
static void pane_go_to_new_location(void)
{
	iw_arena* a = pane_text_begin();
	iw_wstring chosen = {L"", 0};
	if (pane_pick_location(a, &chosen)) iw_frame_open_folder(chosen);
}

/* OpenContainingFolder: the focused item's parent folder opens, which for a search result is the folder that holds it. The item is
   copied under the folder's lock, since a search may grow the listing meanwhile, and its path is copied before the folder opens,
   since opening it replaces the items it points into. */
static void pane_open_containing(void)
{
	const int32_t focus = iw_folder_focus(&app.folder);
	iw_item item;
	if (focus < 0 || !iw_folder_item(&app.folder, (size_t)focus, &item)) return;
	iw_arena* a = pane_text_begin();
	const iw_wstring parent = iw_path_parent(item.path);
	wchar_t* text = parent.len > 0 ? pane_cstr(a, parent) : NULL;
	if (text != NULL) iw_frame_open_folder(iw_wstring_make(text, parent.len));
}

/* OpenInExplorer: Explorer with the focused item selected, or the folder alone when no item has a file. */
static void pane_explore(void)
{
	iw_arena* a = pane_text_begin();
	const int32_t focus = iw_folder_focus(&app.folder);
	iw_wstring file = {L"", 0};
	iw_item item;
	if (focus >= 0 && iw_folder_item(&app.folder, (size_t)focus, &item)) file = item.path;
	iw_shell_show_in_folder(app.ui.main, a, file, app.folder.path);
}

/* ToggleOption: the setting changes and the options pass runs, as the legacy's OnOptionsChanged does. */
static void pane_toggle_option(bool* value)
{
	*value = !*value;
	iw_frame_options_changed();
}

/* Reads the whole file at path into a's bytes. False when it cannot be opened or read. */
static bool pane_read_file(iw_arena* a, iw_wstring path, iw_view_u8* out)
{
	const wchar_t* name = pane_cstr(a, path);
	if (name == NULL) return false;
	HANDLE file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;
	LARGE_INTEGER size;
	bool ok = GetFileSizeEx(file, &size) && size.QuadPart > 0 && (uint64_t)size.QuadPart <= (uint64_t)SIZE_MAX / 2;
	iw_slice_u8 bytes = ok ? iw_arena_bytes(a, (size_t)size.QuadPart) : iw_slice_u8_make(NULL, 0);
	ok = ok && bytes.p != NULL;
	size_t done = 0;
	while (ok && done < bytes.len)
	{
		DWORD got = 0;
		const DWORD chunk = (DWORD)((bytes.len - done) > 0x10000000u ? 0x10000000u : bytes.len - done);
		ok = ReadFile(file, bytes.p + done, chunk, &got, NULL) && got > 0;
		done += got;
	}
	CloseHandle(file);
	if (!ok || done != bytes.len) return false;
	*out = iw_view_u8_make(bytes.p, bytes.len);
	return true;
}

/* Turns one file a quarter turn, left (counter-clockwise) or right, in place. A JPEG turns through the lossless transform
   (JpegTransformer, with the transform's default options); any other picture that its loader can save is decoded, turned by its
   pixels and saved in its own format (ImageTransformer). The file is replaced only when the new one is whole. */
static iw_status pane_rotate_file(iw_arena* a, iw_wstring path, bool left, iw_progress progress, iw_error* error)
{
	const iw_loader* loader = iw_loader_for_extension(iw_path_extension(path));
	if (loader == NULL)
	{
		iw_error_set(error, IW_UNSUPPORTED, "The file is not an image this build reads.");
		return IW_UNSUPPORTED;
	}
	iw_file_stamp stamp;
	memset(&stamp, 0, sizeof stamp);
	iw_status status = iw_file_stamp_take(&stamp, path, false);
	if (status != IW_OK) return status;

	if (loader == iw_loader_for_extension(pane_literal(L"JPG")))
	{
		iw_view_u8 bytes = {NULL, 0};
		if (!pane_read_file(a, path, &bytes))
		{
			iw_error_set(error, IW_FAILED, "The file could not be read.");
			return IW_FAILED;
		}
		iw_jpeg_options options;
		memset(&options, 0, sizeof options);
		options.turn = left ? IW_JPEG_TURN_LEFT : IW_JPEG_TURN_RIGHT;
		iw_file_temp temp;
		memset(&temp, 0, sizeof temp);
		status = iw_file_temp_create_replacing(&temp, path, &stamp);
		if (status != IW_OK) return status;
		status = iw_jpeg_transform(bytes, &options, progress, &temp, error);
		if (status == IW_OK) status = iw_file_temp_commit(&temp, progress);
		else iw_file_temp_abort(&temp);
		return status;
	}

	if ((loader->flags & IW_LOADER_SAVE) == 0)
	{
		iw_error_set(error, IW_UNSUPPORTED, "Saving is not supported for images of this type.");
		return IW_UNSUPPORTED;
	}
	iw_image in;
	iw_image out;
	iw_image_init(&in);
	iw_image_init(&out);
	status = iw_load_file(path, a, progress, &in, error);
	for (uint32_t k = 0; status == IW_OK && k < 8; ++k)
	{
		if (in.metadata[k].len == 0) continue;
		iw_slice_u8 copy = iw_arena_bytes(&out.arena, in.metadata[k].len);
		if (copy.p == NULL)
		{
			status = IW_RESOURCE_LIMIT;
			break;
		}
		memcpy(copy.p, in.metadata[k].p, in.metadata[k].len);
		out.metadata[k] = iw_view_u8_make(copy.p, copy.len);
	}
	for (uint32_t i = 0; status == IW_OK && i < in.page_count; ++i)
	{
		iw_page turned;
		memset(&turned, 0, sizeof turned);
		status = iw_rotate_page(&in.pages[i], left ? 3 : 1, &out.arena, &turned);
		if (status == IW_OK) status = iw_image_append_page(&out, &turned);
	}
	iw_file_temp temp;
	memset(&temp, 0, sizeof temp);
	if (status == IW_OK) status = iw_file_temp_create_replacing(&temp, path, &stamp);
	if (status == IW_OK)
	{
		status = iw_save_image(&out, loader, &app.settings.codec, &temp, progress, error);
		if (status == IW_OK) status = iw_file_temp_commit(&temp, progress);
		else iw_file_temp_abort(&temp);
	}
	iw_image_free(&in);
	iw_image_free(&out);
	return status;
}

/* Rotate Left and Rotate Right (ApplyToSelection with ItemRotater): each selected file turns under the progress dialog, and the
   folder is read again. A cancel is silent; the first failure is shown, as the legacy's error text. */
static void pane_rotate_selection(bool left)
{
	iw_arena* a = pane_text_begin();
	size_t count = 0;
	const iw_wstring* paths = pane_selected_paths(a, &count);
	if (paths == NULL || count == 0) return;
	iw_dlg_progress dialog;
	memset(&dialog, 0, sizeof dialog);
	if (!iw_dlg_progress_open(&dialog, app.ui.main, IDS_ROTATING, true)) return;
	const iw_progress progress = iw_dlg_progress_callbacks(&dialog);
	bool failed = false;
	iw_error failure;
	memset(&failure, 0, sizeof failure);
	for (size_t i = 0; i < count && !dialog.cancelled; ++i)
	{
		iw_dlg_progress_status(&dialog, iw_path_file_name(paths[i]));
		iw_error error;
		memset(&error, 0, sizeof error);
		const iw_status status = pane_rotate_file(a, paths[i], left, progress, &error);
		if (status == IW_CANCELLED) break;
		if (status != IW_OK && !failed)
		{
			failed = true;
			failure = error;
		}
	}
	iw_dlg_progress_close(&dialog);
	if (dialog.cancelled) return;
	pane_after_file_operation();
	if (failed)
	{
		const iw_wstring text = failure.text[0] != '\0' ? iw_utf8_to_wide(a, iw_string_cstr(failure.text))
		                                                : iw_dlg_string(a, IDS_FAILEDTO_UPDATE);
		iw_ui_message(app.ui.main, text, app.rel->name, MB_OK | MB_ICONWARNING);
	}
}

bool iw_folder_pane_invoke(uint32_t id)
{
	if (pane_claims_elsewhere(id)) return false;
	if (id >= IW_COPYTO_FIRST && id <= IW_COPYTO_LAST)
	{
		pane_transfer_favourite(id - IW_COPYTO_FIRST, false);
		return true;
	}
	if (id >= IW_MOVETO_FIRST && id <= IW_MOVETO_LAST)
	{
		pane_transfer_favourite(id - IW_MOVETO_FIRST, true);
		return true;
	}
	switch (id)
	{
	case ID_EDIT_SELECT_ALL:
		iw_folder_select_all(&app.folder);
		iw_folder_pane_selection_changed(false);
		return true;
	case ID_EDIT_SELECTALLIMAGES:
		iw_folder_select_images(&app.folder);
		iw_folder_pane_selection_changed(false);
		return true;
	case ID_EDIT_INVERTSELECTION:
		iw_folder_select_inverse(&app.folder);
		iw_folder_pane_selection_changed(false);
		return true;
	case ID_EDIT_COPY: iw_folder_pane_copy(false); return true;
	case ID_EDIT_CUT: iw_folder_pane_copy(true); return true;
	case ID_EDIT_PASTE: iw_folder_pane_paste(); return true;
	case ID_EDIT_COPY_PATHS: pane_copy_paths(); return true;
	case ID_ARRANGEICONS_NAME: pane_sort(IW_SORT_NAME); return true;
	case ID_ARRANGEICONS_SIZE: pane_sort(IW_SORT_SIZE); return true;
	case ID_ARRANGEICONS_TYPE: pane_sort(IW_SORT_TYPE); return true;
	case ID_ARRANGEICONS_MODIFIED: pane_sort(IW_SORT_MODIFIED); return true;
	case ID_ARRANGEICONS_DATETAKEN: pane_sort(IW_SORT_DATE_TAKEN); return true;
	case ID_THUMBNAILS_THUMBNAIL: pane_view_command(IW_FOLDER_VIEW_NORMAL); return true;
	case ID_THUMBNAILS_DETAIL: pane_view_command(IW_FOLDER_VIEW_DETAIL); return true;
	case ID_THUMBNAILS_MATRIX: pane_view_command(IW_FOLDER_VIEW_MATRIX); return true;
	case ID_BROWSE_NEWFOLDER: iw_folder_pane_create_folder(); return true;
	case ID_BROWSE_PARENT:
		if (iw_folder_open_parent(&app.folder) == IW_OK) iw_frame_folder_changed();
		return true;
	case ID_VIEW_REFRESHX:
	{
		iw_error error;
		memset(&error, 0, sizeof error);
		iw_folder_refresh(&app.folder, true, &error);
		iw_folder_pane_on_folder_changed();
		iw_frame_update_select_status();
	}
		return true;
	case ID_FILE_OPEN: iw_folder_pane_open_focus(false, false); return true;
	case ID_FILE_OPEN_WITH: pane_verb("openas", false); return true;
	case ID_FILE_OPENCONTAINING: pane_open_containing(); return true;
	case ID_FILE_EXPLORE: pane_explore(); return true;
	case ID_FILE_PROPERTIES: pane_verb("properties", false); return true;
	case ID_FILE_GOTO: return true;
	case ID_GOTO_NEWLOCATION: pane_go_to_new_location(); return true;
	case ID_EDIT_DELETE: pane_delete_selection(); return true;
	case ID_EDIT_ROTATELEFT: pane_rotate_selection(true); return true;
	case ID_EDIT_ROTATERIGHT: pane_rotate_selection(false); return true;
	case ID_FILE_COPYTO:
	case ID_FILE_COPYTO_POPUP: pane_track_copy_move(false); return true;
	case ID_FILE_MOVETO:
	case ID_FILE_MOVETO_POPUP: pane_track_copy_move(true); return true;
	case ID_COPYTO_NEWLOCATION: pane_transfer_new_location(false); return true;
	case ID_MOVETO_NEWLOCATION: pane_transfer_new_location(true); return true;
	case ID_MOVECOPY_CLEARLOCATIONS: iw_nav_favourite_clear(&app.settings); return true;
	case ID_OPTIONS_SHOWDESCRIPTIONSINDETAIL: pane_toggle_option(&app.settings.defaults.show_descriptions); return true;
	case ID_OPTIONS_SHOWHIDDENFILES: pane_toggle_option(&app.settings.defaults.hidden); return true;
	case ID_OPTIONS_SHOWMETADATAMARKERS: pane_toggle_option(&app.settings.defaults.markers); return true;
	case ID_OPTIONS_SHOWTHUMBNAILTOOLTIPS: pane_toggle_option(&app.settings.defaults.tool_tips); return true;
	case ID_OPTIONS_USESHORTDATES: pane_toggle_option(&app.settings.defaults.short_dates); return true;
	case ID_OPTIONS_ZOOMTHUMBNAILSINMATRIXVIEW: pane_toggle_option(&app.settings.defaults.zoom_thumbnails); return true;
	default: return false;
	}
}

/* The legacy's CanCopy, CanMove, CanDelete and HasProperties: the selection is non-empty and the shell's attributes common to it
   allow the operation. */
static bool pane_selection_allows(uint32_t attribute)
{
	return iw_folder_has_selection(&app.folder) && (iw_folder_selection_attributes(&app.folder) & attribute) != 0;
}

/* HasImages: the folder holds a picture, an item the decoder read that is not a folder. */
static bool pane_folder_has_images(void)
{
	bool found = false;
	iw_lock_enter(&app.folder.lock);
	for (size_t i = 0; i < app.folder.item_count && !found; ++i)
	{
		found = (app.folder.items[i].flags & IW_ITEM_IMAGE) != 0 &&
		        (app.folder.items[i].shell_attributes & SFGAO_FOLDER) == 0;
	}
	iw_lock_leave(&app.folder.lock);
	return found;
}

bool iw_folder_pane_command_state(uint32_t id, bool* enabled, bool* checked)
{
	switch (id)
	{
	case ID_THUMBNAILS_THUMBNAIL: *checked = pane.view == IW_FOLDER_VIEW_NORMAL; return true;
	case ID_THUMBNAILS_DETAIL: *checked = pane.view == IW_FOLDER_VIEW_DETAIL; return true;
	case ID_THUMBNAILS_MATRIX: *checked = pane.view == IW_FOLDER_VIEW_MATRIX; return true;
	case ID_ARRANGEICONS_MODIFIED:
	case ID_ARRANGEICONS_DATETAKEN:
	case ID_ARRANGEICONS_NAME:
	case ID_ARRANGEICONS_SIZE:
	case ID_ARRANGEICONS_TYPE:
	case ID_BROWSE_NEWFOLDER:
	case ID_VIEW_REFRESHX:
	case ID_EDIT_SELECT_ALL:
	case ID_EDIT_INVERTSELECTION: *enabled = true; return true;
	case ID_EDIT_SELECTALLIMAGES: *enabled = pane_folder_has_images(); return true;
	case ID_EDIT_COPY:
	case ID_FILE_COPYTO:
	case ID_FILE_COPYTO_POPUP:
	case ID_COPYTO_NEWLOCATION: *enabled = pane_selection_allows(SFGAO_CANCOPY); return true;
	case ID_EDIT_CUT:
	case ID_FILE_MOVETO:
	case ID_FILE_MOVETO_POPUP:
	case ID_MOVETO_NEWLOCATION: *enabled = pane_selection_allows(SFGAO_CANMOVE); return true;
	case ID_EDIT_DELETE: *enabled = pane_selection_allows(SFGAO_CANDELETE); return true;
	case ID_EDIT_COPY_PATHS:
	case ID_EDIT_ROTATELEFT:
	case ID_EDIT_ROTATERIGHT: *enabled = iw_folder_has_selection(&app.folder); return true;
	case ID_FILE_PROPERTIES: *enabled = pane_selection_allows(SFGAO_HASPROPSHEET); return true;
	case ID_FILE_OPEN:
	case ID_FILE_OPEN_WITH:
	case ID_FILE_OPENCONTAINING: *enabled = iw_folder_focus(&app.folder) >= 0; return true;
	case ID_FILE_EXPLORE: *enabled = app.folder.path.len > 0; return true;
	case ID_EDIT_PASTE:
		*enabled = IsClipboardFormatAvailable(CF_HDROP) || IsClipboardFormatAvailable(CF_DIB);
		return true;
	case ID_OPTIONS_SHOWDESCRIPTIONSINDETAIL: *checked = app.settings.defaults.show_descriptions; return true;
	case ID_OPTIONS_SHOWHIDDENFILES: *checked = app.settings.defaults.hidden; return true;
	case ID_OPTIONS_SHOWMETADATAMARKERS: *checked = app.settings.defaults.markers; return true;
	case ID_OPTIONS_SHOWTHUMBNAILTOOLTIPS: *checked = app.settings.defaults.tool_tips; return true;
	case ID_OPTIONS_USESHORTDATES: *checked = app.settings.defaults.short_dates; return true;
	case ID_OPTIONS_ZOOMTHUMBNAILSINMATRIXVIEW: *checked = app.settings.defaults.zoom_thumbnails; return true;
	default: return false;
	}
}

/* A selection or focus changed: the normal view shows the focus item, and the status follows the selection. */
static void iw_folder_pane_selection_changed(bool focus_changed)
{
	pane_invalidate_all();
	iw_normal_view_items_changed(focus_changed);
	iw_frame_update_select_status();
}
