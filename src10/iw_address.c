/* The address bar: a ComboBoxEx of the folders reachable from the desktop, and the typed path it accepts. */

#include "iw_app.h"

#include <shellapi.h>

enum
{
	kSpecialFolders = 4,
	kFirstCapacity = 16,
};

static const wchar_t kSeparator = (wchar_t)'\\';

static HWND combo_inner(const iw_address_state* address)
{
	return (HWND)SendMessageW(address->combo, CBEM_GETCOMBOCONTROL, 0, 0);
}

static HWND combo_edit(const iw_address_state* address)
{
	return (HWND)SendMessageW(address->combo, CBEM_GETEDITCONTROL, 0, 0);
}

/* AddressNavigate: the item pane opens the folder and takes the focus. */
static void address_navigate(const iw_item* item)
{
	iw_items_navigate(item);
	SetFocus(iw_app.items.view.hwnd);
}

static bool reserve(iw_address_state* address)
{
	if (address->count < address->capacity) return true;
	const size_t capacity = address->capacity != 0 ? address->capacity * 2 : kFirstCapacity;
	size_t bytes = 0;
	if (!iw_mul_size(capacity, sizeof(iw_item), &bytes)) return false;
	iw_item* items = (iw_item*)iw_arena_grow(&address->arena, address->items, address->capacity * sizeof(iw_item),
	                                         bytes, _Alignof(iw_item));
	if (items == NULL) return false;
	address->items = items;
	address->capacity = capacity;
	return true;
}

static bool push(iw_address_state* address, const iw_item* item)
{
	if (!reserve(address)) return false;
	address->items[address->count] = iw_item_clone(item->pidl);
	++address->count;
	return true;
}

static void pop(iw_address_state* address)
{
	--address->count;
	iw_item_free(&address->items[address->count]);
}

static void clear(iw_address_state* address)
{
	while (address->count != 0) pop(address);
}

static int32_t find(const iw_address_state* address, const iw_item* item)
{
	for (size_t i = 0; i < address->count; ++i)
		if (iw_item_same(&address->items[i], item)) return (int32_t)i;
	return -1;
}

/* Adds a row for item at indent, unless the bar has it already, and returns its row (CAddressBar::Add). */
static int32_t add(iw_address_state* address, const iw_item* item, int32_t indent)
{
	if (iw_item_is_null(item)) return -1;
	const int32_t existing = find(address, item);
	if (existing >= 0) return existing;
	SHFILEINFOW info = {0};
	if (SHGetFileInfoW((LPCWSTR)item->pidl, 0, &info, sizeof info,
	                   SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_DISPLAYNAME) == 0)
		return -1;
	COMBOBOXEXITEMW row = {0};
	row.mask = CBEIF_TEXT | CBEIF_IMAGE | CBEIF_SELECTEDIMAGE | CBEIF_INDENT;
	row.iItem = -1;
	row.pszText = info.szDisplayName;
	row.iImage = info.iIcon;
	row.iSelectedImage = info.iIcon;
	row.iIndent = indent;
	if (!push(address, item)) return -1;
	const int32_t index = (int32_t)SendMessageW(address->combo, CBEM_INSERTITEMW, 0, (LPARAM)&row);
	if (index < 0) pop(address);
	return index;
}

/* The children of item that are folders, each at indent (CAddressBar::AddChildren). */
static void add_children(iw_address_state* address, const iw_item* item, int32_t indent)
{
	if (iw_item_is_null(item)) return;
	iw_shell_folder folder = {NULL};
	iw_shell_items entries = {NULL};
	if (FAILED(iw_shell_folder_open(&folder, item)) ||
	    FAILED(iw_shell_items_create(&entries, GetParent(address->combo), &folder, SHCONTF_FOLDERS)))
	{
		iw_shell_items_close(&entries);
		iw_shell_folder_close(&folder);
		return;
	}
	for (;;)
	{
		LPITEMIDLIST next = NULL;
		if (iw_shell_items_next(&entries, &next) != S_OK) break;
		iw_item relative = {NULL};
		iw_item child = {NULL};
		iw_item_attach(&relative, next);
		iw_item_cat(&child, item, &relative);
		add(address, &child, indent);
		iw_item_free(&child);
		iw_item_free(&relative);
	}
	iw_shell_items_close(&entries);
	iw_shell_folder_close(&folder);
}

/* The folders above current, from the top down, each at its depth, so the list shows where the folder sits. */
static void add_ancestors(iw_address_state* address, const iw_item* current)
{
	const uint32_t depth = iw_item_depth(current);
	if (depth < 2) return;
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_item* ancestors = (iw_item*)iw_arena_array(&iw_app.scratch, depth, sizeof(iw_item), _Alignof(iw_item));
	if (ancestors != NULL)
	{
		iw_item walk = iw_item_clone(current->pidl);
		for (uint32_t level = depth - 1; level >= 1; --level)
		{
			iw_item_strip_to_parent(&walk);
			ancestors[level] = iw_item_clone(walk.pidl);
		}
		iw_item_free(&walk);
		for (uint32_t level = 1; level < depth; ++level)
		{
			add(address, &ancestors[level], (int32_t)level);
			iw_item_free(&ancestors[level]);
		}
	}
	iw_arena_restore(&iw_app.scratch, mark);
}

static bool is_blank(uint8_t c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static iw_string trim_text(iw_string text)
{
	size_t start = 0;
	size_t end = text.len;
	while (start < end && is_blank(text.p[start])) ++start;
	while (end > start && is_blank(text.p[end - 1])) --end;
	return iw_string_sub(text, start, end - start);
}

/* The text of the window as UTF-8 in the arena; empty when there is none. */
static iw_string window_text(HWND window, iw_arena* a)
{
	const iw_string none = IW_STR("");
	const int32_t length = GetWindowTextLengthW(window);
	wchar_t* buffer = (wchar_t*)iw_arena_array(a, (size_t)length + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (buffer == NULL) return none;
	const int32_t copied = GetWindowTextW(window, buffer, length + 1);
	const iw_string text = iw_text_utf8_arena(a, buffer, (size_t)copied);
	return text.p != NULL ? text : none;
}

static bool is_sep(wchar_t c)
{
	return c == '\\' || c == '/';
}

static wchar_t normal_sep(wchar_t c)
{
	return is_sep(c) ? kSeparator : c;
}

static bool is_drive_letter(wchar_t c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* The end of the root of w (a drive or UNC share, with its root directory when there is one, or a lone root
   directory). rooted says whether a root directory is there. */
static size_t root_end(const wchar_t* w, size_t n, bool* rooted)
{
	size_t i = 0;
	if (n >= 2 && is_sep(w[0]) && is_sep(w[1]))
	{
		i = 2;
		while (i < n && !is_sep(w[i])) ++i;
		if (i < n)
		{
			++i;
			while (i < n && !is_sep(w[i])) ++i;
		}
	}
	else if (n >= 2 && is_drive_letter(w[0]) && w[1] == ':')
	{
		i = 2;
	}
	else
	{
		*rooted = n >= 1 && is_sep(w[0]);
		return *rooted ? 1 : 0;
	}
	*rooted = i < n && is_sep(w[i]);
	return *rooted ? i + 1 : i;
}

/* Collapses each run of separators after the root to one. Works in place; returns the new length. */
static size_t collapse_separators(wchar_t* w, size_t n, size_t root)
{
	size_t out = root;
	for (size_t i = root; i < n; ++i)
	{
		if (is_sep(w[i]) && out > 0 && is_sep(w[out - 1])) continue;
		w[out++] = w[i];
	}
	return out;
}

/* Appends the part w[s, s + length) at out, after a separator when there are parts already. The copy runs forward
   and never passes what it reads. */
static size_t write_part(wchar_t* w, size_t out, size_t root, size_t s, size_t length)
{
	if (out > root) w[out++] = kSeparator;
	for (size_t i = 0; i < length; ++i) w[out++] = w[s + i];
	return out;
}

/* std::filesystem::path::lexically_normal for the paths this bar makes: "." parts go, a ".." removes the part before
   it, a ".." above a root is dropped and one with nothing before it stays. A separator is kept where a part that
   followed it was removed. Works in place on the parts after the root; returns the new length. */
static size_t resolve_parts(wchar_t* w, size_t n, size_t root, bool rooted)
{
	const bool ends_with_sep = n > root && is_sep(w[n - 1]);
	size_t out = root;
	size_t s = root;
	bool removed_last = false;
	while (s < n)
	{
		size_t e = s;
		while (e < n && !is_sep(w[e])) ++e;
		const size_t length = e - s;
		const bool dot = length == 1 && w[s] == '.';
		const bool dotdot = length == 2 && w[s] == '.' && w[s + 1] == '.';
		removed_last = dot;
		if (dotdot)
		{
			size_t start = out;
			while (start > root && !is_sep(w[start - 1])) --start;
			const bool last_is_dotdot = out - start == 2 && w[start] == '.' && w[start + 1] == '.';
			if (out > root && !last_is_dotdot)
			{
				out = start > root ? start - 1 : root;
				removed_last = true;
			}
			else if (!rooted)
			{
				out = write_part(w, out, root, s, length);
			}
		}
		else if (!dot)
		{
			out = write_part(w, out, root, s, length);
		}
		s = e + 1;
	}
	if (out > root && (ends_with_sep || removed_last)) w[out++] = kSeparator;
	if (out == 0)
	{
		w[0] = '.';
		out = 1;
	}
	return out;
}

/* The folder and the relative text as one path, normalised: one separator between them unless the folder ends with
   one. The result is NUL-terminated in the arena; empty when the arena refuses it. */
static iw_wslice path_join(iw_arena* a, iw_wslice folder, iw_wslice relative)
{
	const iw_wslice none = {NULL, 0};
	const bool separator = folder.len != 0 && !is_sep(folder.p[folder.len - 1]);
	size_t size = 0;
	if (!iw_add_size(folder.len, separator ? 1 : 0, &size) || !iw_add_size(size, relative.len, &size) ||
	    !iw_add_size(size, 1, &size))
		return none;
	wchar_t* w = (wchar_t*)iw_arena_array(a, size, sizeof(wchar_t), _Alignof(wchar_t));
	if (w == NULL) return none;
	size_t n = 0;
	for (size_t i = 0; i < folder.len; ++i) w[n++] = normal_sep(folder.p[i]);
	if (separator) w[n++] = kSeparator;
	for (size_t i = 0; i < relative.len; ++i) w[n++] = normal_sep(relative.p[i]);
	bool rooted = false;
	const size_t root = root_end(w, n, &rooted);
	n = collapse_separators(w, n, root);
	n = resolve_parts(w, n, root, rooted);
	w[n] = 0;
	return (iw_wslice){w, n};
}

/* Parses path in the desktop and navigates to it when it is a folder (the open of CAddressBar::HandleKey). */
static bool open_path(HWND owner, const iw_shell_folder* desktop, iw_wslice path)
{
	iw_item item = {NULL};
	if (FAILED(iw_shell_parse(desktop, owner, path, &item)) ||
	    (!iw_item_is_desktop(&item) && (iw_item_attributes(&item, SFGAO_FOLDER) & SFGAO_FOLDER) == 0))
	{
		iw_item_free(&item);
		return false;
	}
	address_navigate(&item);
	iw_item_free(&item);
	return true;
}

/* Enter in the edit: the typed path, as a folder of the current one first and then as a parsed display name. */
static void enter_text(iw_address_state* address, const iw_item* current)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const HWND owner = GetParent(address->combo);
	iw_string text = trim_text(window_text(combo_edit(address), &iw_app.scratch));
	if (text.len >= 2 && text.p[0] == '"' && text.p[text.len - 1] == '"') text = iw_string_sub(text, 1, text.len - 2);
	if (text.len == 0)
	{
		iw_arena_restore(&iw_app.scratch, mark);
		return;
	}

	if (iw_string_eq(text, IW_STR("..")))
	{
		if (!iw_item_is_null(current) && !iw_item_is_desktop(current))
		{
			iw_item parent = iw_item_clone(current->pidl);
			iw_item_strip_to_parent(&parent);
			address_navigate(&parent);
			iw_item_free(&parent);
		}
		iw_arena_restore(&iw_app.scratch, mark);
		return;
	}

	const iw_wslice typed = iw_text_wide_arena(&iw_app.scratch, text);
	iw_shell_folder desktop = iw_shell_desktop_folder();
	bool opened = false;
	if (typed.p != NULL && PathIsRelativeW(typed.p))
	{
		iw_string folder_text = IW_STR("");
		if (!iw_item_is_null(current) && iw_item_path(&iw_app.scratch, current, &folder_text))
		{
			const iw_wslice folder = iw_text_wide_arena(&iw_app.scratch, folder_text);
			iw_wslice combined = {NULL, 0};
			if (folder.p != NULL && folder.len != 0 && typed.len != 0)
				combined = path_join(&iw_app.scratch, folder, typed);
			opened = combined.len != 0 && open_path(owner, &desktop, combined);
		}
	}
	if (!opened && (typed.p == NULL || !open_path(owner, &desktop, typed))) MessageBeep(MB_OK);
	iw_shell_folder_close(&desktop);
	iw_arena_restore(&iw_app.scratch, mark);
}

void iw_address_create(iw_address_state* address, HWND owner, int32_t id)
{
	iw_arena_init_growable(&address->arena, 0);
	address->combo = CreateWindowExW(0, WC_COMBOBOXEXW, NULL,
	                                 CBS_DROPDOWN | WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 100, 300, owner,
	                                 (HMENU)(UINT_PTR)id, GetModuleHandleW(NULL), NULL);
	if (address->combo != NULL)
		SendMessageW(address->combo, CBEM_SETEXTENDEDSTYLE, CBES_EX_NOSIZELIMIT, CBES_EX_NOSIZELIMIT);
}

void iw_address_set(iw_address_state* address, iw_string label, int32_t icon)
{
	iw_text_set(&address->label, label);
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	COMBOBOXEXITEMW item = {0};
	item.mask = CBEIF_TEXT | CBEIF_IMAGE | CBEIF_SELECTEDIMAGE;
	item.iItem = -1;
	item.pszText = iw_text_wide_arena(&iw_app.scratch, iw_text_view(&address->label)).p;
	item.iImage = icon;
	item.iSelectedImage = icon;
	SendMessageW(address->combo, CBEM_SETITEMW, 0, (LPARAM)&item);
	iw_arena_restore(&iw_app.scratch, mark);
	iw_address_restore(address);
	InvalidateRect(address->combo, NULL, TRUE);
}

void iw_address_restore(iw_address_state* address)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice text = iw_text_wide_arena(&iw_app.scratch, iw_text_view(&address->label));
	SetWindowTextW(combo_edit(address), text.p);
	iw_arena_restore(&iw_app.scratch, mark);
}

void iw_address_drop_down(iw_address_state* address, const iw_item* current)
{
	const HCURSOR wait = iw_cursor_wait_begin();
	const HWND owner = GetParent(address->combo);
	SendMessageW(address->combo, CB_RESETCONTENT, 0, 0);
	clear(address);
	iw_item desktop = iw_item_desktop();
	int32_t selection = add(address, &desktop, 0);
	add_children(address, &desktop, 1);
	static const int32_t kSpecial[kSpecialFolders] = {CSIDL_MYPICTURES, CSIDL_MYVIDEO, CSIDL_MYMUSIC, CSIDL_DRIVES};
	for (size_t i = 0; i < kSpecialFolders; ++i)
	{
		iw_item item = {NULL};
		if (iw_item_open_special(&item, owner, kSpecial[i]))
		{
			add(address, &item, 1);
			if (kSpecial[i] == CSIDL_DRIVES) add_children(address, &item, 2);
		}
		iw_item_free(&item);
	}
	if (!iw_item_is_null(current))
	{
		add_ancestors(address, current);
		selection = add(address, current, (int32_t)iw_item_depth(current));
	}
	if (selection >= 0) SendMessageW(address->combo, CB_SETCURSEL, (WPARAM)selection, 0);
	iw_item_free(&desktop);
	SetCursor(wait);
}

iw_item iw_address_selected_folder(const iw_address_state* address)
{
	const LRESULT selected = SendMessageW(address->combo, CB_GETCURSEL, 0, 0);
	iw_item none = {NULL};
	if (selected < 0 || (size_t)selected >= address->count) return none;
	return iw_item_clone(address->items[(size_t)selected].pidl);
}

bool iw_address_has_key(const iw_address_state* address, const MSG* message)
{
	if (!IsWindow(address->combo) || message->hwnd == NULL) return false;
	if (message->hwnd == address->combo || IsChild(address->combo, message->hwnd)) return true;
	COMBOBOXINFO info = {sizeof info};
	return GetComboBoxInfo(combo_inner(address), &info) != FALSE && message->hwnd == info.hwndList;
}

bool iw_address_handle_key(iw_address_state* address, const MSG* message, const iw_item* current)
{
	if (message->message != WM_KEYDOWN || !iw_address_has_key(address, message) ||
	    (message->wParam != VK_RETURN && message->wParam != VK_ESCAPE))
		return false;
	const HWND inner = combo_inner(address);
	if (SendMessageW(inner, CB_GETDROPPEDSTATE, 0, 0) != 0)
	{
		/* The choice is taken before the popup closes and the edit text comes back. */
		iw_item item = {NULL};
		if (message->wParam == VK_RETURN) item = iw_address_selected_folder(address);
		SendMessageW(inner, CB_SHOWDROPDOWN, FALSE, 0);
		iw_address_restore(address);
		if (!iw_item_is_null(&item)) address_navigate(&item);
		iw_item_free(&item);
		return true;
	}
	if (message->wParam == VK_ESCAPE)
	{
		iw_address_restore(address);
		return true;
	}
	enter_text(address, current);
	return true;
}
