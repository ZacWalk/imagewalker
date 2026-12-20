/* ImageWalker 2.0, 2.2 and 2.3 in C: hiding the pointer while the session is idle, over a picture only. The contract is
   iw_cursor.h; the rules are the legacy CCursorAutoHide of cursorautohide.h: WM_SETCURSOR hides the pointer over our own
   client area, and idle time comes from GetLastInputInfo across the session. */

#include "iw_cursor.h"

static uint32_t idle_milliseconds(void)
{
	LASTINPUTINFO info;
	info.cbSize = sizeof info;
	info.dwTime = 0;
	if (!GetLastInputInfo(&info)) return 0;
	return (uint32_t)(GetTickCount() - info.dwTime); /* unsigned arithmetic, so a tick wrap is harmless */
}

static bool cursor_is_over(HWND window)
{
	POINT point;
	if (!GetCursorPos(&point)) return false;
	const HWND at = WindowFromPoint(point);
	return at == window || IsChild(window, at);
}

/* Records the new state. When the pointer is over the window it is asked for its cursor at once: a stationary pointer
   would otherwise get no WM_SETCURSOR until it moved. */
static bool set_hidden(iw_cursor_hide* hide, HWND window, bool hidden)
{
	if (hide->hidden == hidden) return false;
	hide->hidden = hidden;
	if (IsWindow(window) && cursor_is_over(window))
		SendMessageW(window, WM_SETCURSOR, (WPARAM)window, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
	return true;
}

bool iw_cursor_update(iw_cursor_hide* hide, HWND window, bool enabled, uint32_t idle_delay_ms)
{
	return set_hidden(hide, window, enabled && idle_milliseconds() >= idle_delay_ms);
}

bool iw_cursor_show(iw_cursor_hide* hide, HWND window)
{
	return set_hidden(hide, window, false);
}

bool iw_cursor_on_set_cursor(const iw_cursor_hide* hide, HWND window, WPARAM wparam, LPARAM lparam)
{
	if (!hide->hidden || (HWND)wparam != window || LOWORD(lparam) != HTCLIENT) return false;
	SetCursor(NULL);
	return true;
}

bool iw_cursor_is_hidden(const iw_cursor_hide* hide)
{
	return hide->hidden;
}
