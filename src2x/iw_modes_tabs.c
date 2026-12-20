/* ImageWalker 2.0 in C: the mode tab strip, 26 pixels tall across the width, with six tabs (iw_modes.h).

   The legacy CModeTabs (ViewModeTabs.h): six equal tabs, each with its glyph and caption. The active tab is the one whose command
   is checked, a tab whose command is disabled is greyed and does nothing, and a click fires the tab's command with PostMessage
   on button-up, when the pointer is still over the tab it was pressed on. The shared resource IDB_TAB_HIGHLIGHT is 2.0's; the
   other releases have no tab strip, so their builds leave the highlight out and fill the tabs with the button face. */

#include "iw_modes.h"

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_style.h"
#include "iw_toolbar.h"

#include "resource.h"

#include <commctrl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windowsx.h>
#include <windows.h>

#define IW_CLASS_MODE_TABS L"ImageWalkerModeTabs"
#define IW_TABS_COUNT 6
/* The strip's height: kHeight in ViewModeTabs.h. */
#define IW_TABS_HEIGHT 26
/* The glyph and the gap between it and the caption (cxIcon and cxGap). */
#define IW_TABS_GLYPH 16
#define IW_TABS_GAP 4

#ifdef IDB_TAB_HIGHLIGHT
#define IW_TABS_HIGHLIGHT_BITMAP IDB_TAB_HIGHLIGHT
#endif

typedef struct iw_tab_info
{
	const wchar_t* caption;
	uint32_t command;
	int32_t glyph;
} iw_tab_info;

/* The tabs in their order, with the captions the legacy wrote and the glyphs of their commands (ViewModeTabs.h's _tabs). */
static const iw_tab_info iw_tabs[IW_TABS_COUNT] = {
	{L"Image", ID_VIEW_NORMAL, IW_IMAGE_NORMAL},     {L"Metadata", ID_VIEW_DESCRIPTION, IW_IMAGE_METADATA},
	{L"Folders", ID_VIEW_FOLDERS, IW_IMAGE_FOLDERS}, {L"Search", ID_VIEW_SEARCHADVANCED, IW_IMAGE_SEARCH_ADVANCED},
	{L"Edit", ID_VIEW_EDIT, IW_IMAGE_FILTER_COLOR},  {L"Print", ID_VIEW_PRINT, IW_IMAGE_PRINT_PREVIEW},
};

static struct
{
	HWND window;
	bool registered;
	bool tracking_leave;
	int32_t hover;   /* the tab under the pointer, or -1 */
	int32_t pressed; /* the tab the button went down on, or -1 */
	int32_t active;  /* the tab whose command is checked, or -1 */
	bool enabled[IW_TABS_COUNT];
	HBITMAP highlight_bitmap;
	HBRUSH highlight;
} tabs = {.hover = -1, .pressed = -1, .active = -1};

static int32_t iw_modes_tabs_index_of(uint32_t command)
{
	for (int32_t i = 0; i < IW_TABS_COUNT; ++i)
	{
		if (iw_tabs[i].command == command) return i;
	}
	return -1;
}

/* TabFromPoint: the tab a client point is over, or -1 outside the strip. */
static int32_t iw_modes_tabs_from_point(int32_t x, int32_t y)
{
	RECT client;
	GetClientRect(tabs.window, &client);
	if (x < client.left || x >= client.right || y < client.top || y >= client.bottom) return -1;
	const int32_t cx = (client.right - client.left) / IW_TABS_COUNT;
	const int32_t tab = x / (cx > 1 ? cx : 1);
	return tab < IW_TABS_COUNT - 1 ? tab : IW_TABS_COUNT - 1;
}

/* TabRect: the strip divided into equal tabs, the last one running to the right edge. */
static RECT iw_modes_tabs_rect(int32_t tab)
{
	RECT client;
	GetClientRect(tabs.window, &client);
	const int32_t cx = (client.right - client.left) / IW_TABS_COUNT;
	RECT rc;
	rc.left = tab * cx;
	rc.top = 0;
	rc.right = tab == IW_TABS_COUNT - 1 ? client.right : (tab + 1) * cx;
	rc.bottom = client.bottom;
	return rc;
}

/* DrawTab (ViewModeTabs.h:107-174): the active tab is raised and etched on top, a hovered tab is sunken with the highlight, and the
   rest are sunken on the workspace colour. A pressed tab's content moves by one pixel. */
static void iw_modes_tabs_draw(HDC dc, int32_t tab, bool first_tab_of_strip, bool last_tab_of_strip)
{
	RECT rect = iw_modes_tabs_rect(tab);
	const bool active = tab == tabs.active;
	const bool hover = tab == tabs.hover && tab != tabs.active;
	const bool pressed = tab == tabs.pressed;

	if (active)
	{
		DrawEdge(dc, &rect, EDGE_ETCHED, BF_TOP | BF_MIDDLE);
		rect.top++;
		rect.bottom--;
		UINT flags = BF_ADJUST | BF_LEFT | BF_RIGHT;
		if (first_tab_of_strip) flags &= ~(UINT)BF_LEFT;
		if (last_tab_of_strip) flags &= ~(UINT)BF_RIGHT;
		DrawEdge(dc, &rect, EDGE_RAISED, flags);
		rect.top += 2;
	}
	else if (hover)
	{
		UINT flags = BF_ADJUST | BF_LEFT | BF_RIGHT;
		if (!pressed)
		{
			flags = BF_TOP | BF_BOTTOM | BF_ADJUST | (first_tab_of_strip ? BF_LEFT : 0) |
			        (last_tab_of_strip ? BF_RIGHT : 0);
		}
		DrawEdge(dc, &rect, pressed ? EDGE_RAISED : EDGE_SUNKEN, flags);
		if (tabs.highlight != NULL)
		{
			FillRect(dc, &rect, tabs.highlight);
		}
		else
		{
			FillRect(dc, &rect, GetSysColorBrush(COLOR_BTNFACE));
		}
	}
	else
	{
		UINT flags = BF_ADJUST | BF_TOP | BF_BOTTOM;
		if (first_tab_of_strip) flags |= BF_LEFT;
		if (last_tab_of_strip) flags |= BF_RIGHT;
		DrawEdge(dc, &rect, EDGE_SUNKEN, flags);
		FillRect(dc, &rect, GetSysColorBrush(COLOR_APPWORKSPACE));
	}

	InflateRect(&rect, -1, -1);
	if (pressed) OffsetRect(&rect, 1, 1);

	SetBkMode(dc, TRANSPARENT);
	const bool lit = active || hover;
	SetTextColor(dc, !tabs.enabled[tab] ? GetSysColor(COLOR_GRAYTEXT)
	                 : lit              ? GetSysColor(COLOR_BTNTEXT)
	                                    : RGB(255, 255, 255));

	const wchar_t* caption = iw_tabs[tab].caption;
	const size_t length = wcslen(caption);
	SIZE text_size = {0, 0};
	GetTextExtentPoint32W(dc, caption, (int)length, &text_size);

	const int32_t group = IW_TABS_GLYPH + IW_TABS_GAP + text_size.cx;
	const int32_t group_left = rect.left +
	                           (rect.right - rect.left - group > 0 ? (rect.right - rect.left - group) / 2 : 0);
	const int32_t icon_top = rect.top + (rect.bottom - rect.top - IW_TABS_GLYPH > 0
	                                         ? (rect.bottom - rect.top - IW_TABS_GLYPH) / 2
	                                         : 0);

	HIMAGELIST glyphs = iw_toolbar_glyphs();
	if (glyphs != NULL)
	{
		ImageList_Draw(glyphs, iw_tabs[tab].glyph, dc, group_left, icon_top, ILD_TRANSPARENT);
	}

	RECT text = {group_left + IW_TABS_GLYPH + IW_TABS_GAP, rect.top, rect.right - 1, rect.bottom};
	DrawTextW(dc, caption, (int)length, &text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void iw_modes_tabs_paint(HWND window)
{
	PAINTSTRUCT ps;
	HDC dc = BeginPaint(window, &ps);
	if (dc != NULL)
	{
		HGDIOBJ previous = SelectObject(dc, iw_style_font(IW_FONT_STANDARD));
		for (int32_t i = 0; i < IW_TABS_COUNT; ++i)
		{
			iw_modes_tabs_draw(dc, i, i == 0, i == IW_TABS_COUNT - 1);
		}
		SelectObject(dc, previous);
	}
	EndPaint(window, &ps);
}

static void iw_modes_tabs_invalidate(void)
{
	if (tabs.window != NULL) InvalidateRect(tabs.window, NULL, FALSE);
}

static LRESULT CALLBACK iw_modes_tabs_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE:
#ifdef IW_TABS_HIGHLIGHT_BITMAP
		tabs.highlight_bitmap = LoadBitmapW(app.ui.instance, MAKEINTRESOURCEW(IW_TABS_HIGHLIGHT_BITMAP));
		if (tabs.highlight_bitmap != NULL)
		{
			tabs.highlight = CreatePatternBrush(tabs.highlight_bitmap);
		}
#endif
		return 0;

	case WM_DESTROY:
		if (tabs.highlight != NULL)
		{
			DeleteObject(tabs.highlight);
			tabs.highlight = NULL;
		}
		if (tabs.highlight_bitmap != NULL)
		{
			DeleteObject(tabs.highlight_bitmap);
			tabs.highlight_bitmap = NULL;
		}
		tabs.window = NULL;
		return 0;

	case WM_ERASEBKGND: return 1;

	case WM_PAINT: iw_modes_tabs_paint(window); return 0;

	case WM_MOUSEMOVE:
	{
		if (!tabs.tracking_leave)
		{
			TRACKMOUSEEVENT tme;
			memset(&tme, 0, sizeof tme);
			tme.cbSize = sizeof tme;
			tme.dwFlags = TME_LEAVE;
			tme.hwndTrack = window;
			if (TrackMouseEvent(&tme)) tabs.tracking_leave = true;
		}
		const int32_t hover = iw_modes_tabs_from_point(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
		if (tabs.hover != hover)
		{
			tabs.hover = hover;
			iw_modes_tabs_invalidate();
		}
	}
		return 0;

	case WM_MOUSELEAVE:
		tabs.tracking_leave = false;
		if (tabs.pressed == -1 && tabs.hover != -1)
		{
			tabs.hover = -1;
			iw_modes_tabs_invalidate();
		}
		return 0;

	case WM_CAPTURECHANGED:
		if ((HWND)lparam == window) return 0;
		if (tabs.hover != -1 || tabs.pressed != -1)
		{
			tabs.hover = -1;
			tabs.pressed = -1;
			iw_modes_tabs_invalidate();
		}
		return 0;

	case WM_LBUTTONDOWN:
		tabs.pressed = iw_modes_tabs_from_point(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
		if (tabs.pressed == -1 || !tabs.enabled[tabs.pressed])
		{
			tabs.pressed = -1;
			return 0;
		}
		SetCapture(window);
		iw_modes_tabs_invalidate();
		return 0;

	case WM_LBUTTONUP:
	{
		if (tabs.pressed == -1) return 0;
		const int32_t pressed = tabs.pressed;
		tabs.pressed = -1;
		if (GetCapture() == window) ReleaseCapture();
		iw_modes_tabs_invalidate();
		if (iw_modes_tabs_from_point(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)) == pressed && tabs.enabled[pressed])
		{
			PostMessageW(GetParent(window), WM_COMMAND, MAKEWPARAM(iw_tabs[pressed].command, 0), 0);
		}
	}
		return 0;

	default: break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

/* The frame's layout: the strip takes the top of the client area below the chrome rows, across its width, and nothing in full
   screen. */
static void iw_modes_tabs_layout(RECT* client)
{
	if (tabs.window == NULL) return;
	if (app.ui.full_screen)
	{
		ShowWindow(tabs.window, SW_HIDE);
		return;
	}
	const int32_t width = client->right - client->left;
	const int32_t height = IW_TABS_HEIGHT;
	SetWindowPos(tabs.window, HWND_TOP, client->left, client->top, width > 0 ? width : 0, height,
	             SWP_NOACTIVATE | SWP_SHOWWINDOW);
	client->top += height;
}

/* The command table's state for a tab's command: checked makes it the active tab, and enabled greys it out. The command table
   answers each command in turn, so an uncheck only clears the tab that was active. */
static void iw_modes_tabs_apply_state(uint32_t id, bool enabled, bool checked)
{
	const int32_t index = iw_modes_tabs_index_of(id);
	if (index < 0) return;
	tabs.enabled[index] = enabled;
	if (checked)
	{
		tabs.active = index;
	}
	else if (tabs.active == index)
	{
		tabs.active = -1;
	}
	iw_modes_tabs_invalidate();
}

static const iw_modes_hooks iw_modes_tabs_hooks = {
	.layout = iw_modes_tabs_layout,
	.apply_state = iw_modes_tabs_apply_state,
	.favourites_changed = NULL,
};

/* The release's mode_selector entry for 2.0: creates the strip under the frame and registers its hooks. */
iw_status iw_modes_tabs_attach(HWND frame)
{
	if (frame == NULL) return IW_FAILED;
	if (!tabs.registered)
	{
		WNDCLASSEXW wc;
		memset(&wc, 0, sizeof wc);
		wc.cbSize = sizeof wc;
		wc.style = CS_HREDRAW | CS_VREDRAW;
		wc.lpfnWndProc = iw_modes_tabs_proc;
		wc.hInstance = app.ui.instance;
		wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
		wc.lpszClassName = IW_CLASS_MODE_TABS;
		if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return IW_FAILED;
		tabs.registered = true;
	}
	tabs.window = CreateWindowExW(0, IW_CLASS_MODE_TABS, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 0, 0,
	                              frame, NULL, app.ui.instance, NULL);
	if (tabs.window == NULL) return IW_FAILED;
	for (int32_t i = 0; i < IW_TABS_COUNT; ++i)
	{
		tabs.enabled[i] = true;
	}
	iw_modes_register(&iw_modes_tabs_hooks);
	return IW_OK;
}
