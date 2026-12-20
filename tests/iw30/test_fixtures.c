// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared test fixtures and helpers (test_fixtures.h): TempBaseScope, run folder management,
// synthetic JPEG/EXIF byte helpers (PhotoFixtures.h), MainWindowAccess, and Tests.cpp helpers.

#include "test_fixtures.h"

#include "app.h"
#include "app_commands.h"
#include "app_internal.h"
#include "view_items.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/strings.h"

#include <stdio.h>
#include <string.h>

/* ---- General helpers from Tests.cpp -------------------------------------------------------------------------- */

iw3_test_element iw3_test_make_item(int32_t id, ld_rect bounds)
{
	iw3_test_element e = {.id = id, .bounds = bounds};
	return e;
}

bool iw3_test_rect_equals(ld_rect a, ld_rect b)
{
	return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

/* ---- TestSystem.h: TempBaseScope & run folder ---------------------------------------------------------------- */

typedef struct iw3_test_sys_state
{
	char temp_base[IW3_PATH_CAP];
	char run_folder[IW3_PATH_CAP];
	bool run_folder_made;
	uint32_t identity_checked;
	bool identity_known;
	uint32_t pinned_checked;
	bool pinned_known;
} iw3_test_sys_state;

static iw3_test_sys_state test_sys;

void iw3_test_temp_base_begin(dd_string base, dd_slice_u8 prev_out, dd_string* prev_view)
{
	const dd_string prev = iw3_cs(test_sys.temp_base);
	if (prev_out.p != NULL && prev_out.len > 0)
	{
		const dd_string copied = iw3_text_copy(prev_out, prev);
		if (prev_view != NULL)
		{
			*prev_view = copied;
		}
	}
	else if (prev_view != NULL)
	{
		*prev_view = iw3_string_empty();
	}
	(void)iw3_text_copy(dd_slice_of((uint8_t*)test_sys.temp_base, sizeof test_sys.temp_base), base);
}

void iw3_test_temp_base_end(dd_string previous)
{
	(void)iw3_text_copy(dd_slice_of((uint8_t*)test_sys.temp_base, sizeof test_sys.temp_base), previous);
}

dd_string iw3_test_temp_base_active(void)
{
	return iw3_cs(test_sys.temp_base);
}

static void prune_stale_run_folders(dd_string base)
{
	const int64_t now = sys_utc_now();
	const int64_t one_hour = INT64_C(3600) * INT64_C(10000000);
	sys_dir_iter it;
	memset(&it, 0, sizeof it);
	if (sys_dir_open(base, &it, NULL) != DD_OK)
	{
		return;
	}
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
	sys_dir_entry entries[16];
	uint8_t* names = (uint8_t*)dd_alloc(iw3_alloc_process(), 4096u + IW3_PATH_CAP);
	char* stale_buf = names != NULL ? (char*)(names + 4096u) : NULL;
	size_t count = 0;
	for (;;)
	{
		if (names == NULL)
		{
			break;
		}
		const dd_status s =
			sys_dir_next(&it, (sys_dir_entries){entries, 16}, dd_slice_of(names, 4096u), &count, NULL);
		if (s != DD_OK || count == 0)
		{
			break;
		}
		for (size_t i = 0; i < count; ++i)
		{
			if (entries[i].info.kind == SYS_KIND_DIRECTORY &&
			    txt_str_starts(entries[i].name, iw3_cs("iw30-run-")) &&
			    entries[i].info.modified != SYS_TIME_UNSET && now - entries[i].info.modified > one_hour)
			{
				const int sn = snprintf(stale_buf, IW3_PATH_CAP, "%.*s/%.*s", (int)base.len,
				                        (const char*)base.p, (int)entries[i].name.len,
				                        (const char*)entries[i].name.p);
				if (sn > 0 && (size_t)sn < IW3_PATH_CAP)
				{
					const dd_string stale = dd_string_make((const uint8_t*)stale_buf, (size_t)sn);
					sys_transfer_result tr = {0};
					(void)sys_delete_items((dd_view_string){&stale, 1}, SYS_DELETE_PERMANENT, NULL, &scratch, &tr,
					                       NULL);
				}
			}
		}
	}
	if (names != NULL)
	{
		dd_free(iw3_alloc_process(), names, 4096u + IW3_PATH_CAP);
	}
	dd_arena_free(&scratch);
	sys_dir_close(&it);
}

dd_string iw3_test_run_folder(dd_slice_u8 out)
{
	if (!test_sys.run_folder_made)
	{
		uint8_t* base_buf = NULL;
		dd_string base = iw3_cs(test_sys.temp_base);
		if (base.len == 0)
		{
			base_buf = (uint8_t*)dd_alloc(iw3_alloc_process(), IW3_PATH_CAP);
			if (base_buf == NULL ||
			    sys_folder_path(SYS_FOLDER_TEMP, dd_slice_of(base_buf, IW3_PATH_CAP), &base, NULL) != DD_OK)
			{
				if (base_buf != NULL)
				{
					dd_free(iw3_alloc_process(), base_buf, IW3_PATH_CAP);
				}
				return iw3_string_empty();
			}
		}
		prune_stale_run_folders(base);
		uint8_t suffix_buf[64];
		const dd_string suffix = iw3_unique_suffix(dd_slice_of(suffix_buf, sizeof suffix_buf));
		if (suffix.len == 0)
		{
			if (base_buf != NULL)
			{
				dd_free(iw3_alloc_process(), base_buf, IW3_PATH_CAP);
			}
			return iw3_string_empty();
		}
		const int n = snprintf(test_sys.run_folder, sizeof test_sys.run_folder, "%.*s/iw30-run-%.*s", (int)base.len,
		                       (const char*)base.p, (int)suffix.len, (const char*)suffix.p);
		if (base_buf != NULL)
		{
			dd_free(iw3_alloc_process(), base_buf, IW3_PATH_CAP);
		}
		if (n <= 0 || (size_t)n >= sizeof test_sys.run_folder)
		{
			test_sys.run_folder[0] = '\0';
			return iw3_string_empty();
		}
		dd_error err = {0};
		if (sys_dir_create_chain(iw3_cs(test_sys.run_folder), &err) != DD_OK)
		{
			test_sys.run_folder[0] = '\0';
			return iw3_string_empty();
		}
		test_sys.run_folder_made = true;
	}
	return iw3_text_copy(out, iw3_cs(test_sys.run_folder));
}

dd_string iw3_test_fixture_folder(const char* name, dd_slice_u8 out)
{
	uint8_t run_buf[IW3_PATH_CAP];
	const dd_string run = iw3_test_run_folder(dd_slice_of(run_buf, sizeof run_buf));
	if (run.len == 0)
	{
		return iw3_string_empty();
	}
	uint8_t suffix_buf[64];
	const dd_string suffix = iw3_unique_suffix(dd_slice_of(suffix_buf, sizeof suffix_buf));
	if (suffix.len == 0)
	{
		return iw3_string_empty();
	}
	char full[IW3_PATH_CAP];
	const int n = snprintf(full, sizeof full, "%.*s/%s-%.*s", (int)run.len, (const char*)run.p,
	                       name != NULL ? name : "fixture", (int)suffix.len, (const char*)suffix.p);
	if (n <= 0 || (size_t)n >= sizeof full)
	{
		return iw3_string_empty();
	}
	return iw3_text_copy(out, dd_string_make((const uint8_t*)full, (size_t)n));
}

void iw3_test_delete_temps(iw3_array* out_failures)
{
	if (!test_sys.run_folder_made || test_sys.run_folder[0] == '\0')
	{
		return;
	}
	dd_error err = {0};
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
	sys_transfer_result tr = {0};
	const dd_string folder = iw3_cs(test_sys.run_folder);
	const dd_status s = sys_delete_items((dd_view_string){&folder, 1}, SYS_DELETE_PERMANENT, NULL, &scratch, &tr, &err);
	dd_arena_free(&scratch);
	if (s != DD_OK && out_failures != NULL)
	{
		dd_string* slot = iw3_array_push(out_failures);
		if (slot != NULL)
		{
			*slot = iw3_intern(iw3_cs(err.text[0] != '\0' ? err.text : test_sys.run_folder));
		}
	}
	test_sys.run_folder[0] = '\0';
	test_sys.run_folder_made = false;
}

bool iw3_test_file_identities_known(void)
{
	if (test_sys.identity_checked != 0)
	{
		return test_sys.identity_known;
	}
	test_sys.identity_checked = 1;
	uint8_t pbuf[IW3_PATH_CAP];
	const dd_string probe = iw3_test_fixture_folder("iw30-identity-probe", dd_slice_of(pbuf, sizeof pbuf));
	if (probe.len == 0)
	{
		return false;
	}
	const uint8_t data[] = {'p', 'r', 'o', 'b', 'e'};
	(void)iw3_test_write_bytes(probe, dd_view_of(data, sizeof data));
	iw3_file_snapshot snap;
	memset(&snap, 0, sizeof snap);
	const bool ok = iw3_snapshot_file(probe, &snap) && snap.exists;
	(void)sys_path_delete(probe, NULL);
	test_sys.identity_known = ok;
	return ok;
}

void iw3_test_skip_without_identities(dd_test* t, const char* what)
{
	char msg[IW3_LINE_CAP];
	(void)snprintf(msg, sizeof msg, "%s: libdesktop reports no file identities on this system",
	               what != NULL ? what : "Test");
	iw3_skip(t, msg);
}

bool iw3_test_pinned_moves_known(void)
{
	if (test_sys.pinned_checked != 0)
	{
		return test_sys.pinned_known;
	}
	test_sys.pinned_checked = 1;
	uint8_t fbuf[IW3_PATH_CAP];
	uint8_t tbuf[IW3_PATH_CAP];
	const dd_string from = iw3_test_fixture_folder("iw30-pinned-probe", dd_slice_of(fbuf, sizeof fbuf));
	const dd_string to = iw3_test_fixture_folder("iw30-pinned-probe-moved", dd_slice_of(tbuf, sizeof tbuf));
	if (from.len == 0 || to.len == 0)
	{
		return false;
	}
	const uint8_t data[] = {'p', 'r', 'o', 'b', 'e'};
	(void)iw3_test_write_bytes(from, dd_view_of(data, sizeof data));
	bool moved = false;
	sys_file handle = {0};
	const sys_open_mode mode = {
		.access = SYS_ACCESS_READ,
		.disposition = SYS_OPEN_EXISTING,
		.share = SYS_SHARE_ALL,
	};
	if (sys_file_open(from, mode, &handle, NULL) == DD_OK && handle.native != 0)
	{
		moved = sys_path_rename(from, to, NULL) == DD_OK;
		sys_file_close(&handle);
	}
	(void)sys_path_delete(from, NULL);
	(void)sys_path_delete(to, NULL);
	test_sys.pinned_known = moved;
	return moved;
}

/* ---- PhotoFixtures.h ----------------------------------------------------------------------------------------- */

static const uint8_t iw3_maker_note_bytes[16] = {
	'T', 'e', 's', 't', 'C', 'a', 'm', 0, 1, 2, 3, 4, 250, 251, 252, 253,
};

dd_view_u8 iw3_test_maker_note(void)
{
	return dd_view_of(iw3_maker_note_bytes, sizeof iw3_maker_note_bytes);
}

dd_string iw3_test_hex(dd_view_u8 bytes, dd_slice_u8 out)
{
	static const char digits[] = "0123456789abcdef";
	if (out.p == NULL || out.len == 0)
	{
		return iw3_string_empty();
	}
	size_t pos = 0;
	for (size_t i = 0; i < bytes.len && pos + 2 < out.len; ++i)
	{
		out.p[pos++] = (uint8_t)digits[(bytes.p[i] >> 4) & 0x0F];
		out.p[pos++] = (uint8_t)digits[bytes.p[i] & 0x0F];
	}
	out.p[pos] = '\0';
	return dd_string_make(out.p, pos);
}

bool iw3_test_read_bytes(dd_string path, iw3_array* out)
{
	iw3_array_clear(out);
	size_t size = 0;
	const dd_status probe = sys_file_read_all(path, dd_slice_u8_make(NULL, 0), &size, NULL);
	if (probe == DD_OK)
	{
		return true;
	}
	if (probe != DD_TOO_SMALL)
	{
		return false;
	}
	if (iw3_array_reserve(out, size) != DD_OK)
	{
		return false;
	}
	size_t read_size = 0;
	if (sys_file_read_all(path, dd_slice_u8_make(out->p, size), &read_size, NULL) != DD_OK)
	{
		return false;
	}
	out->count = read_size;
	return true;
}

bool iw3_test_write_bytes(dd_string path, dd_view_u8 bytes)
{
	sys_file f = {0};
	const sys_open_mode mode = {
		.access = SYS_ACCESS_WRITE,
		.disposition = SYS_CREATE_ALWAYS,
		.share = SYS_SHARE_READ,
	};
	if (sys_file_open(path, mode, &f, NULL) != DD_OK)
	{
		return false;
	}
	size_t done = 0;
	const dd_status s = bytes.len > 0 ? sys_file_write_at(&f, 0, bytes, &done, NULL) : DD_OK;
	sys_file_close(&f);
	return s == DD_OK && done == bytes.len;
}

void iw3_test_header_segments(dd_view_u8 bytes, iw3_array* out)
{
	iw3_array_clear(out);
	size_t at = 2;
	while (at + 4 <= bytes.len && bytes.p[at] == 0xFF && bytes.p[at + 1] != 0xDA)
	{
		const size_t length = ((size_t)bytes.p[at + 2] << 8) | (size_t)bytes.p[at + 3];
		if (length < 2 || at + 2 + length > bytes.len)
		{
			break;
		}
		iw3_test_jpeg_segment* seg = iw3_array_push(out);
		if (seg == NULL)
		{
			break;
		}
		seg->marker = bytes.p[at + 1];
		iw3_array_init(&seg->payload, sizeof(uint8_t));
		(void)iw3_array_append(&seg->payload, dd_view_of(bytes.p + at + 4, length - 2));
		at += 2 + length;
	}
}

void iw3_test_header_segments_free(iw3_array* segments)
{
	for (size_t i = 0; i < segments->count; ++i)
	{
		iw3_test_jpeg_segment* seg = (iw3_test_jpeg_segment*)iw3_array_at(segments, i);
		iw3_array_free(&seg->payload);
	}
	iw3_array_free(segments);
}

void iw3_test_append_segment(iw3_array* out, uint8_t marker, dd_view_u8 payload)
{
	const size_t length = payload.len + 2;
	const uint8_t hdr[4] = {0xFF, marker, (uint8_t)(length >> 8), (uint8_t)(length & 0xFF)};
	(void)iw3_array_append(out, dd_view_of(hdr, sizeof hdr));
	(void)iw3_array_append(out, payload);
}

static void push_u16(iw3_array* out, uint32_t value, bool little)
{
	uint8_t b[2];
	for (int i = 0; i < 2; ++i)
	{
		b[i] = (uint8_t)(value >> (8 * (little ? i : 1 - i)));
	}
	(void)iw3_array_append(out, dd_view_of(b, 2));
}

static void push_u32(iw3_array* out, uint32_t value, bool little)
{
	uint8_t b[4];
	for (int i = 0; i < 4; ++i)
	{
		b[i] = (uint8_t)(value >> (8 * (little ? i : 3 - i)));
	}
	(void)iw3_array_append(out, dd_view_of(b, 4));
}

static void push_ifd_entry(iw3_array* out, uint32_t tag, uint32_t type, uint32_t value, bool little)
{
	push_u16(out, tag, little);
	push_u16(out, type, little);
	push_u32(out, 1, little);
	if (type == 4)
	{
		push_u32(out, value, little);
	}
	else
	{
		push_u16(out, value, little);
		push_u16(out, 0, little);
	}
}

void iw3_test_exif_segment(iw3_array* out, bool little_endian, uint32_t orientation_type, uint32_t first_directory)
{
	iw3_array_clear(out);
	const uint8_t hdr[8] = {'E', 'x', 'i', 'f', 0, 0, little_endian ? 'I' : 'M', little_endian ? 'I' : 'M'};
	(void)iw3_array_append(out, dd_view_of(hdr, sizeof hdr));
	push_u16(out, 42, little_endian);
	push_u32(out, first_directory, little_endian);
	push_u16(out, 2, little_endian);
	push_ifd_entry(out, 274, orientation_type, 6, little_endian);
	push_ifd_entry(out, 34665, 4, 38, little_endian);
	push_u32(out, 68, little_endian);
	push_u16(out, 2, little_endian);
	push_ifd_entry(out, 40962, 3, 4000, little_endian);
	push_ifd_entry(out, 40963, 4, 3000, little_endian);
	push_u32(out, 0, little_endian);
	push_u16(out, 1, little_endian);
	push_ifd_entry(out, 513, 4, 0, little_endian);
	push_u32(out, 0, little_endian);
}

uint32_t iw3_test_read_number(dd_view_u8 bytes, size_t at, size_t size, bool little_endian)
{
	uint32_t value = 0;
	for (size_t i = 0; i < size && at + i < bytes.len; ++i)
	{
		value |= (uint32_t)bytes.p[at + i] << (8 * (little_endian ? i : size - 1 - i));
	}
	return value;
}

/* ---- TestUi.h: Headless UI fixture and MainWindowAccess ---------------------------------------------------- */

static const float iw3_test_face_sizes[UI_FACE_COUNT] = {16.0f, 12.0f, 20.0f, 32.0f, 16.0f,
                                                         16.0f, 12.0f, 28.0f, 24.0f, 20.0f};

static dd_status test_host_font(void* ctx, uint32_t face, float scale, uint32_t zoom, draw_font* out)
{
	iw3_ui_test_host* h = (iw3_ui_test_host*)ctx;
	if (face >= (uint32_t)UI_FACE_COUNT)
	{
		return DD_INVALID_ARGUMENT;
	}
	draw_font_desc desc;
	memset(&desc, 0, sizeof desc);
	const float s = scale > 0.0f ? scale : 1.0f;
	const float z = zoom != 0 ? (float)zoom / 100.0f : 1.0f;
	desc.family = face == (uint32_t)UI_FACE_CODE ? iw3_cs("Test Mono") : iw3_cs("Test Sans");
	desc.size = iw3_test_face_sizes[face] * s * z;
	desc.weight = face == (uint32_t)UI_FACE_TITLE || face >= (uint32_t)UI_FACE_HEADING_1 ? 700 : 400;
	return draw_font_make(h->text, &desc, out);
}

static double test_host_now(void* ctx)
{
	return ((const iw3_ui_test_host*)ctx)->now;
}

static void test_host_invalidate(void* ctx, ui_window* w)
{
	(void)w;
	((iw3_ui_test_host*)ctx)->invalidated += 1;
}

static void test_host_wake(void* ctx, ui_window* w, double at)
{
	iw3_ui_test_host* h = (iw3_ui_test_host*)ctx;
	(void)w;
	h->wakes += 1;
	h->wake_at = at;
}

static iw3_ui_test_popup* test_host_popup(iw3_ui_test_host* h, uint32_t popup, bool make)
{
	for (size_t i = 0; i < IW3_TEST_UI_POPUPS; ++i)
	{
		if (h->popups[i].popup == popup)
		{
			return &h->popups[i];
		}
	}
	if (!make)
	{
		return NULL;
	}
	for (size_t i = 0; i < IW3_TEST_UI_POPUPS; ++i)
	{
		if (h->popups[i].popup == 0 || !h->popups[i].open)
		{
			memset(&h->popups[i], 0, sizeof h->popups[i]);
			h->popups[i].popup = popup;
			return &h->popups[i];
		}
	}
	return NULL;
}

static dd_status test_host_popup_open(void* ctx, ui_window* w, uint32_t popup, const ui_popup_desc* desc)
{
	iw3_ui_test_host* h = (iw3_ui_test_host*)ctx;
	(void)w;
	iw3_ui_test_popup* p = test_host_popup(h, popup, true);
	if (p == NULL)
	{
		return DD_LIMIT;
	}
	p->kind = desc->kind;
	p->flags = desc->flags;
	p->bounds = desc->bounds;
	p->open = true;
	const size_t n = desc->title.len < sizeof p->title - 1 ? desc->title.len : sizeof p->title - 1;
	if (n != 0)
	{
		memcpy(p->title, desc->title.p, n);
	}
	p->title[n] = '\0';
	h->popup_opens += 1;
	return DD_OK;
}

static void test_host_popup_move(void* ctx, ui_window* w, uint32_t popup, ld_rect bounds)
{
	iw3_ui_test_popup* p = test_host_popup((iw3_ui_test_host*)ctx, popup, false);
	(void)w;
	if (p != NULL)
	{
		p->bounds = bounds;
	}
}

static void test_host_popup_close(void* ctx, ui_window* w, uint32_t popup)
{
	iw3_ui_test_host* h = (iw3_ui_test_host*)ctx;
	iw3_ui_test_popup* p = test_host_popup(h, popup, false);
	(void)w;
	if (p != NULL && p->open)
	{
		p->open = false;
		h->popup_closes += 1;
	}
}

static ld_rect test_host_work_area(void* ctx, ui_window* w)
{
	(void)ctx;
	(void)w;
	return (ld_rect){-10000, -10000, 10000, 10000};
}

static dd_status test_host_clipboard_set(void* ctx, dd_string text)
{
	iw3_ui_test_host* h = (iw3_ui_test_host*)ctx;
	const size_t n = text.len < IW3_TEST_UI_CLIPBOARD ? text.len : IW3_TEST_UI_CLIPBOARD;
	if (n != 0)
	{
		memcpy(h->clipboard, text.p, n);
	}
	h->clipboard_len = n;
	h->clipboard_has = true;
	return DD_OK;
}

static dd_status test_host_clipboard_get(void* ctx, dd_slice_u8 out, size_t* len)
{
	const iw3_ui_test_host* h = (const iw3_ui_test_host*)ctx;
	if (!h->clipboard_has)
	{
		*len = 0;
		return DD_NOT_FOUND;
	}
	*len = h->clipboard_len;
	if (out.len < h->clipboard_len)
	{
		return DD_TOO_SMALL;
	}
	if (h->clipboard_len != 0)
	{
		memcpy(out.p, h->clipboard, h->clipboard_len);
	}
	return DD_OK;
}

static void test_host_cursor(void* ctx, ui_window* w, uint32_t cursor)
{
	(void)w;
	((iw3_ui_test_host*)ctx)->cursor = cursor;
}

static void test_host_ime(void* ctx, ui_window* w, uint32_t surface, ld_rect caret, bool on)
{
	iw3_ui_test_host* h = (iw3_ui_test_host*)ctx;
	(void)w;
	(void)surface;
	h->ime = caret;
	h->ime_on = on;
}

static dd_status test_host_format_time(void* ctx, int64_t seconds, uint32_t style, dd_slice_u8 out, size_t* len)
{
	char text[32];
	(void)ctx;
	(void)style;
	const int n = snprintf(text, sizeof text, "@%" PRId64, seconds);
	if (n < 0)
	{
		return DD_INVALID_ARGUMENT;
	}
	*len = (size_t)n;
	if (out.len < (size_t)n)
	{
		return DD_TOO_SMALL;
	}
	memcpy(out.p, text, (size_t)n);
	return DD_OK;
}

static void test_host_window_command(void* ctx, ui_window* w, uint32_t command)
{
	(void)ctx;
	(void)w;
	(void)command;
}

static uint32_t test_host_window_state(void* ctx, ui_window* w)
{
	(void)w;
	return ((const iw3_ui_test_host*)ctx)->window_state;
}

static void ui_test_host_fini(iw3_ui_test_host* h)
{
	if (h->text_block.p != NULL && h->t != NULL)
	{
		dd_free(h->t->alloc, h->text_block.p, h->text_block.len);
		h->text_block = dd_slice_u8_make(NULL, 0);
	}
	h->text = NULL;
}

static dd_status ui_test_host_init(iw3_ui_test_host* h, dd_test* t)
{
	memset(h, 0, sizeof *h);
	h->t = t;
	h->now = 1.0;
	h->engine = draw_test_host();

	draw_text_cache_config tc;
	memset(&tc, 0, sizeof tc);
	tc.fonts = 64;
	tc.entries = 1024;
	tc.arena_bytes = (size_t)1 << 20;
	tc.scratch_glyphs = 4096;
	tc.scratch_lines = 512;
	const size_t tsz = draw_text_cache_size(&tc);
	void* tmem = tsz != 0 ? dd_alloc(t->alloc, tsz) : NULL;
	if (tmem == NULL)
	{
		return DD_NO_MEMORY;
	}
	h->text_block = dd_slice_u8_make((uint8_t*)tmem, tsz);
	const dd_status status = draw_text_cache_init(h->text_block, &h->engine, &tc, &h->text);
	if (status != DD_OK)
	{
		ui_test_host_fini(h);
		return status;
	}

	h->host.ctx = h;
	h->host.text = h->text;
	h->host.font = test_host_font;
	h->host.now = test_host_now;
	h->host.invalidate = test_host_invalidate;
	h->host.wake = test_host_wake;
	h->host.popup_open = test_host_popup_open;
	h->host.popup_move = test_host_popup_move;
	h->host.popup_close = test_host_popup_close;
	h->host.work_area = test_host_work_area;
	h->host.clipboard_set = test_host_clipboard_set;
	h->host.clipboard_get = test_host_clipboard_get;
	h->host.cursor = test_host_cursor;
	h->host.ime = test_host_ime;
	h->host.format_time = test_host_format_time;
	h->host.window_command = test_host_window_command;
	h->host.window_state = test_host_window_state;
	return DD_OK;
}

static void ui_test_window_close(iw3_ui_test_window* tw)
{
	if (tw->w != NULL)
	{
		ui_window_close(tw->w);
		tw->w = NULL;
	}
	if (tw->block.p != NULL && tw->t != NULL)
	{
		dd_free(tw->t->alloc, tw->block.p, tw->block.len);
		tw->block = dd_slice_u8_make(NULL, 0);
	}
	dd_arena_free(&tw->frame);
	dd_arena_free(&tw->scratch);
}

static dd_status ui_test_window_open(iw3_ui_test_window* tw, iw3_ui_test_host* h, const ui_app_def* tables,
                                     ld_size size, float scale)
{
	memset(tw, 0, sizeof *tw);
	tw->t = h->t;
	tw->host = h;
	tw->size = size;
	tw->scale = scale > 0.0f ? scale : 1.0f;
	dd_arena_init_growable(&tw->scratch, h->t->alloc, (size_t)256 * 1024);
	dd_arena_init_growable(&tw->frame, h->t->alloc, (size_t)1024 * 1024);
	if (!dd_arena_reserve(&tw->scratch, (size_t)128 * 1024) || !dd_arena_reserve(&tw->frame, (size_t)512 * 1024))
	{
		ui_test_window_close(tw);
		return DD_NO_MEMORY;
	}
	tw->frame_start = dd_arena_save(&tw->frame);
	if (tables == NULL)
	{
		tw->tables.name = iw3_cs("Test");
		tables = &tw->tables;
	}
	ui_window_config c;
	memset(&c, 0, sizeof c);
	c.host = &h->host;
	c.tables = tables;
	c.scratch = &tw->scratch;
	c.key = 1;
	c.size = size;
	c.scale = tw->scale;
	const size_t n = ui_window_size(&c);
	void* wmem = n != 0 ? dd_alloc(h->t->alloc, n) : NULL;
	if (wmem == NULL)
	{
		ui_test_window_close(tw);
		return DD_NO_MEMORY;
	}
	tw->block = dd_slice_u8_make((uint8_t*)wmem, n);
	const dd_status status = ui_window_init(tw->block, &c, &tw->w);
	if (status != DD_OK)
	{
		ui_test_window_close(tw);
	}
	return status;
}

iw3_ui_test_fixture* iw3_ui_test_begin(dd_test* t, const ui_app_def* tables, ld_size size, float scale)
{
	iw3_ui_test_fixture* fx = (iw3_ui_test_fixture*)dd_alloc(t->alloc, sizeof(iw3_ui_test_fixture));
	if (fx == NULL)
	{
		return NULL;
	}
	memset(fx, 0, sizeof *fx);
	fx->t = t;
	if (ui_test_host_init(&fx->host, t) != DD_OK)
	{
		ui_test_host_fini(&fx->host);
		dd_free(t->alloc, fx, sizeof *fx);
		return NULL;
	}
	if (ui_test_window_open(&fx->window, &fx->host, tables, size, scale) != DD_OK)
	{
		ui_test_window_close(&fx->window);
		ui_test_host_fini(&fx->host);
		dd_free(t->alloc, fx, sizeof *fx);
		return NULL;
	}
	return fx;
}

void iw3_ui_test_end(iw3_ui_test_fixture* fx)
{
	if (fx == NULL)
	{
		return;
	}
	dd_test* t = fx->t;
	ui_test_window_close(&fx->window);
	ui_test_host_fini(&fx->host);
	dd_free(t->alloc, fx, sizeof *fx);
}

static const ui_slot iw3_test_fill_slot[] = {{0, (uint16_t)UI_FILL, {0, 0, 0, 0}, 0, 0, 0}};

dd_status iw3_ui_test_show(iw3_ui_test_fixture* fx, ui_view* view)
{
	ui_window_set_slots(fx->window.w, (ui_slot_list){iw3_test_fill_slot, 1});
	const dd_status status = ui_window_set_view(fx->window.w, 0, view, NULL, NULL);
	(void)iw3_ui_test_frame(&fx->window);
	return status;
}

bool iw3_ui_test_frame(iw3_ui_test_window* tw)
{
	dd_arena_restore(&tw->frame, tw->frame_start);
	memset(&tw->last, 0, sizeof tw->last);
	tw->drew = ui_window_frame(tw->w, &tw->frame, &tw->last);
	tw->frames += 1;
	return tw->drew;
}

const ui_snapshot* iw3_ui_test_snapshot(iw3_ui_test_window* tw)
{
	dd_pack pack = dd_pack_alloc(tw->t->alloc);
	const ui_snapshot* s = NULL;
	if (ui_window_snapshot(tw->w, &pack, &s) != DD_OK)
	{
		return NULL;
	}
	return s;
}

bool iw3_main_window_access_init(iw3_main_window_access* self, dd_test* t, iw3_undo_history* history,
                                 iw3_test_frame_kind frame_kind)
{
	memset(self, 0, sizeof *self);
	self->frame_kind = frame_kind;
	self->previous_history = iw3_undo_set_history(history);
	self->has_previous_history = true;
	if (frame_kind == IW3_TEST_FRAME_HEADLESS && t != NULL)
	{
		self->ui_fx = iw3_ui_test_begin(t, NULL, (ld_size){1000, 700}, 1.0f);
		if (self->ui_fx == NULL)
		{
			return false;
		}
		iw3_commands_update_state();
	}
	return true;
}

void iw3_main_window_access_fini(iw3_main_window_access* self)
{
	if (self->ui_fx != NULL)
	{
		iw3_ui_test_end(self->ui_fx);
		self->ui_fx = NULL;
	}
	if (self->has_previous_history)
	{
		(void)iw3_undo_set_history(self->previous_history);
		self->has_previous_history = false;
	}
	iw3_app_state* const app = iw3_app_state_get();
	app->detail_kinds = 0;
	app->thumbnail_size = 128;
	app->fullscreen = false;
	iw3_collection_state_free(&app->collection);
	iw3_collection_state_init(&app->collection);
	iw3_view_state_free(iw3_view_state_instance());
	iw3_view_state_init(iw3_view_state_instance(), iw3_app_player());
	iw3_view_items_reset_for_test();
	iw3_view_state_reset();
	(void)iw3_async_drain(1024);
}

bool iw3_main_window_access_can_undo(const iw3_main_window_access* self)
{
	(void)self;
	return iw3_frame_can_undo_last_action();
}

dd_string iw3_main_window_access_editable_item(const iw3_main_window_access* self)
{
	(void)self;
	return iw3_frame_editable_item();
}

void iw3_main_window_access_pump(iw3_main_window_access* self)
{
	if (self->ui_fx != NULL)
	{
		(void)iw3_ui_test_frame(&self->ui_fx->window);
	}
}

void iw3_test_begin_folder_scan(dd_string folder, uint32_t generation)
{
	iw3_app_state* const app = iw3_app_state_get();
	app->folder = iw3_intern(folder);
	sys_atomic_store_u32(&app->folder_scan_gen, generation);
	iw3_collection_state_begin_load(&app->collection);
	if (!iw3_frame_task_active())
	{
		iw3_text_copy(dd_slice_of(app->status_text, sizeof app->status_text), iw3_cs("Scanning folder..."));
		app->scanning = true;
	}
	iw3_frame_update_title();
	iw3_frame_update_mode_bar();
	iw3_frame_show_status();
	iw3_commands_update_state();
}

void iw3_test_finish_folder_scan(uint32_t generation, dd_string folder, const iw3_folder_item* items, size_t count,
                                 dd_status status, dd_string open_item)
{
	iw3_app_state* const app = iw3_app_state_get();
	if (generation != sys_atomic_load_u32(&app->folder_scan_gen) || !iw3_path_equal(folder, app->folder))
	{
		return;
	}
	app->scanning = false;
	if (status != DD_OK)
	{
		iw3_collection_state_fail_load(&app->collection, status);
		app->progress_percent = 100;
		iw3_frame_update_selection_status();
		return;
	}

	app->last_folder = iw3_intern(folder);
	iw3_array scan_items;
	iw3_array_init(&scan_items, sizeof(iw3_folder_item));
	for (size_t i = 0; i < count; ++i)
	{
		iw3_folder_item* dst = (iw3_folder_item*)iw3_array_push(&scan_items);
		if (dst != NULL)
		{
			*dst = items[i];
		}
	}
	(void)iw3_collection_state_set_items(&app->collection, &scan_items);
	iw3_array_free(&scan_items);

	iw3_frame_apply_collection_view();

	if (open_item.len > 0)
	{
		const iw3_folder_item* vis = (const iw3_folder_item*)app->collection.visible_items.p;
		const size_t vis_count = app->collection.visible_items.count;
		bool found_vis = false;
		for (size_t i = 0; i < vis_count; ++i)
		{
			if (iw3_path_equal(vis[i].path, open_item))
			{
				iw3_view_items_select_index((int32_t)i, false, false);
				iw3_view_items_load(open_item);
				found_vis = true;
				break;
			}
		}
		if (!found_vis)
		{
			iw3_text_copy(dd_slice_of(app->status_text, sizeof app->status_text),
			              iw3_cs("The requested file is not in this view. Check the current filters."));
			iw3_frame_show_status();
		}
	}
}
