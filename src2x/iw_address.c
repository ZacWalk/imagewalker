/* ImageWalker 2.0, 2.2 and 2.3 in C: the address combo (iw_folder_pane.h).

   The legacy CAddressBar (addressbar.h): a drop-down combo that shows the open folder. Its drop list is the folder's path, each
   level indented under the one before, and then the folder's subfolders one level deeper, each with its icon. Enter opens the
   path typed, a relative path being taken from the open folder as ParseAddress does, and Escape puts the open folder back.

   The combo lives in a small container window, which the frame lays out as the address row (app.ui.address_bar). The container
   answers the frame's height question (CB_GETITEMHEIGHT), hears the folder change by the frame's broadcast (IW_WM_FOLDER_CHANGED),
   and receives the combo's notifications, which a control sends to its parent. The list's strings live in this module's text
   arena, which is restored only when the list is made again, so a path the list holds stays valid until then. */

#include "iw_folder_pane.h"

#include "iw_app.h"
#include "iw_file.h"
#include "iw_shell.h"
#include "iw_style.h"

#include "resource.h"

#include <commctrl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#define IW_CLASS_ADDRESS L"ImageWalkerAddress"
/* The combo's control ID inside the container. The frame does not use it, so it is private to this module. */
#define IW_ADDRESS_ID 0x8065u
#define IW_ADDRESS_DROP_HEIGHT 200
#define IW_ADDRESS_MAX_ITEMS 128
#define IW_ADDRESS_MAX_CHILDREN 96
#define IW_ADDRESS_ARENA_CHUNK (16u * 1024u)
/* The edit's text is copied through one buffer of this size, which is longer than any path the shell opens. */
#define IW_ADDRESS_TEXT_MAX 32768

static wchar_t address_text[IW_ADDRESS_TEXT_MAX];

static struct
{
	HWND container;
	HWND combo;
	HWND edit;
	bool registered;
	bool ready;
	iw_arena text;                          /* the drop list's strings and the icon lookups' scratch */
	iw_arena_mark mark;                     /* the text arena's start: restored only when the drop list is made again */
	iw_wstring paths[IW_ADDRESS_MAX_ITEMS]; /* the path each drop-list item opens, by its index */
	size_t path_count;
} address;

static LRESULT CALLBACK iw_address_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

static void iw_address_init_text(void)
{
	if (!address.ready)
	{
		iw_arena_init_growable(&address.text, IW_ADDRESS_ARENA_CHUNK);
		address.mark = iw_arena_save(&address.text);
		address.ready = true;
	}
}

/* The open folder's path in the edit: a copy, since the listing's text is not terminated. */
static void iw_address_show_folder(void)
{
	if (address.edit == NULL) return;
	const size_t n = app.folder.path.len < IW_ADDRESS_TEXT_MAX - 1 ? app.folder.path.len : IW_ADDRESS_TEXT_MAX - 1;
	if (n > 0) memcpy(address_text, app.folder.path.p, n * sizeof(wchar_t));
	address_text[n] = L'\0';
	SetWindowTextW(address.edit, address_text);
	COMBOBOXEXITEMW item;
	memset(&item, 0, sizeof item);
	item.mask = CBEIF_IMAGE | CBEIF_SELECTEDIMAGE;
	item.iItem = -1;
	item.iImage = iw_shell_file_icon(&address.text, app.folder.path);
	item.iSelectedImage = item.iImage;
	SendMessageW(address.combo, CBEM_SETITEMW, 0, (LPARAM)&item);
}

/* Appends an item to the drop list: its text, its icon, its indent, and the path it opens. The combo copies the text. */
static void iw_address_append(iw_wstring text, iw_wstring path, int32_t indent)
{
	if (address.path_count >= IW_ADDRESS_MAX_ITEMS) return;
	const iw_wstring owned = iw_arena_wstring(&address.text, text);
	wchar_t* display = (wchar_t*)iw_arena_array(&address.text, owned.len + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (display == NULL) return;
	if (owned.len > 0) memcpy(display, owned.p, owned.len * sizeof(wchar_t));
	display[owned.len] = L'\0';

	const int32_t icon = iw_shell_file_icon(&address.text, path);
	COMBOBOXEXITEMW item;
	memset(&item, 0, sizeof item);
	item.mask = CBEIF_TEXT | CBEIF_IMAGE | CBEIF_SELECTEDIMAGE | CBEIF_INDENT;
	item.iItem = -1;
	item.pszText = display;
	item.iImage = icon;
	item.iSelectedImage = icon;
	item.iIndent = indent;
	SendMessageW(address.combo, CBEM_INSERTITEMW, 0, (LPARAM)&item);
	address.paths[address.path_count++] = path;
}

static bool iw_address_is_separator(wchar_t c)
{
	return c == L'\\' || c == L'/';
}

/* The open folder's path split at its separators: each level is one item, indented under the one before. The drive's root keeps
   its separator, so the first item opens "C:\". */
static void iw_address_append_ancestors(void)
{
	const iw_wstring path = app.folder.path;
	size_t start = 0;
	int32_t depth = 0;
	while (start < path.len)
	{
		size_t end = start;
		while (end < path.len && !iw_address_is_separator(path.p[end])) ++end;
		if (end == start)
		{
			++start;
			continue;
		}
		size_t stop = end;
		if (depth == 0 && end < path.len && iw_address_is_separator(path.p[end])) stop = end + 1;
		iw_address_append(iw_wstring_make(path.p + start, end - start), iw_wstring_make(path.p, stop), depth);
		++depth;
		start = end + 1;
	}
}

typedef struct iw_address_children
{
	iw_wstring folder;
	int32_t depth;
	size_t added;
} iw_address_children;

/* One subfolder of the open folder: its name, and its path, which is the folder's path and the child's file name. */
static bool iw_address_visit_child(void* ctx, LPITEMIDLIST child)
{
	iw_address_children* c = (iw_address_children*)ctx;
	if (c->added >= IW_ADDRESS_MAX_CHILDREN || address.path_count >= IW_ADDRESS_MAX_ITEMS)
	{
		iw_pidl_free(child);
		return false;
	}
	const iw_wstring display = iw_shell_name(&address.text, app.folder.shell, child, SHGDN_NORMAL | SHGDN_INFOLDER);
	const iw_wstring file_name = iw_shell_name(&address.text, app.folder.shell, child,
	                                           SHGDN_FORPARSING | SHGDN_INFOLDER);
	iw_pidl_free(child);
	if (file_name.len == 0) return true;

	const bool slash = c->folder.len > 0 && iw_address_is_separator(c->folder.p[c->folder.len - 1]);
	const size_t separator = slash ? 0 : 1;
	const size_t length = c->folder.len + separator + file_name.len;
	wchar_t* full = (wchar_t*)iw_arena_array(&address.text, length, sizeof(wchar_t), _Alignof(wchar_t));
	if (full == NULL) return false;
	memcpy(full, c->folder.p, c->folder.len * sizeof(wchar_t));
	if (separator != 0) full[c->folder.len] = L'\\';
	memcpy(full + c->folder.len + separator, file_name.p, file_name.len * sizeof(wchar_t));

	iw_address_append(display.len > 0 ? display : file_name, iw_wstring_make(full, length), c->depth);
	c->added++;
	return true;
}

/* The drop list: the folder's levels, then its subfolders one level deeper. A search result has no folder to list. */
static void iw_address_populate(void)
{
	if (address.combo == NULL) return;
	iw_address_init_text();
	iw_arena_restore(&address.text, address.mark);
	SendMessageW(address.combo, CB_RESETCONTENT, 0, 0);
	address.path_count = 0;
	if (app.folder.path.len == 0) return;

	iw_address_append_ancestors();
	if (app.folder.shell != NULL && !iw_folder_is_search_mode(&app.folder))
	{
		iw_address_children children;
		children.folder = app.folder.path;
		children.depth = (int32_t)address.path_count;
		children.added = 0;
		iw_shell_enumerate(app.folder.shell, true, app.settings.defaults.hidden, iw_address_visit_child, &children);
	}
}

/* Enter: opens what the edit names. A relative path is taken from the open folder. The text is copied first, because the
   folder's change rewrites the edit. */
static void iw_address_parse(void)
{
	if (address.edit == NULL) return;
	const int length = GetWindowTextW(address.edit, address_text, IW_ADDRESS_TEXT_MAX);
	if (length <= 0) return;
	iw_address_init_text();
	const iw_wstring typed = iw_arena_wstring(&address.text, iw_wstring_make(address_text, (size_t)length));

	const bool absolute = (typed.len >= 2 && typed.p[1] == L':') ||
	                      (typed.len >= 2 && typed.p[0] == L'\\' && typed.p[1] == L'\\');
	if (!absolute && app.folder.path.len > 0)
	{
		const iw_wstring joined = iw_path_join(&address.text, app.folder.path, typed);
		if (joined.len > 0) iw_frame_open_folder(joined);
		return;
	}
	iw_frame_open_folder(typed);
}

/* The key ladder's filter for the combo's edit: Enter opens what was typed, unless the drop list is open (the combo keeps the key
   then), and Escape puts the open folder back. */
static bool iw_address_translate(void* ctx, MSG* msg)
{
	(void)ctx;
	if (msg->message != WM_KEYDOWN || address.edit == NULL || msg->hwnd != address.edit) return false;
	const bool dropped = SendMessageW(address.combo, CB_GETDROPPEDSTATE, 0, 0) != 0;
	if (msg->wParam == VK_RETURN && !dropped)
	{
		iw_address_parse();
		return true;
	}
	if (msg->wParam == VK_ESCAPE && !dropped)
	{
		iw_address_show_folder();
		return true;
	}
	return false;
}

/* The item chosen from the drop list opens its path. The list's index is the item's index (the items are appended in order). */
static void iw_address_chosen(void)
{
	const LRESULT index = SendMessageW(address.combo, CB_GETCURSEL, 0, 0);
	if (index < 0 || (size_t)index >= address.path_count) return;
	const iw_wstring path = address.paths[index];
	if (path.len > 0) iw_frame_open_folder(path);
}

static bool iw_address_register(void)
{
	if (address.registered) return true;
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = iw_address_proc;
	wc.hInstance = app.ui.instance;
	wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
	wc.lpszClassName = IW_CLASS_ADDRESS;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
	address.registered = true;
	return true;
}

static void iw_address_paint_background(HWND window, HDC dc)
{
	iw_frame_paint_chrome_background(window, dc);
}

static void iw_address_place_combo(int width, int height)
{
	if (address.combo == NULL) return;
	RECT combo_rc;
	if (GetWindowRect(address.combo, &combo_rc))
	{
		const int combo_h = combo_rc.bottom - combo_rc.top;
		const int y = height > combo_h ? (height - combo_h) / 2 : 0;
		SetWindowPos(address.combo, NULL, 0, y, width, combo_h, SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

static LRESULT CALLBACK iw_address_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE:
		address.container = window;
		/* ComboBoxEx takes its popup height at creation, not from later resizes of the closed control. */
		address.combo = CreateWindowExW(0, WC_COMBOBOXEXW, NULL,
		                                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | CBS_DROPDOWN | CBS_AUTOHSCROLL |
		                                    WS_VSCROLL,
		                                0, 0, 1, IW_ADDRESS_DROP_HEIGHT, window, (HMENU)(INT_PTR)IW_ADDRESS_ID,
		                                app.ui.instance, NULL);
		if (address.combo == NULL) return -1;
		SendMessageW(address.combo, CBEM_SETIMAGELIST, 0, (LPARAM)iw_shell_image_list(false));
		SendMessageW(address.combo, WM_SETFONT, (WPARAM)iw_style_font(IW_FONT_STANDARD), FALSE);
		address.edit = (HWND)SendMessageW(address.combo, CBEM_GETEDITCONTROL, 0, 0);
		return 0;

	case WM_SIZE:
		iw_address_place_combo(LOWORD(lparam), HIWORD(lparam));
		InvalidateRect(window, NULL, TRUE);
		return 0;

	case WM_SETFOCUS:
		if (address.edit != NULL) SetFocus(address.edit);
		return 0;

	case WM_ERASEBKGND:
		iw_address_paint_background(window, (HDC)wparam);
		return 1;

	case WM_PRINTCLIENT:
		if (wparam != 0) iw_address_paint_background(window, (HDC)wparam);
		return 0;

	case WM_PAINT:
	{
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(window, &ps);
		if (dc != NULL) iw_address_paint_background(window, dc);
		EndPaint(window, &ps);
		return 0;
	}

	/* The frame sizes the address row from the combo's item height (the chrome layout), so the container passes the question on. */
	case CB_GETITEMHEIGHT: return address.combo != NULL ? SendMessageW(address.combo, message, wparam, lparam) : 0;

	/* The frame broadcasts a folder change to every window below it: the edit shows the folder, and the drop list is made again. */
	case IW_WM_FOLDER_CHANGED:
		iw_address_show_folder();
		iw_address_populate();
		return 0;

	case WM_COMMAND:
		if ((HWND)lparam == address.combo)
		{
			if (HIWORD(wparam) == CBN_SELENDOK) iw_address_chosen();
			return 0;
		}
		break;

	case WM_DESTROY:
		address.combo = NULL;
		address.edit = NULL;
		address.container = NULL;
		return 0;

	default: break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

/* The release's address_bar entry: creates the container under the frame and makes it the address row (app.ui.address_bar), and
   takes the address keys as its filter. */
iw_status iw_address_attach(HWND frame)
{
	if (frame == NULL || !iw_address_register()) return IW_FAILED;
	iw_address_init_text();
	app.ui.address_bar = CreateWindowExW(0, IW_CLASS_ADDRESS, NULL, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0,
	                                     0, 0, frame, NULL, app.ui.instance, NULL);
	if (app.ui.address_bar == NULL) return IW_FAILED;
	app.ui.address_filter.fn = iw_address_translate;
	app.ui.address_filter.ctx = NULL;
	return IW_OK;
}

/* The open folder changed: the edit shows its path, and the drop list is made again for it. The container also does this on the
   frame's broadcast; the call is for a caller that changes the folder without the frame. */
void iw_address_folder_changed(void)
{
	iw_address_show_folder();
	iw_address_populate();
}

HWND iw_address_window(void)
{
	return address.container;
}
