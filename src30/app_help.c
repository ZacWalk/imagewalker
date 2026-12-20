// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shows ImageWalker 3.0's help: extracts embedded HTML/CSS/image pages to a content-hashed folder and
// opens the first page in the browser (Help.cpp).

#include "app_help.h"

#include "app_resources.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/launch.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/resources.h"

#include <stdio.h>

typedef struct iw3_help_page
{
	dd_string rel_path;
	dd_view_u8 bytes;
} iw3_help_page;

static dd_status ensure_dir_recursive(dd_string path)
{
	if (path.len == 0)
	{
		return DD_OK;
	}

	sys_file_info info;
	if (sys_path_info(path, &info, NULL) == DD_OK && info.kind == SYS_KIND_DIRECTORY)
	{
		return DD_OK;
	}

	const dd_string parent = sys_path_folder(path);
	if (parent.len > 0 && parent.len < path.len)
	{
		const dd_status pst = ensure_dir_recursive(parent);
		if (pst != DD_OK)
		{
			return pst;
		}
	}

	const dd_status cst = sys_dir_create(path, NULL);
	if (cst == DD_EXISTS)
	{
		return DD_OK;
	}
	return cst;
}

static bool file_holds_bytes(dd_string path, dd_view_u8 bytes, dd_arena* scratch)
{
	sys_file_info info;
	if (sys_path_info(path, &info, NULL) != DD_OK || info.kind != SYS_KIND_FILE || info.size != bytes.len)
	{
		return false;
	}
	if (bytes.len == 0)
	{
		return true;
	}

	const dd_arena_mark mark = dd_arena_save(scratch);
	uint8_t* buf = (uint8_t*)dd_arena_alloc(scratch, bytes.len, 8);
	if (buf == NULL)
	{
		dd_arena_restore(scratch, mark);
		return false;
	}

	size_t got = 0;
	const dd_status st = sys_file_read_all(path, (dd_slice_u8){buf, bytes.len}, &got, NULL);
	const bool match = (st == DD_OK && got == bytes.len && memcmp(buf, bytes.p, bytes.len) == 0);
	dd_arena_restore(scratch, mark);
	return match;
}

static dd_status write_page_atomically(dd_string path, dd_view_u8 bytes, dd_arena* scratch, dd_error* error)
{
	const dd_string parent = sys_path_folder(path);
	const dd_status dir_st = ensure_dir_recursive(parent);
	if (dir_st != DD_OK)
	{
		return dir_st;
	}

	char temp_buf[IW3_PATH_CAP];
	dd_string temp_path = iw3_string_empty();
	sys_file file = {0};
	dd_status st = sys_temp_file_beside(path, iw3_cs(".tmp"), dd_slice_of(temp_buf, sizeof temp_buf), &temp_path, &file,
	                                    error);
	if (st != DD_OK)
	{
		return st;
	}

	size_t written = 0;
	if (bytes.len > 0)
	{
		st = sys_file_write_at(&file, 0, bytes, &written, error);
		if (st == DD_OK && written != bytes.len)
		{
			st = DD_IO;
		}
	}
	if (st == DD_OK)
	{
		st = sys_file_flush(&file, error);
	}
	sys_file_close(&file);

	if (st != DD_OK)
	{
		(void)sys_path_delete(temp_path, NULL);
		return st;
	}

	st = sys_path_replace(temp_path, path, error);
	if (st == DD_OK)
	{
		return DD_OK;
	}

	(void)sys_path_delete(temp_path, NULL);
	if (file_holds_bytes(path, bytes, scratch))
	{
		return DD_OK;
	}
	return st;
}

static dd_string path_file_name_slash(dd_string path)
{
	size_t last = SIZE_MAX;
	for (size_t i = 0; i < path.len; i++)
	{
		if (path.p[i] == '/')
		{
			last = i;
		}
	}
	if (last == SIZE_MAX)
	{
		return path;
	}
	return (dd_string){path.p + last + 1u, path.len - last - 1u};
}

dd_status iw3_help_prepare_pages_in(dd_string base_folder, dd_slice_u8 out_path, dd_string* page_path, dd_error* error)
{
	LD_CHECK(page_path != NULL);
	if (base_folder.len == 0)
	{
		return DD_INVALID_ARGUMENT;
	}

	const dd_string list = iw3_resource_help_list();
	if (list.len == 0)
	{
		return DD_NOT_FOUND;
	}

	iw3_array pages;
	iw3_array_init(&pages, sizeof(iw3_help_page));

	uint64_t hash = UINT64_C(14695981039346656037);
	for (size_t start = 0; start < list.len;)
	{
		size_t end = start;
		while (end < list.len && list.p[end] != '\n')
		{
			end += 1u;
		}
		dd_string rel = {list.p + start, end - start};
		start = end + 1u;
		if (rel.len > 0 && rel.p[rel.len - 1u] == '\r')
		{
			rel.len -= 1u;
		}
		if (rel.len == 0)
		{
			continue;
		}

		const dd_string name = path_file_name_slash(rel);
		const dd_view_u8 bytes = sys_resource_bytes(name);
		if (bytes.len == 0)
		{
			iw3_array_free(&pages);
			return DD_NOT_FOUND;
		}

		iw3_help_page* p = (iw3_help_page*)iw3_array_push(&pages);
		if (p == NULL)
		{
			iw3_array_free(&pages);
			return DD_NO_MEMORY;
		}
		p->rel_path = rel;
		p->bytes = bytes;

		for (size_t i = 0; i < rel.len; i++)
		{
			hash ^= rel.p[i];
			hash *= UINT64_C(1099511628211);
		}
		for (size_t i = 0; i < bytes.len; i++)
		{
			hash ^= bytes.p[i];
			hash *= UINT64_C(1099511628211);
		}
	}

	if (pages.count == 0)
	{
		iw3_array_free(&pages);
		return DD_NOT_FOUND;
	}

	char folder_buf[IW3_PATH_CAP];
	const bool has_sep = (base_folder.p[base_folder.len - 1u] == '/' || base_folder.p[base_folder.len - 1u] == '\\');
	const int fn = snprintf(folder_buf, sizeof folder_buf, "%.*s%sImageWalker-help-%016" PRIx64, (int)base_folder.len,
	                        (const char*)base_folder.p, has_sep ? "" : "/", hash);
	if (fn <= 0 || (size_t)fn >= sizeof folder_buf)
	{
		iw3_array_free(&pages);
		return DD_TOO_LARGE;
	}
	const dd_string folder = {(const uint8_t*)folder_buf, (size_t)fn};

	dd_arena scratch = {0};
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384u);
	dd_status st = DD_OK;

	for (size_t i = 0; i < pages.count; i++)
	{
		const iw3_help_page* page = (const iw3_help_page*)iw3_array_at(&pages, i);
		char path_buf[IW3_PATH_CAP];
		const int pn = snprintf(path_buf, sizeof path_buf, "%.*s/%.*s", (int)folder.len, (const char*)folder.p,
		                        (int)page->rel_path.len, (const char*)page->rel_path.p);
		if (pn <= 0 || (size_t)pn >= sizeof path_buf)
		{
			st = DD_TOO_LARGE;
			break;
		}
		const dd_string path = {(const uint8_t*)path_buf, (size_t)pn};
		if (!file_holds_bytes(path, page->bytes, &scratch))
		{
			st = write_page_atomically(path, page->bytes, &scratch, error);
			if (st != DD_OK)
			{
				break;
			}
		}
	}

	dd_arena_free(&scratch);
	iw3_array_free(&pages);

	if (st != DD_OK)
	{
		return st;
	}

	char index_buf[IW3_PATH_CAP];
	const int idx_n = snprintf(index_buf, sizeof index_buf, "%.*s/iw30.html", (int)folder.len, (const char*)folder.p);
	if (idx_n <= 0 || (size_t)idx_n >= sizeof index_buf)
	{
		return DD_TOO_LARGE;
	}
	if ((size_t)idx_n + 1u > out_path.len)
	{
		return DD_TOO_SMALL;
	}
	*page_path = iw3_text_copy(out_path, (dd_string){(const uint8_t*)index_buf, (size_t)idx_n});
	return DD_OK;
}

dd_status iw3_help_prepare_pages(dd_slice_u8 out_path, dd_string* page_path, dd_error* error)
{
	char temp_buf[IW3_PATH_CAP];
	dd_string temp_dir = iw3_string_empty();
	const dd_status st = sys_folder_path(SYS_FOLDER_TEMP, dd_slice_of(temp_buf, sizeof temp_buf), &temp_dir, error);
	if (st != DD_OK)
	{
		return st;
	}
	return iw3_help_prepare_pages_in(temp_dir, out_path, page_path, error);
}

bool iw3_help_show(dd_error* error)
{
	char page_buf[IW3_PATH_CAP];
	dd_string page = iw3_string_empty();
	if (iw3_help_prepare_pages(dd_slice_of(page_buf, sizeof page_buf), &page, error) != DD_OK)
	{
		return false;
	}
	return sys_open_path(page, error) == DD_OK;
}
