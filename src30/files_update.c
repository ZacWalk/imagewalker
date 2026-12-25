// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Saving and rotating images, atomic staged publication with -original backups, sidecar
// discovery, unique destination generation, file copy/move, and structure row conversion.
// Image saving, rotation and staged publication carry forward Files.cpp.

#include "files.h"
#include "files_internal.h"

#include "av_format.h"
#include "metadata.h"

#include "libdesktop/platform/image.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/strings.h"

#include "libfiles/encode.h"
#include "libfiles/exif.h"
#include "libfiles/icc.h"
#include "libfiles/identify.h"
#include "libfiles/media.h"
#include "libfiles/scan.h"

#include <stdio.h>
#include <string.h>

enum
{
	IW3_MAX_HEX_DUMP_BYTES = 64 * 1024,
	IW3_MAX_UNIQUE_ATTEMPTS = 4096
};

/* ---- Signatures ---------------------------------------------------------------------------------------------- */

const uint8_t IW3_XMP_SIGNATURE[29] = {'h', 't', 't', 'p', ':', '/', '/', 'n', 's', '.', 'a', 'd', 'o', 'b', 'e',
                                       '.', 'c', 'o', 'm', '/', 'x', 'a', 'p', '/', '1', '.', '0', '/', '\0'};
const uint8_t IW3_ICC_SIGNATURE[12] = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', '\0'};
const uint8_t IW3_EXIF_SIGNATURE[6] = {'E', 'x', 'i', 'f', '\0', '\0'};

bool iw3_is_exif_signature(dd_view_u8 block)
{
	return block.len >= sizeof IW3_EXIF_SIGNATURE &&
	       memcmp(IW3_EXIF_SIGNATURE, block.p, sizeof IW3_EXIF_SIGNATURE) == 0;
}

/* ---- Encode params & save format metadata -------------------------------------------------------------------- */

iw3_file_encode_params iw3_file_encode_params_default(void)
{
	iw3_file_encode_params p;
	memset(&p, 0, sizeof p);
	p.quality = 85;
	p.bit_depth = 10;
	p.gain_map.metadata = lf_gain_map_metadata_default();
	return p;
}

static const iw3_image_save_format g_writable_formats[5] = {IW3_SAVE_JPEG, IW3_SAVE_PNG, IW3_SAVE_WEBP, IW3_SAVE_JXL,
                                                            IW3_SAVE_AVIF};

iw3_image_save_format_view iw3_writable_image_formats(void)
{
	iw3_image_save_format_view v = {g_writable_formats, 5};
	return v;
}

dd_string iw3_image_save_format_name(iw3_image_save_format format)
{
	switch (format)
	{
	case IW3_SAVE_PNG: return iw3_cs("PNG");
	case IW3_SAVE_JPEG: return iw3_cs("JPEG");
	case IW3_SAVE_BMP: return iw3_cs("BMP");
	case IW3_SAVE_TIFF: return iw3_cs("TIFF");
	case IW3_SAVE_WEBP: return iw3_cs("WebP");
	case IW3_SAVE_JXL: return iw3_cs("JPEG XL");
	case IW3_SAVE_AVIF: return iw3_cs("AVIF");
	}
	return iw3_cs("PNG");
}

dd_string iw3_image_save_extension(iw3_image_save_format format)
{
	switch (format)
	{
	case IW3_SAVE_PNG: return iw3_cs(".png");
	case IW3_SAVE_JPEG: return iw3_cs(".jpg");
	case IW3_SAVE_BMP: return iw3_cs(".bmp");
	case IW3_SAVE_TIFF: return iw3_cs(".tif");
	case IW3_SAVE_WEBP: return iw3_cs(".webp");
	case IW3_SAVE_JXL: return iw3_cs(".jxl");
	case IW3_SAVE_AVIF: return iw3_cs(".avif");
	}
	return iw3_cs(".png");
}

/* ---- Unique suffix & destinations ---------------------------------------------------------------------------- */

dd_string iw3_unique_suffix(dd_slice_u8 out)
{
	if (out.p == NULL || out.len < 33)
	{
		if (out.p != NULL && out.len > 0)
		{
			out.p[0] = 0;
		}
		return dd_string_make(NULL, 0);
	}
	static uint32_t seq = 0;
	++seq;
	uint64_t x = sys_monotonic_ns() ^ ((uint64_t)sys_process_id() << 32) ^ (uint64_t)seq;
	uint64_t y = (uint64_t)sys_utc_now() ^ UINT64_C(0x9E3779B97F4A7C15);

	x = (x ^ (x >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
	x = (x ^ (x >> 27)) * UINT64_C(0x94D049BB133111EB);
	x = x ^ (x >> 31);

	y = (y ^ (y >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
	y = (y ^ (y >> 27)) * UINT64_C(0x94D049BB133111EB);
	y = y ^ (y >> 31);

	const int n = snprintf((char*)out.p, out.len, "%016" PRIx64 "%016" PRIx64, x, y);
	if (n <= 0 || (size_t)n >= out.len)
	{
		out.p[0] = 0;
		return dd_string_make(NULL, 0);
	}
	return dd_string_make(out.p, (size_t)n);
}

dd_string iw3_next_image_path(dd_string folder, iw3_image_save_format format, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	const dd_string ext = iw3_image_save_extension(format);
	for (size_t number = 1; number <= IW3_MAX_UNIQUE_ATTEMPTS; ++number)
	{
		char name[64];
		(void)snprintf(name, sizeof name, "New %zu%.*s", number, (int)ext.len, (const char*)ext.p);
		const dd_string candidate = iw3_path_combine(folder, iw3_cs(name), out);
		if (!iw3_path_exists(candidate))
		{
			return candidate;
		}
	}
	out.p[0] = 0;
	return dd_string_make(NULL, 0);
}

static bool is_taken(dd_string candidate, iw3_file_taken_fn* also_taken, void* taken_ctx)
{
	if (iw3_path_exists(candidate))
	{
		return true;
	}
	return also_taken != NULL && also_taken(taken_ctx, candidate);
}

dd_string iw3_unique_destination(dd_string proposed, iw3_file_taken_fn* also_taken, void* taken_ctx, dd_slice_u8 out)
{
	if (proposed.len == 0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (!is_taken(proposed, also_taken, taken_ctx))
	{
		return iw3_text_copy(out, proposed);
	}

	const dd_string folder = sys_path_folder(proposed);
	const dd_string stem = iw3_path_stem(proposed);
	const dd_string ext = sys_path_extension(proposed);

	for (int32_t number = 2; number <= IW3_MAX_UNIQUE_ATTEMPTS; ++number)
	{
		char name[IW3_NAME_CAP];
		(void)snprintf(name, sizeof name, "%.*s (%d)%.*s", (int)stem.len, (const char*)stem.p, number, (int)ext.len,
		               (const char*)ext.p);
		const dd_string candidate = iw3_path_combine(folder, iw3_cs(name), out);
		if (!is_taken(candidate, also_taken, taken_ctx))
		{
			return candidate;
		}
	}
	out.p[0] = 0;
	return dd_string_make(NULL, 0);
}

/* ---- Sidecars ------------------------------------------------------------------------------------------------ */

static bool is_sidecar_ext(dd_string ext)
{
	return iw3_text_ieq(ext, iw3_cs(".xmp")) || iw3_text_ieq(ext, iw3_cs(".thm")) || iw3_text_ieq(ext, iw3_cs(".aae"));
}

/* Sets *unique to whether primary is the only file in its folder, sidecars aside, with its stem. A folder that cannot be
   listed owns no stem; only a refused allocation fails, since owning nothing would part the file from its sidecar. */
static dd_status owns_stem(dd_string primary, bool* unique)
{
	const dd_string folder = sys_path_folder(primary);
	const dd_string stem = iw3_path_stem(primary);
	const dd_string name = sys_path_file_name(primary);

	*unique = false;
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();
	const dd_block* listing = NULL;
	dd_error err;
	memset(&err, 0, sizeof err);
	const dd_status listed = sys_listing_list(folder, true, &scratch, &pack, &listing, &err);
	if (listed != DD_OK || listing == NULL)
	{
		dd_arena_free(&scratch);
		return listed == DD_NO_MEMORY ? DD_NO_MEMORY : DD_OK;
	}

	bool owned = true;
	size_t count = 0;
	const sys_entry* entries = sys_listing_entries(listing, &count);
	for (size_t i = 0; i < count; ++i)
	{
		if ((entries[i].flags & SYS_STATE_DIRECTORY) != 0)
		{
			continue;
		}
		const dd_string sibling = sys_listing_name(listing, &entries[i]);
		if (iw3_text_ieq(sibling, name))
		{
			continue;
		}
		const dd_string sib_ext = sys_path_extension(sibling);
		const dd_string sib_stem = dd_string_make(sibling.p, sibling.len - sib_ext.len);
		if (iw3_text_ieq(sib_stem, stem) && !is_sidecar_ext(sib_ext))
		{
			owned = false;
			break;
		}
	}

	if (pack.allocated)
	{
		dd_block_free(listing, pack.alloc);
	}
	dd_arena_free(&scratch);
	*unique = owned;
	return DD_OK;
}

static bool array_has_interned(const iw3_array* arr, dd_string s)
{
	for (size_t i = 0; i < arr->count; ++i)
	{
		const dd_string* item = (const dd_string*)iw3_array_at(arr, i);
		if (iw3_text_ieq(*item, s))
		{
			return true;
		}
	}
	return false;
}

dd_status iw3_sidecar_paths(dd_string primary, iw3_array* out)
{
	static const char* const companions[3] = {".xmp", ".thm", ".aae"};
	LD_CHECK(out != NULL);
	iw3_array_clear(out);
	if (primary.len == 0)
	{
		return DD_OK;
	}
	const dd_string folder = sys_path_folder(primary);
	const dd_string stem = iw3_path_stem(primary);
	const dd_string name = sys_path_file_name(primary);
	if (stem.len == 0 || is_sidecar_ext(sys_path_extension(primary)))
	{
		return DD_OK;
	}

	bool stem_checked = false;
	bool stem_unique = false;

	for (size_t i = 0; i < 3; ++i)
	{
		char exact_name[IW3_NAME_CAP];
		char generic_name[IW3_NAME_CAP];
		(void)snprintf(exact_name, sizeof exact_name, "%.*s%s", (int)name.len, (const char*)name.p, companions[i]);
		(void)snprintf(generic_name, sizeof generic_name, "%.*s%s", (int)stem.len, (const char*)stem.p, companions[i]);

		char cand_buf[2][IW3_PATH_CAP];
		const dd_string candidates[2] = {iw3_path_combine(folder, iw3_cs(generic_name),
		                                                  dd_slice_of((uint8_t*)cand_buf[0], sizeof cand_buf[0])),
		                                 iw3_path_combine(folder, iw3_cs(exact_name),
		                                                  dd_slice_of((uint8_t*)cand_buf[1], sizeof cand_buf[1]))};

		for (size_t c = 0; c < 2; ++c)
		{
			const dd_string cand = candidates[c];
			if (iw3_text_ieq(cand, primary))
			{
				continue;
			}
			sys_file_info info;
			memset(&info, 0, sizeof info);
			dd_error err;
			memset(&err, 0, sizeof err);
			if (sys_path_info(cand, &info, &err) != DD_OK || info.kind != SYS_KIND_FILE)
			{
				continue;
			}
			if (c == 0)
			{
				if (!stem_checked)
				{
					const dd_status owned = owns_stem(primary, &stem_unique);
					if (owned != DD_OK)
					{
						iw3_array_clear(out);
						return owned;
					}
					stem_checked = true;
				}
				if (!stem_unique)
				{
					continue;
				}
			}
			const dd_string interned = iw3_intern(cand);
			dd_status st = interned.len > 0 ? DD_OK : DD_NO_MEMORY;
			if (st == DD_OK && !array_has_interned(out, interned))
			{
				st = iw3_array_append(out, dd_view_u8_make((const uint8_t*)&interned, sizeof interned));
			}
			if (st != DD_OK)
			{
				iw3_array_clear(out);
				return st;
			}
		}
	}
	return DD_OK;
}

/* ---- Atomic publication with -original backup ---------------------------------------------------------------- */

static dd_status make_stage_path(dd_string destination, dd_slice_u8 out)
{
	char suffix_buf[40];
	const dd_string suffix = iw3_unique_suffix(dd_slice_of((uint8_t*)suffix_buf, sizeof suffix_buf));
	const int n = snprintf((char*)out.p, out.len, "%.*s.iw3tmp.%.*s", (int)destination.len, (const char*)destination.p,
	                       (int)suffix.len, (const char*)suffix.p);
	if (n <= 0 || (size_t)n >= out.len)
	{
		return DD_TOO_LARGE;
	}
	return DD_OK;
}

static dd_status make_original_backup_path(dd_string destination, dd_slice_u8 out)
{
	const dd_string folder = sys_path_folder(destination);
	const dd_string file_name = sys_path_file_name(destination);
	const dd_string stem = iw3_path_stem(destination);
	const dd_string ext = dd_string_eq(stem, file_name) ? iw3_string_empty() : sys_path_extension(destination);

	char name[IW3_NAME_CAP];
	(void)snprintf(name, sizeof name, "%.*s-original%.*s", (int)stem.len, (const char*)stem.p, (int)ext.len,
	               (const char*)ext.p);
	const dd_string proposed = iw3_path_combine(folder, iw3_cs(name), out);
	if (!iw3_path_exists(proposed))
	{
		return DD_OK;
	}
	char tmp[IW3_PATH_CAP];
	const dd_string uniq = iw3_unique_destination(proposed, NULL, NULL, dd_slice_of((uint8_t*)tmp, sizeof tmp));
	if (uniq.len == 0)
	{
		return DD_EXISTS;
	}
	iw3_text_copy(out, uniq);
	return DD_OK;
}

static dd_status publish_stage_over(dd_string stage_path, dd_string destination, const iw3_file_snapshot* expected,
                                    bool keep_original, iw3_before_commit_fn* before_commit, void* before_ctx,
                                    dd_slice_u8 original_location_out, dd_error* error)
{
	sys_file pinned = {0};
	bool has_pinned = false;
	if (expected != NULL && expected->exists)
	{
		const sys_open_mode pin_mode = {
			.access = SYS_ACCESS_READ,
			.disposition = SYS_OPEN_EXISTING,
			.share = SYS_SHARE_READ | SYS_SHARE_DELETE,
		};
		if (sys_file_open(destination, pin_mode, &pinned, NULL) == DD_OK)
		{
			has_pinned = true;
		}
	}

	if (before_commit != NULL && !before_commit(before_ctx))
	{
		if (has_pinned)
		{
			sys_file_close(&pinned);
		}
		(void)sys_path_delete(stage_path, NULL);
		return DD_CANCELLED;
	}

	if (expected == NULL || !expected->exists)
	{
		if (has_pinned)
		{
			sys_file_close(&pinned);
		}
		if (iw3_path_exists(destination))
		{
			(void)sys_path_delete(stage_path, NULL);
			return DD_EXISTS;
		}
		const dd_status st = sys_path_rename(stage_path, destination, error);
		if (st != DD_OK)
		{
			(void)sys_path_delete(stage_path, NULL);
		}
		return st;
	}

	if (expected->directory || expected->read_only || expected->reparse || !iw3_matches_snapshot(destination, expected))
	{
		if (has_pinned)
		{
			sys_file_close(&pinned);
		}
		(void)sys_path_delete(stage_path, NULL);
		return DD_CHANGED;
	}

	if (has_pinned)
	{
		sys_file_close(&pinned);
	}

	if (!keep_original)
	{
		const dd_status st = sys_path_replace(stage_path, destination, error);
		if (st != DD_OK)
		{
			(void)sys_path_delete(stage_path, NULL);
		}
		return st;
	}

	char orig_buf[IW3_PATH_CAP];
	dd_status st = make_original_backup_path(destination, dd_slice_of((uint8_t*)orig_buf, sizeof orig_buf));
	if (st != DD_OK)
	{
		(void)sys_path_delete(stage_path, NULL);
		return st;
	}
	const dd_string orig_path = iw3_cs(orig_buf);

	st = sys_path_rename(destination, orig_path, error);
	if (st != DD_OK)
	{
		(void)sys_path_delete(stage_path, NULL);
		return st;
	}

	st = sys_path_rename(stage_path, destination, error);
	if (st != DD_OK)
	{
		(void)sys_path_rename(orig_path, destination, NULL);
		(void)sys_path_delete(stage_path, NULL);
		return st;
	}

	if (original_location_out.p != NULL && original_location_out.len > 0)
	{
		iw3_text_copy(original_location_out, orig_path);
	}
	return DD_OK;
}

/* ---- Copy, move, staged write -------------------------------------------------------------------------------- */

static dd_status prepare_destination_folder(dd_string destination, bool overwrite, dd_error* error)
{
	if (!overwrite && iw3_path_exists(destination))
	{
		return DD_EXISTS;
	}
	const dd_string folder = sys_path_folder(destination);
	if (folder.len != 0 && !iw3_path_exists(folder))
	{
		return sys_dir_create_chain(folder, error);
	}
	return DD_OK;
}

dd_status iw3_copy_file_to(dd_string source, dd_string destination, bool overwrite, iw3_before_commit_fn* before_commit,
                           void* before_ctx, dd_error* error)
{
	if (iw3_text_ieq(source, destination))
	{
		return DD_INVALID_ARGUMENT;
	}
	dd_status st = prepare_destination_folder(destination, overwrite, error);
	if (st != DD_OK)
	{
		return st;
	}
	const iw3_file_attributes src_attr = iw3_read_attributes(source);
	if (!src_attr.known)
	{
		return DD_NOT_FOUND;
	}
	if (src_attr.reparse)
	{
		return DD_UNSUPPORTED;
	}

	iw3_file_snapshot expected;
	memset(&expected, 0, sizeof expected);
	if (overwrite && !iw3_snapshot_file(destination, &expected))
	{
		return DD_IO;
	}

	char stage_buf[IW3_PATH_CAP];
	st = make_stage_path(destination, dd_slice_of((uint8_t*)stage_buf, sizeof stage_buf));
	if (st != DD_OK)
	{
		return st;
	}
	const dd_string stage_path = iw3_cs(stage_buf);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	sys_transfer_options opts;
	memset(&opts, 0, sizeof opts);
	opts.fail_if_exists = true;
	sys_transfer_result res;
	memset(&res, 0, sizeof res);
	st = sys_copy_file(source, stage_path, &opts, &scratch, &res, error);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		(void)sys_path_delete(stage_path, NULL);
		return st;
	}

	return publish_stage_over(stage_path, destination, &expected, true, before_commit, before_ctx, dd_slice_of(NULL, 0),
	                          error);
}

dd_status iw3_move_file_to(dd_string source, dd_string destination, bool overwrite, iw3_before_commit_fn* before_commit,
                           void* before_ctx, dd_error* error)
{
	if (iw3_text_ieq(source, destination))
	{
		return DD_INVALID_ARGUMENT;
	}
	dd_status st = prepare_destination_folder(destination, overwrite, error);
	if (st != DD_OK)
	{
		return st;
	}
	const iw3_file_attributes src_attr = iw3_read_attributes(source);
	if (!src_attr.known)
	{
		return DD_NOT_FOUND;
	}
	if (src_attr.reparse)
	{
		return DD_UNSUPPORTED;
	}

	iw3_file_snapshot expected;
	memset(&expected, 0, sizeof expected);
	if (overwrite && !iw3_snapshot_file(destination, &expected))
	{
		return DD_IO;
	}

	if (before_commit != NULL && !before_commit(before_ctx))
	{
		return DD_CANCELLED;
	}

	if (expected.exists)
	{
		if (expected.directory || expected.read_only || expected.reparse ||
		    !iw3_matches_snapshot(destination, &expected))
		{
			return DD_CHANGED;
		}
		char orig_buf[IW3_PATH_CAP];
		st = make_original_backup_path(destination, dd_slice_of((uint8_t*)orig_buf, sizeof orig_buf));
		if (st != DD_OK)
		{
			return st;
		}
		st = sys_path_rename(destination, iw3_cs(orig_buf), error);
		if (st != DD_OK)
		{
			return st;
		}
		dd_arena scratch;
		dd_arena_init_growable(&scratch, iw3_alloc(), 0);
		sys_transfer_options opts;
		memset(&opts, 0, sizeof opts);
		opts.fail_if_exists = true;
		sys_transfer_result res;
		memset(&res, 0, sizeof res);
		st = sys_move_item(source, destination, &opts, &scratch, &res, error);
		dd_arena_free(&scratch);
		if (st != DD_OK)
		{
			(void)sys_path_rename(iw3_cs(orig_buf), destination, NULL);
		}
		return st;
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	sys_transfer_options opts;
	memset(&opts, 0, sizeof opts);
	opts.fail_if_exists = true;
	sys_transfer_result res;
	memset(&res, 0, sizeof res);
	st = sys_move_item(source, destination, &opts, &scratch, &res, error);
	dd_arena_free(&scratch);
	return st;
}

static int64_t staged_size_cb(void* ctx)
{
	const sys_file* f = (const sys_file*)ctx;
	uint64_t sz = 0;
	if (sys_file_size(f, &sz, NULL) != DD_OK)
	{
		return -1;
	}
	return (int64_t)sz;
}

static bool staged_read_cb(void* ctx, int64_t offset, dd_slice_u8 out)
{
	const sys_file* f = (const sys_file*)ctx;
	if (offset < 0)
	{
		return false;
	}
	size_t got = 0;
	return sys_file_read_at(f, (uint64_t)offset, out, &got, NULL) == DD_OK && got == out.len;
}

static bool staged_write_cb(void* ctx, int64_t offset, dd_view_u8 data)
{
	const sys_file* f = (const sys_file*)ctx;
	if (offset < 0)
	{
		return false;
	}
	size_t done = 0;
	return sys_file_write_at(f, (uint64_t)offset, data, &done, NULL) == DD_OK && done == data.len;
}

dd_status iw3_write_staged_file(dd_string path, const iw3_file_snapshot* expected, iw3_staged_writer_fn* writer,
                                void* writer_ctx, iw3_before_commit_fn* before_commit, void* before_ctx,
                                dd_slice_u8 original_location_out, dd_error* error)
{
	if (path.len == 0 || writer == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	char stage_buf[IW3_PATH_CAP];
	dd_status st = make_stage_path(path, dd_slice_of((uint8_t*)stage_buf, sizeof stage_buf));
	if (st != DD_OK)
	{
		return st;
	}
	const dd_string stage_path = iw3_cs(stage_buf);

	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_READ | SYS_ACCESS_WRITE;
	mode.disposition = SYS_CREATE_NEW;
	mode.share = SYS_SHARE_READ;
	sys_file f;
	memset(&f, 0, sizeof f);
	st = sys_file_open(stage_path, mode, &f, error);
	if (st != DD_OK)
	{
		return st;
	}

	iw3_staged_stream stream;
	stream.ctx = &f;
	stream.size = staged_size_cb;
	stream.read = staged_read_cb;
	stream.write = staged_write_cb;

	const bool written = writer(writer_ctx, &stream);
	dd_status flushed = DD_OK;
	if (written)
	{
		flushed = sys_file_flush(&f, error);
	}
	sys_file_close(&f);

	if (!written || flushed != DD_OK)
	{
		(void)sys_path_delete(stage_path, NULL);
		return written ? flushed : DD_IO;
	}

	return publish_stage_over(stage_path, path, expected, true, before_commit, before_ctx, original_location_out,
	                          error);
}

/* ---- In-place edit block reason & saving --------------------------------------------------------------------- */

static lf_image_format save_format_to_lf(iw3_image_save_format f)
{
	switch (f)
	{
	case IW3_SAVE_JPEG: return LF_IMAGE_FORMAT_JPEG;
	case IW3_SAVE_PNG: return LF_IMAGE_FORMAT_PNG;
	case IW3_SAVE_TIFF: return LF_IMAGE_FORMAT_TIFF;
	case IW3_SAVE_BMP: return LF_IMAGE_FORMAT_BMP;
	case IW3_SAVE_WEBP: return LF_IMAGE_FORMAT_WEBP;
	case IW3_SAVE_JXL: return LF_IMAGE_FORMAT_JXL;
	case IW3_SAVE_AVIF: return LF_IMAGE_FORMAT_HEIF;
	}
	return LF_IMAGE_FORMAT_UNKNOWN;
}

dd_string iw3_in_place_edit_block_reason(dd_string path, iw3_image_save_format output_format, dd_slice_u8 out)
{
	static const char unreadable[] = "The original could not be checked for features the edited copy cannot preserve. "
									 "Use Save as to keep the original.";

	sys_file f;
	memset(&f, 0, sizeof f);
	if (!iw3_open_file_reader(path, &f))
	{
		return iw3_text_copy(out, iw3_cs(unreadable));
	}
	uint64_t sz = 0;
	if (sys_file_size(&f, &sz, NULL) != DD_OK || sz < 16u)
	{
		sys_file_close(&f);
		return iw3_text_copy(out, iw3_cs(unreadable));
	}
	uint8_t head[16];
	size_t got = 0;
	if (sys_file_read_at(&f, 0, dd_slice_of(head, sizeof head), &got, NULL) != DD_OK || got < 16u)
	{
		sys_file_close(&f);
		return iw3_text_copy(out, iw3_cs(unreadable));
	}

	const lf_image_format detected = lf_detect_image_format(dd_view_u8_make(head, sizeof head));
	if (detected != save_format_to_lf(output_format))
	{
		sys_file_close(&f);
		return iw3_text_copy(
			out, iw3_cs("The original's format does not match its filename. Use Save as to keep the original."));
	}

	if (detected == LF_IMAGE_FORMAT_TIFF)
	{
		pf_image_probe probe;
		memset(&probe, 0, sizeof probe);
		if (pf_image_probe_file(path, &probe) != DD_OK)
		{
			sys_file_close(&f);
			return iw3_text_copy(out, iw3_cs(unreadable));
		}
		if (probe.frame_count > 1u)
		{
			sys_file_close(&f);
			return iw3_text_copy(
				out, iw3_cs("Saving over this TIFF would discard additional pages. Use Save as to keep the original."));
		}
	}

	const dd_file_reader reader = sys_file_reader(&f);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	lf_scan_record rec;
	memset(&rec, 0, sizeof rec);
	dd_error err;
	memset(&err, 0, sizeof err);
	const dd_status st = lf_scan(&reader, NULL, &scratch, &rec, &err);
	dd_arena_free(&scratch);
	sys_file_close(&f);

	if (st != DD_OK || !lf_scan_has(&rec, LF_SCAN_SUCCESS))
	{
		return iw3_text_copy(out, iw3_cs(unreadable));
	}
	if (lf_scan_has(&rec, LF_SCAN_ANIMATED))
	{
		return iw3_text_copy(
			out, iw3_cs("Saving over this image would discard its animation. Use Save as to keep the original."));
	}
	if (lf_scan_has(&rec, LF_SCAN_HDR) || lf_scan_has(&rec, LF_SCAN_GAIN_MAP) || rec.picture.bit_depth > 8u)
	{
		return iw3_text_copy(
			out,
			iw3_cs("Saving over this photo would discard HDR or higher bit depth. Use Save as to keep the original."));
	}

	if (out.p != NULL && out.len > 0)
	{
		out.p[0] = 0;
	}
	return dd_string_make(NULL, 0);
}

static bool surface_has_alpha(const iw3_image* img)
{
	if (img == NULL || img->pixels.pixels == NULL || !draw_pixel_has_alpha(img->pixels.format))
	{
		return false;
	}
	if (img->pixels.format != DD_PIXEL_BGRA8)
	{
		return true;
	}
	for (int32_t y = 0; y < img->pixels.height; ++y)
	{
		const uint8_t* row = img->pixels.pixels + (size_t)y * (size_t)img->pixels.stride;
		for (int32_t x = 0; x < img->pixels.width; ++x)
		{
			if (row[(size_t)x * 4u + 3u] != 0xFFu)
			{
				return true;
			}
		}
	}
	return false;
}

static void encode_note_cb(void* ctx, dd_string text)
{
	(void)ctx;
	iw3_log(iw3_cs("encode"), text);
}

static uint32_t png_crc_byte(uint32_t crc, uint8_t byte)
{
	crc ^= byte;
	for (int32_t bit = 0; bit < 8; ++bit)
	{
		crc = (crc >> 1) ^ ((crc & 1u) != 0 ? UINT32_C(0xedb88320) : 0u);
	}
	return crc;
}

static uint32_t png_crc_update(uint32_t crc, dd_view_u8 bytes)
{
	for (size_t i = 0; i < bytes.len; ++i)
	{
		crc = png_crc_byte(crc, bytes.p[i]);
	}
	return crc;
}

static bool png_append_u32(iw3_array* bytes, uint32_t value)
{
	const uint8_t out[4] = {(uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value};
	return iw3_array_append(bytes, dd_view_of(out, sizeof out)) == DD_OK;
}

static bool png_append_raw_text(iw3_array* extra, dd_view_u8 type_and_data)
{
	static const uint8_t png_text_type[] = {'t', 'E', 'X', 't'};
	static const uint8_t png_itext_type[] = {'i', 'T', 'X', 't'};
	if (type_and_data.len < 6 ||
	    (memcmp(type_and_data.p, png_text_type, 4) != 0 && memcmp(type_and_data.p, png_itext_type, 4) != 0) ||
	    type_and_data.len - 4 > UINT32_MAX)
	{
		return false;
	}
	const size_t old_count = extra->count;
	const uint32_t data_size = (uint32_t)(type_and_data.len - 4);
	uint32_t crc = png_crc_update(UINT32_MAX, type_and_data);
	crc ^= UINT32_MAX;
	if (!png_append_u32(extra, data_size) || iw3_array_append(extra, type_and_data) != DD_OK ||
	    !png_append_u32(extra, crc))
	{
		extra->count = old_count;
		return false;
	}
	return true;
}

static bool png_append_named_text(iw3_array* extra, const char* keyword, dd_view_u8 text)
{
	static const uint8_t png_text_type[] = {'t', 'E', 'X', 't'};
	const size_t keyword_len = strlen(keyword);
	size_t data_size = 0;
	if (!dd_add_size(keyword_len, 1, &data_size) || !dd_add_size(data_size, text.len, &data_size) ||
	    data_size > UINT32_MAX)
	{
		return false;
	}
	const size_t old_count = extra->count;
	const dd_view_u8 key = dd_view_u8_make((const uint8_t*)keyword, keyword_len);
	uint32_t crc = png_crc_update(UINT32_MAX, dd_view_of(png_text_type, sizeof png_text_type));
	crc = png_crc_update(crc, key);
	crc = png_crc_byte(crc, 0);
	crc = png_crc_update(crc, text);
	crc ^= UINT32_MAX;
	const uint8_t zero = 0;
	if (!png_append_u32(extra, (uint32_t)data_size) ||
	    iw3_array_append(extra, dd_view_of(png_text_type, sizeof png_text_type)) != DD_OK ||
	    iw3_array_append(extra, key) != DD_OK || iw3_array_append(extra, dd_view_u8_make(&zero, 1)) != DD_OK ||
	    iw3_array_append(extra, text) != DD_OK || !png_append_u32(extra, crc))
	{
		extra->count = old_count;
		return false;
	}
	return true;
}

static size_t png_iend_offset(dd_view_u8 png)
{
	static const uint8_t signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	if (png.len < sizeof signature || memcmp(png.p, signature, sizeof signature) != 0)
	{
		return SIZE_MAX;
	}
	for (size_t pos = sizeof signature; pos + 12 <= png.len;)
	{
		const uint32_t length = ((uint32_t)png.p[pos] << 24) | ((uint32_t)png.p[pos + 1] << 16) |
		                        ((uint32_t)png.p[pos + 2] << 8) | (uint32_t)png.p[pos + 3];
		size_t chunk = 0;
		if (!dd_add_size((size_t)length, 12, &chunk))
		{
			return SIZE_MAX;
		}
		if (chunk > png.len - pos)
		{
			return SIZE_MAX;
		}
		if (memcmp(png.p + pos + 4, "IEND", 4) == 0)
		{
			return pos;
		}
		pos += chunk;
	}
	return SIZE_MAX;
}

static const iw3_encoded_image* png_with_extra_chunks(const iw3_encoded_image* encoded, dd_view_u8 extra)
{
	if (encoded == NULL || extra.len == 0)
	{
		return NULL;
	}
	const dd_view_u8 png = iw3_encoded_image_data(encoded);
	const size_t iend = png_iend_offset(png);
	size_t output_size = 0;
	iw3_array output;
	iw3_array_init(&output, 1);
	if (iend == SIZE_MAX || !dd_add_size(png.len, extra.len, &output_size) ||
	    iw3_array_reserve(&output, output_size) != DD_OK ||
	    iw3_array_append(&output, dd_view_u8_make(png.p, iend)) != DD_OK || iw3_array_append(&output, extra) != DD_OK ||
	    iw3_array_append(&output, dd_view_u8_make(png.p + iend, png.len - iend)) != DD_OK)
	{
		iw3_array_free(&output);
		return NULL;
	}
	const iw3_encoded_image* result = iw3_encoded_image_make(iw3_array_bytes(&output), encoded->dimensions,
	                                                         encoded->format, encoded->orientation);
	iw3_array_free(&output);
	return result;
}

const iw3_encoded_image* iw3_save_surface(iw3_image_save_format format, const iw3_image* surface,
                                          const lf_embedded_metadata* metadata, const iw3_file_encode_params* params,
                                          dd_error* error)
{
	if (error != NULL)
	{
		memset(error, 0, sizeof *error);
	}
	if (surface == NULL || surface->pixels.pixels == NULL || surface->pixels.width <= 0 || surface->pixels.height <= 0)
	{
		(void)dd_fail(error, DD_INVALID_ARGUMENT, iw3_cs("invalid surface"));
		return NULL;
	}
	const iw3_file_encode_params defaults = iw3_file_encode_params_default();
	const iw3_file_encode_params* p = params != NULL ? params : &defaults;
	lf_embedded_metadata supplied_metadata;
	memset(&supplied_metadata, 0, sizeof supplied_metadata);
	if (metadata != NULL)
	{
		supplied_metadata = *metadata;
	}
	if (p->has_hdr)
	{
		supplied_metadata.has_hdr = true;
		supplied_metadata.hdr = p->hdr;
		supplied_metadata.icc = iw3_bytes_empty();
	}
	metadata = &supplied_metadata;

	dd_image_view view = iw3_image_view(surface);
	if (view.format == DD_PIXEL_BGRA8 && !surface_has_alpha(surface))
	{
		view.format = DD_PIXEL_BGRX8;
	}
	const ld_size dims = {view.width, view.height};

	dd_arena out_arena;
	dd_arena_init_growable(&out_arena, iw3_alloc(), 0);
	dd_memory_file mf;
	dd_memory_file_growable(&mf, &out_arena);
	const dd_file_writer writer = dd_memory_file_writer(&mf);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	lf_note_sink notes = {encode_note_cb, NULL};
	dd_error local_err;
	memset(&local_err, 0, sizeof local_err);
	dd_error* err = error != NULL ? error : &local_err;

	dd_status st = DD_UNSUPPORTED;
	iw3_image_format enc_fmt = IW3_IMAGE_FORMAT_UNKNOWN;
	const int32_t quality = iw3_clamp_i32(p->quality, 1, 100);

	switch (format)
	{
	case IW3_SAVE_JPEG:
	{
		enc_fmt = IW3_IMAGE_FORMAT_JPEG;
		lf_jpeg_encoder* encoder = NULL;
		st = lf_jpeg_encoder_create(iw3_alloc(), &encoder);
		if (st == DD_OK && encoder != NULL)
		{
			lf_jpeg_options jopts = lf_jpeg_options_default();
			jopts.quality = quality;
			jopts.source = p->jpeg_source;
			st = lf_jpeg_encoder_encode(encoder, &view, metadata, &jopts, &scratch, &writer, &notes, err);
			lf_jpeg_encoder_destroy(encoder, iw3_alloc());
		}
		else
		{
			(void)dd_fail(err, st, iw3_cs("out of memory"));
		}
		break;
	}
	case IW3_SAVE_PNG:
		enc_fmt = IW3_IMAGE_FORMAT_PNG;
		st = lf_encode_png(&view, metadata, iw3_alloc(), &scratch, &writer, &notes, err);
		break;
	case IW3_SAVE_WEBP:
	{
		enc_fmt = IW3_IMAGE_FORMAT_WEBP;
		lf_webp_options wopts = lf_webp_options_default();
		wopts.quality = quality;
		wopts.lossless = p->lossless;
		wopts.exact = p->lossless;
		st = lf_encode_webp(&view, metadata, &wopts, iw3_alloc(), &scratch, &writer, &notes, err);
		break;
	}
	case IW3_SAVE_JXL:
	{
		enc_fmt = IW3_IMAGE_FORMAT_JXL;
		lf_jxl_options jxopts = lf_jxl_options_default();
		jxopts.quality = quality;
		jxopts.lossless = p->lossless;
		st = lf_encode_jxl(&view, metadata, &jxopts, iw3_alloc(), &scratch, &writer, &notes, err);
		break;
	}
	case IW3_SAVE_AVIF:
	{
		enc_fmt = IW3_IMAGE_FORMAT_AVIF;
		lf_avif_options aopts = lf_avif_options_default();
		aopts.quality = quality;
		aopts.lossless = p->lossless;
		aopts.bit_depth = p->bit_depth >= 12 ? 12 : 10;
		if (p->has_gain_map && p->gain_map.pixels != NULL && !p->has_hdr)
		{
			aopts.has_gain_map = true;
			aopts.gain_map.image = iw3_image_view(p->gain_map.pixels);
			aopts.gain_map.metadata = p->gain_map.metadata;
		}
		st = lf_encode_avif(&view, metadata, &aopts, iw3_alloc(), &scratch, &writer, &notes, err);
		break;
	}
	case IW3_SAVE_BMP:
	case IW3_SAVE_TIFF:
	{
		lf_document_encode_options dopts = lf_document_encode_options_default();
		dopts.quality = quality;
		dopts.reset_orientation_metadata = true;
		st = lf_encode_document_image(&view, save_format_to_lf(format), NULL, metadata, &dopts, iw3_alloc(), &scratch,
		                              &writer, &notes, err);
		break;
	}
	}

	const iw3_encoded_image* result = NULL;
	if (st == DD_OK)
	{
		result = iw3_encoded_image_make(dd_memory_file_bytes(&mf), dims, enc_fmt, view.orientation);
	}
	else if (err->text[0] != 0)
	{
		iw3_log(iw3_cs("iw3_save_surface"), iw3_cs(err->text));
	}

	dd_arena_free(&scratch);
	dd_arena_free(&out_arena);
	return result;
}

bool iw3_save_image(const iw3_image* image, dd_string path, iw3_image_save_format format,
                    const iw3_file_encode_params* params, bool overwrite, iw3_before_commit_fn* before_commit,
                    void* before_ctx, const iw3_file_snapshot* expected, dd_slice_u8 original_location_out)
{
	if (image == NULL || path.len == 0)
	{
		return false;
	}

	iw3_file_snapshot reviewed;
	memset(&reviewed, 0, sizeof reviewed);
	if (overwrite)
	{
		if (expected != NULL)
		{
			reviewed = *expected;
		}
		else if (!iw3_snapshot_file(path, &reviewed))
		{
			return false;
		}
	}

	const iw3_file_encode_params defaults = iw3_file_encode_params_default();
	const iw3_file_encode_params* p = params != NULL ? params : &defaults;

	/* Load carried metadata if requested. */
	const lf_scan_parts* scan = NULL;
	const dd_allocator* scan_alloc = NULL;
	bool scan_allocated = false;
	iw3_array exif_copy;
	iw3_array_init(&exif_copy, sizeof(uint8_t));
	iw3_array png_extra;
	iw3_array_init(&png_extra, sizeof(uint8_t));
	bool png_extra_failed = false;

	lf_embedded_metadata metadata;
	memset(&metadata, 0, sizeof metadata);

	if (p->carry != IW3_CARRY_NONE && p->metadata_source.len != 0)
	{
		sys_file sf;
		memset(&sf, 0, sizeof sf);
		if (iw3_open_file_reader(p->metadata_source, &sf))
		{
			const dd_file_reader reader = sys_file_reader(&sf);
			dd_arena scratch;
			dd_arena_init_growable(&scratch, iw3_alloc(), 0);
			dd_pack pack;
			memset(&pack, 0, sizeof pack);
			pack.alloc = iw3_alloc();
			dd_error err;
			memset(&err, 0, sizeof err);
			if (lf_scan_pack(&reader, NULL, &scratch, &pack, &scan, &err) == DD_OK && scan != NULL)
			{
				scan_alloc = pack.alloc;
				scan_allocated = pack.allocated;
				const dd_view_u8 icc = lf_scan_parts_bytes(scan, LF_PART_ICC);
				if (icc.len != 0 && lf_icc_declares_rgb(icc))
				{
					metadata.icc = icc;
				}
				if (p->carry == IW3_CARRY_ALL)
				{
					const dd_view_u8 exif = lf_scan_parts_bytes(scan, LF_PART_EXIF);
					if (exif.len != 0 && iw3_array_append(&exif_copy, exif) == DD_OK)
					{
						const lf_exif_number updates[6] = {
							{LF_EXIF_DIRECTORY_PRIMARY, 0x0112, 1},
							{LF_EXIF_DIRECTORY_THUMBNAIL, 0x0112, 1},
							{LF_EXIF_DIRECTORY_EXIF, 0xa002, (uint32_t)image->pixels.width},
							{LF_EXIF_DIRECTORY_EXIF, 0xa003, (uint32_t)image->pixels.height},
							{LF_EXIF_DIRECTORY_INTEROPERABILITY, 0x1001, (uint32_t)image->pixels.width},
							{LF_EXIF_DIRECTORY_INTEROPERABILITY, 0x1002, (uint32_t)image->pixels.height},
						};
						const lf_exif_number_list list = {updates, 6};
						(void)lf_set_exif_numbers(dd_slice_of(exif_copy.p, exif_copy.count), list);
						metadata.exif = dd_view_u8_make(exif_copy.p, exif_copy.count);
					}
					metadata.xmp = lf_scan_parts_bytes(scan, LF_PART_XMP);
					metadata.iptc = lf_scan_parts_bytes(scan, LF_PART_IPTC);
					metadata.photoshop = lf_scan_parts_bytes(scan, LF_PART_PHOTOSHOP);
				}
			}
			dd_arena_free(&scratch);
			sys_file_close(&sf);
		}
	}
	if (p->has_hdr)
	{
		metadata.has_hdr = true;
		metadata.hdr = p->hdr;
		metadata.icc = iw3_bytes_empty();
	}

	const iw3_encoded_image* encoded = NULL;
	if (format == IW3_SAVE_JPEG && p->carry == IW3_CARRY_ALL && p->metadata_source.len != 0)
	{
		uint8_t* src_buf = NULL;
		size_t src_len = 0;
		sys_file sf;
		memset(&sf, 0, sizeof sf);
		if (iw3_open_file_reader(p->metadata_source, &sf))
		{
			uint64_t fsize = 0;
			if (sys_file_size(&sf, &fsize, NULL) == DD_OK && fsize > 0 && fsize <= UINT64_C(256) * 1024 * 1024)
			{
				src_buf = (uint8_t*)dd_alloc(iw3_alloc(), (size_t)fsize);
				if (src_buf != NULL)
				{
					size_t nread = 0;
					if (sys_file_read_at(&sf, 0, dd_slice_of(src_buf, (size_t)fsize), &nread, NULL) == DD_OK &&
					    nread == (size_t)fsize)
					{
						src_len = (size_t)fsize;
					}
					else
					{
						dd_free(iw3_alloc(), src_buf, (size_t)fsize);
						src_buf = NULL;
					}
				}
			}
			sys_file_close(&sf);
		}
		if (src_buf != NULL)
		{
			const lf_embedded_metadata none = {0};
			const iw3_encoded_image* bare = iw3_save_surface(format, image, &none, p, NULL);
			if (bare != NULL)
			{
				dd_arena out_arena;
				dd_arena_init_growable(&out_arena, iw3_alloc(), 16384);
				dd_arena scratch;
				dd_arena_init_growable(&scratch, iw3_alloc(), 16384);
				dd_memory_file mf;
				dd_memory_file_growable(&mf, &out_arena);
				const dd_file_writer writer = dd_memory_file_writer(&mf);
				dd_error carry_err = {0};
				if (lf_carry_jpeg_metadata(dd_view_u8_make(src_buf, src_len), iw3_encoded_image_data(bare),
				                           (uint32_t)image->pixels.width, (uint32_t)image->pixels.height, iw3_alloc(),
				                           &scratch, &writer, &carry_err) == DD_OK)
				{
					encoded = iw3_encoded_image_make(dd_memory_file_bytes(&mf),
					                                 (ld_size){image->pixels.width, image->pixels.height},
					                                 IW3_IMAGE_FORMAT_JPEG, image->orientation);
				}
				dd_arena_free(&scratch);
				dd_arena_free(&out_arena);
				iw3_encoded_image_release(bare);
			}
			dd_free(iw3_alloc(), src_buf, src_len);
		}
	}
	else if ((format == IW3_SAVE_PNG || format == IW3_SAVE_TIFF) && p->carry == IW3_CARRY_ALL &&
	         p->metadata_source.len != 0)
	{
		sys_file sf;
		memset(&sf, 0, sizeof sf);
		if (iw3_open_file_reader(p->metadata_source, &sf))
		{
			const dd_file_reader reader = sys_file_reader(&sf);
			dd_arena meta_arena;
			dd_arena_init_growable(&meta_arena, iw3_alloc(), 16384);
			dd_arena scratch;
			dd_arena_init_growable(&scratch, iw3_alloc(), 16384);
			lf_document_keeper keeper;
			lf_document_keeper_init(&keeper, &meta_arena, UINT64_C(16) * 1024 * 1024, false);
			lf_document_options dopts = lf_document_options_default();
			dopts.pixels = false;
			lf_document_outcome outcome = {0};
			dd_error dec_err = {0};
			const lf_image_format lf_fmt = save_format_to_lf(format);
			const dd_status dst = lf_decode_document(&reader, lf_fmt, &dopts, iw3_alloc(), &scratch, &keeper.sink,
			                                         &outcome, &dec_err);
			sys_file_close(&sf);
			if (dst == DD_OK && keeper.document.metadata.len > 0)
			{
				const bool wide_png = format == IW3_SAVE_PNG && draw_pixel_is_wide(image->pixels.format);
				for (size_t i = 0; i < keeper.document.metadata.len && wide_png && !png_extra_failed; ++i)
				{
					const lf_decoded_metadata* m = &keeper.document.metadata.p[i];
					switch (m->kind)
					{
					case LF_DOCUMENT_METADATA_PNG_TEXT:
						png_extra_failed = !png_append_raw_text(&png_extra, m->bytes);
						break;
					case LF_DOCUMENT_METADATA_AUTHOR:
						png_extra_failed = !png_append_named_text(&png_extra, "Author", m->bytes);
						break;
					case LF_DOCUMENT_METADATA_COMMENT:
						png_extra_failed = !png_append_named_text(&png_extra, "Comment", m->bytes);
						break;
					case LF_DOCUMENT_METADATA_EXIF:
					case LF_DOCUMENT_METADATA_IPTC:
					case LF_DOCUMENT_METADATA_XMP:
					case LF_DOCUMENT_METADATA_ICC:
					case LF_DOCUMENT_METADATA_SOURCE_ICC:
					case LF_DOCUMENT_METADATA_PHOTOSHOP: break;
					}
				}
				if (draw_pixel_is_packed(image->pixels.format))
				{
					iw3_array kept;
					iw3_array_init(&kept, sizeof(lf_decoded_metadata));
					for (size_t i = 0; i < keeper.document.metadata.len; ++i)
					{
						const lf_decoded_metadata* m = &keeper.document.metadata.p[i];
						if (m->kind == LF_DOCUMENT_METADATA_SOURCE_ICC ||
						    (m->kind == LF_DOCUMENT_METADATA_ICC && !lf_icc_declares_rgb(m->bytes)))
						{
							continue;
						}
						lf_decoded_metadata* slot = (lf_decoded_metadata*)iw3_array_push(&kept);
						if (slot != NULL)
						{
							*slot = *m;
						}
					}
					const lf_document_storage storage = (image->pixels.format == DD_PIXEL_BGRA8 &&
					                                     surface_has_alpha(image))
					                                        ? LF_DOCUMENT_STORAGE_BGRA32
					                                        : LF_DOCUMENT_STORAGE_BGRX32;
					const lf_decoded_frame frame = {.width = (uint32_t)image->pixels.width,
					                                .height = (uint32_t)image->pixels.height,
					                                .storage = storage,
					                                .stride = (size_t)image->pixels.stride,
					                                .pixels = dd_view_u8_make(image->pixels.pixels,
					                                                          (size_t)image->pixels.height *
					                                                              (size_t)image->pixels.stride)};
					const lf_decoded_document doc = {.info = {.width = frame.width,
					                                          .height = frame.height,
					                                          .storage = storage,
					                                          .bits_per_pixel = 32,
					                                          .frames = 1},
					                                 .frames = {&frame, 1},
					                                 .metadata = {(const lf_decoded_metadata*)kept.p, kept.count}};
					dd_arena out_arena;
					dd_arena_init_growable(&out_arena, iw3_alloc(), 16384);
					dd_memory_file mf;
					dd_memory_file_growable(&mf, &out_arena);
					const dd_file_writer writer = dd_memory_file_writer(&mf);
					lf_document_encode_options enc_opts = lf_document_encode_options_default();
					enc_opts.quality = iw3_clamp_i32(p->quality, 1, 100);
					enc_opts.reset_orientation_metadata = true;
					lf_note_sink notes = {encode_note_cb, NULL};
					dd_error enc_err = {0};
					if (lf_encode_document(&doc, lf_fmt, &enc_opts, iw3_alloc(), &scratch, &writer, &notes, &enc_err) ==
					    DD_OK)
					{
						const iw3_image_format iw_fmt = format == IW3_SAVE_PNG ? IW3_IMAGE_FORMAT_PNG
						                                                       : IW3_IMAGE_FORMAT_UNKNOWN;
						encoded = iw3_encoded_image_make(dd_memory_file_bytes(&mf),
						                                 (ld_size){image->pixels.width, image->pixels.height}, iw_fmt,
						                                 image->orientation);
					}
					dd_arena_free(&out_arena);
					iw3_array_free(&kept);
				}
			}
			dd_arena_free(&scratch);
			dd_arena_free(&meta_arena);
		}
	}
	if (encoded == NULL)
	{
		encoded = iw3_save_surface(format, image, &metadata, p, NULL);
	}
	if (png_extra_failed)
	{
		iw3_encoded_image_release(encoded);
		encoded = NULL;
	}
	else if (encoded != NULL && format == IW3_SAVE_PNG && png_extra.count != 0)
	{
		const iw3_encoded_image* with_extra = png_with_extra_chunks(encoded, iw3_array_bytes(&png_extra));
		iw3_encoded_image_release(encoded);
		encoded = with_extra;
	}
	iw3_array_free(&exif_copy);
	iw3_array_free(&png_extra);
	if (scan_allocated && scan != NULL)
	{
		dd_block_free(&scan->block, scan_alloc);
	}
	if (encoded == NULL)
	{
		return false;
	}

	char stage_buf[IW3_PATH_CAP];
	if (make_stage_path(path, dd_slice_of((uint8_t*)stage_buf, sizeof stage_buf)) != DD_OK)
	{
		iw3_encoded_image_release(encoded);
		return false;
	}
	const dd_string stage_path = iw3_cs(stage_buf);

	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_WRITE;
	mode.disposition = SYS_CREATE_NEW;
	mode.share = SYS_SHARE_READ;
	sys_file f;
	memset(&f, 0, sizeof f);
	dd_error err;
	memset(&err, 0, sizeof err);
	if (sys_file_open(stage_path, mode, &f, &err) != DD_OK)
	{
		iw3_encoded_image_release(encoded);
		return false;
	}

	const dd_view_u8 bytes = iw3_encoded_image_data(encoded);
	size_t written = 0;
	const bool wrote_ok = (bytes.len == 0 ||
	                       (sys_file_write_at(&f, 0, bytes, &written, &err) == DD_OK && written == bytes.len)) &&
	                      sys_file_flush(&f, &err) == DD_OK;
	sys_file_close(&f);
	iw3_encoded_image_release(encoded);

	if (!wrote_ok)
	{
		(void)sys_path_delete(stage_path, NULL);
		return false;
	}

	return publish_stage_over(stage_path, path, &reviewed, true, before_commit, before_ctx, original_location_out,
	                          &err) == DD_OK;
}

/* ---- Lossless JPEG turn & file rotation ---------------------------------------------------------------------- */

static dd_orientation transform_to_orientation(draw_simple_transform t)
{
	switch (t)
	{
	case DRAW_SIMPLE_NONE: return DD_ORIENTATION_TOP_LEFT;
	case DRAW_SIMPLE_FLIP_H: return DD_ORIENTATION_TOP_RIGHT;
	case DRAW_SIMPLE_ROT_180: return DD_ORIENTATION_BOTTOM_RIGHT;
	case DRAW_SIMPLE_FLIP_V: return DD_ORIENTATION_BOTTOM_LEFT;
	case DRAW_SIMPLE_TRANSPOSE: return DD_ORIENTATION_LEFT_TOP;
	case DRAW_SIMPLE_ROT_90: return DD_ORIENTATION_LEFT_BOTTOM;
	case DRAW_SIMPLE_TRANSVERSE: return DD_ORIENTATION_RIGHT_BOTTOM;
	case DRAW_SIMPLE_ROT_270: return DD_ORIENTATION_RIGHT_TOP;
	}
	return DD_ORIENTATION_TOP_LEFT;
}

dd_status iw3_turn_jpeg_losslessly(lf_jpeg_transformer* transformer, lf_jpeg_encoder* encoder, dd_view_u8 src,
                                   draw_simple_transform transform, iw3_array* out_bytes, bool* over_budget,
                                   dd_error* error)
{
	if (over_budget != NULL)
	{
		*over_budget = false;
	}
	if (transformer == NULL || encoder == NULL || out_bytes == NULL || src.len == 0)
	{
		return DD_INVALID_ARGUMENT;
	}

	dd_arena out_arena;
	dd_arena_init_growable(&out_arena, iw3_alloc(), 0);
	dd_memory_file mf;
	dd_memory_file_growable(&mf, &out_arena);
	const dd_file_writer writer = dd_memory_file_writer(&mf);

	lf_lossless_turn turn;
	memset(&turn, 0, sizeof turn);
	const dd_status st = lf_jpeg_transformer_turn(transformer, src, encoder, transform_to_orientation(transform),
	                                              UINT64_C(256) * 1024 * 1024, &writer, &turn, error);
	if (over_budget != NULL)
	{
		*over_budget = turn.over_budget;
	}
	if (st == DD_OK)
	{
		iw3_array_clear(out_bytes);
		const dd_status ast = iw3_array_append(out_bytes, dd_memory_file_bytes(&mf));
		dd_arena_free(&out_arena);
		return ast;
	}
	dd_arena_free(&out_arena);
	return st;
}

bool iw3_rotate_image_file(dd_string path, bool clockwise, bool keep_backup, dd_slice_u8 error_out)
{
	iw3_file_snapshot snapshot;
	if (!iw3_snapshot_file(path, &snapshot) || !snapshot.exists || snapshot.directory || snapshot.read_only ||
	    snapshot.reparse)
	{
		if (error_out.p != NULL && error_out.len > 0)
		{
			iw3_text_copy(error_out, iw3_cs("This file cannot be rotated in place."));
		}
		return false;
	}

	const dd_string ext = sys_path_extension(path);
	if (iw3_text_ieq(ext, iw3_cs(".jpg")) || iw3_text_ieq(ext, iw3_cs(".jpeg")))
	{
		size_t sz = 0;
		if (sys_file_read_all(path, dd_slice_of(NULL, 0), &sz, NULL) == DD_TOO_SMALL && sz > 0 &&
		    sz <= UINT64_C(256) * 1024 * 1024)
		{
			iw3_array src_bytes;
			iw3_array_init(&src_bytes, sizeof(uint8_t));
			if (iw3_array_reserve(&src_bytes, sz) == DD_OK)
			{
				src_bytes.count = sz;
				size_t got = 0;
				if (sys_file_read_all(path, dd_slice_of(src_bytes.p, sz), &got, NULL) == DD_OK)
				{
					lf_jpeg_transformer* tr = NULL;
					lf_jpeg_encoder* enc = NULL;
					if (lf_jpeg_transformer_create(iw3_alloc(), &tr) == DD_OK &&
					    lf_jpeg_encoder_create(iw3_alloc(), &enc) == DD_OK)
					{
						iw3_array turned;
						iw3_array_init(&turned, sizeof(uint8_t));
						dd_error err;
						memset(&err, 0, sizeof err);
						const draw_simple_transform xform = clockwise ? DRAW_SIMPLE_ROT_270 : DRAW_SIMPLE_ROT_90;
						if (iw3_turn_jpeg_losslessly(tr, enc, dd_view_u8_make(src_bytes.p, got), xform, &turned, NULL,
						                             &err) == DD_OK &&
						    turned.count > 0)
						{
							char stage_buf[IW3_PATH_CAP];
							if (make_stage_path(path, dd_slice_of((uint8_t*)stage_buf, sizeof stage_buf)) == DD_OK)
							{
								const dd_string stage_path = iw3_cs(stage_buf);
								sys_open_mode mode;
								memset(&mode, 0, sizeof mode);
								mode.access = SYS_ACCESS_WRITE;
								mode.disposition = SYS_CREATE_NEW;
								mode.share = SYS_SHARE_READ;
								sys_file sf;
								memset(&sf, 0, sizeof sf);
								if (sys_file_open(stage_path, mode, &sf, NULL) == DD_OK)
								{
									size_t w = 0;
									const bool wok = sys_file_write_at(&sf, 0, dd_view_u8_make(turned.p, turned.count),
									                                   &w, NULL) == DD_OK &&
									                 w == turned.count && sys_file_flush(&sf, NULL) == DD_OK;
									sys_file_close(&sf);
									if (wok && publish_stage_over(stage_path, path, &snapshot, keep_backup, NULL, NULL,
									                              dd_slice_of(NULL, 0), &err) == DD_OK)
									{
										iw3_array_free(&turned);
										lf_jpeg_encoder_destroy(enc, iw3_alloc());
										lf_jpeg_transformer_destroy(tr, iw3_alloc());
										iw3_array_free(&src_bytes);
										return true;
									}
									(void)sys_path_delete(stage_path, NULL);
								}
							}
						}
						iw3_array_free(&turned);
					}
					if (enc != NULL) lf_jpeg_encoder_destroy(enc, iw3_alloc());
					if (tr != NULL) lf_jpeg_transformer_destroy(tr, iw3_alloc());
				}
			}
			iw3_array_free(&src_bytes);
		}
	}

	iw3_image_save_format fmt = IW3_SAVE_JPEG;
	bool supported = true;
	if (iw3_text_ieq(ext, iw3_cs(".jpg")) || iw3_text_ieq(ext, iw3_cs(".jpeg"))) fmt = IW3_SAVE_JPEG;
	else if (iw3_text_ieq(ext, iw3_cs(".png"))) fmt = IW3_SAVE_PNG;
	else if (iw3_text_ieq(ext, iw3_cs(".webp"))) fmt = IW3_SAVE_WEBP;
	else if (iw3_text_ieq(ext, iw3_cs(".jxl"))) fmt = IW3_SAVE_JXL;
	else if (iw3_text_ieq(ext, iw3_cs(".avif"))) fmt = IW3_SAVE_AVIF;
	else supported = false;

	if (!supported)
	{
		if (error_out.p != NULL && error_out.len > 0)
		{
			iw3_text_copy(error_out, iw3_cs("This file format cannot be rotated in place."));
		}
		return false;
	}

	char block_buf[IW3_LINE_CAP];
	const dd_string blocked = iw3_in_place_edit_block_reason(path, fmt,
	                                                         dd_slice_of((uint8_t*)block_buf, sizeof block_buf));
	if (blocked.len != 0)
	{
		if (error_out.p != NULL && error_out.len > 0)
		{
			iw3_text_copy(error_out, blocked);
		}
		return false;
	}

	iw3_image* image = iw3_load_image(path);
	if (image == NULL || image->pixels.width <= 0 || image->pixels.height <= 0)
	{
		iw3_image_release(image);
		if (error_out.p != NULL && error_out.len > 0)
		{
			iw3_text_copy(error_out, iw3_cs("Could not decode the photo to rotate it."));
		}
		return false;
	}

	const iw3_image* rotated = iw3_orient_upright(image,
	                                              clockwise ? DD_ORIENTATION_RIGHT_TOP : DD_ORIENTATION_LEFT_BOTTOM);
	iw3_image_release(image);
	if (rotated == NULL)
	{
		if (error_out.p != NULL && error_out.len > 0)
		{
			iw3_text_copy(error_out, iw3_cs("Could not rotate the photo."));
		}
		return false;
	}

	iw3_file_encode_params params = iw3_file_encode_params_default();
	params.quality = 90;
	params.carry = IW3_CARRY_ALL;
	params.metadata_source = path;

	const bool saved = iw3_save_image(rotated, path, fmt, &params, true, NULL, NULL, &snapshot, dd_slice_of(NULL, 0));
	iw3_image_release(rotated);
	if (!saved && error_out.p != NULL && error_out.len > 0)
	{
		iw3_text_copy(error_out, iw3_cs("Could not save the rotated photo."));
	}
	return saved;
}

/* ---- Structure row conversion -------------------------------------------------------------------------------- */

dd_status iw3_to_metadata_kv(const dd_block* block, lf_structure_row_list rows, iw3_metadata_kv_list* out)
{
	if (block == NULL || out == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}

	for (size_t i = 0; i < rows.len; ++i)
	{
		const lf_structure_row* r = &rows.p[i];
		iw3_metadata_kv added;
		memset(&added, 0, sizeof added);
		added.key = dd_block_string(block, r->key);
		added.value = dd_block_string(block, r->value);
		added.shape = dd_block_string(block, r->shape);
		added.id = dd_block_string(block, r->id);
		added.depth = r->depth;
		added.container = r->container != 0;
		added.open_by_default = r->open_by_default != 0;

		switch (r->detail.kind)
		{
		case LF_STRUCTURE_DETAIL_KIND_NONE: break;
		case LF_STRUCTURE_DETAIL_KIND_TABLE:
		{
			const size_t n = lf_structure_table_u16(block, &r->detail, dd_slice_u16_make(NULL, 0));
			if (n > 0 && r->detail.columns > 0)
			{
				iw3_array tmp;
				iw3_array_init(&tmp, sizeof(uint16_t));
				if (iw3_array_reserve(&tmp, n) == DD_OK)
				{
					tmp.count = n;
					(void)lf_structure_table_u16(block, &r->detail, dd_slice_u16_make((uint16_t*)tmp.p, n));
					added.detail_kind = IW3_META_DETAIL_NUMERIC;
					added.detail.numeric.values = dd_view_u16_make((const uint16_t*)tmp.p, n);
					added.detail.numeric.columns = r->detail.columns;
					const dd_status st = iw3_metadata_kv_list_add(out, &added);
					iw3_array_free(&tmp);
					if (st != DD_OK)
					{
						return st;
					}
					continue;
				}
				iw3_array_free(&tmp);
			}
			break;
		}
		case LF_STRUCTURE_DETAIL_KIND_BYTES:
		{
			const dd_view_u8 bytes = dd_block_bytes(block, r->detail.bytes);
			if (bytes.len != 0)
			{
				const size_t kept = iw3_min_size(bytes.len, IW3_MAX_HEX_DUMP_BYTES);
				added.detail_kind = IW3_META_DETAIL_BINARY;
				added.detail.binary.bytes = dd_view_u8_make(bytes.p, kept);
				added.detail.binary.is_image = false;
			}
			break;
		}
		case LF_STRUCTURE_DETAIL_KIND_TEXT:
		{
			const dd_string text = dd_block_string(block, r->detail.text);
			if (text.len != 0)
			{
				added.detail_kind = IW3_META_DETAIL_TEXT;
				added.detail.text = text;
			}
			break;
		}
		}

		const dd_status st = iw3_metadata_kv_list_add(out, &added);
		if (st != DD_OK)
		{
			return st;
		}
	}

	return DD_OK;
}

/* ---- Media scan overlay & sample/cover helpers --------------------------------------------------------------- */

enum
{
	IW3_MAX_RAW_XMP_BYTES = 1024 * 1024
};

iw3_audio_sample_t iw3_coded_sample_type(uint32_t bits_per_sample, bool float_samples)
{
	if (bits_per_sample == 0)
	{
		return IW3_AUDIO_SAMPLE_NONE;
	}
	if (float_samples)
	{
		return bits_per_sample > 32 ? IW3_AUDIO_SAMPLE_SIGNED_DOUBLE : IW3_AUDIO_SAMPLE_SIGNED_FLOAT;
	}
	if (bits_per_sample <= 8) return IW3_AUDIO_SAMPLE_UNSIGNED_8BIT;
	if (bits_per_sample <= 16) return IW3_AUDIO_SAMPLE_SIGNED_16BIT;
	if (bits_per_sample <= 24) return IW3_AUDIO_SAMPLE_SIGNED_24BIT;
	if (bits_per_sample <= 32) return IW3_AUDIO_SAMPLE_SIGNED_32BIT;
	return IW3_AUDIO_SAMPLE_SIGNED_64BIT;
}

bool iw3_is_cover_art_picture_type(int32_t id3_type)
{
	return id3_type != 1 && id3_type != 2 && id3_type != 17;
}

static const lf_media_stream* first_media_stream(const lf_media_scan_result* scan, lf_media_stream_kind kind)
{
	const lf_media_stream_list streams = lf_media_scan_streams(scan);
	for (size_t i = 0; i < streams.len; ++i)
	{
		if (streams.p[i].kind == (uint32_t)kind)
		{
			return &streams.p[i];
		}
	}
	return NULL;
}

static dd_string media_pixel_format_of(const lf_video_format* v)
{
	uint8_t name[LF_PICTURE_NAME_MAX] = {0};
	const size_t length = lf_video_format_pixel_format(v, dd_slice_u8_make(name, sizeof name));
	return iw3_intern(dd_string_make(name, length));
}

static iw3_av_stream_type to_av_stream_type(uint32_t kind)
{
	switch ((lf_media_stream_kind)kind)
	{
	case LF_MEDIA_STREAM_KIND_VIDEO: return IW3_AV_STREAM_VIDEO;
	case LF_MEDIA_STREAM_KIND_AUDIO: return IW3_AV_STREAM_AUDIO;
	case LF_MEDIA_STREAM_KIND_SUBTITLE: return IW3_AV_STREAM_SUBTITLE;
	case LF_MEDIA_STREAM_KIND_DATA: return IW3_AV_STREAM_DATA;
	}
	return IW3_AV_STREAM_DATA;
}

static dd_string format_tag_key(const dd_block* block, const lf_media_tag* tag, dd_slice_u8 buf)
{
	const dd_string key = dd_block_string(block, tag->key);
	if (tag->language.len == 0)
	{
		return iw3_text_copy(buf, key);
	}
	const dd_string lang = dd_block_string(block, tag->language);
	const int n = snprintf((char*)buf.p, buf.len, "%.*s (%.*s)", (int)key.len, (const char*)key.p, (int)lang.len,
	                       (const char*)lang.p);
	return dd_string_make(buf.p, n > 0 && (size_t)n < buf.len ? (size_t)n : 0);
}

static void append_metadata_block(iw3_av_media_info* info, iw3_metadata_standard std_kind,
                                  const iw3_metadata_kv_list* src_kv, uint64_t bytes, bool parsed, dd_view_u8 raw_bytes)
{
	iw3_metadata_block* b = (iw3_metadata_block*)iw3_array_push(&info->metadata);
	if (b == NULL)
	{
		return;
	}
	iw3_metadata_block_init(b, std_kind);
	b->bytes = bytes;
	b->parsed = parsed;
	if (src_kv != NULL)
	{
		for (size_t i = 0; i < src_kv->items.count; ++i)
		{
			const iw3_metadata_kv* row = (const iw3_metadata_kv*)iw3_array_at(&src_kv->items, i);
			(void)iw3_metadata_kv_list_add(&b->values, row);
		}
	}
	if (raw_bytes.len > 0)
	{
		const size_t cap = iw3_min_size(raw_bytes.len, IW3_MAX_RAW_XMP_BYTES);
		b->raw = iw3_bytes_make(dd_view_u8_make(raw_bytes.p, cap));
	}
}

static void describe_media_stream(const dd_block* block, const lf_media_stream* s, iw3_av_stream_info* row)
{
	const dd_string codec = dd_block_string(block, s->codec);
	if (codec.len > 0) row->codec = iw3_intern(codec);
	const dd_string codec_tag = dd_block_string(block, s->codec_tag);
	if (codec_tag.len > 0) row->fourcc = iw3_intern(codec_tag);
	const dd_string title = dd_block_string(block, s->title);
	if (title.len > 0) row->title = iw3_intern(title);
	const dd_string language = dd_block_string(block, s->language);
	if (language.len > 0) row->language = iw3_intern(language);
	row->is_commentary = (s->commentary != 0);
	row->is_audio_description = (s->audio_description != 0);

	if (s->kind == LF_MEDIA_STREAM_KIND_VIDEO)
	{
		row->pixel_format = media_pixel_format_of(&s->video);
		row->profile = iw3_intern(dd_block_string(block, s->video.profile));
		row->bit_depth = (int32_t)s->video.bit_depth;
		row->hdr_transfer = iw3_intern(lf_video_format_hdr_transfer(&s->video));
		row->rotation = s->video.rotation;

		const lf_video_format* v = &s->video;
		const bool no_matrix = (v->chroma == LF_CHROMA_FORMAT_RGB || v->chroma == LF_CHROMA_FORMAT_GRAY);
		if (row->color_primaries == 2) row->color_primaries = (int32_t)v->color_primaries;
		if (row->color_transfer == 2) row->color_transfer = (int32_t)v->transfer;
		if (row->color_matrix == 2) row->color_matrix = no_matrix ? 0 : (int32_t)v->matrix;
		if (!row->has_full_range && v->full_range != 0)
		{
			row->has_full_range = true;
			row->full_range = true;
		}
		if (ld_size_is_empty(row->coded_size)) row->coded_size = (ld_size){(int32_t)v->width, (int32_t)v->height};
		if (row->scan == IW3_AV_SCAN_UNKNOWN && v->interlaced != 0) row->scan = IW3_AV_SCAN_INTERLACED;
	}
	else if (s->kind == LF_MEDIA_STREAM_KIND_AUDIO)
	{
		if (s->audio.sample_rate > 0) row->audio_sample_rate = (int32_t)s->audio.sample_rate;
		if (s->audio.channels > 0) row->audio_channels = (int32_t)s->audio.channels;
		row->audio_sample_type = iw3_coded_sample_type(s->audio.bits_per_sample, s->audio.float_samples != 0);
	}
}

void iw3_overlay_media_scan(const lf_media_scan_result* scan, struct iw3_av_media_info* info, dd_view_u64 stream_ids)
{
	if (scan == NULL || scan->success == 0 || info == NULL)
	{
		return;
	}

	const lf_media_stream_list streams = lf_media_scan_streams(scan);
	int32_t ordinal[4] = {0};

	for (size_t i = 0; i < info->streams.count; ++i)
	{
		iw3_av_stream_info* row = (iw3_av_stream_info*)iw3_array_at(&info->streams, i);
		const int32_t kind_index = ordinal[(size_t)row->type]++;
		const uint64_t id = (i < stream_ids.len) ? stream_ids.p[i] : 0;
		const lf_media_stream* match = NULL;

		if (id != 0)
		{
			for (size_t s = 0; s < streams.len; ++s)
			{
				if (streams.p[s].id == id && to_av_stream_type(streams.p[s].kind) == row->type)
				{
					match = &streams.p[s];
					break;
				}
			}
		}

		if (match == NULL)
		{
			int32_t k = 0;
			for (size_t s = 0; s < streams.len; ++s)
			{
				if (to_av_stream_type(streams.p[s].kind) != row->type)
				{
					continue;
				}
				if (k++ == kind_index)
				{
					match = &streams.p[s];
					break;
				}
			}
		}

		if (match != NULL)
		{
			describe_media_stream(&scan->block, match, row);
		}
	}

	const lf_media_stream* v = first_media_stream(scan, LF_MEDIA_STREAM_KIND_VIDEO);
	if (v != NULL)
	{
		const dd_string codec = dd_block_string(&scan->block, v->codec);
		if (codec.len > 0) info->video_codec = iw3_intern(codec);
		const dd_string name = media_pixel_format_of(&v->video);
		if (name.len > 0) info->pixel_format = name;
	}

	const lf_media_stream* a = first_media_stream(scan, LF_MEDIA_STREAM_KIND_AUDIO);
	if (a != NULL)
	{
		const dd_string codec = dd_block_string(&scan->block, a->codec);
		if (codec.len > 0) info->audio_codec = iw3_intern(codec);
		info->audio_sample_type = iw3_coded_sample_type(a->audio.bits_per_sample, a->audio.float_samples != 0);
	}

	size_t write_idx = 0;
	for (size_t i = 0; i < info->metadata.count; ++i)
	{
		iw3_metadata_block* blk = (iw3_metadata_block*)iw3_array_at(&info->metadata, i);
		if (blk->standard == IW3_METADATA_FFMPEG || blk->standard == IW3_METADATA_MEDIA ||
		    blk->standard == IW3_METADATA_XMP || blk->standard == IW3_METADATA_STRUCTURE)
		{
			iw3_metadata_block_free(blk);
		}
		else
		{
			if (write_idx != i)
			{
				iw3_metadata_block* dst = (iw3_metadata_block*)iw3_array_at(&info->metadata, write_idx);
				*dst = *blk;
			}
			++write_idx;
		}
	}
	info->metadata.count = write_idx;

	iw3_metadata_kv_list tags;
	iw3_metadata_kv_list_init(&tags);
	const lf_media_tag_list media_tags = lf_media_scan_tags(scan);
	for (size_t i = 0; i < media_tags.len; ++i)
	{
		char key_buf[IW3_LINE_CAP];
		iw3_metadata_kv row;
		memset(&row, 0, sizeof row);
		row.key = format_tag_key(&scan->block, &media_tags.p[i], dd_slice_of((uint8_t*)key_buf, sizeof key_buf));
		row.value = dd_block_string(&scan->block, media_tags.p[i].value);
		(void)iw3_metadata_kv_list_add(&tags, &row);
	}
	if (tags.items.count > 0)
	{
		append_metadata_block(info, IW3_METADATA_MEDIA, &tags, 0, true, iw3_bytes_empty());
	}
	iw3_metadata_kv_list_free(&tags);

	const dd_view_u8 xmp = dd_block_bytes(&scan->block, scan->xmp);
	if (xmp.len > 0)
	{
		iw3_metadata_kv_list kv;
		iw3_metadata_kv_list_init(&kv);
		bool parsed = false;
		dd_error err;
		memset(&err, 0, sizeof err);
		(void)iw3_metadata_xmp_to_info(xmp, &kv, &parsed, &err);
		append_metadata_block(info, IW3_METADATA_XMP, &kv, xmp.len, parsed, xmp);
		iw3_metadata_kv_list_free(&kv);
	}

	const lf_structure_row_list structure = lf_media_scan_structure(scan);
	if (structure.len != 0)
	{
		iw3_metadata_kv_list kv;
		iw3_metadata_kv_list_init(&kv);
		iw3_to_metadata_kv(&scan->block, structure, &kv);
		append_metadata_block(info, IW3_METADATA_STRUCTURE, &kv, 0, true, iw3_bytes_empty());
		iw3_metadata_kv_list_free(&kv);
	}
}
