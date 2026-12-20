// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared size, type, date, and count formatting so every surface reads the same (Format.cpp).

#include "app_text.h"

#include "libdesktop/sys/path.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/text/case.h"
#include "libdesktop/text/date.h"

#include <stdio.h>

dd_string iw3_format_size(uint64_t bytes, dd_slice_u8 out)
{
	static const char* const units[] = {"bytes", "KB", "MB", "GB", "TB"};
	double value = (double)bytes;
	size_t unit = 0;
	while (value >= 1024.0 && unit + 1u < 5u)
	{
		value /= 1024.0;
		unit += 1u;
	}

	char buf[64];
	int n = 0;
	if (unit != 0)
	{
		n = snprintf(buf, sizeof buf, "%.1f %s", value, units[unit]);
	}
	else
	{
		n = snprintf(buf, sizeof buf, "%" PRIu64 " %s", bytes, units[unit]);
	}
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}

static dd_string upper_extension_no_dot(dd_string path, dd_slice_u8 buf)
{
	const dd_string ext = sys_path_extension(path);
	if (ext.len <= 1u)
	{
		return iw3_string_empty();
	}
	const dd_string without_dot = {ext.p + 1u, ext.len - 1u};
	size_t written = 0;
	for (size_t i = 0; i < without_dot.len && written < buf.len; i++)
	{
		const uint8_t ch = without_dot.p[i];
		buf.p[written++] = (ch >= 'a' && ch <= 'z') ? (uint8_t)(ch - 'a' + 'A') : ch;
	}
	return (dd_string){buf.p, written};
}

dd_string iw3_format_file_type(dd_string path, dd_slice_u8 out)
{
	uint8_t ext_buf[64];
	const dd_string ext = upper_extension_no_dot(path, dd_slice_of(ext_buf, sizeof ext_buf));
	if (ext.len == 0)
	{
		return iw3_text_copy(out, iw3_cs("Image"));
	}
	char buf[128];
	const int n = snprintf(buf, sizeof buf, "%.*s image", (int)ext.len, (const char*)ext.p);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}

dd_string iw3_format_item_type(dd_string path, iw3_item_kind kind, dd_slice_u8 out)
{
	if (kind == IW3_ITEM_FOLDER)
	{
		return iw3_text_copy(out, iw3_cs("File folder"));
	}
	if (kind == IW3_ITEM_IMAGE)
	{
		return iw3_format_file_type(path, out);
	}
	uint8_t ext_buf[64];
	const dd_string ext = upper_extension_no_dot(path, dd_slice_of(ext_buf, sizeof ext_buf));
	if (ext.len == 0)
	{
		return iw3_text_copy(out, iw3_cs("File"));
	}
	char buf[128];
	const int n = snprintf(buf, sizeof buf, "%.*s file", (int)ext.len, (const char*)ext.p);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}

dd_string iw3_format_modified(int64_t utc_time, dd_slice_u8 out)
{
	if (utc_time == SYS_TIME_UNSET || utc_time <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}

	int64_t local = utc_time;
	if (sys_utc_to_local(utc_time, &local) != DD_OK || local < 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}

	const txt_date d = {(uint64_t)local};
	const txt_day day = txt_date_to_day(d);
	if (txt_day_is_empty(day))
	{
		return iw3_text_copy(out, iw3_string_empty());
	}

	char buf[32];
	const int n = snprintf(buf, sizeof buf, "%04" PRId32 "-%02" PRId32 "-%02" PRId32 " %02" PRId32 ":%02" PRId32,
	                       day.year, day.month, day.day, day.hour, day.minute);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}

dd_string iw3_format_dimensions(int32_t width, int32_t height, dd_slice_u8 out)
{
	if (width <= 0 || height <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	char buf[64];
	const int n = snprintf(buf, sizeof buf, "%" PRId32 " x %" PRId32, width, height);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}

static void append_count_part(dd_slice_u8 out, dd_string part, bool* has_any)
{
	if (*has_any)
	{
		(void)iw3_text_append(out, iw3_cs(", "));
		(void)iw3_text_append(out, part);
	}
	else
	{
		(void)iw3_text_copy(out, part);
		*has_any = true;
	}
}

dd_string iw3_format_item_count(size_t images, size_t folders, size_t other_files, size_t videos, size_t audio,
                                dd_slice_u8 out)
{
	if (out.len == 0)
	{
		return iw3_string_empty();
	}
	out.p[0] = 0;

	bool has_any = false;
	char part[64];

	if (images != 0 || (videos == 0 && audio == 0))
	{
		const int n = snprintf(part, sizeof part, "%zu %s", images, images == 1u ? "image" : "images");
		if (n > 0)
		{
			append_count_part(out, (dd_string){(const uint8_t*)part, (size_t)n}, &has_any);
		}
	}
	if (videos != 0)
	{
		const int n = snprintf(part, sizeof part, "%zu %s", videos, videos == 1u ? "video" : "videos");
		if (n > 0)
		{
			append_count_part(out, (dd_string){(const uint8_t*)part, (size_t)n}, &has_any);
		}
	}
	if (audio != 0)
	{
		const int n = snprintf(part, sizeof part, "%zu audio", audio);
		if (n > 0)
		{
			append_count_part(out, (dd_string){(const uint8_t*)part, (size_t)n}, &has_any);
		}
	}
	if (other_files != 0)
	{
		const int n = snprintf(part, sizeof part, "%zu other %s", other_files, other_files == 1u ? "file" : "files");
		if (n > 0)
		{
			append_count_part(out, (dd_string){(const uint8_t*)part, (size_t)n}, &has_any);
		}
	}
	if (folders != 0)
	{
		const int n = snprintf(part, sizeof part, "%zu %s", folders, folders == 1u ? "folder" : "folders");
		if (n > 0)
		{
			append_count_part(out, (dd_string){(const uint8_t*)part, (size_t)n}, &has_any);
		}
	}

	return iw3_text_of((dd_view_u8){out.p, out.len});
}

dd_string iw3_format_selection_count(size_t selected, size_t images, size_t folders, size_t other_files, size_t videos,
                                     size_t audio, dd_slice_u8 out)
{
	char counts_buf[256];
	const dd_string counts = iw3_format_item_count(images, folders, other_files, videos, audio,
	                                               dd_slice_of(counts_buf, sizeof counts_buf));
	const size_t items = images + videos + audio + folders + other_files;

	char buf[512];
	const int n = snprintf(buf, sizeof buf, "%zu of %zu %s selected (%.*s)", selected, items,
	                       items == 1u ? "item" : "items", (int)counts.len, (const char*)counts.p);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}
