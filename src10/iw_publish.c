#include "iw_app.h"

#include <stdio.h>
#include <string.h>

static bool iw_publish_is_separator(wchar_t c)
{
	return c == L'\\' || c == L'/';
}

/* The screenshot report's line, as window_screenshot.h writes it: to stderr and to the debugger. */
static void iw_publish_report(const wchar_t* text, iw_wslice path)
{
	iw_text_buf message;
	iw_text_buf name;
	iw_text_set_wide(&message, text, wcslen(text));
	iw_text_set_wide(&name, path.p, path.len);
	fprintf(stderr, "ImageWalker screenshot: %s %s\n", message.text, name.text);
	OutputDebugStringW(text);
}

/* Whether path has a root that names a place: a drive, a UNC share or a device path. */
static bool iw_publish_is_absolute(iw_wslice path)
{
	if (path.len >= 3 && path.p[1] == L':' && iw_publish_is_separator(path.p[2]) &&
	    ((path.p[0] >= L'A' && path.p[0] <= L'Z') || (path.p[0] >= L'a' && path.p[0] <= L'z')))
		return true;
	return path.len >= 2 && iw_publish_is_separator(path.p[0]) && iw_publish_is_separator(path.p[1]);
}

/* first followed by second, in the arena. */
static iw_wslice iw_publish_join(iw_arena* a, const wchar_t* first, size_t first_len, const wchar_t* second,
                                 size_t second_len)
{
	iw_wslice result = {NULL, 0};
	wchar_t* p = (wchar_t*)iw_arena_array(a, first_len + second_len + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (p == NULL) return result;
	if (first_len != 0) memcpy(p, first, first_len * sizeof(wchar_t));
	if (second_len != 0) memcpy(p + first_len, second, second_len * sizeof(wchar_t));
	p[first_len + second_len] = L'\0';
	result.p = p;
	result.len = first_len + second_len;
	return result;
}

/* The path as the \\?\ form that lets it run past MAX_PATH, in the arena (publication::extended). */
static iw_wslice iw_publish_extended(iw_arena* a, iw_wslice path)
{
	static const wchar_t verbatim[] = L"\\\\?\\";
	static const wchar_t unc[] = L"\\\\?\\UNC\\";
	const size_t verbatim_len = ARRAYSIZE(verbatim) - 1;
	const size_t unc_len = ARRAYSIZE(unc) - 1;
	if (path.len >= verbatim_len && wcsncmp(path.p, verbatim, verbatim_len) == 0)
		return iw_publish_join(a, path.p, path.len, NULL, 0);
	if (path.len >= 2 && iw_publish_is_separator(path.p[0]) && iw_publish_is_separator(path.p[1]))
		return iw_publish_join(a, unc, unc_len, path.p + 2, path.len - 2);
	return iw_publish_join(a, verbatim, verbatim_len, path.p, path.len);
}

iw_wslice iw_publish_temporary_sibling(iw_arena* a, iw_wslice path, const wchar_t* prefix)
{
	static const wchar_t suffix[] = L".tmp";
	iw_wslice result = {NULL, 0};
	GUID id;
	wchar_t text[40];
	size_t lead = 0;
	size_t prefix_len;
	size_t text_len;
	size_t suffix_len;
	size_t total;
	wchar_t* p;
	if (FAILED(CoCreateGuid(&id)) || StringFromGUID2(&id, text, ARRAYSIZE(text)) == 0) return result;
	for (size_t i = 0; i < path.len; ++i)
	{
		if (iw_publish_is_separator(path.p[i])) lead = i + 1;
	}
	prefix_len = wcslen(prefix);
	text_len = wcslen(text);
	suffix_len = ARRAYSIZE(suffix) - 1;
	total = lead + prefix_len + text_len + suffix_len;
	p = (wchar_t*)iw_arena_array(a, total + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (p == NULL) return result;
	if (lead != 0) memcpy(p, path.p, lead * sizeof(wchar_t));
	memcpy(p + lead, prefix, prefix_len * sizeof(wchar_t));
	memcpy(p + lead + prefix_len, text, text_len * sizeof(wchar_t));
	memcpy(p + lead + prefix_len + text_len, suffix, suffix_len * sizeof(wchar_t));
	p[total] = L'\0';
	result.p = p;
	result.len = total;
	return result;
}

static bool iw_publish_remove(HANDLE file)
{
	FILE_DISPOSITION_INFO disposition = {TRUE};
	return SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof disposition) != FALSE;
}

static bool iw_publish_write_new_in(iw_arena* a, iw_wslice path, iw_view_u8 bytes)
{
	iw_wslice temporary;
	iw_wslice target;
	iw_wslice temporary_path;
	size_t name_bytes;
	FILE_RENAME_INFO* rename_info;
	HANDLE file;
	DWORD done = 0;
	bool published;

	if (!iw_publish_is_absolute(path) || bytes.len == 0 || bytes.len > MAXDWORD) return false;
	temporary = iw_publish_temporary_sibling(a, path, L".iw-capture-");
	if (temporary.p == NULL) return false;
	target = iw_publish_extended(a, path);
	temporary_path = iw_publish_extended(a, temporary);
	if (target.p == NULL || temporary_path.p == NULL) return false;

	name_bytes = target.len * sizeof(wchar_t);
	rename_info = (FILE_RENAME_INFO*)iw_arena_alloc(a, sizeof(FILE_RENAME_INFO) + name_bytes,
	                                                _Alignof(FILE_RENAME_INFO));
	if (rename_info == NULL) return false;
	rename_info->ReplaceIfExists = FALSE;
	rename_info->RootDirectory = NULL;
	rename_info->FileNameLength = (DWORD)name_bytes;
	memcpy(rename_info->FileName, target.p, name_bytes);

	file = CreateFileW(temporary_path.p, GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;

	published = WriteFile(file, bytes.p, (DWORD)bytes.len, &done, NULL) && (size_t)done == bytes.len &&
	            FlushFileBuffers(file) &&
	            SetFileInformationByHandle(file, FileRenameInfo, rename_info,
	                                       (DWORD)(sizeof(FILE_RENAME_INFO) + name_bytes));
	if (!published && !iw_publish_remove(file)) iw_publish_report(L"Could not remove incomplete capture.", temporary);
	CloseHandle(file);
	return published;
}

bool iw_publish_write_new(iw_arena* a, iw_wslice path, iw_view_u8 bytes)
{
	const iw_arena_mark mark = iw_arena_save(a);
	const bool written = iw_publish_write_new_in(a, path, bytes);
	iw_arena_restore(a, mark);
	return written;
}
