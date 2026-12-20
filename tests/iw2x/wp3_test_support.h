/* The file helpers the WP3 test files share: names and files made in a case's folder. Each case makes its files in the run's own
   folder (iw_test_temp_folder), so these only join, write, read and look at them. */
#ifndef WP3_TEST_SUPPORT_H
#define WP3_TEST_SUPPORT_H

#include "iw_shell.h"

#include <string.h>

/* dir, a backslash and name, NUL-terminated in the arena. */
static inline iw_wstring wp3_join(iw_arena* a, iw_wstring dir, const wchar_t* name)
{
	const size_t name_len = wcslen(name);
	const size_t total = dir.len + 1 + name_len;
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, (total + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return (iw_wstring){NULL, 0};
	memcpy(p, dir.p, dir.len * sizeof(wchar_t));
	p[dir.len] = L'\\';
	memcpy(p + dir.len + 1, name, name_len * sizeof(wchar_t));
	p[total] = 0;
	return iw_wstring_make(p, total);
}

/* Replaces the file's contents with text. */
static inline bool wp3_write(iw_wstring path, const char* text)
{
	HANDLE file = CreateFileW(path.p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;
	DWORD written = 0;
	const DWORD length = (DWORD)strlen(text);
	const BOOL ok = WriteFile(file, text, length, &written, NULL);
	CloseHandle(file);
	return ok && written == length;
}

static inline bool wp3_exists(iw_wstring path)
{
	return GetFileAttributesW(path.p) != INVALID_FILE_ATTRIBUTES;
}

/* The file's first cap - 1 bytes, NUL-terminated in out. */
static inline bool wp3_read(iw_wstring path, char* out, size_t cap)
{
	HANDLE file = CreateFileW(path.p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
	                          FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;
	DWORD read = 0;
	const BOOL ok = ReadFile(file, out, (DWORD)(cap - 1), &read, NULL);
	CloseHandle(file);
	out[ok ? read : 0] = 0;
	return ok != FALSE;
}

/* A one-page picture of width by height in format, with its bits zero and, for palette formats, a zeroed palette. */
static inline bool wp3_make_picture(iw_image* image, iw_pixel_format format, int32_t width, int32_t height)
{
	iw_image_init(image);
	iw_page page;
	if (iw_page_alloc(&image->arena, format, 0, 0, width, height, &page) != IW_OK) return false;
	if (iw_image_append_page(image, &page) != IW_OK) return false;
	image->width = width;
	image->height = height;
	image->original_width = width;
	image->original_height = height;
	image->orientation = 1;
	image->x_pels_per_meter = 2834;
	image->y_pels_per_meter = 2834;
	return true;
}

#endif
