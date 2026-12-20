/* WP3 in-app tests: the shell's context menus and the owner-drawn popups of shell items. The reference is the legacy's ShowMenu
   (shelltree.h): GetUIObjectOf for one item, CreateViewObject for a folder's background, and QueryContextMenu(menu, 0, 1, 0x7fff,
   CMF_EXPLORE). The legacy's calls are replayed here, and the items they make must be the items iw_shell_context_build makes:
   the same IDs, types, states, texts and verbs. The popups follow CShellMenu::AddItem (ViewShellMenu.h). */

#define COBJMACROS
#include "iw_shell.h"
#include "iw_test.h"
#include "wp3_test_support.h"

#include <string.h>

typedef struct wp3_menu_entry
{
	UINT id;
	UINT type;
	UINT state;
	wchar_t text[256];
	wchar_t verb[64];
} wp3_menu_entry;

typedef struct wp3_menu_dump
{
	size_t count;
	wp3_menu_entry* items;
} wp3_menu_dump;

/* Every item of the menu, with its command ID, type, state, text, and the verb its ID names (IContextMenu takes the ID less
   the first ID the menu was queried from, 1). */
static bool wp3_dump_menu(iw_arena* a, HMENU menu, IContextMenu* context, wp3_menu_dump* out)
{
	out->count = 0;
	out->items = NULL;
	const int count = GetMenuItemCount(menu);
	if (count < 0) return false;
	if (count == 0) return true;
	out->items = (wp3_menu_entry*)iw_arena_array(a, (size_t)count, sizeof(wp3_menu_entry), _Alignof(wp3_menu_entry));
	if (out->items == NULL) return false;
	out->count = (size_t)count;
	for (int i = 0; i < count; ++i)
	{
		wp3_menu_entry* entry = &out->items[i];
		MENUITEMINFOW info;
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | MIIM_STRING;
		info.dwTypeData = entry->text;
		info.cch = (UINT)(sizeof entry->text / sizeof entry->text[0]);
		if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &info)) return false;
		entry->id = info.wID;
		entry->type = info.fType;
		entry->state = info.fState;
		/* Separators carry no command, and a handler's IDs outside the query's range are not its commands. */
		if ((entry->type & MFT_SEPARATOR) == 0 && entry->id >= 1 && entry->id <= 0x7fff && context != NULL)
		{
			const HRESULT hr = IContextMenu_GetCommandString(context, (UINT_PTR)(entry->id - 1), GCS_VERBW, NULL,
			                                                 (LPSTR)entry->verb,
			                                                 (UINT)(sizeof entry->verb / sizeof entry->verb[0]));
			if (FAILED(hr)) entry->verb[0] = 0;
		}
	}
	return true;
}

static bool wp3_same_entry(const wp3_menu_entry* x, const wp3_menu_entry* y)
{
	return x->type == y->type && x->state == y->state && wcscmp(x->text, y->text) == 0 && wcscmp(x->verb, y->verb) == 0;
}

/* The same items as a multiset: each item of a has one equal item of b, which no other item of a takes. The handlers fill the
   menu as they load, so two builds of one menu can order their items, and number them, differently; the items must match. */
static bool wp3_same_dump(iw_arena* arena, const wp3_menu_dump* a, const wp3_menu_dump* b)
{
	if (a->count != b->count) return false;
	bool* matched = (bool*)iw_arena_array(arena, b->count, sizeof(bool), _Alignof(bool));
	if (matched == NULL && b->count > 0) return false;
	if (b->count > 0) memset(matched, 0, b->count * sizeof(bool));
	for (size_t i = 0; i < a->count; ++i)
	{
		bool found = false;
		for (size_t j = 0; j < b->count && !found; ++j)
		{
			if (!matched[j] && wp3_same_entry(&a->items[i], &b->items[j]))
			{
				matched[j] = true;
				found = true;
			}
		}
		if (!found) return false;
	}
	return true;
}

static bool wp3_has_verb(const wp3_menu_dump* dump, const wchar_t* verb)
{
	for (size_t i = 0; i < dump->count; ++i)
	{
		if (_wcsicmp(dump->items[i].verb, verb) == 0) return true;
	}
	return false;
}

/* A window of this process to own the menus, as the legacy's tree host owns its ShowMenu menus: the shell adds some items only
   for a window owner (Defender's, for one), so every menu here is built with one. */
static HWND wp3_menu_owner(void)
{
	return CreateWindowExW(0, L"STATIC", L"wp3-menu", WS_POPUP, 0, 0, 0, 0, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

/* The legacy's ShowMenu for one item: GetUIObjectOf, a popup menu, and QueryContextMenu with its arguments. */
static bool wp3_replay_item_menu(iw_arena* a, HWND owner, IShellFolder* folder, LPCITEMIDLIST child, wp3_menu_dump* out)
{
	LPCITEMIDLIST items[1] = {child};
	IContextMenu* menu = NULL;
	if (FAILED(IShellFolder_GetUIObjectOf(folder, owner, 1, items, &IID_IContextMenu, NULL, (void**)&menu)) ||
	    menu == NULL)
	{
		return false;
	}
	HMENU hmenu = CreatePopupMenu();
	const bool ok = hmenu != NULL && SUCCEEDED(IContextMenu_QueryContextMenu(menu, hmenu, 0, 1, 0x7fff, CMF_EXPLORE)) &&
	                wp3_dump_menu(a, hmenu, menu, out);
	if (hmenu != NULL) DestroyMenu(hmenu);
	IContextMenu_Release(menu);
	return ok;
}

/* The legacy's ShowMenu for a folder's background: CreateViewObject, then the same QueryContextMenu. */
static bool wp3_replay_background_menu(iw_arena* a, HWND owner, IShellFolder* folder, wp3_menu_dump* out)
{
	IContextMenu* menu = NULL;
	if (FAILED(IShellFolder_CreateViewObject(folder, owner, &IID_IContextMenu, (void**)&menu)) || menu == NULL)
		return false;
	HMENU hmenu = CreatePopupMenu();
	const bool ok = hmenu != NULL && SUCCEEDED(IContextMenu_QueryContextMenu(menu, hmenu, 0, 1, 0x7fff, CMF_EXPLORE)) &&
	                wp3_dump_menu(a, hmenu, menu, out);
	if (hmenu != NULL) DestroyMenu(hmenu);
	IContextMenu_Release(menu);
	return ok;
}

/* Opens the folder a file is in, and finds the file's child PIDL in it. The caller frees *file with iw_pidl_free and releases
 *folder. */
static bool wp3_open_file_folder(iw_check_ctx* ctx, iw_arena* a, iw_wstring dir, const wchar_t* name,
                                 LPITEMIDLIST* file, IShellFolder** folder)
{
	*file = NULL;
	*folder = NULL;
	const iw_wstring path = wp3_join(a, dir, name);
	if (path.p == NULL || !wp3_write(path, "menu")) return false;
	IW_TEST_CHECK(ctx, iw_shell_pidl_from_path(a, path, file) == IW_OK && *file != NULL);
	if (*file == NULL) return false;
	LPITEMIDLIST parent = iw_pidl_parent(*file);
	const bool opened = parent != NULL && iw_shell_folder_open(parent, true, folder) == IW_OK && *folder != NULL;
	iw_pidl_free(parent);
	return opened;
}

/* One build of the shell's menu for a file (child) or for a folder's background (child null), and the legacy's build of the
   same menu, each dumped. */
static bool wp3_build_pair(iw_arena* a, HWND owner, IShellFolder* folder, LPCITEMIDLIST child, wp3_menu_dump* mine,
                           wp3_menu_dump* legacy)
{
	LPCITEMIDLIST items[1] = {child};
	iw_shell_context context;
	const bool built = iw_shell_context_build(owner, folder, items, child != NULL ? 1 : 0, &context) == IW_OK;
	const bool dumped = built && context.hmenu != NULL && wp3_dump_menu(a, context.hmenu, context.menu, mine);
	iw_shell_context_free(&context);
	if (!dumped) return false;
	return child != NULL ? wp3_replay_item_menu(a, owner, folder, child, legacy)
	                     : wp3_replay_background_menu(a, owner, folder, legacy);
}

/* The shell's handlers add some of their items as they load, so one build of a menu can differ from the next for a moment.
   Builds are compared until two agree; a wrapper that made other items would never agree with the legacy's. */
static bool wp3_menu_matches_legacy(iw_arena* a, HWND owner, IShellFolder* folder, LPCITEMIDLIST child,
                                    wp3_menu_dump* mine)
{
	for (int attempt = 0; attempt < 5; ++attempt)
	{
		wp3_menu_dump legacy;
		if (wp3_build_pair(a, owner, folder, child, mine, &legacy) && mine->count > 0 &&
		    wp3_same_dump(a, mine, &legacy))
			return true;
	}
	return false;
}

static void wp3_menu_for_a_file_is_the_legacy_menu(iw_check_ctx* ctx)
{
	iw_wstring folder_path;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder_path) == IW_OK);
	if (folder_path.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	HWND owner = wp3_menu_owner();
	IW_TEST_CHECK(ctx, owner != NULL);

	LPITEMIDLIST file = NULL;
	IShellFolder* folder = NULL;
	if (owner != NULL && wp3_open_file_folder(ctx, &a, folder_path, L"wp3-menu-file.txt", &file, &folder) &&
	    folder != NULL)
	{
		LPCITEMIDLIST child = iw_pidl_last(file);
		wp3_menu_dump mine = {0, NULL};
		IW_TEST_CHECK(ctx, wp3_menu_matches_legacy(&a, owner, folder, child, &mine));
		/* The verbs a file's menu has here, whatever handlers the machine adds. */
		IW_TEST_CHECK(ctx, wp3_has_verb(&mine, L"cut") && wp3_has_verb(&mine, L"copy"));
		IW_TEST_CHECK(ctx, wp3_has_verb(&mine, L"delete") && wp3_has_verb(&mine, L"properties"));
	}
	if (folder != NULL) IShellFolder_Release(folder);
	if (owner != NULL) DestroyWindow(owner);
	iw_pidl_free(file);
	iw_arena_free(&a);
}

static void wp3_menu_for_the_background_is_the_legacy_menu(iw_check_ctx* ctx)
{
	iw_wstring folder_path;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder_path) == IW_OK);
	if (folder_path.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	HWND owner = wp3_menu_owner();
	IW_TEST_CHECK(ctx, owner != NULL);

	LPITEMIDLIST file = NULL;
	IShellFolder* folder = NULL;
	if (owner != NULL && wp3_open_file_folder(ctx, &a, folder_path, L"wp3-menu-background.txt", &file, &folder) &&
	    folder != NULL)
	{
		wp3_menu_dump mine = {0, NULL};
		IW_TEST_CHECK(ctx, wp3_menu_matches_legacy(&a, owner, folder, NULL, &mine));
		IW_TEST_CHECK(ctx, wp3_has_verb(&mine, L"properties"));
	}
	if (folder != NULL) IShellFolder_Release(folder);
	if (owner != NULL) DestroyWindow(owner);
	iw_pidl_free(file);
	iw_arena_free(&a);
}

static void wp3_menu_popup_items_are_owner_drawn_with_their_shell_text(iw_check_ctx* ctx)
{
	iw_wstring folder_path;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder_path) == IW_OK);
	if (folder_path.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);

	LPITEMIDLIST file = NULL;
	IShellFolder* folder = NULL;
	if (wp3_open_file_folder(ctx, &a, folder_path, L"wp3-menu-popup.txt", &file, &folder))
	{
		if (folder != NULL) IShellFolder_Release(folder);
		iw_popup popup;
		IW_TEST_CHECK(ctx, iw_popup_create(&popup) == IW_OK && popup.menu != NULL);
		if (popup.menu != NULL)
		{
			IW_TEST_CHECK(ctx, iw_popup_add_text(&popup, 100, IW_WSTR("Copy To")) == IW_OK);
			IW_TEST_CHECK(ctx, iw_popup_add_separator(&popup) == IW_OK);
			IW_TEST_CHECK(ctx, iw_popup_add_pidl(&popup, 101, file, IW_WSTR("Move to ")) == IW_OK);
			IW_TEST_CHECK(ctx, GetMenuItemCount(popup.menu) == 3);

			MENUITEMINFOW info;
			memset(&info, 0, sizeof info);
			info.cbSize = sizeof info;
			info.fMask = MIIM_FTYPE | MIIM_DATA;
			IW_TEST_CHECK(ctx, GetMenuItemInfoW(popup.menu, 0, TRUE, &info) && (info.fType & MFT_OWNERDRAW) == 0);
			memset(&info, 0, sizeof info);
			info.cbSize = sizeof info;
			info.fMask = MIIM_FTYPE | MIIM_DATA;
			IW_TEST_CHECK(ctx, GetMenuItemInfoW(popup.menu, 2, TRUE, &info) && (info.fType & MFT_OWNERDRAW) != 0);
			const ULONG_PTR data = info.dwItemData;
			IW_TEST_CHECK(ctx, data != 0);

			DRAWITEMSTRUCT draw;
			memset(&draw, 0, sizeof draw);
			draw.CtlType = ODT_MENU;
			draw.itemData = data;
			const iw_popup_item* record = iw_popup_item_of(&draw);
			IW_TEST_CHECK(ctx, record != NULL && record->magic == IW_POPUP_ITEM_MAGIC);
			iw_wstring path = {NULL, 0};
			IW_TEST_CHECK(ctx, iw_shell_file_path(&a, file, &path) == IW_OK);
			if (record != NULL && path.p != NULL)
			{
				const size_t expected_len = wcslen(L"Move to ") + path.len;
				bool same = record->text.len == expected_len;
				same = same && memcmp(record->text.p, L"Move to ", wcslen(L"Move to ") * sizeof(wchar_t)) == 0;
				same = same && memcmp(record->text.p + wcslen(L"Move to "), path.p, path.len * sizeof(wchar_t)) == 0;
				IW_TEST_CHECK(ctx, same);
			}

			MEASUREITEMSTRUCT measure;
			memset(&measure, 0, sizeof measure);
			measure.CtlType = ODT_MENU;
			measure.itemData = data;
			IW_TEST_CHECK(ctx, iw_popup_measure(&measure));
			IW_TEST_CHECK(ctx, measure.itemWidth > 0 && measure.itemHeight >= 24);

			/* An item the program did not make is neither measured nor drawn by it. */
			measure.itemData = 0;
			IW_TEST_CHECK(ctx, !iw_popup_measure(&measure));
			draw.itemData = 0;
			IW_TEST_CHECK(ctx, iw_popup_item_of(&draw) == NULL);

			LRESULT result = 0;
			IW_TEST_CHECK(ctx, !iw_shell_menu_forward(WM_MEASUREITEM, 0, 0, &result));
			iw_popup_destroy(&popup);
		}
	}
	else if (folder != NULL)
	{
		IShellFolder_Release(folder);
	}
	iw_pidl_free(file);
	iw_arena_free(&a);
}

static const iw_test_case wp3_menu_cases[] = {
	{"ContextMenuForAFileIsTheLegacyMenu", wp3_menu_for_a_file_is_the_legacy_menu},
	{"ContextMenuForTheBackgroundIsTheLegacyMenu", wp3_menu_for_the_background_is_the_legacy_menu},
	{"PopupItemsAreOwnerDrawnWithTheirShellText", wp3_menu_popup_items_are_owner_drawn_with_their_shell_text},
};

const iw_test_suite iw2x_wp3_menu = IW_TEST_SUITE("wp3 menu", wp3_menu_cases);
