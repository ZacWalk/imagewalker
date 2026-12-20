/* ImageWalker 2.0, 2.2 and 2.3 in C: the menu bar, its popups and their labels (iw_menu.h).

   The labels follow the legacy's ConstructMenuString and UpdateMenuStrings (AppCommands.h). A tracked popup has its items
   owner-drawn for the length of the track (the legacy converted them the same way), with the record of each item as its
   item data, and its original labels are put back when the track ends. */

#include "iw_menu.h"

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_style.h"
#include "iw_toolbar.h"

#include "resource.h"

#include <commctrl.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <windows.h>

#define IW_MENU_LABEL_CHARS 512
#define IW_MENU_NAME_CHARS 64
#define IW_MENU_MNEMONICS 512u
#define IW_MENU_ACCELS 256u
#define IW_MENU_ITEM_CELL 20  /* the icon cell of a popup item, in pixels at 96 dpi: the legacy's 20 by 20 */
#define IW_MENU_BAR_PAD 8     /* padding either side of a title in the bar, at 96 dpi */
#define IW_MENU_BAR_HEIGHT 24 /* the bar's height at 96 dpi: TB_GETBUTTONSIZE answers it less the chrome's two pixels */
#define IW_MENU_SEPARATOR 6

/* The mnemonics a menu tree has used: the legacy's mapShortcuts. */
typedef struct iw_menu_mnemonics
{
	wchar_t used[IW_MENU_MNEMONICS];
	size_t count;
} iw_menu_mnemonics;

/* One accelerator of the frame's table, in the table's order. */
typedef struct iw_menu_accel
{
	uint8_t virt;
	uint16_t key;
	uint16_t cmd;
} iw_menu_accel;

/* The item data of an owner-drawn popup item while its popup is tracked. */
typedef struct iw_menu_record
{
	uint32_t id;
	int32_t image;
	UINT original_type;
	bool separator;
	bool popup;
	HMENU sub;
	const wchar_t* label; /* the item's label as it was before the track, in the track's arena */
	size_t label_len;
} iw_menu_record;

/* A menu converted for the track, so its labels can be put back. */
typedef struct iw_menu_converted
{
	HMENU menu;
	size_t count;
	iw_menu_record* records;
	struct iw_menu_converted* next;
} iw_menu_converted;

static struct
{
	HWND frame;
	HWND bar;
	HMENU menu;
	HACCEL accel;
	iw_menu_accel accels[IW_MENU_ACCELS];
	size_t accel_count;
	iw_arena track; /* the records of the tracked popups: taken at the track's start and given back at its end */
	iw_menu_converted* converted;
	HHOOK cbt;
	HHOOK msg_filter;
	bool tracking;
	bool bar_tracking;   /* true while tracking a top-level menu from the command bar */
	bool cues;
	bool hover_tracked;  /* TrackMouseEvent(TME_LEAVE) is active on the bar */
	bool selected_popup; /* true while the highlighted menu item is an enabled submenu */
	int submenu_depth;   /* open nested submenus beneath the bar's top-level popup */
	int tracked;         /* the top-level item whose popup is tracked, or -1 */
	int hot;             /* the top-level item shown highlighted, or -1 */
	int next_tracked;    /* top-level item to switch to once the current track ends, or -1 */
	POINT last_mouse;    /* last screen cursor position seen by the menu message filter */
	bool class_registered;
} iw_menu_state;

static const iw_colours* iw_menu_colours(void)
{
	return iw_style_colours();
}

/* The labels. ----------------------------------------------------------------------------------------------------- */

static bool iw_menu_mnemonic_used(const iw_menu_mnemonics* set, wchar_t ch)
{
	for (size_t i = 0; i < set->count; ++i)
	{
		if (set->used[i] == ch) return true;
	}
	return false;
}

static void iw_menu_mnemonic_add(iw_menu_mnemonics* set, wchar_t ch)
{
	if (set->count < IW_MENU_MNEMONICS) set->used[set->count++] = ch;
}

static size_t iw_menu_append(wchar_t* out, size_t at, size_t cap, const wchar_t* text, size_t length)
{
	for (size_t i = 0; i < length && at + 1 < cap; ++i) out[at++] = text[i];
	out[at] = L'\0';
	return at;
}

static size_t iw_menu_append_string(wchar_t* out, size_t at, size_t cap, uint32_t string_id)
{
	wchar_t text[IW_MENU_NAME_CHARS];
	const int n = LoadStringW(app.ui.instance, string_id, text, IW_MENU_NAME_CHARS);
	return iw_menu_append(out, at, cap, text, n > 0 ? (size_t)n : 0);
}

/* The legacy's ConstructMenuString: the text up to its tab, with an ampersand before the first character not yet used
   in the tree (spaces skipped, case sensitive), then the accelerators of the command, the first after a tab. */
static size_t iw_menu_construct(const wchar_t* in, size_t length, uint32_t id, iw_menu_mnemonics* set, wchar_t* out,
                                size_t cap)
{
	size_t at = 0;
	bool inserted = false;
	out[0] = L'\0';
	for (size_t i = 0; i < length; ++i)
	{
		const wchar_t ch = in[i];
		if (ch == L'&') continue;
		if (ch == L'\t') break;
		if (!inserted && ch != L' ' && !iw_menu_mnemonic_used(set, ch))
		{
			at = iw_menu_append(out, at, cap, L"&", 1);
			iw_menu_mnemonic_add(set, ch);
			inserted = true;
		}
		at = iw_menu_append(out, at, cap, &ch, 1);
	}

	bool first = true;
	for (size_t k = 0; k < iw_menu_state.accel_count; ++k)
	{
		const iw_menu_accel* accel = &iw_menu_state.accels[k];
		if (accel->cmd != id) continue;
		if (first)
		{
			at = iw_menu_append(out, at, cap, L"\t", 1);
		}
		else
		{
			at = iw_menu_append(out, at, cap, L" ", 1);
			at = iw_menu_append_string(out, at, cap, IDS_OR);
			at = iw_menu_append(out, at, cap, L" ", 1);
		}
		if (accel->virt & FALT) at = iw_menu_append_string(out, at, cap, IDS_ALT_PLUS);
		if (accel->virt & FCONTROL) at = iw_menu_append_string(out, at, cap, IDS_CTRL_PLUS);
		if (accel->virt & FSHIFT) at = iw_menu_append_string(out, at, cap, IDS_SHIFT_PLUS);

		if (accel->virt & FVIRTKEY)
		{
			wchar_t name[IW_MENU_NAME_CHARS];
			UINT scan = MapVirtualKeyW(accel->key, 0) << 16;
			if (accel->key <= 0x30 && accel->key != VK_SPACE) scan |= (1u << 24);
			const int n = GetKeyNameTextW((LONG)scan, name, IW_MENU_NAME_CHARS);
			at = iw_menu_append(out, at, cap, name, n > 0 ? (size_t)n : 0);
		}
		else
		{
			const wchar_t single = (wchar_t)accel->key;
			at = iw_menu_append(out, at, cap, &single, 1);
		}
		first = false;
	}
	return at;
}

/* The items of a popup and its submenus, labelled with one set of mnemonics (the legacy's UpdateMenuShortcuts). */
static void iw_menu_label_tree(HMENU menu, iw_menu_mnemonics* set)
{
	const int count = GetMenuItemCount(menu);
	for (int i = 0; i < count; ++i)
	{
		MENUITEMINFOW info;
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.fMask = MIIM_FTYPE | MIIM_ID | MIIM_SUBMENU;
		if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &info) || (info.fType & MFT_SEPARATOR) != 0) continue;

		wchar_t in[IW_MENU_LABEL_CHARS];
		wchar_t out[IW_MENU_LABEL_CHARS];
		const int n = GetMenuStringW(menu, (UINT)i, in, IW_MENU_LABEL_CHARS, MF_BYPOSITION);
		if (n <= 0) continue;
		iw_menu_construct(in, (size_t)n, info.wID, set, out, IW_MENU_LABEL_CHARS);
		if (info.hSubMenu != NULL)
		{
			ModifyMenuW(menu, (UINT)i, MF_BYPOSITION | MF_POPUP, (UINT_PTR)info.hSubMenu, out);
			iw_menu_label_tree(info.hSubMenu, set);
		}
		else
		{
			ModifyMenuW(menu, (UINT)i, MF_BYPOSITION | MF_STRING, info.wID, out);
		}
	}
}

/* The frame's menu bar: each title takes its own mnemonic set, the bar's titles share one (the legacy's UpdateMenuStrings). */
static void iw_menu_label_bar(HMENU bar)
{
	iw_menu_mnemonics bar_set;
	memset(&bar_set, 0, sizeof bar_set);
	const int count = GetMenuItemCount(bar);
	for (int i = 0; i < count; ++i)
	{
		MENUITEMINFOW info;
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.fMask = MIIM_ID | MIIM_SUBMENU;
		if (!GetMenuItemInfoW(bar, (UINT)i, TRUE, &info)) continue;

		wchar_t in[IW_MENU_LABEL_CHARS];
		wchar_t out[IW_MENU_LABEL_CHARS];
		const int n = GetMenuStringW(bar, (UINT)i, in, IW_MENU_LABEL_CHARS, MF_BYPOSITION);
		if (n <= 0) continue;
		iw_menu_construct(in, (size_t)n, 0, &bar_set, out, IW_MENU_LABEL_CHARS);
		if (info.hSubMenu != NULL)
		{
			ModifyMenuW(bar, (UINT)i, MF_BYPOSITION | MF_POPUP, (UINT_PTR)info.hSubMenu, out);
			iw_menu_mnemonics popup_set;
			memset(&popup_set, 0, sizeof popup_set);
			iw_menu_label_tree(info.hSubMenu, &popup_set);
		}
		else
		{
			ModifyMenuW(bar, (UINT)i, MF_BYPOSITION | MF_STRING, info.wID, out);
		}
	}
}

static void iw_menu_load_accelerators(void)
{
	iw_menu_state.accel_count = 0;
	if (iw_menu_state.accel == NULL) return;
	ACCEL table[IW_MENU_ACCELS];
	const int count = CopyAcceleratorTableW(iw_menu_state.accel, table, (int)IW_MENU_ACCELS);
	for (int i = 0; i < count && iw_menu_state.accel_count < IW_MENU_ACCELS; ++i)
	{
		iw_menu_accel* accel = &iw_menu_state.accels[iw_menu_state.accel_count++];
		accel->virt = table[i].fVirt;
		accel->key = table[i].key;
		accel->cmd = table[i].cmd;
	}
}

/* The bar. -------------------------------------------------------------------------------------------------------- */

static int iw_menu_top_count(void)
{
	return iw_menu_state.menu != NULL ? GetMenuItemCount(iw_menu_state.menu) : 0;
}

/* The text of a title with its ampersands and tab, as the bar draws it. */
static size_t iw_menu_title(int index, wchar_t* out, size_t cap)
{
	wchar_t in[IW_MENU_LABEL_CHARS];
	const int n = GetMenuStringW(iw_menu_state.menu, (UINT)index, in, IW_MENU_LABEL_CHARS, MF_BYPOSITION);
	size_t at = 0;
	out[0] = L'\0';
	for (int i = 0; i < n && at + 1 < cap; ++i)
	{
		if (in[i] == L'\t') break;
		out[at++] = in[i];
	}
	out[at] = L'\0';
	return at;
}

static RECT iw_menu_title_rect(HDC dc, int index, int* x_out)
{
	wchar_t text[IW_MENU_LABEL_CHARS];
	const size_t n = iw_menu_title(index, text, IW_MENU_LABEL_CHARS);
	RECT measure = {0, 0, 0, 0};
	DrawTextW(dc, text, (int)n, &measure, DT_CALCRECT | DT_SINGLELINE);
	const int pad = iw_ui_px(IW_MENU_BAR_PAD);
	RECT out = {*x_out, 0, *x_out + (measure.right - measure.left) + 2 * pad, 0};
	*x_out = out.right;
	return out;
}

static int iw_menu_title_at(int x)
{
	HDC dc = GetDC(iw_menu_state.bar);
	HFONT font = iw_style_font(IW_FONT_STANDARD);
	HGDIOBJ old = SelectObject(dc, font);
	int left = 0;
	int hit = -1;
	const int count = iw_menu_top_count();
	for (int i = 0; i < count; ++i)
	{
		const RECT rc = iw_menu_title_rect(dc, i, &left);
		if (x >= rc.left && x < rc.right)
		{
			hit = i;
			break;
		}
	}
	SelectObject(dc, old);
	ReleaseDC(iw_menu_state.bar, dc);
	return hit;
}

static void iw_menu_paint_bar(HWND bar)
{
	PAINTSTRUCT ps;
	HDC dc = BeginPaint(bar, &ps);
	RECT client;
	GetClientRect(bar, &client);
	const iw_colours* colours = iw_menu_colours();
	iw_frame_paint_chrome_background(bar, dc);

	HFONT font = iw_style_font(IW_FONT_STANDARD);
	HGDIOBJ old = SelectObject(dc, font);
	SetBkMode(dc, TRANSPARENT);
	const int count = iw_menu_top_count();
	int left = 0;
	for (int i = 0; i < count; ++i)
	{
		RECT rc = iw_menu_title_rect(dc, i, &left);
		rc.top = client.top;
		rc.bottom = client.bottom;
		const bool shown = i == iw_menu_state.hot || i == iw_menu_state.tracked;
		SetTextColor(dc, shown ? colours->highlight_text : colours->window_text);
		if (shown)
		{
			HBRUSH brush = CreateSolidBrush(colours->highlight);
			FillRect(dc, &rc, brush);
			DeleteObject(brush);
		}
		wchar_t text[IW_MENU_LABEL_CHARS];
		const size_t n = iw_menu_title(i, text, IW_MENU_LABEL_CHARS);
		UINT flags = DT_CENTER | DT_VCENTER | DT_SINGLELINE;
		if (!iw_menu_state.cues) flags |= DT_HIDEPREFIX;
		DrawTextW(dc, text, (int)n, &rc, flags);
	}
	SelectObject(dc, old);
	EndPaint(bar, &ps);
}

/* The popup tracking. -------------------------------------------------------------------------------------------- */

static void iw_menu_convert(HMENU menu)
{
	for (const iw_menu_converted* c = iw_menu_state.converted; c != NULL; c = c->next)
	{
		if (c->menu == menu) return; /* already converted for this track */
	}
	const int count = GetMenuItemCount(menu);
	if (count <= 0) return;

	iw_menu_converted* entry = (iw_menu_converted*)iw_arena_alloc(&iw_menu_state.track, sizeof *entry, sizeof(void*));
	iw_menu_record* records = (iw_menu_record*)iw_arena_array(&iw_menu_state.track, (size_t)count, sizeof *records,
	                                                          sizeof(void*));
	if (entry == NULL || records == NULL) return;
	entry->menu = menu;
	entry->count = (size_t)count;
	entry->records = records;
	entry->next = iw_menu_state.converted;
	iw_menu_state.converted = entry;

	for (int i = 0; i < count; ++i)
	{
		MENUITEMINFOW info;
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.fMask = MIIM_FTYPE | MIIM_ID | MIIM_SUBMENU;
		if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &info)) continue;

		iw_menu_record* record = &records[i];
		record->id = info.wID;
		record->original_type = info.fType;
		record->separator = (info.fType & MFT_SEPARATOR) != 0;
		record->popup = !record->separator && info.hSubMenu != NULL;
		record->sub = info.hSubMenu;
		record->image = IW_IMAGE_NONE;

		if (!record->separator)
		{
			wchar_t in[IW_MENU_LABEL_CHARS];
			const int n = GetMenuStringW(menu, (UINT)i, in, IW_MENU_LABEL_CHARS, MF_BYPOSITION);
			wchar_t* label = (wchar_t*)iw_arena_alloc_uninit(&iw_menu_state.track, ((size_t)n + 1) * sizeof(wchar_t),
			                                                 sizeof(wchar_t));
			if (label == NULL) continue;
			memcpy(label, in, (size_t)(n > 0 ? n : 0) * sizeof(wchar_t));
			label[n > 0 ? n : 0] = L'\0';
			record->label = label;
			record->label_len = (size_t)(n > 0 ? n : 0);
			const iw_command* row = info.hSubMenu == NULL ? iw_command_find(info.wID) : NULL;
			if (row != NULL) record->image = row->image;
		}

		MENUITEMINFOW set;
		memset(&set, 0, sizeof set);
		set.cbSize = sizeof set;
		set.fMask = MIIM_FTYPE | MIIM_DATA;
		set.fType = info.fType | MFT_OWNERDRAW;
		set.dwItemData = (ULONG_PTR)record;
		SetMenuItemInfoW(menu, (UINT)i, TRUE, &set);
	}
}

static void iw_menu_restore(void)
{
	for (iw_menu_converted* c = iw_menu_state.converted; c != NULL; c = c->next)
	{
		for (size_t i = 0; i < c->count; ++i)
		{
			const iw_menu_record* record = &c->records[i];
			if (!record->separator && record->label == NULL) continue;
			MENUITEMINFOW set;
			memset(&set, 0, sizeof set);
			set.cbSize = sizeof set;
			set.fMask = MIIM_FTYPE | MIIM_DATA;
			set.fType = record->original_type & ~(UINT)MFT_OWNERDRAW;
			set.dwItemData = 0;
			if (!record->separator)
			{
				set.fMask |= MIIM_STRING;
				set.dwTypeData = (LPWSTR)record->label;
			}
			SetMenuItemInfoW(c->menu, (UINT)i, TRUE, &set);
		}
	}
	iw_menu_state.converted = NULL;
}

static LRESULT CALLBACK iw_menu_flat_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                          DWORD_PTR data)
{
	(void)id;
	(void)data;
	if (message == WM_NCPAINT)
	{
		/* The flat menu: outer border emphasized from the menu colour, inner border in the menu colour. */
		RECT window;
		GetWindowRect(hwnd, &window);
		OffsetRect(&window, -window.left, -window.top);
		HDC dc = GetWindowDC(hwnd);
		if (dc != NULL)
		{
			const COLORREF menu_bg = iw_menu_colours()->menu_background;
			HBRUSH border = CreateSolidBrush(iw_style_emphasize(menu_bg, 32));
			FillRect(dc, &window, border);
			DeleteObject(border);
			InflateRect(&window, -1, -1);
			HBRUSH inner = CreateSolidBrush(menu_bg);
			FillRect(dc, &window, inner);
			DeleteObject(inner);
			ReleaseDC(hwnd, dc);
		}
		return 0;
	}
	if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, iw_menu_flat_proc, 1);
	return DefSubclassProc(hwnd, message, wparam, lparam);
}

static LRESULT CALLBACK iw_menu_cbt(int code, WPARAM wparam, LPARAM lparam)
{
	if (code == HCBT_CREATEWND)
	{
		wchar_t name[8];
		HWND hwnd = (HWND)wparam;
		if (GetClassNameW(hwnd, name, 8) > 0 && wcscmp(name, L"#32768") == 0)
		{
			SetWindowSubclass(hwnd, iw_menu_flat_proc, 1, 0);
		}
	}
	return CallNextHookEx(iw_menu_state.cbt, code, wparam, lparam);
}

static bool iw_menu_track_ex(HWND owner, HMENU menu, UINT flags, int x, int y, const TPMPARAMS* params)
{
	if (menu == NULL) return false;
	const iw_arena_mark mark = iw_arena_save(&iw_menu_state.track);
	iw_menu_state.tracking = true;
	iw_menu_state.cbt = SetWindowsHookExW(WH_CBT, iw_menu_cbt, NULL, GetCurrentThreadId());
	iw_menu_convert(menu);
	TPMPARAMS copy;
	if (params != NULL) copy = *params;
	const BOOL result = TrackPopupMenuEx(menu, flags, x, y, owner, params != NULL ? &copy : NULL);
	iw_menu_restore();
	if (iw_menu_state.cbt != NULL) UnhookWindowsHookEx(iw_menu_state.cbt);
	iw_menu_state.cbt = NULL;
	iw_menu_state.tracking = false;
	iw_arena_restore(&iw_menu_state.track, mark);
	return result != FALSE;
}

bool iw_menu_track(HWND owner, HMENU menu, UINT flags, int x, int y)
{
	return iw_menu_track_ex(owner, menu, flags, x, y, NULL);
}

/* Filters input while a top-level menu of the bar is open: hovering over another title switches to its popup, clicking
   the active title closes it, and Left/Right switch between top-level menus when not navigating a submenu. */
static LRESULT CALLBACK iw_menu_msg_filter(int code, WPARAM wparam, LPARAM lparam)
{
	if (code == MSGF_MENU && iw_menu_state.bar_tracking && lparam != 0 && IsWindow(iw_menu_state.bar))
	{
		const MSG* msg = (const MSG*)lparam;
		if (msg->message == WM_MOUSEMOVE)
		{
			const POINT pt = msg->pt;
			if (pt.x != iw_menu_state.last_mouse.x || pt.y != iw_menu_state.last_mouse.y)
			{
				iw_menu_state.last_mouse = pt;
				RECT bar_rc;
				if (GetWindowRect(iw_menu_state.bar, &bar_rc) && PtInRect(&bar_rc, pt))
				{
					POINT client_pt = pt;
					ScreenToClient(iw_menu_state.bar, &client_pt);
					const int hit = iw_menu_title_at(client_pt.x);
					if (hit >= 0 && hit != iw_menu_state.tracked)
					{
						iw_menu_state.next_tracked = hit;
						EndMenu();
						return 1;
					}
				}
			}
		}
		else if (msg->message == WM_LBUTTONDOWN)
		{
			const POINT pt = msg->pt;
			RECT bar_rc;
			if (GetWindowRect(iw_menu_state.bar, &bar_rc) && PtInRect(&bar_rc, pt))
			{
				POINT client_pt = pt;
				ScreenToClient(iw_menu_state.bar, &client_pt);
				const int hit = iw_menu_title_at(client_pt.x);
				if (hit == iw_menu_state.tracked)
				{
					iw_menu_state.next_tracked = -1;
					EndMenu();
					return 1;
				}
				if (hit >= 0 && hit != iw_menu_state.tracked)
				{
					iw_menu_state.next_tracked = hit;
					EndMenu();
					return 1;
				}
			}
		}
		else if (msg->message == WM_KEYDOWN)
		{
			const int count = iw_menu_top_count();
			if (count > 0 && iw_menu_state.tracked >= 0)
			{
				if (msg->wParam == VK_LEFT && iw_menu_state.submenu_depth <= 0)
				{
					iw_menu_state.next_tracked = (iw_menu_state.tracked + count - 1) % count;
					EndMenu();
					return 1;
				}
				if (msg->wParam == VK_RIGHT && !iw_menu_state.selected_popup)
				{
					iw_menu_state.next_tracked = (iw_menu_state.tracked + 1) % count;
					EndMenu();
					return 1;
				}
			}
		}
	}
	return CallNextHookEx(iw_menu_state.msg_filter, code, wparam, lparam);
}

static int iw_menu_hot_from_cursor(void)
{
	POINT pt;
	RECT bar_rc;
	if (!IsWindow(iw_menu_state.bar) || !GetCursorPos(&pt) || !GetWindowRect(iw_menu_state.bar, &bar_rc) ||
	    !PtInRect(&bar_rc, pt))
		return -1;
	ScreenToClient(iw_menu_state.bar, &pt);
	return iw_menu_title_at(pt.x);
}

/* Opens a title's popup under it and follows hover or arrow-key switches across the bar until the menu closes. */
static void iw_menu_open_title(int index)
{
	const int count = iw_menu_top_count();
	if (index < 0 || index >= count) return;
	if (iw_menu_state.bar_tracking)
	{
		iw_menu_state.next_tracked = index;
		EndMenu();
		return;
	}

	iw_command_update_all();
	iw_menu_state.bar_tracking = true;
	bool switching = false;

	while (index >= 0 && index < count && IsWindow(iw_menu_state.bar))
	{
		HMENU popup = GetSubMenu(iw_menu_state.menu, index);
		if (popup == NULL) break;
		RECT bar;
		GetWindowRect(iw_menu_state.bar, &bar);
		HDC dc = GetDC(iw_menu_state.bar);
		HGDIOBJ old = SelectObject(dc, iw_style_font(IW_FONT_STANDARD));
		int left = 0;
		RECT rc = {0, 0, 0, 0};
		for (int i = 0; i <= index; ++i) rc = iw_menu_title_rect(dc, i, &left);
		SelectObject(dc, old);
		ReleaseDC(iw_menu_state.bar, dc);

		iw_menu_state.tracked = index;
		iw_menu_state.hot = index;
		iw_menu_state.next_tracked = -1;
		iw_menu_state.submenu_depth = 0;
		iw_menu_state.selected_popup = false;
		GetCursorPos(&iw_menu_state.last_mouse);
		InvalidateRect(iw_menu_state.bar, NULL, FALSE);
		UpdateWindow(iw_menu_state.bar);

		TPMPARAMS params;
		memset(&params, 0, sizeof params);
		params.cbSize = sizeof params;
		params.rcExclude = bar;

		UINT flags = TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON | TPM_RIGHTBUTTON | TPM_VERTICAL;
		if (switching) flags |= TPM_NOANIMATION;

		iw_menu_state.msg_filter = SetWindowsHookExW(WH_MSGFILTER, iw_menu_msg_filter, NULL, GetCurrentThreadId());
		iw_menu_track_ex(iw_menu_state.frame, popup, flags, bar.left + rc.left, bar.bottom, &params);
		if (iw_menu_state.msg_filter != NULL) UnhookWindowsHookEx(iw_menu_state.msg_filter);
		iw_menu_state.msg_filter = NULL;

		if (iw_menu_state.next_tracked < 0 && IsWindow(iw_menu_state.bar))
		{
			/* Swallow a click on the active title that already dismissed its popup, so it does not re-open. */
			RECT title_screen = {bar.left + rc.left, bar.top, bar.left + rc.right, bar.bottom};
			MSG queued;
			if (PeekMessageW(&queued, iw_menu_state.bar, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_NOREMOVE) &&
			    PtInRect(&title_screen, queued.pt))
			{
				PeekMessageW(&queued, iw_menu_state.bar, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_REMOVE);
			}
		}

		index = iw_menu_state.next_tracked;
		switching = true;
	}

	iw_menu_state.bar_tracking = false;
	iw_menu_state.tracked = -1;
	iw_menu_state.next_tracked = -1;
	iw_menu_state.submenu_depth = 0;
	iw_menu_state.selected_popup = false;
	iw_menu_state.hot = iw_menu_hot_from_cursor();
	if (IsWindow(iw_menu_state.bar)) InvalidateRect(iw_menu_state.bar, NULL, FALSE);
}

static LRESULT CALLBACK iw_menu_bar_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_ERASEBKGND: return 1;

	case WM_PAINT: iw_menu_paint_bar(hwnd); return 0;

	case WM_MOUSEMOVE:
	{
		if (!iw_menu_state.hover_tracked)
		{
			TRACKMOUSEEVENT tme;
			memset(&tme, 0, sizeof tme);
			tme.cbSize = sizeof tme;
			tme.dwFlags = TME_LEAVE;
			tme.hwndTrack = hwnd;
			if (TrackMouseEvent(&tme)) iw_menu_state.hover_tracked = true;
		}
		if (!iw_menu_state.bar_tracking)
		{
			const int index = iw_menu_title_at((int)(short)LOWORD(lparam));
			if (index != iw_menu_state.hot)
			{
				iw_menu_state.hot = index;
				InvalidateRect(hwnd, NULL, FALSE);
			}
		}
		return 0;
	}

	case WM_MOUSELEAVE:
		iw_menu_state.hover_tracked = false;
		if (!iw_menu_state.bar_tracking && iw_menu_state.hot != -1)
		{
			iw_menu_state.hot = -1;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;

	case WM_LBUTTONDOWN:
	{
		iw_menu_state.cues = false;
		const int index = iw_menu_title_at((int)(short)LOWORD(lparam));
		if (index >= 0)
		{
			iw_menu_state.hot = index;
			iw_menu_open_title(index);
		}
		return 0;
	}

	/* The chrome layout measures a toolbar-like row: its height is the bar's, and its width the titles' total. */
	case TB_GETBUTTONSIZE: return MAKELRESULT(0, iw_ui_px(IW_MENU_BAR_HEIGHT) - iw_ui_px(2));

	case TB_GETMAXSIZE:
	{
		SIZE* size = (SIZE*)lparam;
		HDC dc = GetDC(hwnd);
		HGDIOBJ old = SelectObject(dc, iw_style_font(IW_FONT_STANDARD));
		int left = 0;
		const int count = iw_menu_top_count();
		for (int i = 0; i < count; ++i) iw_menu_title_rect(dc, i, &left);
		SelectObject(dc, old);
		ReleaseDC(hwnd, dc);
		size->cx = left;
		size->cy = 0;
		return TRUE;
	}

	case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

static bool iw_menu_register_bar(void)
{
	if (iw_menu_state.class_registered) return true;
	WNDCLASSEXW cls;
	memset(&cls, 0, sizeof cls);
	cls.cbSize = sizeof cls;
	cls.style = CS_HREDRAW | CS_VREDRAW;
	cls.lpfnWndProc = iw_menu_bar_proc;
	cls.hInstance = app.ui.instance;
	cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
	cls.lpszClassName = IW_CLASS_COMMAND_BAR;
	if (RegisterClassExW(&cls) == 0) return false;
	iw_menu_state.class_registered = true;
	return true;
}

bool iw_menu_create(HWND frame, HWND* bar_out)
{
	iw_arena_init_growable(&iw_menu_state.track, 0);
	iw_menu_state.frame = frame;
	iw_menu_state.tracked = -1;
	iw_menu_state.hot = -1;
	iw_menu_state.next_tracked = -1;
	iw_menu_state.hover_tracked = false;
	iw_menu_state.bar_tracking = false;
	iw_menu_state.submenu_depth = 0;
	iw_menu_state.selected_popup = false;
	iw_menu_state.menu = LoadMenuW(app.ui.instance, MAKEINTRESOURCEW(IDR_MAINFRAME));
	iw_menu_state.accel = LoadAcceleratorsW(app.ui.instance, MAKEINTRESOURCEW(IDR_MAINFRAME));
	if (iw_menu_state.menu == NULL || !iw_menu_register_bar()) return false;

	iw_menu_load_accelerators();
	iw_menu_label_bar(iw_menu_state.menu);

	iw_menu_state.bar = CreateWindowExW(0, IW_CLASS_COMMAND_BAR, NULL, WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, frame,
	                                    NULL, app.ui.instance, NULL);
	if (iw_menu_state.bar == NULL) return false;
	*bar_out = iw_menu_state.bar;
	return true;
}

void iw_menu_free(void)
{
	if (iw_menu_state.menu != NULL) DestroyMenu(iw_menu_state.menu);
	iw_menu_state.menu = NULL;
	iw_menu_state.accel = NULL;
	iw_menu_state.bar = NULL;
	iw_menu_state.accel_count = 0;
	iw_arena_free(&iw_menu_state.track);
}

HACCEL iw_menu_accelerators(void)
{
	return iw_menu_state.accel;
}

HMENU iw_menu_handle(void)
{
	return iw_menu_state.menu;
}

static void iw_menu_set_item(HMENU menu, uint32_t id, bool enabled, bool checked)
{
	const int count = GetMenuItemCount(menu);
	for (int i = 0; i < count; ++i)
	{
		HMENU sub = GetSubMenu(menu, i);
		if (sub != NULL) iw_menu_set_item(sub, id, enabled, checked);
		if (GetMenuItemID(menu, i) != id || sub != NULL) continue;
		EnableMenuItem(menu, (UINT)i, MF_BYPOSITION | (enabled ? MF_ENABLED : MF_GRAYED));
		CheckMenuItem(menu, (UINT)i, MF_BYPOSITION | (checked ? MF_CHECKED : MF_UNCHECKED));
	}
}

void iw_menu_apply_state(uint32_t id, uint32_t update, bool enabled, bool checked)
{
	if (iw_menu_state.menu == NULL || (update & (IW_UPD_MENUBAR | IW_UPD_MENUPOPUP)) == 0) return;
	iw_menu_set_item(iw_menu_state.menu, id, enabled, checked);
}

bool iw_menu_active(void)
{
	return iw_menu_state.tracking;
}

bool iw_menu_cues(void)
{
	return iw_menu_state.cues;
}

bool iw_menu_measure(MEASUREITEMSTRUCT* measure)
{
	if (measure->CtlType != ODT_MENU) return false;
	const iw_menu_record* record = (const iw_menu_record*)measure->itemData;
	if (record == NULL) return false;
	if (record->separator)
	{
		measure->itemWidth = 0;
		measure->itemHeight = (UINT)iw_ui_px(IW_MENU_SEPARATOR);
		return true;
	}
	const int cell = iw_ui_px(IW_MENU_ITEM_CELL);
	int text_width = iw_ui_px(120);
	HDC screen = GetDC(NULL);
	if (screen != NULL && record->label != NULL && record->label_len > 0)
	{
		HGDIOBJ old = SelectObject(screen, iw_style_font(IW_FONT_STANDARD));
		size_t split = record->label_len;
		for (size_t i = 0; i < record->label_len; ++i)
		{
			if (record->label[i] == L'\t')
			{
				split = i;
				break;
			}
		}
		RECT left_rc = {0, 0, 0, 0};
		DrawTextW(screen, record->label, (int)split, &left_rc, DT_SINGLELINE | DT_CALCRECT | DT_HIDEPREFIX);
		int right_w = 0;
		if (split < record->label_len)
		{
			RECT right_rc = {0, 0, 0, 0};
			DrawTextW(screen, record->label + split + 1, (int)(record->label_len - split - 1), &right_rc,
			          DT_SINGLELINE | DT_CALCRECT | DT_HIDEPREFIX);
			right_w = iw_ui_px(20) + (right_rc.right - right_rc.left);
		}
		SelectObject(screen, old);
		text_width = (left_rc.right - left_rc.left) + right_w;
	}
	if (screen != NULL) ReleaseDC(NULL, screen);
	measure->itemWidth = (UINT)(cell + iw_ui_px(30) + text_width);
	measure->itemHeight = (UINT)(cell + iw_ui_px(2));
	return true;
}

bool iw_menu_draw(DRAWITEMSTRUCT* draw)
{
	if (draw->CtlType != ODT_MENU) return false;
	const iw_menu_record* record = (const iw_menu_record*)draw->itemData;
	if (record == NULL) return false;
	const iw_colours* colours = iw_menu_colours();

	if (record->separator)
	{
		HBRUSH bg = CreateSolidBrush(colours->menu_background);
		FillRect(draw->hDC, &draw->rcItem, bg);
		DeleteObject(bg);
		RECT line = draw->rcItem;
		line.top = line.bottom = (line.top + line.bottom) / 2;
		InflateRect(&line, -2, 1);
		HBRUSH sep = CreateSolidBrush(iw_style_emphasize(colours->menu_background, 64));
		FillRect(draw->hDC, &line, sep);
		DeleteObject(sep);
		return true;
	}

	if (record->label == NULL) return false;
	const bool selected = (draw->itemState & ODS_SELECTED) != 0;
	const bool grey = (draw->itemState & ODS_GRAYED) != 0;
	const bool checked = (draw->itemState & ODS_CHECKED) != 0;
	HBRUSH brush = CreateSolidBrush(selected ? colours->highlight : colours->menu_background);
	FillRect(draw->hDC, &draw->rcItem, brush);
	DeleteObject(brush);
	if (selected)
	{
		FrameRect(draw->hDC, &draw->rcItem, iw_style_brush(iw_style_emphasize(colours->highlight, 32)));
	}

	HGDIOBJ old = SelectObject(draw->hDC, iw_style_font(IW_FONT_STANDARD));
	SetBkMode(draw->hDC, TRANSPARENT);
	const COLORREF grey_text = app.rel->chrome == IW_CHROME_BLACK_SKIN
	                               ? iw_style_emphasize(colours->menu_background, 100)
	                               : GetSysColor(COLOR_GRAYTEXT);
	SetTextColor(draw->hDC, grey ? grey_text : (selected ? colours->highlight_text : colours->window_text));

	const int cell = iw_ui_px(IW_MENU_ITEM_CELL);
	const int glyph = iw_ui_px(16);
	const int x = draw->rcItem.left + (cell - glyph) / 2;
	const int y = draw->rcItem.top + (draw->rcItem.bottom - draw->rcItem.top - glyph) / 2;
	if (checked)
	{
		RECT box = {draw->rcItem.left + 1, draw->rcItem.top + 1, draw->rcItem.left + cell - 1, draw->rcItem.bottom - 1};
		FrameRect(draw->hDC, &box, iw_style_brush(iw_style_emphasize(colours->highlight, 32)));
		if (record->image < 0)
		{
			RECT mark = {x, y, x + glyph, y + glyph};
			FillRect(draw->hDC, &mark, iw_style_brush(iw_style_average(colours->highlight, colours->window)));
		}
	}
	if (record->image >= 0)
	{
		IMAGELISTDRAWPARAMS image = {.cbSize = sizeof image,
		                             .himl = iw_toolbar_glyphs(),
		                             .i = record->image,
		                             .hdcDst = draw->hDC,
		                             .x = x,
		                             .y = y,
		                             .cx = glyph,
		                             .cy = glyph,
		                             .rgbBk = CLR_NONE,
		                             .rgbFg = CLR_NONE,
		                             .fStyle = ILD_TRANSPARENT | ILD_SCALE};
		ImageList_DrawIndirect(&image);
	}

	/* The label before its tab, then the accelerators after it. */
	size_t split = record->label_len;
	for (size_t i = 0; i < record->label_len; ++i)
	{
		if (record->label[i] == L'\t')
		{
			split = i;
			break;
		}
	}
	RECT text = draw->rcItem;
	text.left += cell + iw_ui_px(6);
	text.right -= iw_ui_px(12);
	DrawTextW(draw->hDC, record->label, (int)split, &text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX);
	if (split < record->label_len)
	{
		DrawTextW(draw->hDC, record->label + split + 1, (int)(record->label_len - split - 1), &text,
		          DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX);
	}
	SelectObject(draw->hDC, old);
	return true;
}

bool iw_menu_next(WPARAM key, MDINEXTMENU* next)
{
	const int count = iw_menu_top_count();
	if (!iw_menu_state.tracking || count <= 0 || next == NULL || iw_menu_state.tracked < 0) return false;
	int target = iw_menu_state.tracked;
	if (key == VK_LEFT) target = (target + count - 1) % count;
	else if (key == VK_RIGHT) target = (target + 1) % count;
	else return false;
	next->hmenuNext = GetSubMenu(iw_menu_state.menu, target);
	next->hwndNext = iw_menu_state.frame;
	iw_menu_state.tracked = target;
	return next->hmenuNext != NULL;
}

void iw_menu_popup_opened(HMENU menu)
{
	if (iw_menu_state.tracking && menu != NULL) iw_menu_convert(menu);
	if (iw_menu_state.bar_tracking && menu != NULL && iw_menu_state.tracked >= 0)
	{
		if (menu != GetSubMenu(iw_menu_state.menu, iw_menu_state.tracked)) ++iw_menu_state.submenu_depth;
	}
}

void iw_menu_popup_closed(HMENU menu)
{
	if (iw_menu_state.bar_tracking && menu != NULL && iw_menu_state.tracked >= 0)
	{
		if (menu != GetSubMenu(iw_menu_state.menu, iw_menu_state.tracked) && iw_menu_state.submenu_depth > 0)
			--iw_menu_state.submenu_depth;
	}
}

void iw_menu_selected(UINT flags)
{
	if (!iw_menu_state.bar_tracking) return;
	iw_menu_state.selected_popup =
		flags != 0xFFFFu && (flags & MF_POPUP) != 0 && (flags & (MF_DISABLED | MF_GRAYED)) == 0;
}

bool iw_menu_key(UINT message, WPARAM key)
{
	if (message == WM_SYSKEYDOWN && key == VK_MENU)
	{
		iw_menu_state.cues = true;
		InvalidateRect(iw_menu_state.bar, NULL, FALSE);
		return false; /* the key itself goes on, so the menu's own handling still sees it */
	}
	if (message == WM_KEYDOWN && key == VK_F10)
	{
		iw_menu_state.cues = true;
		InvalidateRect(iw_menu_state.bar, NULL, FALSE);
		return true;
	}
	if (message == WM_SYSCHAR && iw_menu_state.cues)
	{
		const wchar_t wanted = (wchar_t)towupper((wint_t)key);
		const int count = iw_menu_top_count();
		for (int i = 0; i < count; ++i)
		{
			wchar_t text[IW_MENU_LABEL_CHARS];
			GetMenuStringW(iw_menu_state.menu, (UINT)i, text, IW_MENU_LABEL_CHARS, MF_BYPOSITION);
			for (wchar_t* p = text; *p != L'\0'; ++p)
			{
				if (*p == L'&' && p[1] != L'\0' && (wchar_t)towupper((wint_t)p[1]) == wanted)
				{
					iw_menu_open_title(i);
					return true;
				}
			}
		}
	}
	return false;
}
