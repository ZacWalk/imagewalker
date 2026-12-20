#ifndef IW_LEGACY_DRAG_BADGE_H
#define IW_LEGACY_DRAG_BADGE_H

#include <windows.h>
#include <wchar.h>

static inline HWND iw_legacy_drag_badge(HWND owner, const wchar_t* name, size_t count)
{
	if (count == 0 || !IsWindowVisible(owner)) return NULL;
	wchar_t number[48];
	const wchar_t* text = name;
	if (count != 1 || text == NULL || text[0] == L'\0')
	{
		if (swprintf(number, sizeof number / sizeof number[0], count == 1 ? L"%zu item" : L"%zu items", count) <= 0)
			return NULL;
		text = number;
	}
	HWND badge = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT, L"STATIC",
	                            text, WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS,
	                            0, 0, 200, 24, owner, NULL, GetModuleHandleW(NULL), NULL);
	if (badge == NULL) return NULL;
	SetLayeredWindowAttributes(badge, 0, 240, LWA_ALPHA);
	const HGDIOBJ font = GetStockObject(DEFAULT_GUI_FONT);
	SendMessageW(badge, WM_SETFONT, (WPARAM)font, 0);
	HDC dc = GetDC(badge);
	if (dc != NULL)
	{
		const HGDIOBJ old_font = SelectObject(dc, font);
		SIZE size;
		if (GetTextExtentPoint32W(dc, text, lstrlenW(text), &size) && size.cx < 180)
		{
			SetWindowPos(badge, NULL, 0, 0, size.cx + 20, 24, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		}
		SelectObject(dc, old_font);
		ReleaseDC(badge, dc);
	}
	return badge;
}

static inline void iw_legacy_drag_badge_follow(HWND badge)
{
	POINT cursor;
	if (badge != NULL && GetCursorPos(&cursor))
	{
		SetWindowPos(badge, HWND_TOPMOST, cursor.x + 18, cursor.y + 20, 0, 0,
		             SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	}
}

#endif
