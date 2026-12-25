// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: File enumeration, snapshots, metadata extraction, image decoding, and surface helpers
// over libfiles and libdesktop (Files.cpp).

#include "files.h"
#include "files_internal.h"

#include "av_format.h"
#include "av_tracker.h"
#include "media_edit.h"
#include "metadata.h"

#include "lib64/sid.h"
#include "lib64/sid_analysis.h"

#include "libdesktop/draw/color.h"
#include "libdesktop/platform/image.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/resources.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/date.h"
#include "libdesktop/text/number.h"
#include "libdesktop/text/strings.h"

#include "libfiles/decode.h"
#include "libfiles/document.h"
#include "libfiles/exif.h"
#include "libfiles/icc.h"
#include "libfiles/identify.h"
#include "libfiles/media.h"
#include "libfiles/properties.h"
#include "libfiles/raw.h"
#include "libfiles/scan.h"

#include <stdio.h>
#include <string.h>

enum
{
	IW3_MAX_DECODE_PIXELS = 16000 * 16000,
	IW3_MAX_DECODE_BYTES = 512 * 1024 * 1024
};

typedef struct iw3_files_state
{
	uint32_t show_hidden; /* atomic u32 */
} iw3_files_state;

static iw3_files_state g_files_state;

void iw3_set_show_hidden(bool show_hidden)
{
	sys_atomic_store_u32(&g_files_state.show_hidden, show_hidden ? 1u : 0u);
}

bool iw3_show_hidden(void)
{
	return sys_atomic_load_u32(&g_files_state.show_hidden) != 0u;
}

/* ---- Encoded image & load result structs --------------------------------------------------------------------- */

iw3_encoded_image* iw3_encoded_image_make(dd_view_u8 data, ld_size dimensions, iw3_image_format format,
                                          dd_orientation orientation)
{
	size_t total = 0;
	if (!dd_add_size(sizeof(iw3_encoded_image), data.len, &total))
	{
		return NULL;
	}
	iw3_encoded_image* img = (iw3_encoded_image*)iw3_shared_alloc(total, IW3_SHARED_ENCODED_IMAGE, NULL);
	if (img == NULL)
	{
		return NULL;
	}
	img->len = data.len;
	img->dimensions = dimensions;
	img->format = format;
	img->orientation = orientation;
	if (data.len > 0 && data.p != NULL)
	{
		memcpy((uint8_t*)(img + 1), data.p, data.len);
	}
	return img;
}

const iw3_encoded_image* iw3_encoded_image_retain(const iw3_encoded_image* image)
{
	if (image == NULL)
	{
		return NULL;
	}
	LD_CHECK(image->shared.kind == IW3_SHARED_ENCODED_IMAGE);
	return (const iw3_encoded_image*)iw3_shared_retain(&image->shared);
}

void iw3_encoded_image_release(const iw3_encoded_image* image)
{
	if (image == NULL)
	{
		return;
	}
	LD_CHECK(image->shared.kind == IW3_SHARED_ENCODED_IMAGE);
	iw3_shared_release(&image->shared);
}

dd_view_u8 iw3_encoded_image_data(const iw3_encoded_image* image)
{
	if (image == NULL || image->len == 0)
	{
		return iw3_bytes_empty();
	}
	return dd_view_u8_make((const uint8_t*)(image + 1), image->len);
}

void iw3_picture_signal_init(iw3_picture_signal* s)
{
	memset(s, 0, sizeof *s);
	iw3_array_init(&s->profile, sizeof(uint8_t));
}

void iw3_picture_signal_free(iw3_picture_signal* s)
{
	if (s != NULL)
	{
		iw3_array_free(&s->profile);
	}
}

void iw3_gain_map_surface_init(iw3_gain_map_surface* g)
{
	memset(g, 0, sizeof *g);
	g->metadata = lf_gain_map_metadata_default();
}

void iw3_gain_map_surface_free(iw3_gain_map_surface* g)
{
	if (g != NULL && g->pixels != NULL)
	{
		iw3_image_release(g->pixels);
		g->pixels = NULL;
	}
}

void iw3_file_load_result_init(iw3_file_load_result* r)
{
	memset(r, 0, sizeof *r);
	iw3_picture_signal_init(&r->signal);
}

void iw3_file_load_result_free(iw3_file_load_result* r)
{
	if (r != NULL)
	{
		iw3_image_release(r->s);
		iw3_encoded_image_release(r->i);
		r->s = NULL;
		r->i = NULL;
		iw3_picture_signal_free(&r->signal);
	}
}

/* ---- Internal helpers ---------------------------------------------------------------------------------------- */

bool iw3_open_file_reader(dd_string path, sys_file* out)
{
	if (path.len == 0 || out == NULL)
	{
		return false;
	}
	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;
	mode.sequential = true;
	dd_error err;
	memset(&err, 0, sizeof err);
	return sys_file_open(path, mode, out, &err) == DD_OK;
}

bool iw3_exceeds_decode_budget(ld_size dimensions, size_t bytes_per_pixel)
{
	if (dimensions.width <= 0 || dimensions.height <= 0)
	{
		return false;
	}
	if (dimensions.width > IW3_MAX_IMAGE_DIMENSION || dimensions.height > IW3_MAX_IMAGE_DIMENSION)
	{
		return true;
	}
	const uint64_t pixels = (uint64_t)dimensions.width * (uint64_t)dimensions.height;
	if (pixels > (uint64_t)IW3_MAX_DECODE_PIXELS)
	{
		return true;
	}
	return pixels * (uint64_t)bytes_per_pixel > (uint64_t)IW3_MAX_DECODE_BYTES;
}

bool iw3_reject_over_budget_source(iw3_load_diagnostic* diagnostic, ld_size source_dimensions, dd_string format,
                                   int32_t bytes_per_pixel)
{
	if (!iw3_exceeds_decode_budget(source_dimensions, (size_t)bytes_per_pixel))
	{
		return false;
	}
	if (diagnostic != NULL)
	{
		diagnostic->source_dimensions = source_dimensions;
		diagnostic->over_budget = true;
	}
	char msg[IW3_LINE_CAP];
	(void)snprintf(msg, sizeof msg, "%.*s is %d x %d, past the decode budget", (int)format.len, (const char*)format.p,
	               source_dimensions.width, source_dimensions.height);
	iw3_log(iw3_cs("decode"), iw3_cs(msg));
	return true;
}

void iw3_show_profile_as_srgb(dd_view_u8 icc_profile, iw3_image* pixels)
{
	if (icc_profile.len == 0 || pixels == NULL || pixels->pixels.pixels == NULL)
	{
		return;
	}
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	if (lf_icc_maps_to_srgb(icc_profile, &scratch))
	{
		const dd_image_view view = iw3_image_view(pixels);
		dd_error err;
		memset(&err, 0, sizeof err);
		(void)lf_map_icc_to_srgb(&view, icc_profile, &scratch, pixels->pixels, &err);
	}
	dd_arena_free(&scratch);
}

dd_status iw3_scan_memory(dd_view_u8 bytes, const dd_allocator* alloc, const lf_scan_parts** out, bool* allocated,
                          dd_error* error)
{
	dd_view_file vf;
	vf.bytes = bytes;
	const dd_file_reader reader = dd_view_file_reader(&vf);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, alloc, 0);

	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = alloc;

	const dd_status st = lf_scan_pack(&reader, NULL, &scratch, &pack, out, error);
	if (allocated != NULL)
	{
		*allocated = pack.allocated;
	}
	dd_arena_free(&scratch);
	return st;
}

bool iw3_path_exists(dd_string path)
{
	if (path.len == 0)
	{
		return false;
	}
	sys_path_state ps;
	memset(&ps, 0, sizeof ps);
	dd_error err;
	memset(&err, 0, sizeof err);
	return sys_path_state_get(path, &ps, &err) == DD_OK && ps.presence == SYS_PRESENCE_FOUND;
}

/* ---- Classification ------------------------------------------------------------------------------------------ */

static bool ext_in_list(dd_string ext, const char* const* list, size_t count)
{
	for (size_t i = 0; i < count; ++i)
	{
		if (iw3_text_ieq(ext, iw3_cs(list[i])))
		{
			return true;
		}
	}
	return false;
}

bool iw3_is_raw_extension(dd_string extension)
{
	static const char* const raw_exts[] = {".dng", ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".sr2",
	                                       ".srf", ".orf", ".ori", ".rw2", ".raf", ".pef", ".srw", ".3fr",
	                                       ".fff", ".iiq", ".mrw", ".dcr", ".erf", ".mos", ".mdc"};
	return ext_in_list(extension, raw_exts, sizeof raw_exts / sizeof raw_exts[0]);
}

static bool is_modern_image_ext(dd_string ext)
{
	static const char* const modern_exts[] = {".jxl", ".avif", ".heic", ".heif", ".hif"};
	return ext_in_list(ext, modern_exts, sizeof modern_exts / sizeof modern_exts[0]);
}

static bool is_core_image_ext(dd_string ext)
{
	static const char* const core_exts[] = {".jpg",  ".jpeg", ".png", ".bmp", ".gif", ".tif",
	                                        ".tiff", ".webp", ".psd", ".ico", ".dib", ".rle"};
	return ext_in_list(ext, core_exts, sizeof core_exts / sizeof core_exts[0]);
}

bool iw3_is_supported_image(dd_string path)
{
	const dd_string ext = sys_path_extension(path);
	return is_core_image_ext(ext) || is_modern_image_ext(ext) || iw3_is_raw_extension(ext);
}

bool iw3_is_editable_image(dd_string path)
{
	if (!iw3_is_supported_image(path))
	{
		return false;
	}
	sys_file_info info;
	memset(&info, 0, sizeof info);
	dd_error err;
	memset(&err, 0, sizeof err);
	if (sys_path_info(path, &info, &err) != DD_OK)
	{
		return false;
	}
	return info.kind == SYS_KIND_FILE && (info.attributes & SYS_ATTR_READ_ONLY) == 0;
}

iw3_item_kind iw3_classify(dd_string path, bool directory)
{
	if (directory)
	{
		return IW3_ITEM_FOLDER;
	}
	const dd_string ext = sys_path_extension(path);
	if (is_core_image_ext(ext) || is_modern_image_ext(ext) || iw3_is_raw_extension(ext))
	{
		return IW3_ITEM_IMAGE;
	}
	static const char* const doc_exts[] = {".doc", ".docx", ".pdf", ".ppt",  ".pptx",
	                                       ".rtf", ".txt",  ".xls", ".xlsx", ".csv"};
	static const char* const vid_exts[] = {".avi",  ".m4v", ".mkv",  ".mov", ".mp4", ".mpeg", ".mpg", ".wmv",
	                                       ".webm", ".mts", ".m2ts", ".asf", ".3gp", ".3g2",  ".ts",  ".flv"};
	static const char* const aud_exts[] = {".aac", ".flac", ".m4a",  ".mp3", ".ogg",
	                                       ".wav", ".wma",  ".opus", ".aif", ".aiff"};
	if (ext_in_list(ext, doc_exts, sizeof doc_exts / sizeof doc_exts[0])) return IW3_ITEM_DOCUMENT;
	if (ext_in_list(ext, vid_exts, sizeof vid_exts / sizeof vid_exts[0])) return IW3_ITEM_VIDEO;
	if (ext_in_list(ext, aud_exts, sizeof aud_exts / sizeof aud_exts[0])) return IW3_ITEM_AUDIO;
	if (iw3_text_ieq(ext, iw3_cs(".sid")) || iw3_is_tracker_extension(ext)) return IW3_ITEM_AUDIO;
	return IW3_ITEM_OTHER;
}

int32_t iw3_group_rank(iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_FOLDER: return 0;
	case IW3_ITEM_IMAGE: return 1;
	case IW3_ITEM_VIDEO: return 2;
	case IW3_ITEM_AUDIO: return 3;
	case IW3_ITEM_DOCUMENT: return 4;
	case IW3_ITEM_OTHER: return 5;
	}
	return 5;
}

dd_string iw3_group_name(iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_FOLDER: return iw3_cs("folders");
	case IW3_ITEM_IMAGE: return iw3_cs("photos");
	case IW3_ITEM_VIDEO: return iw3_cs("videos");
	case IW3_ITEM_AUDIO: return iw3_cs("audio");
	case IW3_ITEM_DOCUMENT: return iw3_cs("documents");
	case IW3_ITEM_OTHER: return iw3_cs("other");
	}
	return iw3_cs("other");
}

/* ---- Snapshots, attributes, SHA-256, CRC32C ------------------------------------------------------------------ */

iw3_file_attributes iw3_read_attributes(dd_string path)
{
	iw3_file_attributes a;
	memset(&a, 0, sizeof a);
	sys_path_state ps;
	memset(&ps, 0, sizeof ps);
	dd_error err;
	memset(&err, 0, sizeof err);
	if (sys_path_state_get(path, &ps, &err) != DD_OK || ps.presence != SYS_PRESENCE_FOUND)
	{
		return a;
	}
	a.known = true;
	a.hidden = (ps.flags & SYS_STATE_HIDDEN) != 0;
	a.directory = (ps.flags & SYS_STATE_DIRECTORY) != 0;
	a.reparse = (ps.flags & SYS_STATE_LINK) != 0;
	return a;
}

bool iw3_snapshot_file(dd_string path, iw3_file_snapshot* out)
{
	if (out == NULL || path.len == 0)
	{
		return false;
	}
	memset(out, 0, sizeof *out);

	sys_path_state ps;
	memset(&ps, 0, sizeof ps);
	dd_error err;
	memset(&err, 0, sizeof err);
	if (sys_path_state_get(path, &ps, &err) != DD_OK)
	{
		return false;
	}
	if (ps.presence == SYS_PRESENCE_NOT_FOUND)
	{
		return true; /* exists = false */
	}
	if (ps.presence != SYS_PRESENCE_FOUND || (ps.flags & SYS_STATE_IDENTITY) == 0)
	{
		return false;
	}

	out->exists = true;
	out->directory = (ps.flags & SYS_STATE_DIRECTORY) != 0;
	out->read_only = (ps.flags & SYS_STATE_READ_ONLY) != 0;
	out->reparse = (ps.flags & SYS_STATE_LINK) != 0;
	out->volume = ps.volume;
	out->identity = ps.index;
	out->size = ps.size;
	out->modified = (uint64_t)ps.modified;
	out->created = (uint64_t)ps.created;
	return true;
}

bool iw3_matches_snapshot(dd_string path, const iw3_file_snapshot* snapshot)
{
	if (snapshot == NULL)
	{
		return false;
	}
	iw3_file_snapshot current;
	if (!iw3_snapshot_file(path, &current))
	{
		return false;
	}
	return iw3_file_snapshot_eq(&current, snapshot);
}

/* FIPS 180-4 SHA-256 for iw3_file_digest. */
typedef struct sha256_ctx
{
	uint32_t state[8];
	uint64_t total;
	uint8_t buf[64];
	size_t buf_len;
} sha256_ctx;

static uint32_t rotr32(uint32_t x, uint32_t n)
{
	return (x >> n) | (x << (32u - n));
}

static void sha256_transform(sha256_ctx* ctx, const uint8_t block[64])
{
	static const uint32_t k[64] = {0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
	                               0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
	                               0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
	                               0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	                               0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
	                               0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
	                               0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
	                               0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	                               0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
	                               0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
	                               0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
	uint32_t w[64];
	for (size_t i = 0; i < 16; ++i)
	{
		w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) | ((uint32_t)block[i * 4 + 2] << 8) |
		       (uint32_t)block[i * 4 + 3];
	}
	for (size_t i = 16; i < 64; ++i)
	{
		const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
	uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
	for (size_t i = 0; i < 64; ++i)
	{
		const uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
		const uint32_t ch = (e & f) ^ ((~e) & g);
		const uint32_t t1 = h + s1 + ch + k[i] + w[i];
		const uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
		const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		const uint32_t t2 = s0 + maj;
		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	ctx->state[0] += a;
	ctx->state[1] += b;
	ctx->state[2] += c;
	ctx->state[3] += d;
	ctx->state[4] += e;
	ctx->state[5] += f;
	ctx->state[6] += g;
	ctx->state[7] += h;
}

static void sha256_init(sha256_ctx* ctx)
{
	ctx->state[0] = 0x6a09e667u;
	ctx->state[1] = 0xbb67ae85u;
	ctx->state[2] = 0x3c6ef372u;
	ctx->state[3] = 0xa54ff53au;
	ctx->state[4] = 0x510e527fu;
	ctx->state[5] = 0x9b05688cu;
	ctx->state[6] = 0x1f83d9abu;
	ctx->state[7] = 0x5be0cd19u;
	ctx->total = 0;
	ctx->buf_len = 0;
}

static void sha256_update(sha256_ctx* ctx, dd_view_u8 data)
{
	ctx->total += data.len;
	size_t off = 0;
	if (ctx->buf_len > 0)
	{
		const size_t take = iw3_min_size(64u - ctx->buf_len, data.len);
		memcpy(ctx->buf + ctx->buf_len, data.p, take);
		ctx->buf_len += take;
		off += take;
		if (ctx->buf_len == 64u)
		{
			sha256_transform(ctx, ctx->buf);
			ctx->buf_len = 0;
		}
	}
	while (off + 64u <= data.len)
	{
		sha256_transform(ctx, data.p + off);
		off += 64u;
	}
	if (off < data.len)
	{
		ctx->buf_len = data.len - off;
		memcpy(ctx->buf, data.p + off, ctx->buf_len);
	}
}

static void sha256_final(sha256_ctx* ctx, uint8_t out[32])
{
	const uint64_t bits = ctx->total * 8u;
	const uint8_t one = 0x80u;
	sha256_update(ctx, dd_view_u8_make(&one, 1));
	const uint8_t zero = 0x00u;
	while (ctx->buf_len != 56u)
	{
		sha256_update(ctx, dd_view_u8_make(&zero, 1));
	}
	uint8_t len_be[8];
	for (size_t i = 0; i < 8; ++i)
	{
		len_be[i] = (uint8_t)(bits >> ((7u - i) * 8u));
	}
	sha256_update(ctx, dd_view_u8_make(len_be, 8));
	for (size_t i = 0; i < 8; ++i)
	{
		out[i * 4] = (uint8_t)(ctx->state[i] >> 24);
		out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
		out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
		out[i * 4 + 3] = (uint8_t)ctx->state[i];
	}
}

bool iw3_file_digest(dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen, uint8_t out_sha256[32])
{
	sys_file f;
	memset(&f, 0, sizeof f);
	if (!iw3_open_file_reader(path, &f))
	{
		return false;
	}

	sha256_ctx ctx;
	sha256_init(&ctx);

	uint8_t buf[8192];
	uint64_t offset = 0;
	bool ok = true;
	for (;;)
	{
		if (cancel != NULL && iw3_cancelled(cancel, cancel_gen))
		{
			ok = false;
			break;
		}
		size_t got = 0;
		dd_error err;
		memset(&err, 0, sizeof err);
		if (sys_file_read_at(&f, offset, dd_slice_of(buf, sizeof buf), &got, &err) != DD_OK)
		{
			ok = false;
			break;
		}
		if (got == 0)
		{
			break;
		}
		sha256_update(&ctx, dd_view_u8_make(buf, got));
		offset += got;
	}
	sys_file_close(&f);
	if (ok)
	{
		sha256_final(&ctx, out_sha256);
	}
	return ok;
}

uint32_t iw3_file_crc32c(dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen)
{
	sys_file f;
	memset(&f, 0, sizeof f);
	if (!iw3_open_file_reader(path, &f))
	{
		return 0;
	}

	uint8_t buf[8192];
	uint64_t offset = 0;
	uint32_t crc = 0;
	for (;;)
	{
		if (cancel != NULL && iw3_cancelled(cancel, cancel_gen))
		{
			sys_file_close(&f);
			return 0;
		}
		size_t got = 0;
		dd_error err;
		memset(&err, 0, sizeof err);
		if (sys_file_read_at(&f, offset, dd_slice_of(buf, sizeof buf), &got, &err) != DD_OK)
		{
			sys_file_close(&f);
			return 0;
		}
		if (got == 0)
		{
			break;
		}
		crc = txt_number_crc32c_update(crc, dd_view_u8_make(buf, got));
		offset += got;
	}
	sys_file_close(&f);
	return crc;
}

/* ---- Folder scanning & sorting ------------------------------------------------------------------------------- */

typedef struct sort_ctx
{
	iw3_sort_field field;
	bool ascending;
} sort_ctx;

static int32_t compare_folder_items(void* ctx_ptr, const void* a_ptr, const void* b_ptr)
{
	const sort_ctx* ctx = (const sort_ctx*)ctx_ptr;
	const iw3_folder_item* left = (const iw3_folder_item*)a_ptr;
	const iw3_folder_item* right = (const iw3_folder_item*)b_ptr;

	const int32_t lg = iw3_group_rank(left->kind);
	const int32_t rg = iw3_group_rank(right->kind);
	if (lg != rg)
	{
		return lg < rg ? -1 : 1;
	}

	int32_t cmp = 0;
	switch (ctx->field)
	{
	case IW3_SORT_MODIFIED:
		if (left->has_modified != right->has_modified)
		{
			cmp = left->has_modified ? -1 : 1;
		}
		else if (left->has_modified && left->modified != right->modified)
		{
			cmp = left->modified < right->modified ? -1 : 1;
		}
		break;
	case IW3_SORT_TYPE:
		if (left->kind != IW3_ITEM_FOLDER)
		{
			const dd_string le = sys_path_extension(left->path);
			const dd_string re = sys_path_extension(right->path);
			cmp = txt_icmp(le, re);
		}
		break;
	case IW3_SORT_SIZE:
		if (left->has_size != right->has_size)
		{
			cmp = left->has_size ? -1 : 1;
		}
		else if (left->has_size && left->size != right->size)
		{
			cmp = left->size < right->size ? -1 : 1;
		}
		break;
	case IW3_SORT_DIMENSIONS:
		if (left->width != right->width)
		{
			cmp = left->width < right->width ? -1 : 1;
		}
		else if (left->height != right->height)
		{
			cmp = left->height < right->height ? -1 : 1;
		}
		break;
	case IW3_SORT_DURATION:
		if (left->has_duration != right->has_duration)
		{
			return left->has_duration ? -1 : 1;
		}
		if (left->has_duration && left->duration != right->duration)
		{
			cmp = left->duration < right->duration ? -1 : 1;
		}
		break;
	case IW3_SORT_NAME: break;
	}

	if (cmp == 0)
	{
		const dd_string ln = sys_path_file_name(left->path);
		const dd_string rn = sys_path_file_name(right->path);
		cmp = txt_natural_cmp(ln, rn);
	}
	if (cmp == 0)
	{
		return 0;
	}
	return ctx->ascending ? cmp : -cmp;
}

dd_status iw3_sort_items(iw3_array* items, iw3_sort_field field, bool ascending)
{
	if (items == NULL || items->count < 2)
	{
		return DD_OK;
	}
	sort_ctx ctx = {field, ascending};
	return iw3_array_sort(items, compare_folder_items, &ctx);
}

dd_status iw3_scan_folder_items(dd_string folder, const iw3_cancel* cancel, uint32_t cancel_gen,
                                iw3_scan_progress_fn* progress, void* progress_ctx, iw3_array* out, dd_error* error)
{
	LD_CHECK(out != NULL);
	iw3_array_clear(out);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);

	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();

	const dd_block* listing = NULL;
	const bool include_hidden = iw3_show_hidden();
	const dd_status st = sys_listing_list(folder, include_hidden, &scratch, &pack, &listing, error);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		return st;
	}

	size_t count = 0;
	const sys_entry* entries = sys_listing_entries(listing, &count);
	size_t images = 0;

	for (size_t i = 0; i < count; ++i)
	{
		if (cancel != NULL && iw3_cancelled(cancel, cancel_gen))
		{
			iw3_array_clear(out);
			if (pack.allocated && listing != NULL)
			{
				dd_block_free(listing, pack.alloc);
			}
			return DD_CANCELLED;
		}

		const sys_entry* e = &entries[i];
		const bool is_dir = (e->flags & SYS_STATE_DIRECTORY) != 0;
		const bool is_link = (e->flags & SYS_STATE_LINK) != 0;
		if (is_dir && is_link)
		{
			continue;
		}

		const dd_string name = sys_listing_name(listing, e);
		char path_buf[IW3_PATH_CAP];
		const dd_string full = iw3_path_combine(folder, name, dd_slice_of((uint8_t*)path_buf, sizeof path_buf));

		iw3_folder_item item;
		memset(&item, 0, sizeof item);
		item.path = iw3_intern(full);
		item.kind = iw3_classify(full, is_dir);
		if (item.kind == IW3_ITEM_IMAGE)
		{
			++images;
		}
		if (!is_dir)
		{
			item.has_size = true;
			item.size = e->size;
		}
		if (e->modified != SYS_TIME_UNSET)
		{
			item.has_modified = true;
			item.modified = e->modified;
		}

		if (item.kind == IW3_ITEM_VIDEO || item.kind == IW3_ITEM_AUDIO)
		{
			if (progress != NULL)
			{
				progress(progress_ctx, i + 1, images);
			}
			if (cancel != NULL && iw3_cancelled(cancel, cancel_gen))
			{
				iw3_array_clear(out);
				if (pack.allocated && listing != NULL)
				{
					dd_block_free(listing, pack.alloc);
				}
				return DD_CANCELLED;
			}
			iw3_media_info info;
			iw3_media_probe(full, cancel, cancel_gen, &info);
			item.width = info.width;
			item.height = info.height;
			item.duration = info.duration;
			item.has_duration = info.has_duration;
			iw3_media_info_free(&info);
		}

		(void)iw3_array_append(out, dd_view_u8_make((const uint8_t*)&item, sizeof item));
		if (progress != NULL && ((i + 1) % 32u) == 0)
		{
			progress(progress_ctx, i + 1, images);
		}
	}

	if (progress != NULL)
	{
		progress(progress_ctx, count, images);
	}
	if (pack.allocated && listing != NULL)
	{
		dd_block_free(listing, pack.alloc);
	}

	(void)iw3_sort_items(out, IW3_SORT_NAME, true);
	return DD_OK;
}

static int32_t compare_interned_paths(void* ctx, const void* a_ptr, const void* b_ptr)
{
	(void)ctx;
	const dd_string* a = (const dd_string*)a_ptr;
	const dd_string* b = (const dd_string*)b_ptr;
	return txt_natural_cmp(sys_path_file_name(*a), sys_path_file_name(*b));
}

dd_status iw3_scan_folder(dd_string folder, const iw3_cancel* cancel, uint32_t cancel_gen,
                          iw3_scan_progress_fn* progress, void* progress_ctx, iw3_array* out)
{
	LD_CHECK(out != NULL);
	iw3_array_clear(out);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();

	const dd_block* listing = NULL;
	dd_error err;
	memset(&err, 0, sizeof err);
	const dd_status st = sys_listing_list(folder, iw3_show_hidden(), &scratch, &pack, &listing, &err);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		return st;
	}

	size_t count = 0;
	const sys_entry* entries = sys_listing_entries(listing, &count);
	for (size_t i = 0; i < count; ++i)
	{
		if (cancel != NULL && iw3_cancelled(cancel, cancel_gen))
		{
			iw3_array_clear(out);
			if (pack.allocated && listing != NULL)
			{
				dd_block_free(listing, pack.alloc);
			}
			return DD_CANCELLED;
		}
		const sys_entry* e = &entries[i];
		if ((e->flags & SYS_STATE_DIRECTORY) != 0)
		{
			continue;
		}
		const dd_string name = sys_listing_name(listing, e);
		char path_buf[IW3_PATH_CAP];
		const dd_string full = iw3_path_combine(folder, name, dd_slice_of((uint8_t*)path_buf, sizeof path_buf));
		if (iw3_is_supported_image(full))
		{
			const dd_string interned = iw3_intern(full);
			(void)iw3_array_append(out, dd_view_u8_make((const uint8_t*)&interned, sizeof interned));
		}
		if (progress != NULL && ((i + 1) % 32u) == 0)
		{
			progress(progress_ctx, i + 1, out->count);
		}
	}
	if (progress != NULL)
	{
		progress(progress_ctx, count, out->count);
	}
	if (pack.allocated && listing != NULL)
	{
		dd_block_free(listing, pack.alloc);
	}

	(void)iw3_array_sort(out, compare_interned_paths, NULL);
	return DD_OK;
}

/* ---- Metadata reading ---------------------------------------------------------------------------------------- */

static dd_string format_exif_date_interned(const lf_date* d)
{
	if (!lf_date_valid(d))
	{
		return dd_string_make(NULL, 0);
	}
	char buf[32];
	int n = 0;
	if (d->has_time != 0)
	{
		n = snprintf(buf, sizeof buf, "%04d:%02d:%02d %02d:%02d:%02d", d->year, d->month, d->day, d->hour, d->minute,
		             d->second);
	}
	else if (d->day != 0)
	{
		n = snprintf(buf, sizeof buf, "%04d:%02d:%02d", d->year, d->month, d->day);
	}
	else if (d->month != 0)
	{
		n = snprintf(buf, sizeof buf, "%04d:%02d", d->year, d->month);
	}
	else
	{
		n = snprintf(buf, sizeof buf, "%04d", d->year);
	}
	if (n <= 0)
	{
		return dd_string_make(NULL, 0);
	}
	return iw3_intern(dd_string_make((const uint8_t*)buf, (size_t)n));
}

static int64_t taken_seconds_of(const lf_date* d)
{
	if (!lf_date_valid(d))
	{
		return 0;
	}
	const txt_day day = {d->year, d->month > 0 ? d->month : 1, d->day > 0 ? d->day : 1, d->hour, d->minute, d->second};
	const txt_date td = txt_date_from_day(day);
	if (td.intervals < TXT_DATE_OFFSET_1970)
	{
		return 0;
	}
	return (int64_t)((td.intervals - TXT_DATE_OFFSET_1970) / TXT_DATE_INTERVALS_PER_SECOND);
}

static void add_properties_to_metadata(iw3_item_metadata* result, const dd_block* block, const lf_properties_data* p)
{
	const dd_string make = dd_block_string(block, p->camera_make);
	const dd_string model = dd_block_string(block, p->camera_model);
	result->camera_manufacturer = iw3_intern(make);
	result->camera_model = iw3_intern(model);
	if (make.len != 0 && model.len != 0)
	{
		char cam[IW3_LINE_CAP];
		(void)snprintf(cam, sizeof cam, "%.*s %.*s", (int)make.len, (const char*)make.p, (int)model.len,
		               (const char*)model.p);
		result->camera = iw3_intern(iw3_cs(cam));
	}
	else
	{
		result->camera = make.len != 0 ? result->camera_manufacturer : result->camera_model;
	}

	result->date_taken = format_exif_date_interned(&p->created);
	result->taken = taken_seconds_of(&p->created);

	if (p->exposure_time > 0.0)
	{
		char buf[64];
		result->exposure_time = (float)p->exposure_time;
		result->exposure_text = iw3_intern(
			iw3_format_exposure(p->exposure_time, dd_slice_of((uint8_t*)buf, sizeof buf)));
	}
	if (p->f_number > 0.0)
	{
		char buf[64];
		result->f_number = (float)p->f_number;
		result->aperture_text = iw3_intern(iw3_format_f_num(p->f_number, dd_slice_of((uint8_t*)buf, sizeof buf)));
	}
	if (p->iso_speed > 0)
	{
		char buf[64];
		result->iso_speed = (uint16_t)p->iso_speed;
		result->iso_text = iw3_intern(iw3_format_iso(p->iso_speed, dd_slice_of((uint8_t*)buf, sizeof buf)));
	}
	if (p->focal_length > 0.0)
	{
		char buf[64];
		result->focal_length = (float)p->focal_length;
		result->focal_length_text = iw3_intern(
			iw3_format_focal_length(p->focal_length, 0, dd_slice_of((uint8_t*)buf, sizeof buf)));
	}
	if (p->focal_length_35mm > 0)
	{
		char buf[64];
		result->focal_length_35mm_equivalent = (uint16_t)p->focal_length_35mm;
		(void)snprintf(buf, sizeof buf, "%d mm", p->focal_length_35mm);
		result->focal_length_35mm_text = iw3_intern(iw3_cs(buf));
	}
	if (p->has_orientation != 0)
	{
		result->orientation = (dd_orientation)p->orientation;
	}

	result->title = iw3_intern(dd_block_string(block, p->title));
	if (p->has_rating != 0)
	{
		result->has_rating = true;
		result->rating = (int16_t)p->rating;
	}
	result->label = iw3_intern(dd_block_string(block, p->label));
	result->lens = iw3_intern(dd_block_string(block, p->lens));
	if (p->has_location != 0)
	{
		result->coordinate = iw3_gps_make(p->location.latitude, p->location.longitude);
	}
	result->location_city = iw3_intern(dd_block_string(block, p->city));
	result->location_state = iw3_intern(dd_block_string(block, p->state));
	result->location_country = iw3_intern(dd_block_string(block, p->country));

	{
		char place[IW3_LINE_CAP];
		place[0] = 0;
		const dd_slice_u8 ps = dd_slice_of((uint8_t*)place, sizeof place);
		const dd_string parts[3] = {result->location_city, result->location_state, result->location_country};
		for (size_t i = 0; i < 3; ++i)
		{
			if (parts[i].len != 0)
			{
				if (place[0] != 0)
				{
					iw3_text_append(ps, iw3_cs(", "));
				}
				iw3_text_append(ps, parts[i]);
			}
		}
		result->location_place = iw3_intern(iw3_cs(place));
	}

	char list_buf[IW3_MESSAGE_CAP];
	const dd_slice_u8 list_text = dd_slice_of(list_buf, sizeof list_buf);
	{
		list_buf[0] = 0;
		const lf_ref_list kws = lf_block_ref_list(block, p->keywords);
		for (size_t i = 0; i < kws.len; ++i)
		{
			const dd_string k = dd_block_string(block, kws.p[i]);
			if (k.len != 0)
			{
				if (list_buf[0] != 0)
				{
					iw3_text_append(list_text, iw3_cs(" "));
				}
				iw3_text_append(list_text, k);
			}
		}
		result->keywords = iw3_intern(iw3_cs(list_buf));
	}

	{
		list_buf[0] = 0;
		const lf_ref_list ppl = lf_block_ref_list(block, p->people);
		for (size_t i = 0; i < ppl.len; ++i)
		{
			const dd_string person = dd_block_string(block, ppl.p[i]);
			if (person.len != 0)
			{
				if (list_buf[0] != 0)
				{
					iw3_text_append(list_text, iw3_cs("; "));
				}
				iw3_text_append(list_text, person);
			}
		}
		result->people = iw3_intern(iw3_cs(list_buf));
	}

	result->description = iw3_intern(dd_block_string(block, p->description));
	result->synopsis = iw3_intern(dd_block_string(block, p->synopsis));
	{
		const lf_media_text_list comments = lf_block_media_texts(block, p->comments);
		if (comments.len != 0)
		{
			result->comment = iw3_intern(dd_block_string(block, comments.p[0].text));
		}
	}
	result->artist = iw3_intern(dd_block_string(block, p->artist));
	result->album_artist = iw3_intern(dd_block_string(block, p->album_artist));
	result->album = iw3_intern(dd_block_string(block, p->album));
	result->genre = iw3_intern(dd_block_string(block, p->genre));
	result->composer = iw3_intern(dd_block_string(block, p->composer));
	result->performer = iw3_intern(dd_block_string(block, p->performer));
	result->publisher = iw3_intern(dd_block_string(block, p->publisher));
	result->encoder = iw3_intern(dd_block_string(block, p->encoder));
	result->show = iw3_intern(dd_block_string(block, p->show));
	result->season = (uint16_t)p->season;
	result->episode = iw3_number_pair(p->episode, p->episode_count);
	result->track = iw3_number_pair(p->track, p->track_count);
	result->disk = iw3_number_pair(p->disc, p->disc_count);
	result->year = (uint16_t)p->year;
	result->copyright_notice = iw3_intern(dd_block_string(block, p->copyright));

	{
		char cr_buf[IW3_LINE_CAP];
		cr_buf[0] = 0;
		const dd_slice_u8 cs = dd_slice_of((uint8_t*)cr_buf, sizeof cr_buf);
		const lf_ref_list creators = lf_block_ref_list(block, p->creators);
		for (size_t i = 0; i < creators.len; ++i)
		{
			const dd_string c = dd_block_string(block, creators.p[i]);
			if (c.len != 0)
			{
				if (cr_buf[0] != 0)
				{
					iw3_text_append(cs, iw3_cs("; "));
				}
				iw3_text_append(cs, c);
			}
		}
		result->copyright_creator = iw3_intern(iw3_cs(cr_buf));
	}

	result->copyright_credit = iw3_intern(dd_block_string(block, p->credit));
	result->copyright_source = iw3_intern(dd_block_string(block, p->source));
	result->copyright_url = iw3_intern(dd_block_string(block, p->copyright_url));
}

static void write_windows_text(iw3_item_metadata* result, const dd_block* block, const lf_exif_data* exif)
{
	result->windows_title = iw3_intern(dd_block_string(block, exif->title));
	const dd_ref comment_ref = exif->windows_comment.len == 0 ? exif->comment : exif->windows_comment;
	result->windows_comment = iw3_intern(dd_block_string(block, comment_ref));
	const dd_ref subject_ref = exif->windows_subject.len == 0 ? exif->description : exif->windows_subject;
	result->windows_subject = iw3_intern(dd_block_string(block, subject_ref));
}

static void apply_scanned_image_metadata(const lf_scan_parts* scan, iw3_item_metadata* result, dd_arena* scratch)
{
	const lf_scan_record* r = &scan->record;
	const dd_orientation ori = lf_scan_has(r, LF_SCAN_CONTAINER_TRANSFORM) ? DD_ORIENTATION_TOP_LEFT
	                                                                       : (dd_orientation)r->orientation;
	const bool swapped = dd_orientation_swaps_axes(ori);
	result->width = swapped ? r->height : r->width;
	result->height = swapped ? r->width : r->height;
	if (lf_scan_has(r, LF_SCAN_HAS_ORIENTATION))
	{
		result->orientation = (dd_orientation)r->orientation;
	}
	if (lf_scan_has(r, LF_SCAN_HDR))
	{
		result->hdr = r->colour_transfer == 18u ? IW3_HDR_HLG : IW3_HDR_PQ;
	}
	if (lf_scan_has(r, LF_SCAN_GAIN_MAP))
	{
		result->picture_flags |= IW3_PICTURE_GAIN_MAP;
	}
	if (lf_scan_has(r, LF_SCAN_ANIMATED))
	{
		result->picture_flags |= IW3_PICTURE_ANIMATED;
	}
	result->bit_depth = (uint8_t)r->picture.bit_depth;
	result->pixel_format = iw3_intern(lf_short_text_string(&r->pixel_format));
	if (r->colour_transfer == 16u)
	{
		result->hdr_transfer = iw3_intern(iw3_cs("PQ"));
	}
	else if (r->colour_transfer == 18u)
	{
		result->hdr_transfer = iw3_intern(iw3_cs("HLG"));
	}

	const dd_view_u8 icc = lf_scan_parts_bytes(scan, LF_PART_ICC);
	if (icc.len == 0)
	{
		return;
	}

	dd_pack sum_pack;
	memset(&sum_pack, 0, sizeof sum_pack);
	sum_pack.alloc = iw3_alloc();
	const lf_icc_summary* summary = NULL;
	dd_error err;
	memset(&err, 0, sizeof err);
	if (lf_summarize_icc(icc, scratch, &sum_pack, &summary, &err) == DD_OK && summary != NULL)
	{
		const dd_string name = dd_block_string(&summary->block, summary->name);
		if (name.len != 0)
		{
			result->color_profile = iw3_intern(name);
		}
		else
		{
			const dd_string primaries = dd_block_string(&summary->block, summary->primaries);
			if (!dd_string_eq(primaries, iw3_cs("custom")))
			{
				result->color_profile = iw3_intern(primaries);
			}
		}
		if (sum_pack.allocated)
		{
			dd_block_free(&summary->block, sum_pack.alloc);
		}
	}

	if (lf_scan_has(r, LF_SCAN_HDR))
	{
		result->color_mapping = iw3_intern(iw3_cs("HDR"));
		return;
	}
	lf_srgb_mapping mapping = LF_SRGB_MAPPING_UNMAPPED;
	if (lf_icc_srgb_mapping(icc, scratch, &mapping) == DD_OK)
	{
		switch (mapping)
		{
		case LF_SRGB_MAPPING_MAPPED: result->color_mapping = iw3_intern(iw3_cs("mapped to sRGB")); break;
		case LF_SRGB_MAPPING_SRGB: result->color_mapping = iw3_intern(iw3_cs("sRGB")); break;
		case LF_SRGB_MAPPING_UNMAPPED: result->color_mapping = iw3_intern(iw3_cs("unmapped")); break;
		}
	}
}

iw3_item_metadata iw3_read_metadata(dd_string path)
{
	iw3_item_metadata result = iw3_item_metadata_empty();
	if (path.len == 0)
	{
		return result;
	}

	sys_file_info info;
	memset(&info, 0, sizeof info);
	dd_error err;
	memset(&err, 0, sizeof err);
	if (sys_path_info(path, &info, &err) == DD_OK)
	{
		result.size = info.size;
		result.has_size = true;
		if (info.modified != SYS_TIME_UNSET)
		{
			result.modified = info.modified;
			result.has_modified = true;
		}
	}

	const iw3_item_kind kind = iw3_classify(path, false);

	if (kind == IW3_ITEM_VIDEO || kind == IW3_ITEM_AUDIO)
	{
		iw3_media_info av;
		iw3_media_probe(path, NULL, 0, &av);
		result.duration = av.duration;
		result.has_duration = av.has_duration;
		result.video_width = (uint32_t)av.width;
		result.video_height = (uint32_t)av.height;
		result.frame_rate = (float)av.frame_rate;
		result.codec = av.codec;
		result.media_error = iw3_intern(iw3_cs(av.error));
		result.has_video = av.has_video;
		result.has_audio = av.has_audio;
		const bool ok = av.error[0] == 0;
		iw3_media_info_free(&av);
		if (ok)
		{
			sys_file f;
			memset(&f, 0, sizeof f);
			if (iw3_open_file_reader(path, &f))
			{
				const dd_file_reader reader = sys_file_reader(&f);
				dd_arena scratch;
				dd_arena_init_growable(&scratch, iw3_alloc(), 0);
				dd_pack prop_pack;
				memset(&prop_pack, 0, sizeof prop_pack);
				prop_pack.alloc = iw3_alloc();
				const lf_properties_result* props = NULL;
				if (lf_read_properties(&reader, NULL, &scratch, &prop_pack, &props, &err) == DD_OK && props != NULL)
				{
					add_properties_to_metadata(&result, &props->block, &props->values);
				}
				if (prop_pack.allocated && props != NULL)
				{
					dd_block_free(&props->block, prop_pack.alloc);
				}

				dd_pack med_pack;
				memset(&med_pack, 0, sizeof med_pack);
				med_pack.alloc = iw3_alloc();
				const lf_media_scan_result* media = NULL;
				if (lf_scan_media(&reader, NULL, &scratch, &med_pack, &media, &err) == DD_OK && media != NULL &&
				    media->success != 0)
				{
					if (media->bit_rate > 0)
					{
						result.bitrate = (int64_t)media->bit_rate;
					}
					const lf_media_stream_list streams = lf_media_scan_streams(media);
					for (size_t i = 0; i < streams.len; ++i)
					{
						const lf_media_stream* s = &streams.p[i];
						if (s->kind == (uint32_t)LF_MEDIA_STREAM_KIND_VIDEO && result.video_codec.len == 0)
						{
							result.video_codec = iw3_intern(dd_block_string(&media->block, s->codec));
							uint8_t fmt_buf[LF_PICTURE_NAME_MAX];
							const size_t flen = lf_video_format_pixel_format(&s->video,
							                                                 dd_slice_of(fmt_buf, sizeof fmt_buf));
							result.pixel_format = iw3_intern(
								dd_string_make(fmt_buf, iw3_min_size(flen, sizeof fmt_buf)));
							result.bit_depth = (uint8_t)s->video.bit_depth;
							const dd_string hdr_tr = lf_video_format_hdr_transfer(&s->video);
							if (hdr_tr.len != 0)
							{
								result.hdr = dd_string_eq(hdr_tr, iw3_cs("HLG")) ? IW3_HDR_HLG : IW3_HDR_PQ;
								result.hdr_transfer = iw3_intern(hdr_tr);
							}
						}
						else if (s->kind == (uint32_t)LF_MEDIA_STREAM_KIND_AUDIO && result.audio_codec.len == 0)
						{
							result.audio_codec = iw3_intern(dd_block_string(&media->block, s->codec));
							result.audio_sample_rate = s->audio.sample_rate;
							result.audio_channels = (uint16_t)s->audio.channels;
							if (s->audio.bits_per_sample > 0)
							{
								char st_buf[64];
								(void)snprintf(st_buf, sizeof st_buf, "%ubit%s", s->audio.bits_per_sample,
								               s->audio.float_samples != 0 ? " float" : "");
								result.audio_sample_type_text = iw3_intern(iw3_cs(st_buf));
							}
						}
					}
				}
				if (med_pack.allocated && media != NULL)
				{
					dd_block_free(&media->block, med_pack.alloc);
				}
				dd_arena_free(&scratch);
				sys_file_close(&f);
			}
		}
		if (iw3_retro_is_rendered(path))
		{
			iw3_retro_describe(path, &result);
		}
		return result;
	}

	if (kind == IW3_ITEM_IMAGE)
	{
		sys_file f;
		memset(&f, 0, sizeof f);
		if (iw3_open_file_reader(path, &f))
		{
			const dd_file_reader reader = sys_file_reader(&f);
			dd_arena scratch;
			dd_arena_init_growable(&scratch, iw3_alloc(), 0);

			dd_pack scan_pack;
			memset(&scan_pack, 0, sizeof scan_pack);
			scan_pack.alloc = iw3_alloc();
			const lf_scan_parts* scanned = NULL;
			const dd_status scan_st = lf_scan_pack(&reader, NULL, &scratch, &scan_pack, &scanned, &err);

			if (scan_st == DD_OK && scanned != NULL && scanned->error.status != (uint32_t)DD_UNSUPPORTED)
			{
				apply_scanned_image_metadata(scanned, &result, &scratch);

				dd_pack prop_pack;
				memset(&prop_pack, 0, sizeof prop_pack);
				prop_pack.alloc = iw3_alloc();
				const lf_properties_result* props = NULL;
				if (lf_read_properties_scanned(scanned, &scratch, &prop_pack, &props, &err) == DD_OK && props != NULL)
				{
					add_properties_to_metadata(&result, &props->block, &props->values);
				}
				if (prop_pack.allocated && props != NULL)
				{
					dd_block_free(&props->block, prop_pack.alloc);
				}

				if (lf_scan_has(&scanned->record, LF_SCAN_TIFF_METADATA))
				{
					write_windows_text(&result, &scanned->block, &scanned->tiff_metadata);
				}
				else
				{
					const dd_view_u8 exif_bytes = lf_scan_parts_bytes(scanned, LF_PART_EXIF);
					if (exif_bytes.len != 0)
					{
						dd_pack ex_pack;
						memset(&ex_pack, 0, sizeof ex_pack);
						ex_pack.alloc = iw3_alloc();
						const lf_exif_metadata* exif = NULL;
						if (lf_read_exif(exif_bytes, &scratch, &ex_pack, &exif, &err) == DD_OK && exif != NULL)
						{
							write_windows_text(&result, &exif->block, &exif->data);
						}
						if (ex_pack.allocated && exif != NULL)
						{
							dd_block_free(&exif->block, ex_pack.alloc);
						}
					}
				}
			}
			else if (iw3_is_raw_extension(sys_path_extension(path)))
			{
				dd_pack raw_pack;
				memset(&raw_pack, 0, sizeof raw_pack);
				raw_pack.alloc = iw3_alloc();
				const lf_raw_scan_result* raw = NULL;
				if (lf_scan_raw(&reader, path, LF_SCAN_INTENT_INDEX, iw3_alloc(), &scratch, NULL, &raw_pack, &raw,
				                &err) == DD_OK &&
				    raw != NULL && raw->success != 0)
				{
					const bool swapped = raw->orientation >= 5u && raw->orientation <= 8u;
					result.width = swapped ? raw->height : raw->width;
					result.height = swapped ? raw->width : raw->height;
					result.orientation = (dd_orientation)raw->orientation;
					result.pixel_format = iw3_intern(dd_block_string(&raw->block, raw->pixel_format));
					result.camera_manufacturer = iw3_intern(dd_block_string(&raw->block, raw->camera_make));
					result.camera_model = iw3_intern(dd_block_string(&raw->block, raw->camera_model));
					if (raw->iso_speed > 0)
					{
						char buf[32];
						result.iso_speed = (uint16_t)raw->iso_speed;
						result.iso_text = iw3_intern(
							iw3_format_iso(raw->iso_speed, dd_slice_of((uint8_t*)buf, sizeof buf)));
					}
					if (raw->f_number > 0.0f)
					{
						char buf[32];
						result.f_number = raw->f_number;
						result.aperture_text = iw3_intern(
							iw3_format_f_num((double)raw->f_number, dd_slice_of((uint8_t*)buf, sizeof buf)));
					}
					if (raw->focal_length > 0.0f)
					{
						char buf[32];
						result.focal_length = raw->focal_length;
						result.focal_length_text = iw3_intern(
							iw3_format_focal_length((double)raw->focal_length, 0,
						                            dd_slice_of((uint8_t*)buf, sizeof buf)));
					}
					if (raw->exposure_time > 0.0f)
					{
						char buf[32];
						result.exposure_time = raw->exposure_time;
						result.exposure_text = iw3_intern(
							iw3_format_exposure((double)raw->exposure_time, dd_slice_of((uint8_t*)buf, sizeof buf)));
					}
					if (raw->has_gps != 0)
					{
						result.coordinate = iw3_gps_make(raw->gps.latitude, raw->gps.longitude);
					}
					const dd_view_u8 xmp = dd_block_bytes(&raw->block, raw->xmp);
					if (xmp.len != 0)
					{
						dd_pack xp;
						memset(&xp, 0, sizeof xp);
						xp.alloc = iw3_alloc();
						const lf_properties_result* xmp_props = NULL;
						if (lf_properties_from_xmp_bytes(xmp, &scratch, &xp, &xmp_props, &err) == DD_OK &&
						    xmp_props != NULL)
						{
							add_properties_to_metadata(&result, &xmp_props->block, &xmp_props->values);
						}
						if (xp.allocated && xmp_props != NULL)
						{
							dd_block_free(&xmp_props->block, xp.alloc);
						}
					}
				}
				if (raw_pack.allocated && raw != NULL)
				{
					dd_block_free(&raw->block, raw_pack.alloc);
				}
			}

			if (scan_pack.allocated && scanned != NULL)
			{
				dd_block_free(&scanned->block, scan_pack.alloc);
			}
			dd_arena_free(&scratch);
			sys_file_close(&f);
		}

		if (result.width == 0)
		{
			pf_image_probe probe;
			memset(&probe, 0, sizeof probe);
			if (pf_image_probe_file(path, &probe) == DD_OK)
			{
				const bool swapped = probe.orientation >= 5u && probe.orientation <= 8u;
				result.width = swapped ? probe.height : probe.width;
				result.height = swapped ? probe.width : probe.height;
			}
		}
	}

	return result;
}

dd_string iw3_read_colour_profile(dd_string path, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0 || iw3_classify(path, false) != IW3_ITEM_IMAGE)
	{
		return dd_string_make(NULL, 0);
	}
	sys_file f;
	memset(&f, 0, sizeof f);
	if (!iw3_open_file_reader(path, &f))
	{
		return dd_string_make(NULL, 0);
	}
	const dd_file_reader reader = sys_file_reader(&f);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack scan_pack;
	memset(&scan_pack, 0, sizeof scan_pack);
	scan_pack.alloc = iw3_alloc();
	const lf_scan_parts* scan = NULL;
	dd_error err;
	memset(&err, 0, sizeof err);

	dd_string result = dd_string_make(NULL, 0);
	if (lf_scan_pack(&reader, NULL, &scratch, &scan_pack, &scan, &err) == DD_OK && scan != NULL)
	{
		const dd_view_u8 icc = lf_scan_parts_bytes(scan, LF_PART_ICC);
		if (icc.len != 0)
		{
			dd_pack sum_pack;
			memset(&sum_pack, 0, sizeof sum_pack);
			sum_pack.alloc = iw3_alloc();
			const lf_icc_summary* summary = NULL;
			if (lf_summarize_icc(icc, &scratch, &sum_pack, &summary, &err) == DD_OK && summary != NULL)
			{
				const dd_string name = dd_block_string(&summary->block, summary->name);
				if (name.len != 0)
				{
					result = iw3_text_copy(out, name);
				}
				else
				{
					const dd_string primaries = dd_block_string(&summary->block, summary->primaries);
					if (!dd_string_eq(primaries, iw3_cs("custom")))
					{
						result = iw3_text_copy(out, primaries);
					}
				}
				if (sum_pack.allocated)
				{
					dd_block_free(&summary->block, sum_pack.alloc);
				}
			}
		}
	}
	if (scan_pack.allocated && scan != NULL)
	{
		dd_block_free(&scan->block, scan_pack.alloc);
	}
	dd_arena_free(&scratch);
	sys_file_close(&f);
	return result;
}

dd_status iw3_read_colour_profile_bytes(dd_string path, iw3_array* out)
{
	if (out == NULL || out->stride != 1)
	{
		return DD_INVALID_ARGUMENT;
	}
	iw3_array_clear(out);

	sys_file f;
	memset(&f, 0, sizeof f);
	if (!iw3_open_file_reader(path, &f))
	{
		return DD_NOT_FOUND;
	}
	const dd_file_reader reader = sys_file_reader(&f);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();
	const lf_scan_parts* scan = NULL;
	dd_error err;
	memset(&err, 0, sizeof err);
	dd_status st = lf_scan_pack(&reader, NULL, &scratch, &pack, &scan, &err);
	if (st == DD_OK && scan != NULL)
	{
		const dd_view_u8 icc = lf_scan_parts_bytes(scan, LF_PART_ICC);
		if (icc.len != 0 && lf_icc_declares_rgb(icc))
		{
			st = iw3_array_append(out, icc);
		}
	}
	if (pack.allocated && scan != NULL)
	{
		dd_block_free(&scan->block, pack.alloc);
	}
	dd_arena_free(&scratch);
	sys_file_close(&f);
	if (st != DD_OK)
	{
		iw3_array_clear(out);
	}
	return st;
}

bool iw3_read_dimensions(dd_string path, int32_t* width, int32_t* height)
{
	if (width == NULL || height == NULL || path.len == 0)
	{
		return false;
	}
	if (iw3_classify(path, false) == IW3_ITEM_VIDEO)
	{
		iw3_media_info info;
		iw3_media_probe(path, NULL, 0, &info);
		const int32_t w = info.width;
		const int32_t h = info.height;
		iw3_media_info_free(&info);
		if (w <= 0 || h <= 0)
		{
			return false;
		}
		*width = w;
		*height = h;
		return true;
	}

	sys_file f;
	memset(&f, 0, sizeof f);
	if (iw3_open_file_reader(path, &f))
	{
		const dd_file_reader reader = sys_file_reader(&f);
		dd_arena scratch;
		dd_arena_init_growable(&scratch, iw3_alloc(), 0);
		dd_error err;
		memset(&err, 0, sizeof err);

		if (iw3_is_raw_extension(sys_path_extension(path)))
		{
			dd_pack raw_pack;
			memset(&raw_pack, 0, sizeof raw_pack);
			raw_pack.alloc = iw3_alloc();
			const lf_raw_scan_result* raw = NULL;
			if (lf_scan_raw(&reader, path, LF_SCAN_INTENT_INDEX, iw3_alloc(), &scratch, NULL, &raw_pack, &raw, &err) ==
			        DD_OK &&
			    raw != NULL && raw->success != 0 && raw->width > 0 && raw->height > 0)
			{
				const bool swapped = raw->orientation >= 5u && raw->orientation <= 8u;
				*width = (int32_t)(swapped ? raw->height : raw->width);
				*height = (int32_t)(swapped ? raw->width : raw->height);
				if (raw_pack.allocated) dd_block_free(&raw->block, raw_pack.alloc);
				dd_arena_free(&scratch);
				sys_file_close(&f);
				return true;
			}
			if (raw_pack.allocated && raw != NULL) dd_block_free(&raw->block, raw_pack.alloc);
		}

		lf_scan_record rec;
		memset(&rec, 0, sizeof rec);
		if (lf_scan(&reader, NULL, &scratch, &rec, &err) == DD_OK && lf_scan_has(&rec, LF_SCAN_SUCCESS) &&
		    rec.width > 0 && rec.height > 0)
		{
			const dd_orientation ori = lf_scan_has(&rec, LF_SCAN_CONTAINER_TRANSFORM) ? DD_ORIENTATION_TOP_LEFT
			                                                                          : (dd_orientation)rec.orientation;
			const bool swapped = dd_orientation_swaps_axes(ori);
			*width = (int32_t)(swapped ? rec.height : rec.width);
			*height = (int32_t)(swapped ? rec.width : rec.height);
			dd_arena_free(&scratch);
			sys_file_close(&f);
			return true;
		}
		dd_arena_free(&scratch);
		sys_file_close(&f);
	}

	pf_image_probe probe;
	memset(&probe, 0, sizeof probe);
	if (pf_image_probe_file(path, &probe) == DD_OK && probe.width > 0 && probe.height > 0)
	{
		const bool swapped = probe.orientation >= 5u && probe.orientation <= 8u;
		*width = (int32_t)(swapped ? probe.height : probe.width);
		*height = (int32_t)(swapped ? probe.width : probe.height);
		return true;
	}
	return false;
}

dd_orientation iw3_read_orientation(dd_string path)
{
	sys_file f;
	memset(&f, 0, sizeof f);
	if (!iw3_open_file_reader(path, &f))
	{
		return DD_ORIENTATION_TOP_LEFT;
	}
	const dd_file_reader reader = sys_file_reader(&f);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	lf_scan_record rec;
	memset(&rec, 0, sizeof rec);
	dd_error err;
	memset(&err, 0, sizeof err);
	dd_orientation ori = DD_ORIENTATION_TOP_LEFT;
	if (lf_scan(&reader, NULL, &scratch, &rec, &err) == DD_OK && lf_scan_has(&rec, LF_SCAN_SUCCESS))
	{
		if (!lf_scan_has(&rec, LF_SCAN_CONTAINER_TRANSFORM) && lf_scan_has(&rec, LF_SCAN_HAS_ORIENTATION))
		{
			ori = (dd_orientation)rec.orientation;
		}
	}
	dd_arena_free(&scratch);
	sys_file_close(&f);
	return ori;
}

/* ---- Surface operations & decoding --------------------------------------------------------------------------- */

const iw3_image* iw3_orient_upright(const iw3_image* image, dd_orientation orientation)
{
	if (image == NULL)
	{
		return NULL;
	}
	const draw_simple_transform t = draw_orientation_transform(orientation);
	if (t == DRAW_SIMPLE_NONE)
	{
		return iw3_image_retain(image);
	}
	const bool swaps = draw_simple_transform_swaps(t);
	const int32_t w = swaps ? image->pixels.height : image->pixels.width;
	const int32_t h = swaps ? image->pixels.width : image->pixels.height;
	iw3_image* out = iw3_image_create(image->pixels.format, w, h);
	if (out == NULL)
	{
		return NULL;
	}
	if (draw_surface_transform(iw3_image_view(image), t, out->pixels) != DD_OK)
	{
		iw3_image_release(out);
		return NULL;
	}
	out->orientation = DD_ORIENTATION_TOP_LEFT;
	return out;
}

static inline uint32_t average_2x2(uint32_t top_left, uint32_t top_right, uint32_t bottom_left, uint32_t bottom_right)
{
	const uint32_t low = (top_left & 0x00ff00ffu) + (top_right & 0x00ff00ffu) + (bottom_left & 0x00ff00ffu) +
	                     (bottom_right & 0x00ff00ffu);
	const uint32_t high = ((top_left >> 8) & 0x00ff00ffu) + ((top_right >> 8) & 0x00ff00ffu) +
	                      ((bottom_left >> 8) & 0x00ff00ffu) + ((bottom_right >> 8) & 0x00ff00ffu);
	return (((low + 0x00020002u) >> 2) & 0x00ff00ffu) | ((((high + 0x00020002u) >> 2) & 0x00ff00ffu) << 8);
}

iw3_image* iw3_downsample_bgra_2x(const iw3_image* image)
{
	if (image == NULL || image->pixels.pixels == NULL || image->pixels.width <= 0 || image->pixels.height <= 0 ||
	    !draw_pixel_is_packed(image->pixels.format))
	{
		return NULL;
	}
	const int32_t sw = image->pixels.width;
	const int32_t sh = image->pixels.height;
	const int32_t w = (sw + 1) / 2;
	const int32_t h = (sh + 1) / 2;
	iw3_image* out = iw3_image_create(image->pixels.format, w, h);
	if (out == NULL)
	{
		return NULL;
	}
	for (int32_t y = 0; y < h; ++y)
	{
		const int32_t sy = y * 2;
		const int32_t sy1 = sy + 1 < sh ? sy + 1 : sh - 1;
		const uint32_t* top = (const uint32_t*)(image->pixels.pixels + (ptrdiff_t)sy * image->pixels.stride);
		const uint32_t* bottom = (const uint32_t*)(image->pixels.pixels + (ptrdiff_t)sy1 * image->pixels.stride);
		uint32_t* dst = (uint32_t*)(out->pixels.pixels + (ptrdiff_t)y * out->pixels.stride);
		for (int32_t x = 0; x < w; ++x)
		{
			const int32_t sx = x * 2 < sw ? x * 2 : sw - 1;
			const int32_t nx = sx + 1 < sw ? sx + 1 : sw - 1;
			dst[x] = average_2x2(top[sx], top[nx], bottom[sx], bottom[nx]);
		}
	}
	out->orientation = image->orientation;
	return out;
}

typedef struct iw3_decode_sink_state
{
	iw3_load_diagnostic* diagnostic;
	dd_string format_name;
	iw3_image* surface;
	bool over_budget_wide;
	bool allow_16bit;
} iw3_decode_sink_state;

static bool iw3_sink_accept(void* ctx, const lf_frame_info* frame)
{
	iw3_decode_sink_state* self = (iw3_decode_sink_state*)ctx;
	const ld_size dims = {(int32_t)(frame->source_width ? frame->source_width : frame->width),
	                      (int32_t)(frame->source_height ? frame->source_height : frame->height)};
	if (dims.width <= 0 || dims.height <= 0)
	{
		return false;
	}
	const size_t bpp = draw_pixel_size(frame->format);
	if (draw_pixel_is_wide(frame->format) && iw3_exceeds_decode_budget(dims, bpp))
	{
		self->over_budget_wide = true;
		return false;
	}
	return !iw3_reject_over_budget_source(self->diagnostic, dims, self->format_name, 4);
}

static dd_image_slice iw3_sink_allocate(void* ctx, const lf_frame_info* frame)
{
	iw3_decode_sink_state* self = (iw3_decode_sink_state*)ctx;
	iw3_image* img = iw3_image_create(frame->format, (int32_t)frame->width, (int32_t)frame->height);
	if (img == NULL)
	{
		dd_image_slice empty;
		memset(&empty, 0, sizeof empty);
		return empty;
	}
	img->orientation = frame->orientation;
	self->surface = img;
	return img->pixels;
}

static iw3_image* decode_via_libfiles_reader(const dd_file_reader* reader, int32_t max_w, int32_t max_h, bool thumbnail,
                                             bool map_to_srgb, iw3_load_diagnostic* diagnostic,
                                             iw3_picture_signal* edit)
{
	iw3_decode_sink_state sink;
	memset(&sink, 0, sizeof sink);
	sink.diagnostic = diagnostic;
	sink.format_name = iw3_cs("image");
	sink.allow_16bit = edit != NULL;

	lf_image_sink table;
	memset(&table, 0, sizeof table);
	table.ctx = &sink;
	table.accept = iw3_sink_accept;
	table.allocate = iw3_sink_allocate;

	lf_decode_options opts = lf_decode_options_default();
	if (max_w > 0 && max_h > 0)
	{
		opts.target_width = (uint32_t)max_w;
		opts.target_height = (uint32_t)max_h;
		opts.fit_within_target = true;
	}
	opts.heif_thumbnail = thumbnail;
	opts.map_to_srgb = map_to_srgb && edit == NULL;
	opts.allow_16bit = edit != NULL;
	opts.keep_hdr = edit != NULL;

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	lf_decode_outcome outcome;
	memset(&outcome, 0, sizeof outcome);
	dd_error err;
	memset(&err, 0, sizeof err);

	dd_status st = lf_decode(reader, &opts, iw3_alloc(), &scratch, &table, &outcome, &err);
	if ((st != DD_OK || sink.surface == NULL) && thumbnail)
	{
		iw3_image_release(sink.surface);
		sink.surface = NULL;
		opts.heif_thumbnail = false;
		st = lf_decode(reader, &opts, iw3_alloc(), &scratch, &table, &outcome, &err);
	}
	if (edit != NULL && sink.over_budget_wide)
	{
		iw3_image_release(sink.surface);
		sink.surface = NULL;
		sink.over_budget_wide = false;
		opts.allow_16bit = false;
		opts.keep_hdr = false;
		st = lf_decode(reader, &opts, iw3_alloc(), &scratch, &table, &outcome, &err);
		edit->narrowed = true;
	}
	dd_arena_free(&scratch);

	if (st != DD_OK || sink.surface == NULL)
	{
		iw3_image_release(sink.surface);
		return NULL;
	}
	if (edit != NULL)
	{
		edit->tone_mapped = outcome.frame.tone_mapped;
		if (!outcome.frame.tone_mapped)
		{
			edit->has_hdr = outcome.frame.has_hdr;
			if (outcome.frame.has_hdr)
			{
				edit->hdr = outcome.frame.hdr;
			}
		}
	}
	if (!outcome.frame.transformed && outcome.frame.orientation > DD_ORIENTATION_TOP_LEFT)
	{
		const iw3_image* upright = iw3_orient_upright(sink.surface, outcome.frame.orientation);
		iw3_image_release(sink.surface);
		return (iw3_image*)(uintptr_t)upright;
	}
	return sink.surface;
}

iw3_image* iw3_load_heif(dd_view_u8 data, iw3_load_diagnostic* diagnostic, iw3_picture_signal* edit, bool map_to_srgb)
{
	dd_view_file vf;
	vf.bytes = data;
	const dd_file_reader reader = dd_view_file_reader(&vf);
	return decode_via_libfiles_reader(&reader, 0, 0, false, map_to_srgb, diagnostic, edit);
}

iw3_image* iw3_load_jxl(dd_view_u8 data, iw3_load_diagnostic* diagnostic, iw3_picture_signal* edit)
{
	dd_view_file vf;
	vf.bytes = data;
	const dd_file_reader reader = dd_view_file_reader(&vf);
	return decode_via_libfiles_reader(&reader, 0, 0, false, false, diagnostic, edit);
}

iw3_image* iw3_load_png(dd_view_u8 data, bool wide, iw3_picture_signal* edit, bool map_to_srgb)
{
	dd_view_file vf;
	vf.bytes = data;
	const dd_file_reader reader = dd_view_file_reader(&vf);
	return decode_via_libfiles_reader(&reader, 0, 0, false, map_to_srgb, NULL, wide ? edit : NULL);
}

iw3_image* iw3_load_webp(dd_view_u8 data, bool can_use_yuv, ld_size target_extent, bool map_to_srgb)
{
	(void)can_use_yuv;
	dd_view_file vf;
	vf.bytes = data;
	const dd_file_reader reader = dd_view_file_reader(&vf);
	return decode_via_libfiles_reader(&reader, target_extent.width, target_extent.height, false, map_to_srgb, NULL,
	                                  NULL);
}

iw3_image* iw3_load_psd(dd_view_u8 data, iw3_load_diagnostic* diagnostic, bool map_to_srgb)
{
	dd_view_file vf;
	vf.bytes = data;
	const dd_file_reader reader = dd_view_file_reader(&vf);
	return decode_via_libfiles_reader(&reader, 0, 0, false, map_to_srgb, diagnostic, NULL);
}

iw3_file_load_result iw3_load_raw(dd_string path, bool can_load_preview, bool wide)
{
	iw3_file_load_result result;
	iw3_file_load_result_init(&result);

	sys_file f;
	memset(&f, 0, sizeof f);
	if (!iw3_open_file_reader(path, &f))
	{
		result.reason = IW3_LOAD_FAILURE_UNREADABLE;
		return result;
	}
	const dd_file_reader reader = sys_file_reader(&f);

	iw3_decode_sink_state sink;
	memset(&sink, 0, sizeof sink);
	sink.format_name = iw3_cs("RAW");
	sink.allow_16bit = wide;

	lf_image_sink table;
	memset(&table, 0, sizeof table);
	table.ctx = &sink;
	table.accept = iw3_sink_accept;
	table.allocate = iw3_sink_allocate;

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_arena preview_arena;
	dd_arena_init_growable(&preview_arena, iw3_alloc(), 0);
	dd_memory_file preview_mf;
	dd_memory_file_growable(&preview_mf, &preview_arena);
	const dd_file_writer preview_writer = dd_memory_file_writer(&preview_mf);

	lf_raw_load_outcome outcome;
	memset(&outcome, 0, sizeof outcome);
	dd_error err;
	memset(&err, 0, sizeof err);

	const dd_status st = lf_load_raw(&reader, path, can_load_preview, wide, iw3_alloc(), &scratch, &table,
	                                 &preview_writer, &outcome, &err);
	const dd_view_u8 jpeg = dd_memory_file_bytes(&preview_mf);
	if (st == DD_OK && jpeg.len != 0)
	{
		iw3_image* img = iw3_load_webp(jpeg, false, (ld_size){0, 0}, true);
		if (img != NULL)
		{
			const iw3_image* upright = iw3_orient_upright(img, outcome.orientation);
			iw3_image_release(img);
			result.s = upright;
			result.success = upright != NULL;
			result.is_preview = true;
			dd_arena_free(&preview_arena);
			dd_arena_free(&scratch);
			sys_file_close(&f);
			return result;
		}
	}

	dd_arena_free(&preview_arena);
	dd_arena_free(&scratch);
	sys_file_close(&f);

	if (st == DD_OK && sink.surface != NULL)
	{
		const iw3_image* upright = iw3_orient_upright(sink.surface, outcome.orientation);
		iw3_image_release(sink.surface);
		result.s = upright;
		result.success = upright != NULL;
		result.is_preview = outcome.preview;
	}
	else
	{
		iw3_image_release(sink.surface);
		result.reason = sink.over_budget_wide ? IW3_LOAD_FAILURE_TOO_LARGE : IW3_LOAD_FAILURE_UNREADABLE;
	}
	return result;
}

static iw3_image* decode_document_via_libfiles(const dd_file_reader* reader)
{
	const lf_file_type ftype = lf_identify_file(reader);
	const lf_file_type_info* info = lf_file_type_info_of(ftype);
	if (info == NULL || !lf_can_decode_document(info->image))
	{
		return NULL;
	}

	dd_arena doc_arena;
	dd_arena_init_growable(&doc_arena, iw3_alloc(), 16384);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384);
	lf_document_keeper keeper;
	lf_document_keeper_init(&keeper, &doc_arena, UINT64_C(64) * 1024 * 1024, false);
	lf_document_options opts = lf_document_options_default();
	lf_document_outcome outcome = {0};
	dd_error err = {0};
	const dd_status st = lf_decode_document(reader, info->image, &opts, iw3_alloc(), &scratch, &keeper.sink, &outcome,
	                                        &err);

	iw3_image* out = NULL;
	if (st == DD_OK && keeper.document.frames.len > 0)
	{
		const lf_decoded_frame* f0 = &keeper.document.frames.p[0];
		if (f0->width > 0 && f0->height > 0 && f0->width <= 65536u && f0->height <= 65536u)
		{
			out = iw3_image_create(DD_PIXEL_BGRA8, (int32_t)f0->width, (int32_t)f0->height);
			if (out != NULL)
			{
				const lf_pixel_rows rows = lf_decoded_frame_rows(f0);
				const size_t stride_px = (size_t)out->pixels.stride / 4u;
				if (lf_copy_bgra(&rows,
				                 dd_slice_u32_make((uint32_t*)out->pixels.pixels, stride_px * (size_t)f0->height),
				                 stride_px, false, NULL) != DD_OK)
				{
					iw3_image_release(out);
					out = NULL;
				}
			}
		}
	}

	dd_arena_free(&scratch);
	dd_arena_free(&doc_arena);
	return out;
}

static iw3_image* decode_photo(dd_string path, int32_t max_w, int32_t max_h, bool thumbnail, bool shown,
                               iw3_picture_signal* edit)
{
	if (path.len == 0)
	{
		return NULL;
	}
	const dd_string ext = sys_path_extension(path);
	if (iw3_is_raw_extension(ext))
	{
		iw3_file_load_result raw = iw3_load_raw(path, thumbnail || max_w > 0, edit != NULL);
		iw3_image* img = (iw3_image*)(uintptr_t)iw3_image_retain(raw.s);
		iw3_file_load_result_free(&raw);
		return img;
	}

	sys_file f;
	memset(&f, 0, sizeof f);
	if (iw3_open_file_reader(path, &f))
	{
		const dd_file_reader reader = sys_file_reader(&f);
		iw3_image* img = decode_via_libfiles_reader(&reader, max_w, max_h, thumbnail, shown, NULL, edit);
		sys_file_close(&f);
		if (img != NULL)
		{
			return img;
		}
	}

	/* Platform fallback for BMP, ICO, GIF, TIFF, PCX, WPG, etc. */
	pf_image_options opts;
	memset(&opts, 0, sizeof opts);
	opts.max_pixels = (uint64_t)IW3_MAX_DECODE_PIXELS;
	opts.max_decoded_bytes = (uint64_t)IW3_MAX_DECODE_BYTES;
	opts.target_width = max_w > 0 ? (uint32_t)max_w : 0u;
	opts.target_height = max_h > 0 ? (uint32_t)max_h : 0u;
	opts.thumbnail = thumbnail;
	opts.apply_orientation = true;

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();
	const pf_image_block* block = NULL;
	iw3_image* out = NULL;
	if (pf_image_load_file(path, &opts, &pack, &scratch, &block) == DD_OK && block != NULL && pf_image_success(block))
	{
		out = iw3_image_copy(pf_image_view(block));
	}
	if (pack.allocated && block != NULL)
	{
		dd_block_free(&block->header, pack.alloc);
	}
	dd_arena_free(&scratch);
	if (out == NULL && iw3_open_file_reader(path, &f))
	{
		const dd_file_reader reader = sys_file_reader(&f);
		out = decode_document_via_libfiles(&reader);
		sys_file_close(&f);
	}
	return out;
}

iw3_image* iw3_load_image(dd_string path)
{
	return decode_photo(path, 0, 0, false, false, NULL);
}

iw3_image* iw3_load_image_for_area(dd_string path, int32_t max_width, int32_t max_height)
{
	return decode_photo(path, max_width, max_height, false, false, NULL);
}

iw3_image* iw3_load_image_for_edit(dd_string path, iw3_picture_signal* signal)
{
	return decode_photo(path, 0, 0, false, false, signal);
}

iw3_image* iw3_load_shown_image(dd_string path, int32_t max_width, int32_t max_height)
{
	return decode_photo(path, max_width, max_height, false, true, NULL);
}

iw3_image* iw3_load_thumbnail(dd_string path, int32_t max_width, int32_t max_height)
{
	iw3_image* decoded = iw3_classify(path, false) == IW3_ITEM_VIDEO
	                         ? iw3_media_poster(path, max_width, max_height, NULL, 0)
	                         : decode_photo(path, max_width, max_height, true, true, NULL);
	if (decoded == NULL || max_width <= 0 || max_height <= 0)
	{
		return decoded;
	}
	/* A codec's target is only a decode hint; the cached raster must fit even when it ignored that hint. */
	iw3_image* thumbnail = iw3_make_preview(decoded, (ld_size){max_width, max_height});
	iw3_image_release(decoded);
	return thumbnail;
}

iw3_image* iw3_embedded_bitmap(dd_string name, bool* has_alpha)
{
	if (has_alpha != NULL)
	{
		*has_alpha = false;
	}
	const dd_view_u8 bytes = sys_resource_bytes(name);
	if (bytes.len == 0)
	{
		return NULL;
	}
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();
	const pf_image_block* block = NULL;
	iw3_image* out = NULL;
	if (pf_image_load_memory(bytes, NULL, &pack, &scratch, &block) == DD_OK && block != NULL && pf_image_success(block))
	{
		const dd_image_view view = pf_image_view(block);
		out = iw3_image_copy(view);
		if (has_alpha != NULL)
		{
			*has_alpha = view.format == DD_PIXEL_BGRA8;
		}
	}
	if (pack.allocated && block != NULL)
	{
		dd_block_free(&block->header, pack.alloc);
	}
	dd_arena_free(&scratch);
	return out;
}

int64_t iw3_render_max_decode_bytes(void)
{
	return (int64_t)IW3_MAX_DECODE_BYTES;
}

const iw3_image* iw3_load_image_file_bytes(dd_view_u8 data)
{
	if (data.p == NULL || data.len == 0)
	{
		return NULL;
	}
	dd_memory_file mem;
	dd_memory_file_fixed(&mem, dd_slice_u8_make((uint8_t*)(uintptr_t)data.p, data.len), data.len);
	const dd_file_reader reader = dd_memory_file_reader(&mem);
	return decode_via_libfiles_reader(&reader, 0, 0, false, true, NULL, NULL);
}

const lf_media_scan_result* iw3_scan_media_reader(dd_file_reader reader, lf_scan_intent intent, bool inspect_structure)
{
	(void)inspect_structure;
	if (reader.read_at == NULL || reader.size == NULL)
	{
		return NULL;
	}
	lf_scan_options opts;
	memset(&opts, 0, sizeof opts);
	opts.intent = intent;

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 16 * 1024);
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();

	const lf_media_scan_result* out = NULL;
	dd_error err;
	memset(&err, 0, sizeof err);
	const dd_status st = lf_scan_media(&reader, &opts, &scratch, &pack, &out, &err);
	dd_arena_free(&scratch);
	if (st != DD_OK || out == NULL)
	{
		if (pack.allocated && out != NULL)
		{
			dd_block_free(&out->block, pack.alloc);
		}
		return NULL;
	}
	return out;
}

bool iw3_has_media_header_rule(dd_string extension)
{
	const lf_file_type ft = lf_file_type_from_extension(extension);
	if (ft == LF_FILE_TYPE_UNKNOWN)
	{
		return false;
	}
	const lf_file_type_info* info = lf_file_type_info_of(ft);
	return info != NULL && info->family == LF_FILE_FAMILY_MEDIA;
}

bool iw3_media_header_matches(dd_string extension, dd_view_u8 header)
{
	const lf_file_type expected = lf_file_type_from_extension(extension);
	if (expected == LF_FILE_TYPE_UNKNOWN)
	{
		return true;
	}
	if (expected == LF_FILE_TYPE_MPEG_TS && header.len < LF_IDENTIFY_BYTES)
	{
		return true;
	}
	return lf_identify(header) == expected;
}

void iw3_files_scan_sid_to_info(dd_view_u8 data, struct iw3_av_media_info* out)
{
	if (out == NULL || data.p == NULL || data.len == 0)
	{
		return;
	}
	c64_sid_tune tune;
	memset(&tune, 0, sizeof tune);
	if (c64_read_sid_tune(data, &tune) != DD_OK)
	{
		return;
	}
	const c64_sid_header_texts texts = c64_sid_read_header_texts(data);
	const dd_string chip = c64_sid_chip_name(tune.chip_8580);
	out->has_audio = true;
	out->audio_codec = iw3_intern(chip);
	out->audio_sample_rate = 44100;
	out->audio_channels = 2;
	out->audio_sample_type = IW3_AUDIO_SAMPLE_SIGNED_16BIT;
	iw3_av_media_info_set_tracker_metadata(out, iw3_cs(texts.title), iw3_cs(texts.author), chip, iw3_string_empty(),
	                                       iw3_cs(texts.released), iw3_cs("SID"));
}
