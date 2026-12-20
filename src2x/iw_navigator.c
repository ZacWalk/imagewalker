/* ImageWalker 2.0, 2.2 and 2.3 in C: the navigation popup (the legacy CImageNavigation, ViewImageNavigation.h). It opens from the
   Navigate drop-down of the gutter (2.0 and 2.2): a window the size of the navigation thumbnail, centred on the button and kept on
   the screen. Drag from the button or click and then drag within the preview. Escape restores the opening scroll position. */

#include "iw_app.h"
#include "iw_frames.h"

#include "iw_style.h"
#include "iw_ui.h"

#include <windowsx.h>

#include <string.h>

/* The popup's state, one per open popup, on the stack of iw_navigator_track: the window's procedure reaches it through its
   window's user data. */
typedef struct iw_navigator_popup
{
	const iw_nav_source* source;
	RECT scroller;  /* the viewport in the thumbnail's coordinates */
	RECT drawn;     /* the picture in the thumbnail's coordinates */
	iw_size offset; /* the scroller's position less the pointer, so the scroller follows the pointer */
	iw_size thumb;
	iw_size canvas;
	iw_size viewport;
	POINT start_scroll; /* the scroll offset when the popup opened: Escape restores it */
	POINT pressed;
	bool dragging;
	bool opening_press;
	bool moved;
	HWND window;
} iw_navigator_popup;

static bool iw_navigator_class_registered;

static LRESULT CALLBACK iw_navigator_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

static bool iw_navigator_register(void)
{
	WNDCLASSEXW wc;

	if (iw_navigator_class_registered) return true;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = iw_navigator_proc;
	wc.hInstance = app.ui.instance;
	wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
	wc.lpszClassName = IW_CLASS_NAVIGATOR;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
	iw_navigator_class_registered = true;
	return true;
}

static iw_navigator_popup* iw_navigator_of(HWND hwnd)
{
	return (iw_navigator_popup*)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
}

/* The viewport rectangle moves with the pointer, clamped to the thumbnail, and the scroll follows (the legacy OnMouseMove). */
static void iw_navigator_move(iw_navigator_popup* popup, POINT point)
{
	RECT client;
	HDC dc;
	POINT to;

	GetClientRect(popup->window, &client);
	dc = GetDC(popup->window);
	DrawFocusRect(dc, &popup->scroller);
	{
		const int32_t width = popup->scroller.right - popup->scroller.left;
		const int32_t height = popup->scroller.bottom - popup->scroller.top;

		popup->scroller.left = point.x + popup->offset.cx;
		popup->scroller.top = point.y + popup->offset.cy;
		popup->scroller.right = popup->scroller.left + width;
		popup->scroller.bottom = popup->scroller.top + height;
	}
	popup->scroller = iw_frames_clamp_rect(popup->scroller, client);
	DrawFocusRect(dc, &popup->scroller);
	ReleaseDC(popup->window, dc);

	const int32_t range_x = client.right - (popup->scroller.right - popup->scroller.left);
	const int32_t range_y = client.bottom - (popup->scroller.bottom - popup->scroller.top);
	to.x = range_x > 0 ? iw_mul_div(popup->scroller.left, popup->canvas.cx - popup->viewport.cx, range_x) : 0;
	to.y = range_y > 0 ? iw_mul_div(popup->scroller.top, popup->canvas.cy - popup->viewport.cy, range_y) : 0;
	if (popup->source->scroll_to != NULL) popup->source->scroll_to(to);
}

static void iw_navigator_paint(iw_navigator_popup* popup, HDC dc)
{
	RECT client;
	PAINTSTRUCT paint;
	HDC paint_dc = dc != NULL ? dc : BeginPaint(popup->window, &paint);

	GetClientRect(popup->window, &client);
	FillRect(paint_dc, &client, iw_style_brush(iw_style_colours()->window & 0xFFFFFFu));
	if (popup->source->thumb != NULL && popup->source->thumb->page_count != 0)
	{
		iw_draw_page(paint_dc, &popup->source->thumb->pages[0], popup->drawn);
	}
	DrawFocusRect(paint_dc, &popup->scroller);
	if (dc == NULL) EndPaint(popup->window, &paint);
}

static LRESULT CALLBACK iw_navigator_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_navigator_popup* popup = iw_navigator_of(hwnd);

	switch (message)
	{
	case WM_PAINT:
		if (popup != NULL) iw_navigator_paint(popup, NULL);
		return 0;

	case WM_PRINTCLIENT:
		if (popup != NULL && wparam != 0) iw_navigator_paint(popup, (HDC)wparam);
		return 0;

	case WM_ERASEBKGND: return 1;

	case WM_MOUSEMOVE:
		if (popup != NULL && popup->dragging)
		{
			const POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
			if (point.x != popup->pressed.x || point.y != popup->pressed.y) popup->moved = true;
			if (popup->moved) iw_navigator_move(popup, point);
		}
		return 0;

	case WM_LBUTTONDOWN:
		if (popup != NULL)
		{
			const POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
			RECT client;
			GetClientRect(hwnd, &client);
			if (!PtInRect(&client, point)) DestroyWindow(hwnd);
			else
			{
				popup->opening_press = false;
				popup->dragging = true;
				popup->offset.cx = -(popup->scroller.right - popup->scroller.left) / 2;
				popup->offset.cy = -(popup->scroller.bottom - popup->scroller.top) / 2;
				iw_navigator_move(popup, point);
			}
		}
		return 0;

	case WM_LBUTTONUP:
		if (popup != NULL && popup->opening_press && !popup->moved)
		{
			popup->opening_press = false;
			popup->dragging = false;
		}
		else DestroyWindow(hwnd);
		return 0;

	case WM_RBUTTONDOWN:
	case WM_CANCELMODE:
	case WM_CAPTURECHANGED:
		if (popup != NULL) PostMessageW(hwnd, WM_CLOSE, 0, 0);
		return 0;

	case WM_DESTROY:
		if (GetCapture() == hwnd) ReleaseCapture();
		return 0;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

void iw_navigator_track(const iw_nav_source* source, RECT screen_rect)
{
	iw_navigator_popup popup;
	RECT window_rect;
	MSG msg;
	HWND hwnd;
	const int32_t cx = source->thumb != NULL ? source->thumb->width : 0;
	const int32_t cy = source->thumb != NULL ? source->thumb->height : 0;

	if (cx <= 0 || cy <= 0) return;
	if (!iw_navigator_register())
	{
		iw_log_last_error(&app.log, IW_WSTR("Register navigator window"));
		return;
	}
	memset(&popup, 0, sizeof popup);
	popup.source = source;
	popup.thumb.cx = cx;
	popup.thumb.cy = cy;
	popup.canvas = source->canvas;
	popup.viewport = source->client;
	popup.start_scroll = source->scroll;

	/* The window is centred on the button and clamped to the screen. */
	{
		const POINT centre = {(screen_rect.left + screen_rect.right) / 2, (screen_rect.top + screen_rect.bottom) / 2};

		window_rect.left = centre.x - cx / 2;
		window_rect.top = centre.y - cy / 2;
		window_rect.right = window_rect.left + cx;
		window_rect.bottom = window_rect.top + cy;
	}
	const DWORD style = WS_POPUP | WS_BORDER | WS_VISIBLE;
	AdjustWindowRect(&window_rect, style, FALSE);
	MONITORINFO monitor = {.cbSize = sizeof monitor};
	if (GetMonitorInfoW(MonitorFromRect(&screen_rect, MONITOR_DEFAULTTONEAREST), &monitor))
		window_rect = iw_frames_clamp_rect(window_rect, monitor.rcWork);

	{
		const RECT viewport = {source->scroll.x, source->scroll.y, source->scroll.x + source->client.cx,
		                       source->scroll.y + source->client.cy};
		popup.scroller = iw_frames_mul_div_rect(viewport, popup.thumb, popup.canvas);
		if (popup.scroller.right <= popup.scroller.left) popup.scroller.right = popup.scroller.left + 1;
		if (popup.scroller.bottom <= popup.scroller.top) popup.scroller.bottom = popup.scroller.top + 1;
		popup.scroller = iw_frames_clamp_rect(popup.scroller, (RECT){0, 0, cx, cy});
		popup.drawn = iw_frames_mul_div_rect(source->drawn, popup.thumb, popup.canvas);
	}

	hwnd = CreateWindowExW(WS_EX_NOACTIVATE, IW_CLASS_NAVIGATOR, NULL, style, window_rect.left, window_rect.top,
	                       window_rect.right - window_rect.left, window_rect.bottom - window_rect.top, app.ui.main,
	                       NULL, app.ui.instance, NULL);
	if (hwnd == NULL)
	{
		iw_log_last_error(&app.log, IW_WSTR("Create navigator window"));
		return;
	}
	popup.window = hwnd;
	SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)&popup);
	SetCapture(hwnd);
	const bool captured = GetCapture() == hwnd;
	popup.opening_press = captured && (GetKeyState(VK_LBUTTON) & 0x8000) != 0;
	popup.dragging = popup.opening_press;

	{
		POINT pointer;

		GetCursorPos(&pointer);
		ScreenToClient(hwnd, &pointer);
		popup.pressed = pointer;
		popup.offset.cx = popup.scroller.left - pointer.x;
		popup.offset.cy = popup.scroller.top - pointer.y;
	}

	/* The popup's messages come from its own loop until the popup closes or loses the capture. */
	while (IsWindow(hwnd) && (!captured || GetCapture() == hwnd))
	{
		const BOOL result = GetMessageW(&msg, NULL, 0, 0);

		if (result == -1) break;
		if (result == 0)
		{
			PostQuitMessage((int)msg.wParam);
			break;
		}
		if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
		{
			if (source->scroll_to != NULL) source->scroll_to(popup.start_scroll);
			break;
		}
		if (!captured && msg.hwnd != hwnd &&
		    (msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN ||
		     (msg.message == WM_ACTIVATEAPP && msg.wParam == FALSE)))
		{
			DestroyWindow(hwnd);
		}
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (IsWindow(hwnd)) DestroyWindow(hwnd);
}
