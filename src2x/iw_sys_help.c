/* ImageWalker 2.0, 2.2 and 2.3 in C: the help file the executable embeds.

   HTML Help shows blank pages for a .chm that Windows has marked as downloaded, and for one on a network share. So the
   executable embeds ImageWalker.chm and writes an unmarked copy to the user's temporary folder before it shows it. The
   copy is named after its contents, so executables from different releases never share one, and an existing copy is used
   only when its bytes match. The legacy help_file.h and help.h, in C. */

#include "iw_sys.h"
#include "iw_file.h"

#include <htmlhelp.h>
#include <inttypes.h>
#include <string.h>
#include <wchar.h>

/* The RCDATA resource each executable's resource script embeds the help file as. */
#define IW_HELP_RESOURCE L"IMAGEWALKER_HELP"
#define IW_HELP_CHUNK_BYTES (64 * 1024)

/* FNV-1a, 64-bit: the offset basis and the prime. */
#define IW_HELP_FNV_BASIS UINT64_C(14695981039346656037)
#define IW_HELP_FNV_PRIME UINT64_C(1099511628211)

static iw_wstring iw_help_empty(void)
{
	iw_wstring empty = {NULL, 0};
	return empty;
}

/* a and b joined, NUL terminated, in arena. */
static iw_wstring iw_help_join(iw_arena* arena, iw_wstring a, iw_wstring b)
{
	size_t total;
	if (!iw_add_size(a.len, b.len, &total)) return iw_help_empty();
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(arena, (total + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return iw_help_empty();
	if (a.len != 0) memcpy(p, a.p, a.len * sizeof(wchar_t));
	if (b.len != 0) memcpy(p + a.len, b.p, b.len * sizeof(wchar_t));
	p[total] = 0;
	return iw_wstring_make(p, total);
}

/* Whether the file holds exactly these bytes and carries no mark of the web. */
static bool iw_help_holds(iw_arena* arena, iw_wstring path, iw_view_u8 bytes)
{
	const iw_wstring zone = iw_help_join(arena, path, IW_WSTR(":Zone.Identifier"));
	if (zone.p == NULL || GetFileAttributesW(zone.p) != INVALID_FILE_ATTRIBUTES) return false;

	const HANDLE file = CreateFileW(path.p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
	                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;

	bool same = false;
	LARGE_INTEGER length;
	if (GetFileSizeEx(file, &length) && (uint64_t)length.QuadPart == bytes.len)
	{
		same = true;
		uint8_t* buffer = (uint8_t*)iw_arena_alloc_uninit(arena, IW_HELP_CHUNK_BYTES, 1);
		for (size_t offset = 0; same && offset < bytes.len;)
		{
			const size_t wanted = bytes.len - offset < IW_HELP_CHUNK_BYTES ? bytes.len - offset : IW_HELP_CHUNK_BYTES;
			DWORD read = 0;
			if (buffer == NULL || !ReadFile(file, buffer, (DWORD)wanted, &read, NULL) || read != wanted ||
			    memcmp(buffer, bytes.p + offset, wanted) != 0)
				same = false;
			offset += wanted;
		}
	}
	CloseHandle(file);
	return same;
}

/* Writes all of bytes to file. */
static bool iw_help_write(HANDLE file, iw_view_u8 bytes)
{
	for (size_t offset = 0; offset < bytes.len;)
	{
		const size_t wanted = bytes.len - offset < IW_HELP_CHUNK_BYTES ? bytes.len - offset : IW_HELP_CHUNK_BYTES;
		DWORD written = 0;
		if (!WriteFile(file, bytes.p + offset, (DWORD)wanted, &written, NULL) || written != wanted) return false;
		offset += wanted;
	}
	return true;
}

iw_wstring iw_help_file_name(iw_arena* a, iw_view_u8 bytes)
{
	uint64_t hash = IW_HELP_FNV_BASIS;
	for (size_t i = 0; i < bytes.len; ++i)
	{
		hash ^= bytes.p[i];
		hash *= IW_HELP_FNV_PRIME;
	}
	wchar_t name[40];
	const int n = swprintf_s(name, 40, L"ImageWalker-%016" PRIx64 L".chm", hash);
	if (n <= 0) return iw_help_empty();
	return iw_arena_wstring(a, iw_wstring_make(name, (size_t)n));
}

/* The path of an identical copy in folder, or of the one written now. */
static iw_wstring iw_help_copy_in(iw_arena* a, iw_view_u8 bytes, iw_wstring folder)
{
	const iw_wstring name = iw_help_file_name(a, bytes);
	if (name.p == NULL) return iw_help_empty();
	const iw_wstring path = iw_path_join(a, folder, name);
	if (path.p == NULL) return iw_help_empty();
	if (iw_help_holds(a, path, bytes)) return path;

	/* The copy is written under a name of its own and moved into place, so a reader never sees a part of it. */
	wchar_t suffix[64];
	const int n = swprintf_s(suffix, 64, L".%" PRIx32 L"-%" PRIx32 L"-%" PRIx32 L".tmp",
	                         (uint32_t)GetCurrentProcessId(), (uint32_t)GetCurrentThreadId(), (uint32_t)GetTickCount());
	if (n <= 0) return iw_help_empty();
	const iw_wstring temporary = iw_help_join(a, path, iw_wstring_make(suffix, (size_t)n));
	if (temporary.p == NULL) return iw_help_empty();

	const HANDLE file = CreateFileW(temporary.p, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return iw_help_empty();
	const bool written = iw_help_write(file, bytes);
	const bool closed = CloseHandle(file) != FALSE;
	if (!closed || !written)
	{
		DeleteFileW(temporary.p);
		return iw_help_empty();
	}
	if (MoveFileExW(temporary.p, path.p, MOVEFILE_REPLACE_EXISTING)) return path;
	DeleteFileW(temporary.p);
	/* Another instance may have written the same copy first. */
	return iw_help_holds(a, path, bytes) ? path : iw_help_empty();
}

iw_wstring iw_help_prepare_in(iw_wstring folder, iw_arena* a)
{
	const HRSRC resource = FindResourceW(NULL, IW_HELP_RESOURCE, RT_RCDATA);
	const HGLOBAL loaded = resource != NULL ? LoadResource(NULL, resource) : NULL;
	const void* data = loaded != NULL ? LockResource(loaded) : NULL;
	const DWORD size = resource != NULL ? SizeofResource(NULL, resource) : 0;
	if (data == NULL || size == 0 || folder.len == 0) return iw_help_empty();
	return iw_help_copy_in(a, iw_view_u8_make((const uint8_t*)data, size), folder);
}

void iw_help_open(HWND owner, uint32_t context_id)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	wchar_t folder[MAX_PATH + 1];
	const DWORD length = GetTempPathW(MAX_PATH + 1, folder);
	const iw_wstring path = length > 0 && length <= MAX_PATH
	                           ? iw_help_prepare_in(iw_wstring_make(folder, length), &scratch)
	                           : iw_help_empty();
	if (path.p == NULL)
	{
		MessageBoxW(owner, L"The help file could not be written to the temporary folder.", L"Help",
		            MB_OK | MB_ICONWARNING);
		iw_arena_free(&scratch);
		return;
	}

	if (context_id != 0 && HtmlHelpW(owner, path.p, HH_HELP_CONTEXT, context_id))
	{
		iw_arena_free(&scratch);
		return;
	}
	if (!HtmlHelpW(owner, path.p, HH_DISPLAY_TOPIC, 0))
		MessageBoxW(owner, L"Windows HTML Help could not open the ImageWalker guide.", L"Help", MB_OK | MB_ICONWARNING);
	iw_arena_free(&scratch);
}
