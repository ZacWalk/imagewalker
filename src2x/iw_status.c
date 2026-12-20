/* ImageWalker 2.0, 2.2 and 2.3 in C: the status bar (iw_status.h).

   Part 0 is the message (iw_ui_set_status_text); part 1 is the folder's status (iw_status_update_folder), drawn over the
   thumbnail progress. In 2.2 the system status control holds the parts and part 1 is owner-drawn; in 2.3 the bar paints its
   own parts in the skin and the system control is only measured. The layout is the frame's (AppMainFrame.cpp:700-745): the
   folder part is 340 pixels, the slider 140 with an 8 pixel gap, and in 2.3 the folder bar follows the slider.

   One bar exists per process, so the module keeps one static state (named bar here, because iw_status is the type of the
   status codes). Texts are copied into it, so no status message allocates. */

#include "iw_status.h"

#include "iw_app.h"
#include "iw_folder.h"
#include "iw_folder_pane.h"
#include "iw_release.h"
#include "iw_skin.h"
#include "iw_style.h"
#include "iw_ui.h"

#include "resource.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <commctrl.h>
#include <windows.h>

/* The most text a status part holds, with its terminator. */
#define IW_STATUS_TEXT_CHARS 512
/* The thumbnail slider's range starts at 64 pixels, or at the maximum when that is smaller (SetThumbnailRange). */
#define IW_STATUS_SLIDER_MIN 64
/* The slider's page and line steps (TBM_SETPAGESIZE 16 and TBM_SETLINESIZE 8, as the frame sets them). */
#define IW_STATUS_SLIDER_PAGE 16
#define IW_STATUS_SLIDER_LINE 8
/* The folder bar's right margin, which the frame's layout adds after its last button. */
#define IW_STATUS_FOLDER_MARGIN 20
/* The folder bar's text starts four pixels in from the bar's left edge (2.3's OnPaint). */
#define IW_STATUS_TEXT_INSET 4
/* The thumbnail pass reports its time from 5 seconds (50 deciseconds), or from 0 in a debug build (ViewStatusBar.h). */
#ifdef _DEBUG
#define IW_STATUS_SECONDS_MIN 0
#else
#define IW_STATUS_SECONDS_MIN 50
#endif

typedef struct iw_status_state
{
	HWND window;     /* the bar: IW_CLASS_STATUS */
	HWND control;    /* the system status control: it holds the parts in 2.2 and is measured in 2.3 */
	HWND slider;     /* the thumbnail slider */
	HWND folder_bar; /* 2.3: the four view buttons at the right end of the bar */
	bool skinned;    /* 2.3: the bar paints its parts itself */
	bool registered;
	int32_t height; /* the bar's natural height */
	size_t message_len;
	size_t folder_len;
	wchar_t message[IW_STATUS_TEXT_CHARS];
	wchar_t folder[IW_STATUS_TEXT_CHARS];
	RECT parts[3]; /* 2.3: the three parts' rectangles, as the last layout made them */
} iw_status_state;

static iw_status_state bar;

static LRESULT CALLBACK iw_status_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

static HINSTANCE iw_status_instance(void)
{
	return GetModuleHandleW(NULL);
}

static bool iw_status_shown(HWND window)
{
	return window != NULL && (GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) != 0;
}

static bool iw_status_register(void)
{
	if (bar.registered)
	{
		return true;
	}
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.lpfnWndProc = iw_status_proc;
	wc.hInstance = iw_status_instance();
	wc.lpszClassName = IW_CLASS_STATUS;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
	{
		return false;
	}
	bar.registered = true;
	return true;
}

/* The thumbnail box's limits: the maximum is the larger side of the box at its largest size, and the minimum is 64 or that
   maximum, whichever is smaller (AppMainFrame.cpp:1571-1573). */
static void iw_status_slider_limits(int32_t* minimum, int32_t* maximum)
{
	const int32_t cx = app.settings.defaults.thumb_cx;
	const int32_t cy = app.settings.defaults.thumb_cy;
	const int32_t largest = cx > cy ? cx : cy;
	*maximum = largest < 1 ? 1 : largest;
	*minimum = IW_STATUS_SLIDER_MIN < *maximum ? IW_STATUS_SLIDER_MIN : *maximum;
}

/* The bar's natural height: the system status control's, which it takes from the font when it is sized. */
static int32_t iw_status_measure(void)
{
	if (bar.control == NULL)
	{
		return iw_ui_metric(SM_CYSIZE) + iw_ui_px(6);
	}
	SendMessageW(bar.control, WM_SIZE, 0, 0);
	RECT rect;
	GetWindowRect(bar.control, &rect);
	const int32_t height = rect.bottom - rect.top;
	return height > 0 ? height : iw_ui_metric(SM_CYSIZE) + iw_ui_px(6);
}

/* Puts the message in part 0 of the system control (2.2), or repaints the skinned bar (2.3). */
static void iw_status_show_message(void)
{
	if (!bar.skinned)
	{
		if (bar.control != NULL)
		{
			SendMessageW(bar.control, SB_SETTEXTW, 0, (LPARAM)bar.message);
		}
		return;
	}
	if (bar.window != NULL)
	{
		InvalidateRect(bar.window, NULL, FALSE);
	}
}

/* Part 1 repaints: in 2.2 the owner-drawn part of the system control, in 2.3 the bar's own part. */
static void iw_status_invalidate_folder(void)
{
	if (!bar.skinned)
	{
		RECT part = {0, 0, 0, 0};
		if (bar.control != NULL)
		{
			SendMessageW(bar.control, SB_GETRECT, 1, (LPARAM)&part);
			InvalidateRect(bar.control, &part, FALSE);
		}
		return;
	}
	if (bar.window != NULL)
	{
		InvalidateRect(bar.window, &bar.parts[1], FALSE);
	}
}

/* Lays out the parts and the controls in them, for the bar's client width (AppMainFrame.cpp:700-745). */
static void iw_status_layout_parts(void)
{
	RECT client;
	GetClientRect(bar.window, &client);
	const int32_t width = client.right - client.left;
	const int32_t height = client.bottom - client.top;

	const bool slider_shown = iw_status_shown(bar.slider);
	const int32_t slider_limit = iw_ui_px(IW_STATUS_SLIDER_WIDTH);
	const int32_t slider_width = slider_shown ? (slider_limit < width / 3 ? slider_limit : width / 3) : 0;
	const int32_t slider_gap = slider_shown ? iw_ui_px(IW_STATUS_SLIDER_GAP) : 0;
	const int32_t folder_width = iw_ui_px(IW_STATUS_FOLDER_WIDTH);

	if (!bar.skinned)
	{
		int32_t folder_part = width - slider_width - slider_gap;
		folder_part = folder_part < 0 ? 0 : folder_part;
		int32_t widths[2];
		widths[0] = folder_part - folder_width;
		if (widths[0] < folder_part / 3) widths[0] = folder_part / 3;
		widths[1] = -1;
		SendMessageW(bar.control, SB_SETPARTS, 2, (LPARAM)widths);
		SendMessageW(bar.control, SB_SETTEXTW, MAKEWPARAM(1, SBT_OWNERDRAW), (LPARAM)L"");
		iw_status_show_message();

		RECT part = {0, 0, 0, 0};
		SendMessageW(bar.control, SB_GETRECT, 1, (LPARAM)&part);
		if (slider_shown)
		{
			SetWindowPos(bar.slider, HWND_TOP, part.right - slider_width, part.top, slider_width,
			             part.bottom - part.top, SWP_NOACTIVATE);
			part.right -= slider_width + slider_gap;
			if (part.right < part.left) part.right = part.left;
		}
		bar.parts[1] = part;
		return;
	}

	/* 2.3: the folder bar's width is its last button's right edge plus the margin, even when the bar is hidden. */
	const bool folder_bar_shown = iw_status_shown(bar.folder_bar);
	RECT last = {0, 0, 0, 0};
	if (folder_bar_shown)
	{
		const LRESULT count = SendMessageW(bar.folder_bar, TB_BUTTONCOUNT, 0, 0);
		if (count > 0)
		{
			SendMessageW(bar.folder_bar, TB_GETITEMRECT, (WPARAM)(count - 1), (LPARAM)&last);
		}
	}
	const int32_t folder_bar_width = last.right + iw_ui_px(IW_STATUS_FOLDER_MARGIN);
	const int32_t controls = folder_bar_width + slider_width + slider_gap;
	int32_t folder_part = width - controls;
	folder_part = folder_part < 0 ? 0 : folder_part;
	int32_t message_part = folder_part - folder_width;
	message_part = message_part < 0 ? 0 : message_part;

	bar.parts[0] = (RECT){0, 0, message_part, height};
	bar.parts[1] = (RECT){message_part, 0, folder_part, height};
	bar.parts[2] = (RECT){folder_part, 0, width, height};

	const RECT third = bar.parts[2];
	if (slider_shown)
	{
		MoveWindow(bar.slider, third.left + iw_ui_px(2), third.top, slider_width, third.bottom - third.top, TRUE);
	}
	if (folder_bar_shown)
	{
		const int32_t bar_height = last.bottom;
		const int32_t x = third.left + 2 + slider_width + slider_gap;
		const int32_t y = third.top + (third.bottom - third.top - bar_height) / 2;
		MoveWindow(bar.folder_bar, x, y, last.right, bar_height, TRUE);
	}
}

/* The bar's own place: at the foot of the frame, as wide as the frame's client and as tall as its natural height. The frame
   reads this rectangle back to take the bar's height from its content. */
static void iw_status_place(void)
{
	HWND frame = GetParent(bar.window);
	if (frame == NULL)
	{
		return;
	}
	RECT client;
	GetClientRect(frame, &client);
	const int32_t height = iw_status_measure();
	bar.height = height;
	SetWindowPos(bar.window, NULL, 0, client.bottom - height, client.right, height, SWP_NOZORDER | SWP_NOACTIVATE);
	if (bar.control != NULL)
	{
		MoveWindow(bar.control, 0, 0, client.right, height, TRUE);
	}
	iw_status_layout_parts();
}

/* The sort key's title: the property title the legacy's App::GetMetaDataTitle gives the sort (App.cpp:368-375). */
static void iw_status_sort_title(uint32_t key, wchar_t* out, size_t capacity)
{
	uint32_t id;
	switch (key)
	{
	case IW_SORT_NAME: id = IDS_FILENAME; break;
	case IW_SORT_TYPE: id = IDS_FILETYPE; break;
	case IW_SORT_SIZE: id = IDS_FILESIZE; break;
	case IW_SORT_MODIFIED: id = IDS_FILEMODIFIED; break;
	case IW_SORT_CREATED: id = IDS_FILECREATED; break;
	case IW_SORT_PATH: id = IDS_FILEPATH; break;
	case IW_SORT_MODIFIED_TIME: id = IDS_FILEMODIFIED_TIME; break;
	case IW_SORT_CREATED_TIME: id = IDS_FILECREATED_TIME; break;
	case IW_SORT_WIDTH: id = IDS_WIDTH; break;
	case IW_SORT_HEIGHT: id = IDS_HEIGHT; break;
	case IW_SORT_DEPTH: id = IDS_DEPTH; break;
	case IW_SORT_DATE_TAKEN:
	default: wcsncpy_s(out, capacity, L"Date Taken", _TRUNCATE); return;
	}
	if (LoadStringW(iw_status_instance(), id, out, (int)capacity) == 0)
	{
		out[0] = L'\0';
	}
}

/* FileSize::ToString: the size in kilobytes, or in megabytes above one megabyte, with two decimals in the user's locale
   (CoreSupport.h:680-700). */
static size_t iw_status_size_text(uint64_t bytes, wchar_t* out, size_t capacity)
{
	const uint64_t mb = 1024u * 1024u;
	const uint64_t kb = 1024u;
	uint64_t divisor = kb;
	const wchar_t* unit = L" kb";
	if (bytes > mb)
	{
		divisor = mb;
		unit = L" mb";
	}

	wchar_t number[64];
	swprintf_s(number, 64, L"%I64u.%02I64u", bytes / divisor, ((bytes % divisor) * 100) / divisor);
	wchar_t formatted[128];
	if (GetNumberFormatW(LOCALE_USER_DEFAULT, 0, number, NULL, formatted, 128) > 0)
	{
		wcsncpy_s(number, 64, formatted, _TRUNCATE);
	}
	const int written = swprintf_s(out, capacity, L"%ls%ls", number, unit);
	return written < 0 ? 0 : (size_t)written;
}

/* Paints the part in the monitor's UI font, truncating at its visible boundary. */
static void iw_status_draw_text(HDC dc, RECT rect, const wchar_t* text, size_t length, UINT format, COLORREF colour)
{
	HFONT old = (HFONT)SelectObject(dc, iw_style_font(IW_FONT_STANDARD));
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, colour);
	DrawTextW(dc, text, (int)length, &rect, format | DT_END_ELLIPSIS | DT_NOPREFIX);
	SelectObject(dc, old);
}

/* The thumbnail progress under the folder part: a bar to the share of the thumbnails loaded. 2.3 outlines the bar. */
static void iw_status_draw_progress(HDC dc, RECT part, bool outline)
{
	iw_folder_state* folder = &app.folder;
	const bool searching = iw_folder_is_searching(folder);
	iw_lock_enter(&folder->lock);
	const bool thumbnailing = folder->thumbnailing;
	iw_lock_leave(&folder->lock);
	if (!thumbnailing || searching)
	{
		return;
	}
	RECT share = part;
	share.right = share.left + MulDiv(part.right - part.left, iw_folder_percent_loaded(folder), 100);
	const iw_colours* colours = iw_style_colours();
	FillRect(dc, &share, iw_style_brush(colours->highlight));
	if (outline)
	{
		FrameRect(dc, &share, iw_style_brush(iw_style_emphasize(colours->highlight, 32)));
	}
}

/* 2.2's owner-drawn part: the progress, then the folder text centred in the system's button text colour. */
static void iw_status_draw_part_2_2(const DRAWITEMSTRUCT* item)
{
	RECT part;
	if (!IntersectRect(&part, &item->rcItem, &bar.parts[1])) return;
	iw_status_draw_progress(item->hDC, part, false);
	iw_status_draw_text(item->hDC, part, bar.folder, bar.folder_len, DT_SINGLELINE | DT_VCENTER | DT_CENTER,
	                    GetSysColor(COLOR_BTNTEXT));
}

/* 2.3's paint: the skinned gradient, the message in part 0 and the progress and folder text in part 1. */
static void iw_status_paint_2_3(HWND window)
{
	PAINTSTRUCT paint;
	HDC dc = BeginPaint(window, &paint);
	RECT client;
	GetClientRect(window, &client);
	const iw_colours* colours = iw_style_colours();
	iw_skin_draw_gradient(dc, &client, colours->window, iw_style_emphasize(colours->window, 64));

	RECT first = bar.parts[0];
	first.left += iw_ui_px(IW_STATUS_TEXT_INSET);
	iw_status_draw_text(dc, first, bar.message, bar.message_len, DT_SINGLELINE | DT_VCENTER | DT_LEFT,
	                    colours->window_text);

	iw_status_draw_progress(dc, bar.parts[1], true);
	iw_status_draw_text(dc, bar.parts[1], bar.folder, bar.folder_len, DT_SINGLELINE | DT_VCENTER | DT_CENTER,
	                    colours->window_text);
	EndPaint(window, &paint);
}

/* The slider's skin in 2.3: the gradient, the channel and the thumb, which is the highlight while it is held. */
static LRESULT iw_status_slider_draw(const NMCUSTOMDRAW* draw)
{
	if (draw->dwDrawStage != CDDS_PREPAINT)
	{
		return CDRF_DODEFAULT;
	}
	const iw_colours* colours = iw_style_colours();
	HDC dc = draw->hdc;
	RECT client;
	GetClientRect(bar.slider, &client);
	iw_skin_draw_gradient(dc, &client, colours->window, iw_style_emphasize(colours->window, 64));

	RECT channel;
	RECT thumb;
	SendMessageW(bar.slider, TBM_GETCHANNELRECT, 0, (LPARAM)&channel);
	SendMessageW(bar.slider, TBM_GETTHUMBRECT, 0, (LPARAM)&thumb);
	const int32_t middle = channel.top + (channel.bottom - channel.top) / 2;
	channel.top = middle - 2;
	channel.bottom = channel.top + 4;
	FillRect(dc, &channel, iw_style_brush(iw_style_emphasize(colours->window, 96)));
	FrameRect(dc, &channel, iw_style_brush(iw_style_emphasize(colours->highlight, 32)));

	const bool held = GetCapture() == bar.slider;
	FillRect(dc, &thumb, iw_style_brush(held ? colours->highlight : iw_style_emphasize(colours->window, 128)));
	FrameRect(dc, &thumb, iw_style_brush(iw_style_emphasize(colours->highlight, 32)));
	return CDRF_SKIPDEFAULT;
}

/* The slider moved: its position is the thumbnail size, and the items pane follows it (AppMainFrame.cpp:1600-1610). */
static void iw_status_slider_moved(UINT action)
{
	const int32_t size = (int32_t)SendMessageW(bar.slider, TBM_GETPOS, 0, 0);
	if (size != app.settings.thumbnail_size)
	{
		app.settings.thumbnail_size = size;
		iw_folder_pane_on_thumbnail_size_changed(action == TB_THUMBTRACK);
	}
	else if (action == TB_ENDTRACK) iw_folder_pane_on_thumbnail_size_changed(false);
}

void iw_status_set_dpi(void)
{
	if (bar.folder_bar != NULL &&
	    !iw_dpi_toolbar_glyphs(bar.folder_bar, app.ui.instance, IDB_FOLDER_VIEW_BUTTONS, 8, app.ui.dpi))
		iw_log_warn(&app.log, IW_WSTR("Could not scale the status bar glyphs"));
}

/* The four view buttons of the 2.3 folder bar: the thumbnail views and the arrange drop-down, which the frame answers. */
static void iw_status_create_folder_bar(void)
{
	static const TBBUTTON buttons[] = {
		{0, ID_THUMBNAILS_MATRIX, TBSTATE_ENABLED, BTNS_BUTTON, {0}, 0, 0},
		{1, ID_THUMBNAILS_THUMBNAIL, TBSTATE_ENABLED, BTNS_BUTTON, {0}, 0, 0},
		{2, ID_THUMBNAILS_DETAIL, TBSTATE_ENABLED, BTNS_BUTTON, {0}, 0, 0},
		{3, ID_VIEW_ARRANGEICONS, TBSTATE_ENABLED, BTNS_DROPDOWN, {0}, 0, 0},
	};

	const DWORD style = WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | CCS_NODIVIDER | CCS_NORESIZE |
	                    CCS_NOPARENTALIGN | TBSTYLE_TOOLTIPS | TBSTYLE_FLAT | TBSTYLE_TRANSPARENT;
	bar.folder_bar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, style, 0, 0, 0, 0, bar.window,
	                                 (HMENU)(INT_PTR)IW_FOLDER_ID_VIEWBAR, iw_status_instance(), NULL);
	if (bar.folder_bar == NULL)
	{
		return;
	}
	SendMessageW(bar.folder_bar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	iw_status_set_dpi();
	SendMessageW(bar.folder_bar, TB_ADDBUTTONSW, (WPARAM)(sizeof buttons / sizeof buttons[0]), (LPARAM)buttons);
	ShowWindow(bar.folder_bar, SW_HIDE);
}

/* Notifications from the children: the 2.3 slider's custom draw; anything else goes to the frame, as the legacy forwards it. */
static LRESULT iw_status_notify(HWND window, WPARAM wparam, LPARAM lparam)
{
	const NMHDR* header = (const NMHDR*)lparam;
	if (header->hwndFrom == bar.slider && header->code == NM_CUSTOMDRAW && bar.skinned)
	{
		return iw_status_slider_draw((const NMCUSTOMDRAW*)lparam);
	}
	HWND frame = GetParent(window);
	return frame != NULL ? SendMessageW(frame, WM_NOTIFY, wparam, lparam) : 0;
}

static LRESULT CALLBACK iw_status_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_SIZE: iw_status_place(); return 0;

	case WM_ERASEBKGND: return 1;

	case WM_PAINT:
		if (bar.skinned)
		{
			iw_status_paint_2_3(hwnd);
			return 0;
		}
		break;

	case WM_DRAWITEM:
	{
		const DRAWITEMSTRUCT* item = (const DRAWITEMSTRUCT*)lparam;
		if (!bar.skinned && item->hwndItem == bar.control && item->itemID == 1)
		{
			iw_status_draw_part_2_2(item);
			return TRUE;
		}
		break;
	}

	case WM_HSCROLL:
		if ((HWND)lparam == bar.slider)
		{
			iw_status_slider_moved(LOWORD(wparam));
			return 0;
		}
		break;

	case WM_COMMAND:
	{
		HWND frame = GetParent(hwnd);
		return frame != NULL ? SendMessageW(frame, WM_COMMAND, wparam, lparam) : 0;
	}

	case WM_NOTIFY: return iw_status_notify(hwnd, wparam, lparam);

	case IW_WM_FOLDER_CHANGED: iw_status_update_folder(); return 0;

	default: break;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

/* Replaces part 0's text with a string-table entry (the frame's SetStatusText of IDS_*). */
void iw_ui_set_status_text(uint32_t string_id)
{
	const int copied = LoadStringW(iw_status_instance(), string_id, bar.message, IW_STATUS_TEXT_CHARS);
	bar.message_len = copied > 0 ? (size_t)copied : 0;
	bar.message[bar.message_len] = L'\0';
	iw_status_show_message();
}

/* Replaces part 0's text with the given text, cut to the part's capacity. */
void iw_ui_set_status_text_text(iw_wstring text)
{
	const size_t copy = text.len < IW_STATUS_TEXT_CHARS - 1 ? text.len : IW_STATUS_TEXT_CHARS - 1;
	if (copy > 0)
	{
		memcpy(bar.message, text.p, copy * sizeof(wchar_t));
	}
	bar.message[copy] = L'\0';
	bar.message_len = copy;
	iw_status_show_message();
}

iw_status iw_status_attach(HWND frame)
{
	if (frame == NULL || !iw_status_register())
	{
		return IW_FAILED;
	}
	const HINSTANCE instance = iw_status_instance();
	bar.skinned = app.rel != NULL && app.rel->status_style == IW_STATUS_SKINNED_THREE_PARTS;
	bar.window = CreateWindowExW(0, IW_CLASS_STATUS, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0,
	                             0, 0, 0, frame, NULL, instance, NULL);
	if (bar.window == NULL)
	{
		return IW_FAILED;
	}
	app.ui.status_bar = bar.window;
	bar.control = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SBARS_TOOLTIPS,
	                              0, 0, 0, 0, bar.window, NULL, instance, NULL);
	if (bar.control == NULL)
	{
		return IW_FAILED;
	}
	SendMessageW(bar.control, WM_SETFONT, (WPARAM)iw_style_font(IW_FONT_STANDARD), FALSE);
	SendMessageW(bar.control, SB_SIMPLE, FALSE, 0);
	if (bar.skinned)
	{
		ShowWindow(bar.control, SW_HIDE);
	}
	bar.slider = CreateWindowExW(0, TRACKBAR_CLASSW, NULL,
	                             WS_CHILD | WS_CLIPSIBLINGS | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS | TBS_TOOLTIPS, 0, 0,
	                             0, 0, bar.window, NULL, instance, NULL);
	if (bar.slider == NULL)
	{
		return IW_FAILED;
	}
	SendMessageW(bar.slider, TBM_SETPAGESIZE, 0, IW_STATUS_SLIDER_PAGE);
	SendMessageW(bar.slider, TBM_SETLINESIZE, 0, IW_STATUS_SLIDER_LINE);
	if (bar.skinned)
	{
		iw_status_create_folder_bar();
	}
	iw_status_options_changed();
	iw_status_place();
	iw_status_update_folder();
	return IW_OK;
}

HWND iw_status_window(void)
{
	return bar.window;
}

/* The slider's range follows the thumbnail box, and a size of zero or less is the largest box (AppMainFrame.cpp:1580-1591).
   The position is clamped to the range. */
void iw_status_options_changed(void)
{
	if (bar.slider == NULL)
	{
		return;
	}
	int32_t minimum;
	int32_t maximum;
	iw_status_slider_limits(&minimum, &maximum);
	if (app.settings.thumbnail_size <= 0)
	{
		app.settings.thumbnail_size = maximum;
	}
	else if (app.settings.thumbnail_size < minimum)
	{
		app.settings.thumbnail_size = minimum;
	}
	else if (app.settings.thumbnail_size > maximum)
	{
		app.settings.thumbnail_size = maximum;
	}
	SendMessageW(bar.slider, TBM_SETRANGE, TRUE, MAKELONG(minimum, maximum));
	SendMessageW(bar.slider, TBM_SETPOS, TRUE, app.settings.thumbnail_size);
	iw_folder_pane_on_options_changed();
}

/* The slider and the folder bar show in the items modes while the bar shows, and the slider only in Normal thumbnails
   (AppMainFrame.cpp, UpdateToolbarsShown). */
void iw_status_update_visibility(void)
{
	const bool status_shown = !iw_frame_full_screen();
	const bool items = iw_frame_items_mode();
	const bool thumbnails = iw_folder_pane_view() == IW_FOLDER_VIEW_NORMAL;

	if (bar.folder_bar != NULL)
	{
		ShowWindow(bar.folder_bar, status_shown && items ? SW_SHOW : SW_HIDE);
	}
	if (bar.slider != NULL)
	{
		ShowWindow(bar.slider, status_shown && items && thumbnails ? SW_SHOW : SW_HIDE);
	}
	if (bar.window != NULL)
	{
		iw_status_layout_parts();
	}
}

iw_wstring iw_status_format_folder(const iw_status_counts* counts, iw_wslice storage)
{
	if (storage.len == 0) return iw_wstring_make(NULL, 0);
	wchar_t format[256] = {0};
	int written = 0;
	if (counts->searching)
	{
		if (LoadStringW(iw_status_instance(), IDS_STATUS_FOUND, format, 256) > 0)
			written = swprintf(storage.p, storage.len, format, counts->images, counts->files);
	}
	else if (counts->selected > 1)
	{
		wchar_t size_text[64];
		iw_status_size_text(counts->selected_bytes, size_text, 64);
		if (LoadStringW(iw_status_instance(), IDS_IMAGES_FILES_FOLDERS, format, 256) > 0)
			written = swprintf(storage.p, storage.len, format, counts->selected_images, counts->selected, size_text);
	}
	else if (counts->thumbnailing && counts->remaining > 0)
	{
		if (LoadStringW(iw_status_instance(), IDS_STATUS_REMAINING, format, 256) > 0)
			written = swprintf(storage.p, storage.len, format, counts->images, counts->files, counts->remaining / 10);
	}
	else
	{
		wchar_t order[64];
		iw_status_sort_title(counts->sort_key, order, 64);
		if (counts->taken >= IW_STATUS_SECONDS_MIN)
		{
			if (LoadStringW(iw_status_instance(), IDS_STATUS_SECONDS, format, 256) > 0)
				written = swprintf(storage.p, storage.len, format, counts->images, counts->files, order, counts->taken / 10);
		}
		else
		{
			if (LoadStringW(iw_status_instance(), IDS_STATUS_NORMAL, format, 256) > 0)
				written = swprintf(storage.p, storage.len, format, counts->images, counts->files, order);
		}
	}
	const size_t len = written > 0 && (size_t)written < storage.len ? (size_t)written : 0;
	storage.p[len] = L'\0';
	return iw_wstring_make(storage.p, len);
}

static int32_t count_value(size_t count)
{
	return count <= INT32_MAX ? (int32_t)count : INT32_MAX;
}

/* The folder part of the bar (UpdateSelectStatus): the search's count, the selection, or the thumbnail counts and their time. */
void iw_status_update_folder(void)
{
	iw_folder_state* folder = &app.folder;
	iw_status_counts counts = {0};
	size_t selected = 0;
	size_t selected_images = 0;
	iw_folder_selection_status(folder, &selected, &selected_images, &counts.selected_bytes);
	counts.selected = count_value(selected);
	counts.selected_images = count_value(selected_images);
	counts.searching = iw_folder_is_searching(folder);
	iw_lock_enter(&folder->lock);
	counts.files = count_value(folder->item_count);
	counts.images = count_value(folder->image_count);
	counts.taken = (int32_t)((folder->time_last - folder->time_first) / 100u);
	counts.thumbnailing = folder->thumbnailing;
	counts.sort_key = folder->sort_key;
	iw_lock_leave(&folder->lock);
	if (!counts.searching && counts.selected <= 1)
	{
		counts.remaining = iw_folder_time_remaining(folder);
	}
	bar.folder_len = iw_status_format_folder(&counts, (iw_wslice){bar.folder, IW_STATUS_TEXT_CHARS}).len;
	iw_status_invalidate_folder();
}
