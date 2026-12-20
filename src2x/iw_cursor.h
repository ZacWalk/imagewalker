/* ImageWalker 2.0, 2.2 and 2.3 in C: hiding the mouse pointer while the user is idle, over a picture only.

   The historical implementations used ShowCursor(FALSE), a counter that no window scopes, so the pointer could stay hidden
   over other applications and nothing restored it. WM_SETCURSOR has none of that: returning TRUE after SetCursor(NULL)
   hides the pointer only while it is over our own client area, and every other window sets its own cursor. Idle time is
   measured with GetLastInputInfo across the session. Implementations are in iw_cursor.c. */

#ifndef IW_CURSOR_H
#define IW_CURSOR_H

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The hiding state of one pane. */
typedef struct iw_cursor_hide
{
	bool hidden;
} iw_cursor_hide;

/* Drive from the owning window's timer. Hides the pointer when hiding is enabled and the session has been idle for
   idle_delay_ms, and shows it again otherwise. Returns true when the state changed. */
bool iw_cursor_update(iw_cursor_hide* hide, HWND window, bool enabled, uint32_t idle_delay_ms);
/* Shows the pointer now. Returns true when it was hidden. */
bool iw_cursor_show(iw_cursor_hide* hide, HWND window);
/* WM_SETCURSOR for the window. True when the message was consumed, in which case the window must return TRUE without
   calling DefWindowProc. */
bool iw_cursor_on_set_cursor(const iw_cursor_hide* hide, HWND window, WPARAM wparam, LPARAM lparam);
bool iw_cursor_is_hidden(const iw_cursor_hide* hide);

#ifdef __cplusplus
}
#endif

#endif
