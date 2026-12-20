#include "iw_app.h"

#include <htmlhelp.h>

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <strsafe.h>

#define IW_HELP_CHUNK (64 * 1024) /* the bytes compared or written at a time */
#define IW_HELP_PATH 1024         /* a path in the temporary folder, its name and the temporary suffix */

/* True when path holds exactly these bytes and carries no mark of the web. */
static bool iw_help_holds(const wchar_t* path, const uint8_t* bytes, size_t size)
{
	wchar_t zone[IW_HELP_PATH];
	uint8_t buffer[IW_HELP_CHUNK];
	LARGE_INTEGER length = {0};
	HANDLE file;
	bool same = false;
	StringCchCopyW(zone, ARRAYSIZE(zone), path);
	StringCchCatW(zone, ARRAYSIZE(zone), L":Zone.Identifier");
	if (GetFileAttributesW(zone) != INVALID_FILE_ATTRIBUTES) return false;
	file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
	                   FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;
	if (GetFileSizeEx(file, &length) && (uint64_t)length.QuadPart == (uint64_t)size)
	{
		same = true;
		for (size_t offset = 0; same && offset < size;)
		{
			const size_t left = size - offset;
			const DWORD wanted = (DWORD)(left < sizeof buffer ? left : sizeof buffer);
			DWORD read = 0;
			if (!ReadFile(file, buffer, wanted, &read, NULL) || read != wanted ||
			    memcmp(buffer, bytes + offset, wanted) != 0)
				same = false;
			else offset += read;
		}
	}
	CloseHandle(file);
	return same;
}

static bool iw_help_write_all(HANDLE file, const uint8_t* bytes, size_t size)
{
	for (size_t offset = 0; offset < size;)
	{
		const size_t left = size - offset;
		const DWORD wanted = (DWORD)(left < IW_HELP_CHUNK ? left : IW_HELP_CHUNK);
		DWORD written = 0;
		if (!WriteFile(file, bytes + offset, wanted, &written, NULL) || written != wanted) return false;
		offset += written;
	}
	return true;
}

/* Writes an unmarked copy of these help bytes to folder, named by their hash, unless an identical copy is there
   already. path receives the copy's path. */
static bool iw_help_write_copy(const uint8_t* bytes, size_t size, const wchar_t* folder, wchar_t* path, size_t cap)
{
	uint64_t hash = UINT64_C(14695981039346656037); /* 64-bit FNV-1a */
	char narrow[64];
	wchar_t name[64];
	char tail[64];
	wchar_t suffix[64];
	wchar_t temporary[IW_HELP_PATH];
	HANDLE file;
	bool written;
	size_t length;

	if (bytes == NULL || size == 0 || folder[0] == L'\0') return false;
	for (size_t i = 0; i < size; ++i)
	{
		hash ^= bytes[i];
		hash *= UINT64_C(1099511628211);
	}
	snprintf(narrow, sizeof narrow, "ImageWalker-%016" PRIx64 ".chm", hash);
	if (iw_text_wide_into(iw_string_cstr(narrow), name, ARRAYSIZE(name)) == 0) return false;

	StringCchCopyW(path, cap, folder);
	length = wcslen(path);
	if (path[length - 1] != L'\\' && path[length - 1] != L'/') StringCchCatW(path, cap, L"\\");
	StringCchCatW(path, cap, name);
	if (iw_help_holds(path, bytes, size)) return true;

	snprintf(tail, sizeof tail, ".%" PRIx32 "-%" PRIx32 "-%" PRIx32 ".tmp", (uint32_t)GetCurrentProcessId(),
	         (uint32_t)GetCurrentThreadId(), (uint32_t)GetTickCount());
	if (iw_text_wide_into(iw_string_cstr(tail), suffix, ARRAYSIZE(suffix)) == 0) return false;
	StringCchCopyW(temporary, ARRAYSIZE(temporary), path);
	StringCchCatW(temporary, ARRAYSIZE(temporary), suffix);

	file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;
	written = iw_help_write_all(file, bytes, size);
	if (!CloseHandle(file) || !written)
	{
		DeleteFileW(temporary);
		return false;
	}
	if (MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING)) return true;
	DeleteFileW(temporary);
	/* Another instance may have written the same copy first. */
	return iw_help_holds(path, bytes, size);
}

bool iw_help_prepare_in(const wchar_t* folder, wchar_t* path, size_t cap)
{
	const HRSRC resource = FindResourceW(NULL, L"IMAGEWALKER_HELP", MAKEINTRESOURCEW(10)); /* RT_RCDATA */
	const HGLOBAL loaded = resource != NULL ? LoadResource(NULL, resource) : NULL;
	const void* data = loaded != NULL ? LockResource(loaded) : NULL;
	const DWORD size = resource != NULL ? SizeofResource(NULL, resource) : 0;
	if (data == NULL || size == 0) return false;
	return iw_help_write_copy((const uint8_t*)data, size, folder, path, cap);
}

void iw_help_invoke(HWND owner, uint32_t topic)
{
	wchar_t folder[MAX_PATH + 1];
	wchar_t path[IW_HELP_PATH];
	const DWORD length = GetTempPathW(ARRAYSIZE(folder), folder);
	if (length == 0 || length >= ARRAYSIZE(folder) || !iw_help_prepare_in(folder, path, ARRAYSIZE(path)))
	{
		MessageBoxW(owner, L"The help file could not be written to the temporary folder.", L"Help",
		            MB_OK | MB_ICONWARNING);
		return;
	}
	if (topic != 0 && HtmlHelpW(owner, path, HH_HELP_CONTEXT, topic)) return;
	if (!HtmlHelpW(owner, path, HH_DISPLAY_TOPIC, 0))
		MessageBoxW(owner, L"Windows HTML Help could not open the ImageWalker guide.", L"Help", MB_OK | MB_ICONWARNING);
}
