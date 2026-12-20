/* ImageWalker 2.0, 2.2 and 2.3 in C: the About box (ViewAboutDlg.h, IDD_ABOUT).

   The title is the release's name, "released" and its year, then a line feed and the copyright line. The details are the
   release's first sentence, the free software line, the build (64-bit or 32-bit, from _WIN64) and the build date. The
   three links are static controls the box subclasses: the text is drawn in the link colour, underlined, with the hand
   cursor, and a click opens the address with the shell. A link visited in this box draws in the visited colour, as the
   WTL CHyperLink did. The colours come from the Internet Explorer settings when the user has them, as CHyperLink reads them. */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_sys.h"

#include "resource.h"

#include <commctrl.h>
#include <shellapi.h>
#include <windows.h>

#define IW_ABOUT_TEXT_CAP 1024

typedef struct iw_about_link
{
	HWND window;
	iw_wstring label;
	iw_wstring url;
	COLORREF colour;
	COLORREF visited_colour;
	bool visited;
	HFONT font; /* the window's font, underlined; freed with the window */
	RECT area;  /* the measured text: the drawing and the click area */
} iw_about_link;

typedef struct iw_about
{
	wchar_t title[IW_ABOUT_TEXT_CAP];
	wchar_t details[IW_ABOUT_TEXT_CAP];
	iw_about_link links[3];
} iw_about;

/* The colour of an Internet Explorer setting, "R,G,B" in decimal, or the fallback when the user has none (CHyperLink's
   _ParseColorString). */
static COLORREF iw_about_registry_colour(const wchar_t* name, COLORREF fallback)
{
	HKEY key;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Internet Explorer\\Settings", 0, KEY_QUERY_VALUE,
	                  &key) != ERROR_SUCCESS)
	{
		return fallback;
	}

	wchar_t value[64];
	DWORD bytes = sizeof value;
	DWORD type = 0;
	COLORREF colour = fallback;
	if (RegQueryValueExW(key, name, NULL, &type, (LPBYTE)value, &bytes) == ERROR_SUCCESS && type == REG_SZ)
	{
		const size_t length = wcsnlen(value, sizeof value / sizeof value[0]);
		int parts[3];
		size_t start = 0;
		bool ok = true;
		for (size_t i = 0; i < 2 && ok; ++i)
		{
			size_t end = start;
			while (end < length && value[end] != L',') ++end;
			if (end >= length) ok = false;
			else
			{
				parts[i] = iw_parse_long((iw_wstring){value + start, end - start});
				start = end + 1;
			}
		}
		if (ok && start < length)
		{
			parts[2] = iw_parse_long((iw_wstring){value + start, length - start});
			colour = RGB((BYTE)parts[0], (BYTE)parts[1], (BYTE)parts[2]);
		}
	}
	RegCloseKey(key);
	return colour;
}

/* The measured text of the link, placed as the static's alignment places it: centred or right, else left. */
static void iw_about_link_measure(iw_about_link* link)
{
	RECT client;
	GetClientRect(link->window, &client);

	HDC dc = GetDC(link->window);
	HFONT old = (HFONT)SelectObject(dc, link->font);
	RECT measured = client;
	DrawTextW(dc, link->label.p, (int)link->label.len, &measured, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
	SelectObject(dc, old);
	ReleaseDC(link->window, dc);

	const LONG_PTR style = GetWindowLongPtrW(link->window, GWL_STYLE);
	int dx = 0;
	if ((style & SS_CENTER) != 0) dx = (client.right - measured.right) / 2;
	else if ((style & SS_RIGHT) != 0) dx = client.right - measured.right;
	OffsetRect(&measured, dx, 0);
	link->area = measured;
}

static void iw_about_link_paint(iw_about_link* link)
{
	PAINTSTRUCT ps;
	HDC dc = BeginPaint(link->window, &ps);
	RECT client;
	GetClientRect(link->window, &client);
	FillRect(dc, &client, GetSysColorBrush(COLOR_BTNFACE));

	const LONG_PTR style = GetWindowLongPtrW(link->window, GWL_STYLE);
	UINT format = DT_LEFT;
	if ((style & SS_CENTER) != 0) format = DT_CENTER;
	else if ((style & SS_RIGHT) != 0) format = DT_RIGHT;

	SetBkMode(dc, TRANSPARENT);
	const bool enabled = IsWindowEnabled(link->window) != FALSE;
	SetTextColor(dc, enabled ? (link->visited ? link->visited_colour : link->colour) : GetSysColor(COLOR_GRAYTEXT));
	HFONT old = (HFONT)SelectObject(dc, link->font);
	DrawTextW(dc, link->label.p, (int)link->label.len, &link->area, format | DT_WORDBREAK);
	SelectObject(dc, old);
	EndPaint(link->window, &ps);
}

static void iw_about_link_open(iw_about_link* link)
{
	const HINSTANCE result = ShellExecuteW(NULL, L"open", link->url.p, NULL, NULL, SW_SHOWNORMAL);
	if ((INT_PTR)result > 32)
	{
		link->visited = true;
		InvalidateRect(link->window, NULL, FALSE);
	}
}

static LRESULT CALLBACK iw_about_link_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                           DWORD_PTR data)
{
	iw_about_link* link = (iw_about_link*)data;
	switch (message)
	{
	case WM_SETCURSOR: SetCursor(LoadCursorW(NULL, IDC_HAND)); return TRUE;

	case WM_PAINT: iw_about_link_paint(link); return 0;

	case WM_LBUTTONUP:
	{
		POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
		if (PtInRect(&link->area, point)) iw_about_link_open(link);
		return 0;
	}

	case WM_NCDESTROY:
		RemoveWindowSubclass(window, iw_about_link_proc, id);
		if (link->font != NULL)
		{
			DeleteObject(link->font);
			link->font = NULL;
		}
		break;
	}
	return DefSubclassProc(window, message, wparam, lparam);
}

/* Subclasses a static control as a link: its font is the window's font, underlined, and it is measured once. */
static void iw_about_link_attach(iw_about_link* link, HWND window, iw_wstring label, iw_wstring url, UINT_PTR id,
                                 COLORREF colour, COLORREF visited_colour)
{
	link->window = window;
	link->label = label;
	link->url = url;
	link->colour = colour;
	link->visited_colour = visited_colour;
	link->visited = false;

	HFONT base = (HFONT)SendMessageW(window, WM_GETFONT, 0, 0);
	if (base == NULL) base = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
	LOGFONTW lf;
	memset(&lf, 0, sizeof lf);
	GetObjectW(base, sizeof lf, &lf);
	lf.lfUnderline = 1;
	link->font = CreateFontIndirectW(&lf);

	SetWindowSubclass(window, iw_about_link_proc, id, (DWORD_PTR)link);
	iw_about_link_measure(link);
}

static INT_PTR CALLBACK iw_about_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_about* about = (iw_about*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
	{
		about = (iw_about*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)about);
		iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));

		SetDlgItemTextW(dialog, IDC_TITLE, about->title);
		SetDlgItemTextW(dialog, IDC_ABOUT_DETAILS, about->details);

		const COLORREF blue = RGB(0, 0, 255);
		const COLORREF purple = RGB(128, 0, 128);
		const COLORREF link_colour = iw_about_registry_colour(L"Anchor Color", blue);
		const COLORREF visited = iw_about_registry_colour(L"Anchor Color Visited", purple);

		iw_about_link_attach(&about->links[0], GetDlgItem(dialog, IDC_WEB_PAGE), IW_WSTR("www.ImageWalker.com"),
		                     IW_WSTR("www.ImageWalker.com"), 1, link_colour, visited);
		iw_about_link_attach(&about->links[1], GetDlgItem(dialog, IDC_SOURCE_PAGE),
		                     IW_WSTR("github.com/ZacWalk/imagewalker"),
		                     IW_WSTR("https://github.com/ZacWalk/imagewalker"), 2, link_colour, visited);
		iw_about_link_attach(&about->links[2], GetDlgItem(dialog, IDC_THEME_SONG), app.rel->about_song,
		                     app.rel->about_link, 3, link_colour, visited);
		return TRUE;
	}

	case WM_COMMAND:
		if (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL)
		{
			EndDialog(dialog, LOWORD(wparam));
			return TRUE;
		}
		return FALSE;
	}
	return FALSE;
}

void iw_dlg_about(HWND owner)
{
	iw_about about;
	memset(&about, 0, sizeof about);

	swprintf_s(about.title, IW_ABOUT_TEXT_CAP, L"%.*ls - released %u\nCopyright \x00A9 Zac Walker",
	           (int)app.rel->name.len, app.rel->name.p, app.rel->year);

#if defined(_WIN64)
	static const wchar_t bits[] = L"64-bit build of ";
#else
	static const wchar_t bits[] = L"32-bit build of ";
#endif
	swprintf_s(about.details, IW_ABOUT_TEXT_CAP,
	           L"%.*ls\r\n\r\nFree software. No registration, no reminders, no limits. %ls%hs.",
	           (int)app.rel->about_details.len, app.rel->about_details.p, bits, __DATE__);

	DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_ABOUT), owner, iw_about_proc, (LPARAM)&about);
}
