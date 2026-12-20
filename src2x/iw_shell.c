/* ImageWalker 2.0, 2.2 and 2.3 in C: PIDLs, folders, enumeration, names, icons and type names, shell actions, browse, recycle
   and transfer. The legacy's wrappers (include\iw\shell.h, legacy\ShellFileOperations.h, core\recycle.h, shelltree.h) and the
   item code of ViewModelItems.cpp and App.cpp are the reference for every rule here. */

#define COBJMACROS
#include "iw_shell.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <knownfolders.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>

/* ---- PIDLs ------------------------------------------------------------------------------------------------------------ */

static LPCITEMIDLIST pidl_next(LPCITEMIDLIST p)
{
	return (LPCITEMIDLIST)((const BYTE*)p + p->mkid.cb);
}

/* The bytes of a PIDL, its terminator included. */
static size_t pidl_size(LPCITEMIDLIST pidl)
{
	size_t total = 0;
	LPCITEMIDLIST at = pidl;
	while (at->mkid.cb != 0)
	{
		total += at->mkid.cb;
		at = pidl_next(at);
	}
	return total + sizeof(USHORT);
}

void iw_pidl_free(LPITEMIDLIST pidl)
{
	if (pidl != NULL) CoTaskMemFree(pidl);
}

LPITEMIDLIST iw_pidl_copy(LPCITEMIDLIST pidl)
{
	if (pidl == NULL) return NULL;
	const size_t bytes = pidl_size(pidl);
	LPITEMIDLIST out = (LPITEMIDLIST)CoTaskMemAlloc(bytes);
	if (out != NULL) memcpy(out, pidl, bytes);
	return out;
}

LPITEMIDLIST iw_pidl_join(LPCITEMIDLIST parent, LPCITEMIDLIST child)
{
	if (child == NULL) return NULL;
	if (parent == NULL || parent->mkid.cb == 0) return iw_pidl_copy(child);
	if (child->mkid.cb == 0) return iw_pidl_copy(parent);
	const size_t keep = pidl_size(parent) - sizeof(USHORT);
	const size_t tail = pidl_size(child);
	LPITEMIDLIST out = (LPITEMIDLIST)CoTaskMemAlloc(keep + tail);
	if (out == NULL) return NULL;
	memcpy(out, parent, keep);
	memcpy((BYTE*)out + keep, child, tail);
	return out;
}

LPITEMIDLIST iw_pidl_parent(LPCITEMIDLIST pidl)
{
	if (pidl == NULL || pidl->mkid.cb == 0) return NULL;
	size_t offset = 0;
	size_t last = 0;
	for (LPCITEMIDLIST at = pidl; at->mkid.cb != 0; at = pidl_next(at))
	{
		last = offset;
		offset += at->mkid.cb;
	}
	/* last is 0 for a one-item PIDL, whose parent is the desktop: the empty PIDL written below. */
	BYTE* out = (BYTE*)CoTaskMemAlloc(last + sizeof(USHORT));
	if (out == NULL) return NULL;
	memcpy(out, pidl, last);
	out[last] = 0;
	out[last + 1] = 0;
	return (LPITEMIDLIST)out;
}

LPCITEMIDLIST iw_pidl_last(LPCITEMIDLIST pidl)
{
	LPCITEMIDLIST last = pidl;
	for (LPCITEMIDLIST at = pidl; at->mkid.cb != 0; at = pidl_next(at)) last = at;
	return last;
}

size_t iw_pidl_depth(LPCITEMIDLIST pidl)
{
	size_t depth = 0;
	for (LPCITEMIDLIST at = pidl; at->mkid.cb != 0; at = pidl_next(at)) ++depth;
	return depth;
}

/* ---- Text from the shell ----------------------------------------------------------------------------------------------- */

static iw_wstring arena_text(iw_arena* a, const wchar_t* text)
{
	return iw_arena_wstring(a, iw_wstring_cstr(text));
}

/* ANSI text, as STRRET_OFFSET and STRRET_CSTR carry it, converted with the ANSI code page as the legacy did. */
static iw_wstring ansi_text(iw_arena* a, const char* text, size_t bytes)
{
	iw_wstring out = {NULL, 0};
	if (bytes == 0)
	{
		out = iw_arena_wstring(a, iw_wstring_make(NULL, 0));
		return out;
	}
	if (bytes > INT_MAX) return out;
	const int chars = MultiByteToWideChar(CP_ACP, 0, text, (int)bytes, NULL, 0);
	if (chars <= 0) return out;
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, ((size_t)chars + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return out;
	if (MultiByteToWideChar(CP_ACP, 0, text, (int)bytes, p, chars) != chars) return out;
	p[chars] = 0;
	out.p = p;
	out.len = (size_t)chars;
	return out;
}

static iw_wstring strret_text(iw_arena* a, STRRET* ret, LPCITEMIDLIST pidl)
{
	iw_wstring out = {NULL, 0};
	switch (ret->uType)
	{
	case STRRET_WSTR:
		if (ret->pOleStr != NULL) out = arena_text(a, ret->pOleStr);
		CoTaskMemFree(ret->pOleStr);
		return out;
	case STRRET_OFFSET: return ansi_text(a, (const char*)pidl + ret->uOffset, strlen((const char*)pidl + ret->uOffset));
	case STRRET_CSTR: return ansi_text(a, ret->cStr, strnlen(ret->cStr, MAX_PATH));
	default: return out;
	}
}

/* ---- Folders ------------------------------------------------------------------------------------------------------------ */

iw_status iw_shell_desktop(IShellFolder** out)
{
	*out = NULL;
	return SUCCEEDED(SHGetDesktopFolder(out)) && *out != NULL ? IW_OK : IW_FAILED;
}

/* A copy of the first item of a PIDL that has one, as a PIDL of its own. */
static LPITEMIDLIST first_item(LPCITEMIDLIST item)
{
	const size_t bytes = item->mkid.cb;
	BYTE* out = (BYTE*)CoTaskMemAlloc(bytes + sizeof(USHORT));
	if (out == NULL) return NULL;
	memcpy(out, item, bytes);
	out[bytes] = 0;
	out[bytes + 1] = 0;
	return (LPITEMIDLIST)out;
}

iw_status iw_shell_folder_open(LPCITEMIDLIST absolute, bool build_up, IShellFolder** out)
{
	*out = NULL;
	IShellFolder* current = NULL;
	if (iw_shell_desktop(&current) != IW_OK) return IW_FAILED;
	if (absolute == NULL || absolute->mkid.cb == 0)
	{
		*out = current;
		return IW_OK;
	}
	LPCITEMIDLIST item = absolute;
	while (build_up && iw_pidl_depth(item) > 1)
	{
		LPITEMIDLIST head = first_item(item);
		IShellFolder* next = NULL;
		HRESULT hr = E_OUTOFMEMORY;
		if (head != NULL) hr = IShellFolder_BindToObject(current, head, NULL, &IID_IShellFolder, (void**)&next);
		iw_pidl_free(head);
		IShellFolder_Release(current);
		if (FAILED(hr) || next == NULL) return IW_FAILED;
		current = next;
		item = pidl_next(item);
	}
	const HRESULT hr = IShellFolder_BindToObject(current, item, NULL, &IID_IShellFolder, (void**)out);
	IShellFolder_Release(current);
	return SUCCEEDED(hr) && *out != NULL ? IW_OK : IW_FAILED;
}

iw_status iw_shell_pidl_from_path(iw_arena* scratch, iw_wstring path, LPITEMIDLIST* out)
{
	*out = NULL;
	const iw_wstring text = iw_arena_wstring(scratch, path);
	if (text.p == NULL) return IW_FAILED;
	IShellFolder* desktop = NULL;
	if (iw_shell_desktop(&desktop) != IW_OK) return IW_FAILED;
	ULONG eaten = 0;
	ULONG attributes = 0;
	const HRESULT hr = IShellFolder_ParseDisplayName(desktop, NULL, NULL, (LPWSTR)text.p, &eaten, out, &attributes);
	IShellFolder_Release(desktop);
	return SUCCEEDED(hr) && *out != NULL ? IW_OK : IW_FAILED;
}

iw_status iw_shell_pidl_special(HWND owner, int folder, LPITEMIDLIST* out)
{
	*out = NULL;
	return SUCCEEDED(SHGetSpecialFolderLocation(owner, folder, out)) && *out != NULL ? IW_OK : IW_FAILED;
}

iw_status iw_shell_enumerate(IShellFolder* folder, bool folders_only, bool include_hidden, iw_shell_visit_fn visit,
                             void* ctx)
{
	SHCONTF flags = folders_only ? SHCONTF_FOLDERS : (SHCONTF)(SHCONTF_FOLDERS | SHCONTF_NONFOLDERS);
	if (include_hidden) flags = (SHCONTF)(flags | SHCONTF_INCLUDEHIDDEN);
	IEnumIDList* en = NULL;
	const HRESULT hr = IShellFolder_EnumObjects(folder, NULL, flags, &en);
	if (FAILED(hr)) return IW_FAILED;
	if (en == NULL) return IW_OK;
	for (;;)
	{
		LPITEMIDLIST child = NULL;
		ULONG fetched = 0;
		if (IEnumIDList_Next(en, 1, &child, &fetched) != S_OK) break;
		if (!visit(ctx, child)) break;
	}
	IEnumIDList_Release(en);
	return IW_OK;
}

uint32_t iw_shell_attributes(IShellFolder* parent, LPCITEMIDLIST child, uint32_t mask)
{
	LPCITEMIDLIST items[1] = {child};
	SFGAOF attributes = (SFGAOF)mask;
	if (FAILED(IShellFolder_GetAttributesOf(parent, 1, items, &attributes))) return 0;
	return (uint32_t)attributes & mask;
}

iw_wstring iw_shell_name(iw_arena* a, IShellFolder* parent, LPCITEMIDLIST child, uint32_t flags)
{
	iw_wstring out = {NULL, 0};
	STRRET ret;
	memset(&ret, 0, sizeof ret);
	if (FAILED(IShellFolder_GetDisplayNameOf(parent, child, (SHGDNF)flags, &ret))) return out;
	return strret_text(a, &ret, child);
}

iw_wstring iw_shell_pidl_name(iw_arena* a, LPCITEMIDLIST absolute)
{
	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	SHGetFileInfoW((LPCWSTR)absolute, 0, &info, sizeof info, SHGFI_PIDL | SHGFI_DISPLAYNAME);
	return arena_text(a, info.szDisplayName);
}

iw_status iw_shell_file_path(iw_arena* a, LPCITEMIDLIST absolute, iw_wstring* out)
{
	wchar_t path[MAX_PATH];
	path[0] = 0;
	*out = (iw_wstring){NULL, 0};
	if (!SHGetPathFromIDListW(absolute, path)) return IW_FAILED;
	*out = arena_text(a, path);
	return out->p != NULL ? IW_OK : IW_FAILED;
}

bool iw_shell_pidl_has_subfolders(LPCITEMIDLIST absolute)
{
	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	info.dwAttributes = SFGAO_HASSUBFOLDER;
	SHGetFileInfoW((LPCWSTR)absolute, 0, &info, sizeof info, SHGFI_PIDL | SHGFI_ATTRIBUTES | SHGFI_ATTR_SPECIFIED);
	return (info.dwAttributes & SFGAO_HASSUBFOLDER) != 0;
}

/* ---- Extensions ------------------------------------------------------------------------------------------------------- */

/* The extension of a name as PathFindExtension reads it: from the last dot of the last element, the dot included. Empty
   when there is none. */
static iw_wstring path_extension(iw_wstring path)
{
	size_t dot = path.len;
	for (size_t i = 0; i < path.len; ++i)
	{
		if (path.p[i] == L'\\' || path.p[i] == L'/') dot = path.len;
		else if (path.p[i] == L'.') dot = i;
	}
	return iw_wstring_sub(path, dot, path.len - dot);
}

uint32_t iw_shell_extension_key(iw_wstring file_name)
{
	const iw_wstring ext = path_extension(file_name);
	if (ext.len <= 1) return 0;
	uint32_t key = 2166136261u;
	for (size_t i = 1; i < ext.len; ++i)
	{
		wchar_t c = ext.p[i];
		CharUpperBuffW(&c, 1);
		key ^= (uint32_t)(uint16_t)c;
		key *= 16777619u;
	}
	return key == 0 ? 1 : key;
}

/* Extensions whose icons differ from file to file: their icon is asked for each file, and is not cached. */
static bool icon_per_file(uint32_t key)
{
	return key == iw_shell_extension_key(IW_WSTR(".EXE")) || key == iw_shell_extension_key(IW_WSTR(".LNK")) ||
	       key == iw_shell_extension_key(IW_WSTR(".SCR")) || key == iw_shell_extension_key(IW_WSTR(".DLL")) ||
	       key == iw_shell_extension_key(IW_WSTR(".COM"));
}

/* ---- The icon and type-name caches ------------------------------------------------------------------------------------- */

/* The caches are process state: one table of icons and one of type names, each in one arena. The arena is freed when the
   process exits, after the workers have stopped. The lock covers table access only, never a shell call, as the legacy's
   type-name lock did. */
typedef struct iw_icon_entry
{
	uint32_t key;
	int32_t icon;
} iw_icon_entry;

typedef struct iw_type_entry
{
	iw_wstring key;
	iw_wstring name;
} iw_type_entry;

typedef struct iw_shell_cache
{
	bool ready;
	iw_arena arena;
	iw_icon_entry* icons;
	size_t icon_count;
	size_t icon_capacity;
	iw_type_entry* types;
	size_t type_count;
	size_t type_capacity;
	HIMAGELIST lists[2];
} iw_shell_cache;

static SRWLOCK iw_shell_lock = SRWLOCK_INIT;
static iw_shell_cache iw_shell_caches;

static void cache_exit(void)
{
	iw_arena_free(&iw_shell_caches.arena);
}

/* Caller holds the lock. The arena and its exit hook are made on first use. */
static void cache_ensure(void)
{
	if (iw_shell_caches.ready) return;
	iw_arena_init_growable(&iw_shell_caches.arena, 0);
	iw_shell_caches.ready = true;
	(void)atexit(cache_exit);
}

static bool icon_cached(uint32_t key, int32_t* icon)
{
	bool found = false;
	AcquireSRWLockExclusive(&iw_shell_lock);
	for (size_t i = 0; i < iw_shell_caches.icon_count && !found; ++i)
	{
		if (iw_shell_caches.icons[i].key == key)
		{
			*icon = iw_shell_caches.icons[i].icon;
			found = true;
		}
	}
	ReleaseSRWLockExclusive(&iw_shell_lock);
	return found;
}

/* Only a real index is stored: a failed lookup is asked again, as the legacy's -1 was. */
static void icon_store(uint32_t key, int32_t icon)
{
	AcquireSRWLockExclusive(&iw_shell_lock);
	cache_ensure();
	bool present = false;
	for (size_t i = 0; i < iw_shell_caches.icon_count && !present; ++i) present = iw_shell_caches.icons[i].key == key;
	if (!present)
	{
		if (iw_shell_caches.icon_count == iw_shell_caches.icon_capacity)
		{
			const size_t next = iw_shell_caches.icon_capacity != 0 ? iw_shell_caches.icon_capacity * 2 : 32;
			iw_icon_entry* grown = (iw_icon_entry*)iw_arena_grow(&iw_shell_caches.arena, iw_shell_caches.icons,
			                                                     iw_shell_caches.icon_capacity * sizeof(iw_icon_entry),
			                                                     next * sizeof(iw_icon_entry), _Alignof(iw_icon_entry));
			if (grown != NULL)
			{
				iw_shell_caches.icons = grown;
				iw_shell_caches.icon_capacity = next;
			}
		}
		if (iw_shell_caches.icon_count < iw_shell_caches.icon_capacity)
		{
			iw_shell_caches.icons[iw_shell_caches.icon_count].key = key;
			iw_shell_caches.icons[iw_shell_caches.icon_count].icon = icon;
			iw_shell_caches.icon_count++;
		}
	}
	ReleaseSRWLockExclusive(&iw_shell_lock);
}

static bool type_cached(iw_wstring key, iw_wstring* name)
{
	bool found = false;
	AcquireSRWLockExclusive(&iw_shell_lock);
	for (size_t i = 0; i < iw_shell_caches.type_count && !found; ++i)
	{
		if (iw_wstring_eq(iw_shell_caches.types[i].key, key))
		{
			*name = iw_shell_caches.types[i].name;
			found = true;
		}
	}
	ReleaseSRWLockExclusive(&iw_shell_lock);
	return found;
}

/* Stores key and name and returns the cached name. Empty when the arena refuses, so the caller shows no name. */
static iw_wstring type_store(iw_wstring key, iw_wstring name)
{
	iw_wstring cached = {NULL, 0};
	AcquireSRWLockExclusive(&iw_shell_lock);
	cache_ensure();
	for (size_t i = 0; i < iw_shell_caches.type_count && cached.p == NULL; ++i)
	{
		if (iw_wstring_eq(iw_shell_caches.types[i].key, key)) cached = iw_shell_caches.types[i].name;
	}
	if (cached.p == NULL)
	{
		if (iw_shell_caches.type_count == iw_shell_caches.type_capacity)
		{
			const size_t next = iw_shell_caches.type_capacity != 0 ? iw_shell_caches.type_capacity * 2 : 16;
			iw_type_entry* grown = (iw_type_entry*)iw_arena_grow(&iw_shell_caches.arena, iw_shell_caches.types,
			                                                     iw_shell_caches.type_capacity * sizeof(iw_type_entry),
			                                                     next * sizeof(iw_type_entry), _Alignof(iw_type_entry));
			if (grown != NULL)
			{
				iw_shell_caches.types = grown;
				iw_shell_caches.type_capacity = next;
			}
		}
		if (iw_shell_caches.type_count < iw_shell_caches.type_capacity)
		{
			iw_type_entry* entry = &iw_shell_caches.types[iw_shell_caches.type_count];
			entry->key = iw_arena_wstring(&iw_shell_caches.arena, key);
			entry->name = iw_arena_wstring(&iw_shell_caches.arena, name);
			if (entry->key.p != NULL && entry->name.p != NULL)
			{
				iw_shell_caches.type_count++;
				cached = entry->name;
			}
		}
	}
	ReleaseSRWLockExclusive(&iw_shell_lock);
	return cached;
}

int32_t iw_shell_file_icon(iw_arena* scratch, iw_wstring path)
{
	const uint32_t key = iw_shell_extension_key(path);
	const bool cacheable = !icon_per_file(key);
	int32_t icon = -1;
	if (cacheable && icon_cached(key, &icon)) return icon;
	const iw_wstring text = iw_arena_wstring(scratch, path);
	if (text.p == NULL) return -1;
	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	if (SHGetFileInfoW(text.p, 0, &info, sizeof info, SHGFI_SYSICONINDEX) != 0) icon = info.iIcon;
	if (cacheable && icon >= 0) icon_store(key, icon);
	return icon;
}

int32_t iw_shell_pidl_icon(LPCITEMIDLIST absolute, bool open)
{
	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	UINT flags = SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON;
	if (open) flags |= SHGFI_OPENICON;
	SHGetFileInfoW((LPCWSTR)absolute, 0, &info, sizeof info, flags);
	return info.iIcon;
}

iw_wstring iw_shell_type_name(iw_arena* scratch, iw_wstring path, bool is_folder)
{
	iw_wstring out = {NULL, 0};
	const iw_wstring ext = path_extension(path);
	const bool cacheable = !is_folder && ext.len != 0;

	iw_wstring key = {NULL, 0};
	if (cacheable)
	{
		wchar_t* upper = (wchar_t*)iw_arena_alloc_uninit(scratch, ext.len * sizeof(wchar_t), sizeof(wchar_t));
		if (upper == NULL) return out;
		memcpy(upper, ext.p, ext.len * sizeof(wchar_t));
		CharUpperBuffW(upper, (DWORD)ext.len);
		key = iw_wstring_make(upper, ext.len);
		iw_wstring cached = {NULL, 0};
		if (type_cached(key, &cached)) return cached;
	}

	const iw_wstring text = iw_arena_wstring(scratch, path);
	if (text.p == NULL) return out;
	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	const bool got = SHGetFileInfoW(text.p, 0, &info, sizeof info, SHGFI_TYPENAME | SHGFI_DISPLAYNAME) != 0 &&
	                 info.szTypeName[0] != 0;
	if (!got) return out;
	const iw_wstring name = arena_text(scratch, info.szTypeName);
	if (!cacheable || name.p == NULL) return name;
	return type_store(key, name);
}

HIMAGELIST iw_shell_image_list(bool large)
{
	const size_t slot = large ? 1 : 0;
	AcquireSRWLockExclusive(&iw_shell_lock);
	HIMAGELIST list = iw_shell_caches.lists[slot];
	ReleaseSRWLockExclusive(&iw_shell_lock);
	if (list != NULL) return list;

	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	list = (HIMAGELIST)SHGetFileInfoW(L"C:\\", 0, &info, sizeof info,
	                                  SHGFI_SYSICONINDEX | (large ? SHGFI_LARGEICON : SHGFI_SMALLICON));

	AcquireSRWLockExclusive(&iw_shell_lock);
	if (iw_shell_caches.lists[slot] == NULL) iw_shell_caches.lists[slot] = list;
	list = iw_shell_caches.lists[slot];
	ReleaseSRWLockExclusive(&iw_shell_lock);
	return list;
}

/* ---- Shell actions ----------------------------------------------------------------------------------------------------- */

static iw_status shell_execute_status(HINSTANCE result)
{
	return (INT_PTR)result > 32 ? IW_OK : IW_FAILED;
}

iw_status iw_shell_open(HWND owner, iw_arena* scratch, iw_wstring path)
{
	const iw_wstring text = iw_arena_wstring(scratch, path);
	if (text.p == NULL) return IW_FAILED;
	return shell_execute_status(ShellExecuteW(owner, L"open", text.p, NULL, NULL, SW_SHOWNORMAL));
}

static iw_status shell_execute_ex(const wchar_t* verb, iw_arena* scratch, iw_wstring target)
{
	const iw_wstring text = iw_arena_wstring(scratch, target);
	if (text.p == NULL) return IW_FAILED;
	SHELLEXECUTEINFOW info;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.fMask = SEE_MASK_FLAG_DDEWAIT;
	info.lpVerb = verb;
	info.lpFile = text.p;
	info.nShow = SW_SHOWNORMAL;
	return ShellExecuteExW(&info) ? IW_OK : IW_FAILED;
}

iw_status iw_shell_open_with(HWND owner, iw_arena* scratch, iw_wstring path)
{
	(void)owner;
	return shell_execute_ex(L"OpenAs", scratch, path);
}

iw_status iw_shell_explore(HWND owner, iw_arena* scratch, iw_wstring folder)
{
	(void)owner;
	return shell_execute_ex(L"explore", scratch, folder);
}

iw_status iw_shell_open_url(HWND owner, iw_arena* scratch, iw_wstring url)
{
	const iw_wstring text = iw_arena_wstring(scratch, url);
	if (text.p == NULL) return IW_FAILED;
	return shell_execute_status(ShellExecuteW(owner, L"open", text.p, NULL, NULL, SW_SHOW));
}

iw_status iw_shell_show_in_folder(HWND owner, iw_arena* scratch, iw_wstring file, iw_wstring folder)
{
	if (file.len != 0)
	{
		const iw_wstring text = iw_arena_wstring(scratch, file);
		if (text.p == NULL) return IW_FAILED;
		LPITEMIDLIST pidl = ILCreateFromPathW(text.p);
		if (pidl != NULL)
		{
			SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
			iw_pidl_free(pidl);
			return IW_OK;
		}
	}
	if (folder.len == 0) return IW_FAILED;
	return iw_shell_explore(owner, scratch, folder);
}

/* ---- Paths for the Recycle Bin and for transfers ----------------------------------------------------------------------- */

static bool is_separator(wchar_t c)
{
	return c == L'\\' || c == L'/';
}

/* A path as the legacy's to_bin made it (lexically_normal and make_preferred): separators are backslashes, '.' elements go,
   and '..' pops the element before it. Terminated in scratch. Empty when the result has no file name: nothing is left, or
   the last element is '.' or '..', or the path ends with a separator. */
static iw_wstring normal_path(iw_arena* scratch, iw_wstring path)
{
	iw_wstring none = {NULL, 0};
	if (path.len == 0 || is_separator(path.p[path.len - 1])) return none;
	const bool drive = path.len >= 2 && path.p[1] == L':';
	const bool rooted = drive && path.len >= 3 && is_separator(path.p[2]);

	iw_wstring* parts = (iw_wstring*)iw_arena_array(scratch, path.len / 2 + 1, sizeof(iw_wstring),
	                                                _Alignof(iw_wstring));
	wchar_t* buffer = (wchar_t*)iw_arena_alloc_uninit(scratch, (path.len + 4) * sizeof(wchar_t), sizeof(wchar_t));
	if (parts == NULL || buffer == NULL) return none;

	size_t count = 0;
	bool last_dotty = false;
	size_t at = drive ? 2 : 0;
	while (at < path.len)
	{
		while (at < path.len && is_separator(path.p[at])) ++at;
		const size_t start = at;
		while (at < path.len && !is_separator(path.p[at])) ++at;
		const iw_wstring element = iw_wstring_make(path.p + start, at - start);
		if (element.len == 0) continue;
		if (element.len == 1 && element.p[0] == L'.')
		{
			last_dotty = true;
			continue;
		}
		if (element.len == 2 && element.p[0] == L'.' && element.p[1] == L'.')
		{
			last_dotty = true;
			if (count != 0) --count;
			continue;
		}
		last_dotty = false;
		parts[count++] = element;
	}
	if (count == 0 || last_dotty) return none;

	size_t n = 0;
	if (drive)
	{
		buffer[n++] = path.p[0];
		buffer[n++] = L':';
	}
	if (rooted) buffer[n++] = L'\\';
	for (size_t i = 0; i < count; ++i)
	{
		if (i != 0) buffer[n++] = L'\\';
		memcpy(buffer + n, parts[i].p, parts[i].len * sizeof(wchar_t));
		n += parts[i].len;
	}
	return iw_arena_wstring(scratch, iw_wstring_make(buffer, n));
}

/* The checks the legacy's to_bin made of a normalised path before it touched the bin: a drive path with a backslash after
   the drive, no character the shell refuses, and no colon after the drive. */
static bool recyclable_path(iw_wstring path)
{
	if (path.len < 4 || path.p[1] != L':' || path.p[2] != L'\\') return false;
	for (size_t i = 0; i < path.len; ++i)
	{
		const wchar_t c = path.p[i];
		if (c == 0 || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|' || c == L'\r' ||
		    c == L'\n')
			return false;
		if (c == L':' && i >= 2) return false;
	}
	return true;
}

/* The legacy's IsShellFilePath: a drive path or a UNC path, with no character the shell refuses. */
static bool shell_file_path(iw_wstring path)
{
	if (path.len < 3) return false;
	for (size_t i = 0; i < path.len; ++i)
	{
		const wchar_t c = path.p[i];
		if (c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|' || c == L'\r' || c == L'\n')
			return false;
	}
	if (path.p[0] == L'\\' && path.p[1] == L'\\')
	{
		if (path.p[2] == L'.') return false;
		for (size_t i = 0; i < path.len; ++i)
		{
			if (path.p[i] == L':') return false;
		}
		return true;
	}
	const wchar_t drive = path.p[0];
	const bool letter = (drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z');
	if (!letter || path.p[1] != L':' || path.p[2] != L'\\') return false;
	for (size_t i = 2; i < path.len; ++i)
	{
		if (path.p[i] == L':') return false;
	}
	return true;
}

/* ---- Recycle ----------------------------------------------------------------------------------------------------------- */

typedef struct iw_recycle_entry
{
	IShellItem* item;
	ITransferSource* source;
} iw_recycle_entry;

static void recycle_release(iw_recycle_entry* entries, size_t count)
{
	for (size_t i = 0; i < count; ++i)
	{
		if (entries[i].source != NULL) ITransferSource_Release(entries[i].source);
		if (entries[i].item != NULL) IShellItem_Release(entries[i].item);
		entries[i].source = NULL;
		entries[i].item = NULL;
	}
}

/* Binds one path to its item and to the transfer source of its folder. */
static iw_status recycle_bind(iw_arena* scratch, iw_wstring path, iw_recycle_entry* entry)
{
	const iw_wstring name = normal_path(scratch, path);
	if (name.p == NULL || !recyclable_path(name)) return IW_FAILED;

	HRESULT hr = SHCreateItemFromParsingName(name.p, NULL, &IID_IShellItem, (void**)&entry->item);
	if (FAILED(hr) || entry->item == NULL) return IW_FAILED;

	SFGAOF attributes = 0;
	if (IShellItem_GetAttributes(entry->item, SFGAO_FILESYSTEM, &attributes) != S_OK ||
	    !(attributes & SFGAO_FILESYSTEM))
		return IW_FAILED;

	IShellItem* parent = NULL;
	hr = IShellItem_GetParent(entry->item, &parent);
	if (FAILED(hr) || parent == NULL) return IW_FAILED;
	hr = IShellItem_BindToHandler(parent, NULL, &BHID_Transfer, &IID_ITransferSource, (void**)&entry->source);
	IShellItem_Release(parent);
	return FAILED(hr) || entry->source == NULL ? IW_FAILED : IW_OK;
}

iw_status iw_shell_recycle(iw_arena* scratch, const iw_wstring* paths, size_t count)
{
	if (count == 0) return IW_FAILED;
	iw_recycle_entry* entries = (iw_recycle_entry*)iw_arena_array(scratch, count, sizeof(iw_recycle_entry),
	                                                              _Alignof(iw_recycle_entry));
	if (entries == NULL) return IW_FAILED;

	IShellItem* bin = NULL;
	const HRESULT bin_hr = SHCreateItemInKnownFolder(&FOLDERID_RecycleBinFolder, 0, NULL, &IID_IShellItem,
	                                                 (void**)&bin);
	if (FAILED(bin_hr) || bin == NULL) return IW_FAILED;

	/* Every path is bound before any item moves, so one refused path leaves the whole selection where it is. */
	iw_status status = IW_OK;
	for (size_t i = 0; i < count && status == IW_OK; ++i) status = recycle_bind(scratch, paths[i], &entries[i]);

	/* A failure stops at the first item that does not go; the items before it stay in the bin. */
	for (size_t i = 0; i < count && status == IW_OK; ++i)
	{
		IShellItem* recycled = NULL;
		const HRESULT hr = ITransferSource_RecycleItem(entries[i].source, entries[i].item, bin, TSF_NORMAL, &recycled);
		if (recycled != NULL) IShellItem_Release(recycled);
		if (FAILED(hr) || recycled == NULL) status = IW_FAILED;
	}
	recycle_release(entries, count);
	IShellItem_Release(bin);
	return status;
}

/* ---- Transfer ---------------------------------------------------------------------------------------------------------- */

iw_status iw_shell_transfer(HWND owner, iw_arena* scratch, const iw_wstring* sources, size_t count,
                            iw_wstring destination, bool move)
{
	if (count == 0 || !shell_file_path(destination)) return IW_FAILED;
	const iw_wstring to_text = iw_arena_wstring(scratch, destination);
	if (to_text.p == NULL || !PathIsDirectoryW(to_text.p)) return IW_FAILED;

	size_t chars = 1;
	for (size_t i = 0; i < count; ++i)
	{
		if (!shell_file_path(sources[i])) return IW_FAILED;
		chars += sources[i].len + 1;
	}
	wchar_t* from = (wchar_t*)iw_arena_alloc(scratch, chars * sizeof(wchar_t), sizeof(wchar_t));
	wchar_t* to = (wchar_t*)iw_arena_alloc(scratch, (to_text.len + 2) * sizeof(wchar_t), sizeof(wchar_t));
	if (from == NULL || to == NULL) return IW_FAILED;

	size_t n = 0;
	for (size_t i = 0; i < count; ++i)
	{
		memcpy(from + n, sources[i].p, sources[i].len * sizeof(wchar_t));
		n += sources[i].len;
		from[n++] = 0;
	}
	memcpy(to, to_text.p, to_text.len * sizeof(wchar_t));

	SHFILEOPSTRUCTW op;
	memset(&op, 0, sizeof op);
	op.hwnd = owner;
	op.wFunc = move ? FO_MOVE : FO_COPY;
	op.pFrom = from;
	op.pTo = to;
	op.fFlags = FOF_ALLOWUNDO | FOF_RENAMEONCOLLISION | FOF_NO_CONNECTED_ELEMENTS;
	const int error = SHFileOperationW(&op);
	if (op.fAnyOperationsAborted != FALSE) return IW_CANCELLED;
	return error == 0 ? IW_OK : IW_FAILED;
}

/* ---- Browse ------------------------------------------------------------------------------------------------------------ */

static int CALLBACK browse_callback(HWND window, UINT message, LPARAM lparam, LPARAM data)
{
	(void)lparam;
	if (message != BFFM_INITIALIZED) return 0;
	SendMessageW(window, BFFM_SETSELECTION, FALSE, data);
	return 1;
}

bool iw_shell_browse_folder(HWND owner, iw_arena* a, iw_wstring start, iw_wstring* chosen)
{
	*chosen = (iw_wstring){NULL, 0};
	LPITEMIDLIST start_pidl = NULL;
	if (start.len != 0)
	{
		wchar_t* text = (wchar_t*)iw_arena_alloc_uninit(a, (start.len + 1) * sizeof(wchar_t), sizeof(wchar_t));
		if (text == NULL) return false;
		for (size_t i = 0; i < start.len; ++i) text[i] = is_separator(start.p[i]) ? L'\\' : start.p[i];
		text[start.len] = 0;
		if (iw_shell_pidl_from_path(a, iw_wstring_make(text, start.len), &start_pidl) != IW_OK) start_pidl = NULL;
	}

	wchar_t display[MAX_PATH];
	memset(display, 0, sizeof display);
	BROWSEINFOW info;
	memset(&info, 0, sizeof info);
	info.hwndOwner = owner;
	info.pszDisplayName = display;
	info.lpszTitle = L"Select Folder...";
	info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	info.lpfn = browse_callback;
	info.lParam = (LPARAM)start_pidl;

	LPITEMIDLIST picked = SHBrowseForFolderW(&info);
	iw_pidl_free(start_pidl);
	if (picked == NULL) return false;
	const iw_status status = iw_shell_file_path(a, picked, chosen);
	iw_pidl_free(picked);
	return status == IW_OK;
}
