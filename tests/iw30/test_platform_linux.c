// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Linux/POSIX-specific test helpers (TestSystemLinux.h): path mapping, UI pump without message loop,
// byte-level EXIF photo writer, and no-op WIC/Media Foundation stubs.

#include "test_fixtures.h"
#include "test_runner.h"

#include "app_tools.h"
#include "files.h"
#include "iw3_async.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/thread.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

dd_string iw3_test_fixture_path(const char* windows_path, dd_slice_u8 out)
{
	if (windows_path == NULL || out.p == NULL || out.len == 0)
	{
		return iw3_string_empty();
	}
	char buf[IW3_PATH_CAP];
	size_t pos = 0;
	const size_t wlen = strlen(windows_path);
	size_t start = 0;
	if (wlen >= 2 && windows_path[1] == ':')
	{
		buf[pos++] = '/';
		buf[pos++] = windows_path[0];
		start = 2;
	}
	for (size_t i = start; i < wlen && pos + 1 < sizeof buf; ++i)
	{
		buf[pos++] = (windows_path[i] == '\\') ? '/' : windows_path[i];
	}
	buf[pos] = '\0';
	return iw3_text_copy(out, dd_string_make((const uint8_t*)buf, pos));
}

dd_string iw3_test_stored_name(dd_string path, dd_slice_u8 out)
{
	const dd_string parent = sys_path_folder(path);
	const dd_string target = sys_path_file_name(path);
	if (parent.len == 0 || target.len == 0)
	{
		return iw3_string_empty();
	}
	sys_dir_iter dir = {0};
	if (sys_dir_open(parent, &dir, NULL) != DD_OK)
	{
		return iw3_string_empty();
	}
	dd_string found = iw3_string_empty();
	sys_dir_entry entry;
	uint8_t names[1024];
	size_t count = 0;
	while (sys_dir_next(&dir, (sys_dir_entries){&entry, 1}, dd_slice_of(names, sizeof names), &count, NULL) == DD_OK &&
	       count > 0)
	{
		if (dd_string_eq(entry.name, target))
		{
			found = iw3_text_copy(out, entry.name);
			break;
		}
	}
	sys_dir_close(&dir);
	return found;
}

bool iw3_test_names_ignore_case(void)
{
	return false;
}

bool iw3_test_held_files_are_exclusive(void)
{
	return false;
}

dd_string iw3_test_program_fixture(const char* windows_name, dd_slice_u8 out)
{
	if (windows_name == NULL)
	{
		return iw3_string_empty();
	}
	dd_string s = iw3_cs(windows_name);
	if (s.len > 4 && iw3_text_ieq(dd_string_make(s.p + s.len - 4, 4), iw3_cs(".exe")))
	{
		s.len -= 4;
	}
	return iw3_text_copy(out, s);
}

void iw3_test_check_program_names(dd_test* t)
{
	const iw3_tool_declaration decl1 = {.exe = iw3_cs("gimp-2.10"), .invoke = iw3_cs("{exe-path} {item-path}")};
	const iw3_tool_declaration decl2 = {.exe = iw3_cs("run.sh"), .invoke = iw3_cs("{exe-path} {item-path}")};
	iw3_check(t, iw3_tools_declaration_usable(&decl1) && iw3_tools_declaration_usable(&decl2),
	          "a Linux tool is a program file of any name");
}

static void linux_push_u16(iw3_array* out, uint32_t value)
{
	const uint8_t b[2] = {(uint8_t)value, (uint8_t)(value >> 8)};
	(void)iw3_array_append(out, dd_view_of(b, 2));
}

static void linux_push_u32(iw3_array* out, uint32_t value)
{
	const uint8_t b[4] = {(uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
	(void)iw3_array_append(out, dd_view_of(b, 4));
}

static void linux_push_entry(iw3_array* out, uint32_t tag, uint32_t type, uint32_t count, uint32_t value)
{
	linux_push_u16(out, tag);
	linux_push_u16(out, type);
	linux_push_u32(out, count);
	linux_push_u32(out, value);
}

bool iw3_test_write_exif_jpeg(dd_string path)
{
	iw3_image* img = iw3_image_create(DD_PIXEL_BGRX8, 8, 8);
	if (img == NULL)
	{
		return false;
	}
	for (int32_t y = 0; y < 8; ++y)
	{
		memset(img->pixels.pixels + (size_t)y * (size_t)img->pixels.stride, 0x80, 8u * 4u);
	}
	const iw3_file_encode_params params = iw3_file_encode_params_default();
	const bool saved =
		iw3_save_image(img, path, IW3_SAVE_JPEG, &params, true, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0));
	iw3_image_release(img);
	if (!saved)
	{
		return false;
	}

	iw3_array encoded;
	iw3_array_init(&encoded, sizeof(uint8_t));
	if (!iw3_test_read_bytes(path, &encoded) || encoded.count < 4 || encoded.p[0] != 0xFF || encoded.p[1] != 0xD8)
	{
		iw3_array_free(&encoded);
		return false;
	}

	iw3_array exif;
	iw3_array_init(&exif, sizeof(uint8_t));
	const uint8_t hdr[14] = {'E', 'x', 'i', 'f', 0, 0, 'I', 'I', 42, 0, 8, 0, 0, 0};
	(void)iw3_array_append(&exif, dd_view_of(hdr, sizeof hdr));
	linux_push_u16(&exif, 3);
	linux_push_entry(&exif, 271, 2, 8, 50);
	linux_push_entry(&exif, 272, 2, 10, 58);
	linux_push_entry(&exif, 34665, 4, 1, 68);
	linux_push_u32(&exif, 0);
	const uint8_t cam[8] = {'T', 'e', 's', 't', 'C', 'a', 'm', 0};
	const uint8_t mod[10] = {'Q', 'A', '-', '9', '0', '0', '0', ' ', ' ', 0};
	const uint8_t dt[20] = {'2', '0', '2', '5', ':', '0', '7', ':', '1', '4',
	                        ' ', '1', '0', ':', '2', '0', ':', '3', '0', 0};
	(void)iw3_array_append(&exif, dd_view_of(cam, sizeof cam));
	(void)iw3_array_append(&exif, dd_view_of(mod, sizeof mod));
	linux_push_u16(&exif, 1);
	linux_push_entry(&exif, 36867, 2, 20, 86);
	linux_push_u32(&exif, 0);
	(void)iw3_array_append(&exif, dd_view_of(dt, sizeof dt));

	size_t at = 2;
	if (encoded.count > 6 && encoded.p[2] == 0xFF && encoded.p[3] == 0xE0)
	{
		at += 2 + (((size_t)encoded.p[4] << 8) | (size_t)encoded.p[5]);
	}
	if (at > encoded.count)
	{
		iw3_array_free(&exif);
		iw3_array_free(&encoded);
		return false;
	}

	iw3_array out;
	iw3_array_init(&out, sizeof(uint8_t));
	(void)iw3_array_append(&out, dd_view_of(encoded.p, at));
	iw3_test_append_segment(&out, 0xE1, iw3_array_bytes(&exif));
	(void)iw3_array_append(&out, dd_view_of(encoded.p + at, encoded.count - at));

	const bool ok = iw3_test_write_bytes(path, iw3_array_bytes(&out));
	iw3_array_free(&out);
	iw3_array_free(&exif);
	iw3_array_free(&encoded);
	return ok;
}

void iw3_test_check_contrast_colours(dd_test* t)
{
	(void)t;
}

bool iw3_test_photo_writer_available(void)
{
	return false;
}

dd_string iw3_test_system_profile(const char* name, dd_slice_u8 out)
{
	(void)name;
	(void)out;
	return iw3_string_empty();
}

bool iw3_test_write_photo(dd_string path, const iw3_image* stored, const iw3_test_photo* photo)
{
	(void)path;
	(void)stored;
	(void)photo;
	return false;
}

dd_string iw3_test_property_text(dd_string path, const char* query, dd_slice_u8 out)
{
	(void)path;
	(void)query;
	(void)out;
	return iw3_string_empty();
}

void iw3_test_profile_spaces(dd_string path, iw3_array* out_spaces)
{
	(void)path;
	iw3_array_clear(out_spaces);
}

void iw3_test_check_media_imports(dd_test* t)
{
	(void)t;
}

bool iw3_test_wait_until(iw3_test_ready_fn* ready, void* ctx, uint32_t timeout_ms)
{
	const uint64_t end = iw3_now_ms() + (uint64_t)timeout_ms;
	do
	{
		(void)iw3_async_drain(1024);
		if (ready != NULL && ready(ctx))
		{
			return true;
		}
		sys_sleep_ms(10);
	} while (iw3_now_ms() < end);
	return ready != NULL && ready(ctx);
}

void iw3_test_without_system_media_begin(void)
{
}

void iw3_test_without_system_media_end(void)
{
}

void iw3_test_check_unavailable_injection(dd_test* t)
{
	(void)t;
}
