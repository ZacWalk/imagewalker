/* Shell items, shell folders and the enumerator (shell.h): PIDLs the shell allocates, owned one at a time. */

#include "iw_app.h"

/* The largest PIDL the settings may describe (nMaxItemListBytes). */
#define IW_MAX_ITEM_LIST_BYTES (64 * 1024)

/* The settings are user-supplied: the SHITEMIDs are walked against the bytes they arrived in. */
static bool iw_item_list_valid(iw_view_u8 bytes)
{
	iw_reader reader;
	if (bytes.p == NULL || bytes.len < sizeof(uint16_t) || bytes.len > IW_MAX_ITEM_LIST_BYTES) return false;
	reader = iw_reader_make(bytes);
	for (;;)
	{
		size_t start = reader.pos;
		uint16_t cb = iw_read_u16le(&reader);
		if (reader.failed) return false;
		if (cb == 0) return true;
		if ((size_t)cb < sizeof(SHITEMID) || (size_t)cb > bytes.len - start) return false;
		iw_reader_seek(&reader, start + cb);
	}
}

iw_item iw_item_clone(LPCITEMIDLIST pidl)
{
	iw_item item = {NULL};
	if (pidl != NULL) item.pidl = ILCloneFull(pidl);
	return item;
}

void iw_item_free(iw_item* item)
{
	CoTaskMemFree(item->pidl);
	item->pidl = NULL;
}

void iw_item_attach(iw_item* item, LPITEMIDLIST pidl)
{
	CoTaskMemFree(item->pidl);
	item->pidl = pidl;
}

LPITEMIDLIST iw_item_detach(iw_item* item)
{
	LPITEMIDLIST pidl = item->pidl;
	item->pidl = NULL;
	return pidl;
}

bool iw_item_is_null(const iw_item* item)
{
	return item->pidl == NULL;
}

bool iw_item_is_desktop(const iw_item* item)
{
	return item->pidl != NULL && item->pidl->mkid.cb == 0;
}

/* Two null items are the same; a null item is the same as no other. */
bool iw_item_same(const iw_item* a, const iw_item* b)
{
	if (a->pidl == NULL || b->pidl == NULL) return a->pidl == b->pidl;
	return ILIsEqual(a->pidl, b->pidl) != FALSE;
}

uint32_t iw_item_depth(const iw_item* item)
{
	uint32_t depth = 0;
	for (LPCITEMIDLIST p = item->pidl; p != NULL && p->mkid.cb != 0; p = ILGetNext(p)) ++depth;
	return depth;
}

void iw_item_strip_to_parent(iw_item* item)
{
	if (item->pidl != NULL) ILRemoveLastID(item->pidl);
}

void iw_item_cat(iw_item* out, const iw_item* parent, const iw_item* child)
{
	LPITEMIDLIST combined = ILCombine(parent->pidl, child->pidl);
	if (combined != NULL) iw_item_attach(out, combined);
}

bool iw_item_open_special(iw_item* item, HWND owner, int32_t csidl)
{
	LPITEMIDLIST pidl = NULL;
	HRESULT hr = SHGetSpecialFolderLocation(owner, csidl, &pidl);
	if (FAILED(hr) || pidl == NULL)
	{
		CoTaskMemFree(pidl);
		return false;
	}
	iw_item_attach(item, pidl);
	return true;
}

bool iw_item_path(iw_arena* a, const iw_item* item, iw_string* out)
{
	PWSTR path = NULL;
	iw_string text = {NULL, 0};
	bool found = false;
	if (item->pidl != NULL && SUCCEEDED(SHGetNameFromIDList(item->pidl, SIGDN_FILESYSPATH, &path)) && path != NULL)
	{
		text = iw_text_utf8_arena(a, path, (size_t)lstrlenW(path));
		found = text.p != NULL && text.len != 0;
	}
	CoTaskMemFree(path);
	if (found) *out = text;
	return found;
}

bool iw_shell_show_file(iw_wslice path)
{
	PIDLIST_ABSOLUTE item = NULL;
	HRESULT hr = SHParseDisplayName(path.p, NULL, &item, 0, NULL);
	if (SUCCEEDED(hr)) hr = item != NULL ? SHOpenFolderAndSelectItems(item, 0, NULL, 0) : E_FAIL;
	CoTaskMemFree(item);
	if (SUCCEEDED(hr)) return true;
	iw_log_write(IW_LOG_ERROR, IW_STR("Could not select the file in Windows Explorer"));
	return false;
}

bool iw_shell_copy_file_path(HWND owner, iw_wslice path)
{
	size_t bytes;
	if (!iw_add_size(path.len, 1, &bytes) || !iw_mul_size(bytes, sizeof(*path.p), &bytes))
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("File path is too long for the clipboard"));
		return false;
	}
	const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
	if (memory == NULL)
	{
		iw_log_last_error(IW_STR("Allocate clipboard text"));
		return false;
	}
	void* text = GlobalLock(memory);
	bool copied = false;
	if (text == NULL) iw_log_last_error(IW_STR("Lock clipboard text"));
	else
	{
		memcpy(text, path.p, bytes);
		GlobalUnlock(memory);
		if (!OpenClipboard(owner)) iw_log_last_error(IW_STR("Open clipboard"));
		else
		{
			copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory) != NULL;
			if (!copied) iw_log_last_error(IW_STR("Copy file path to clipboard"));
			CloseClipboard();
		}
	}
	if (!copied) GlobalFree(memory);
	return copied;
}

iw_string iw_item_type_name(iw_arena* a, const iw_item* item)
{
	SHFILEINFOW info;
	size_t length = 0;
	memset(&info, 0, sizeof info);
	if (item->pidl != NULL)
		SHGetFileInfoW((LPCWSTR)item->pidl, 0, &info, (UINT)sizeof info, SHGFI_PIDL | SHGFI_TYPENAME);
	while (length < ARRAYSIZE(info.szTypeName) && info.szTypeName[length] != 0) ++length;
	return iw_text_utf8_arena(a, info.szTypeName, length);
}

uint32_t iw_item_attributes(const iw_item* item, uint32_t mask)
{
	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	info.dwAttributes = mask;
	if (item->pidl == NULL) return 0;
	if (SHGetFileInfoW((LPCWSTR)item->pidl, 0, &info, (UINT)sizeof info,
	                   SHGFI_PIDL | SHGFI_ATTRIBUTES | SHGFI_ATTR_SPECIFIED) == 0)
		return 0;
	return info.dwAttributes;
}

/* The map key hashes the first SHITEMID's data, where a file's name, size and write time sit, so an edited file
   gets a new key. */
uint32_t iw_item_hash_key(const iw_item* item)
{
	uint32_t hash = 0;
	iw_view_u8 bytes = {NULL, 0};
	if (item->pidl != NULL && (size_t)item->pidl->mkid.cb > sizeof(USHORT))
	{
		size_t cb = item->pidl->mkid.cb;
		bytes = iw_view_u8_make((const uint8_t*)item->pidl + sizeof(USHORT), cb - sizeof(USHORT));
	}
	for (size_t i = 0; i < bytes.len; ++i) hash = (hash << 5) + hash + bytes.p[i];
	return hash;
}

uint32_t iw_item_size(const iw_item* item)
{
	return item->pidl != NULL ? ILGetSize(item->pidl) : 0;
}

bool iw_item_from_settings(iw_item* item, const char* section, const char* key)
{
	iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_view_u8 bytes = {NULL, 0};
	bool ok = iw_settings_get_binary(&iw_app.scratch, section, key, &bytes) && iw_item_list_valid(bytes);
	if (ok)
	{
		LPITEMIDLIST pidl = (LPITEMIDLIST)CoTaskMemAlloc(bytes.len);
		ok = pidl != NULL;
		if (ok)
		{
			memcpy(pidl, bytes.p, bytes.len);
			iw_item_attach(item, pidl);
		}
	}
	iw_arena_restore(&iw_app.scratch, mark);
	return ok;
}

void iw_item_to_settings(const iw_item* item, const char* section, const char* key)
{
	iw_view_u8 bytes = {NULL, 0};
	if (item->pidl != NULL) bytes = iw_view_u8_make((const uint8_t*)item->pidl, iw_item_size(item));
	iw_settings_put_binary(section, key, bytes);
}

iw_item iw_item_desktop(void)
{
	iw_item desktop = {NULL};
	(void)iw_item_open_special(&desktop, NULL, CSIDL_DESKTOP);
	return desktop;
}

iw_shell_folder iw_shell_desktop_folder(void)
{
	iw_shell_folder folder = {NULL};
	iw_item desktop = iw_item_desktop();
	(void)iw_shell_folder_open(&folder, &desktop);
	iw_item_free(&desktop);
	return folder;
}

/* Tries the remembered folder, then My Pictures, Personal and the desktop; the first that open accepts is returned as
   a PIDL the caller frees with iw_item_free, or null when none is accepted. */
iw_item iw_shell_startup_folder(HWND owner, const iw_item* remembered, bool (*open)(void* ctx, const iw_item* item),
                                void* ctx)
{
	iw_item item = {NULL};
	if (!iw_item_is_null(remembered) && open(ctx, remembered)) return iw_item_clone(remembered->pidl);
	if (iw_item_open_special(&item, owner, CSIDL_MYPICTURES) && open(ctx, &item)) return item;
	iw_item_free(&item);
	if (iw_item_open_special(&item, owner, CSIDL_PERSONAL) && open(ctx, &item)) return item;
	iw_item_free(&item);
	item = iw_item_desktop();
	if (open(ctx, &item)) return item;
	iw_item_free(&item);
	return item;
}

HRESULT iw_shell_folder_open(iw_shell_folder* folder, const iw_item* item)
{
	IShellFolder* desktop = NULL;
	IShellFolder* bound = NULL;
	HRESULT hr;
	if (iw_item_is_null(item)) return E_INVALIDARG;
	hr = SHGetDesktopFolder(&desktop);
	if (FAILED(hr)) return hr;
	if (iw_item_is_desktop(item))
	{
		iw_shell_folder_close(folder);
		folder->folder = desktop;
		return S_OK;
	}
	hr = IShellFolder_BindToObject(desktop, item->pidl, NULL, &IID_IShellFolder, (void**)&bound);
	IShellFolder_Release(desktop);
	if (SUCCEEDED(hr))
	{
		iw_shell_folder_close(folder);
		folder->folder = bound;
	}
	return hr;
}

void iw_shell_folder_close(iw_shell_folder* folder)
{
	if (folder->folder != NULL)
	{
		IShellFolder_Release(folder->folder);
		folder->folder = NULL;
	}
}

iw_string iw_shell_folder_name(iw_arena* a, const iw_shell_folder* folder, const iw_item* item, DWORD flags)
{
	STRRET name;
	PWSTR text = NULL;
	iw_string result = {NULL, 0};
	memset(&name, 0, sizeof name);
	if (folder->folder == NULL || item->pidl == NULL) return result;
	if (FAILED(IShellFolder_GetDisplayNameOf(folder->folder, item->pidl, (SHGDNF)flags, &name))) return result;
	if (SUCCEEDED(StrRetToStrW(&name, item->pidl, &text)) && text != NULL)
		result = iw_text_utf8_arena(a, text, (size_t)lstrlenW(text));
	CoTaskMemFree(text);
	return result;
}

void iw_shell_resolve_link(iw_item* item)
{
	IShellFolder* parent = NULL;
	PCUITEMID_CHILD child = NULL;
	IShellLinkW* link = NULL;
	LPITEMIDLIST target = NULL;
	HRESULT hr;
	if (item->pidl == NULL || FAILED(SHBindToParent(item->pidl, &IID_IShellFolder, (void**)&parent, &child))) return;
	hr = IShellFolder_GetUIObjectOf(parent, NULL, 1, &child, &IID_IShellLinkW, NULL, (void**)&link);
	IShellFolder_Release(parent);
	if (FAILED(hr)) return;
	hr = IShellLinkW_GetIDList(link, &target);
	IShellLinkW_Release(link);
	if (SUCCEEDED(hr) && target != NULL) iw_item_attach(item, target);
}

HRESULT iw_shell_parse(const iw_shell_folder* folder, HWND owner, iw_wslice name, iw_item* out)
{
	LPITEMIDLIST pidl = NULL;
	ULONG eaten = 0;
	HRESULT hr;
	if (name.p == NULL || name.len == 0 || folder->folder == NULL) return E_INVALIDARG;
	hr = IShellFolder_ParseDisplayName(folder->folder, owner, NULL, name.p, &eaten, &pidl, NULL);
	if (SUCCEEDED(hr)) iw_item_attach(out, pidl);
	return hr;
}

HRESULT iw_shell_items_create(iw_shell_items* items, HWND owner, const iw_shell_folder* folder, DWORD flags)
{
	IEnumIDList* raw = NULL;
	HRESULT hr = folder != NULL && folder->folder != NULL
	                 ? IShellFolder_EnumObjects(folder->folder, owner, (SHCONTF)flags, &raw)
	                 : E_INVALIDARG;
	if (SUCCEEDED(hr))
	{
		iw_shell_items_close(items);
		items->items = raw;
	}
	return hr;
}

void iw_shell_items_close(iw_shell_items* items)
{
	if (items->items != NULL)
	{
		IEnumIDList_Release(items->items);
		items->items = NULL;
	}
}

HRESULT iw_shell_items_next(iw_shell_items* items, LPITEMIDLIST* pidl)
{
	ULONG fetched = 0;
	*pidl = NULL;
	if (items->items == NULL) return S_FALSE;
	return IEnumIDList_Next(items->items, 1, pidl, &fetched);
}
