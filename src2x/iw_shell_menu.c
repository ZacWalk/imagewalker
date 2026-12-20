/* ImageWalker 2.0, 2.2 and 2.3 in C: the shell's context menus and the owner-drawn popups of shell items. The reference is the
   legacy's ShowMenu in shelltree.h and ProcessFolderWindowMessage and Invoke in ViewFolderWindow.h, and CShellMenu in
   ViewShellMenu.h. */

#define COBJMACROS
#include "iw_shell.h"

#include <stdint.h>
#include <string.h>

/* The tracked menu's IContextMenu2, which forwards the owner's menu messages. Menus are tracked on the UI thread, one at a
   time, so this is one static pointer. */
static IContextMenu2* tracked_menu2 = NULL;

iw_status iw_shell_context_build(HWND owner, IShellFolder* folder, LPCITEMIDLIST* children, size_t count,
                                 iw_shell_context* out)
{
	out->menu = NULL;
	out->hmenu = NULL;
	HRESULT hr;
	if (count == 0) hr = IShellFolder_CreateViewObject(folder, owner, &IID_IContextMenu, (void**)&out->menu);
	else
		hr = IShellFolder_GetUIObjectOf(folder, owner, (UINT)count, children, &IID_IContextMenu, NULL,
		                                (void**)&out->menu);
	if (FAILED(hr) || out->menu == NULL) return IW_FAILED;

	out->hmenu = CreatePopupMenu();
	if (out->hmenu == NULL)
	{
		iw_shell_context_free(out);
		return IW_FAILED;
	}
	hr = IContextMenu_QueryContextMenu(out->menu, out->hmenu, 0, 1, 0x7fff, CMF_EXPLORE);
	if (FAILED(hr))
	{
		iw_shell_context_free(out);
		return IW_FAILED;
	}
	return IW_OK;
}

void iw_shell_context_free(iw_shell_context* context)
{
	if (context->hmenu != NULL) DestroyMenu(context->hmenu);
	if (context->menu != NULL) IContextMenu_Release(context->menu);
	context->hmenu = NULL;
	context->menu = NULL;
}

iw_status iw_shell_track_context(HWND owner, IShellFolder* folder, LPCITEMIDLIST* children, size_t count,
                                 POINT screen_at)
{
	iw_shell_context context;
	const iw_status built = iw_shell_context_build(owner, folder, children, count, &context);
	if (built != IW_OK) return built;

	IContextMenu2* menu2 = NULL;
	if (FAILED(IContextMenu_QueryInterface(context.menu, &IID_IContextMenu2, (void**)&menu2))) menu2 = NULL;
	tracked_menu2 = menu2;

	const UINT command = TrackPopupMenu(context.hmenu, TPM_LEFTALIGN | TPM_RETURNCMD | TPM_RIGHTBUTTON, screen_at.x,
	                                    screen_at.y, 0, owner, NULL);

	tracked_menu2 = NULL;
	if (menu2 != NULL) IContextMenu2_Release(menu2);

	iw_status status = IW_OK;
	if (command != 0)
	{
		CMINVOKECOMMANDINFO info;
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.hwnd = owner;
		info.lpVerb = MAKEINTRESOURCEA(command - 1);
		info.nShow = SW_SHOWNORMAL;
		status = SUCCEEDED(IContextMenu_InvokeCommand(context.menu, &info)) ? IW_OK : IW_FAILED;
	}
	iw_shell_context_free(&context);
	return status;
}

iw_status iw_shell_invoke_verb(HWND owner, IShellFolder* folder, LPCITEMIDLIST* children, size_t count,
                               const char* verb)
{
	IContextMenu* menu = NULL;
	HRESULT hr;
	if (count == 0) hr = IShellFolder_CreateViewObject(folder, owner, &IID_IContextMenu, (void**)&menu);
	else hr = IShellFolder_GetUIObjectOf(folder, owner, (UINT)count, children, &IID_IContextMenu, NULL, (void**)&menu);
	if (FAILED(hr) || menu == NULL) return IW_FAILED;

	CMINVOKECOMMANDINFO info;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.hwnd = owner;
	info.lpVerb = verb;
	info.nShow = SW_SHOWNORMAL;
	hr = IContextMenu_InvokeCommand(menu, &info);
	IContextMenu_Release(menu);
	return SUCCEEDED(hr) ? IW_OK : IW_FAILED;
}

bool iw_shell_menu_forward(UINT message, WPARAM wparam, LPARAM lparam, LRESULT* result)
{
	if (tracked_menu2 == NULL) return false;
	if (message == WM_MENUCHAR)
	{
		IContextMenu3* menu3 = NULL;
		if (FAILED(IContextMenu2_QueryInterface(tracked_menu2, &IID_IContextMenu3, (void**)&menu3)) || menu3 == NULL)
			return false;
		const HRESULT hr = IContextMenu3_HandleMenuMsg2(menu3, message, wparam, lparam, result);
		IContextMenu3_Release(menu3);
		return SUCCEEDED(hr);
	}
	if (message == WM_DRAWITEM || message == WM_MEASUREITEM || message == WM_INITMENUPOPUP)
	{
		if (!SUCCEEDED(IContextMenu2_HandleMenuMsg(tracked_menu2, message, wparam, lparam))) return false;
		*result = 0;
		return true;
	}
	return false;
}

/* ---- Owner-drawn popups ------------------------------------------------------------------------------------------------ */

iw_status iw_popup_create(iw_popup* popup)
{
	memset(popup, 0, sizeof *popup);
	iw_arena_init_growable(&popup->arena, 0);
	popup->menu = CreatePopupMenu();
	if (popup->menu == NULL)
	{
		iw_arena_free(&popup->arena);
		return IW_FAILED;
	}
	return IW_OK;
}

void iw_popup_destroy(iw_popup* popup)
{
	if (popup->menu != NULL) DestroyMenu(popup->menu);
	popup->menu = NULL;
	iw_arena_free(&popup->arena);
}

iw_status iw_popup_add_text(iw_popup* popup, UINT id, iw_wstring text)
{
	const iw_wstring copy = iw_arena_wstring(&popup->arena, text);
	if (copy.p == NULL) return IW_FAILED;
	return AppendMenuW(popup->menu, MF_ENABLED | MF_STRING, id, copy.p) ? IW_OK : IW_FAILED;
}

iw_status iw_popup_add_separator(iw_popup* popup)
{
	return AppendMenuW(popup->menu, MF_SEPARATOR, 0, NULL) ? IW_OK : IW_FAILED;
}

iw_status iw_popup_add_pidl(iw_popup* popup, UINT id, LPCITEMIDLIST absolute, iw_wstring prefix)
{
	iw_popup_item* item = (iw_popup_item*)iw_arena_alloc(&popup->arena, sizeof *item, _Alignof(iw_popup_item));
	if (item == NULL) return IW_FAILED;

	iw_wstring path = {NULL, 0};
	iw_wstring tail;
	if (iw_shell_file_path(&popup->arena, absolute, &path) == IW_OK) tail = path;
	else tail = iw_shell_pidl_name(&popup->arena, absolute);
	if (tail.p == NULL && tail.len != 0) return IW_FAILED;

	const size_t total = prefix.len + tail.len;
	wchar_t* text = (wchar_t*)iw_arena_alloc_uninit(&popup->arena, (total + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (text == NULL) return IW_FAILED;
	if (prefix.len != 0) memcpy(text, prefix.p, prefix.len * sizeof(wchar_t));
	if (tail.len != 0) memcpy(text + prefix.len, tail.p, tail.len * sizeof(wchar_t));
	text[total] = 0;

	item->magic = IW_POPUP_ITEM_MAGIC;
	item->icon = iw_shell_pidl_icon(absolute, false);
	item->text = iw_wstring_make(text, total);

	MENUITEMINFOW info;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.fMask = MIIM_ID | MIIM_TYPE | MIIM_DATA;
	info.wID = id;
	info.fType = MFT_OWNERDRAW;
	info.dwItemData = (ULONG_PTR)item;
	return InsertMenuItemW(popup->menu, UINT_MAX, TRUE, &info) ? IW_OK : IW_FAILED;
}

bool iw_popup_measure(MEASUREITEMSTRUCT* measure)
{
	if (measure->CtlType != ODT_MENU) return false;
	const iw_popup_item* item = (const iw_popup_item*)(uintptr_t)measure->itemData;
	if (item == NULL || item->magic != IW_POPUP_ITEM_MAGIC) return false;

	HDC dc = CreateICW(L"DISPLAY", NULL, NULL, NULL);
	if (dc == NULL)
	{
		measure->itemWidth = 20;
		measure->itemHeight = 24;
		return true;
	}
	HGDIOBJ old = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
	SIZE size = {0, 0};
	GetTextExtentPoint32W(dc, item->text.p, (int)item->text.len, &size);
	SelectObject(dc, old);
	DeleteDC(dc);

	measure->itemWidth = (UINT)size.cx + 20;
	measure->itemHeight = size.cy > 24 ? (UINT)size.cy : 24;
	return true;
}

const iw_popup_item* iw_popup_item_of(const DRAWITEMSTRUCT* draw)
{
	if (draw->CtlType != ODT_MENU) return NULL;
	const iw_popup_item* item = (const iw_popup_item*)(uintptr_t)draw->itemData;
	return item != NULL && item->magic == IW_POPUP_ITEM_MAGIC ? item : NULL;
}
