// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Backs up before mutation and refuses undo when any completed state has changed (Undo.cpp).

#include "app_undo.h"

#include "app_util.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/compare.h"

#include <stdio.h>
#include <string.h>

enum
{
	IW3_SHARED_UNDO_BATCH = IW3_SHARED_FIRST_MODULE + 14,
	IW3_SHA256_BYTES = 32
};

/* ---- Self-contained SHA-256 for file fingerprinting ---------------------------------------------------------- */

typedef struct undo_sha256
{
	uint32_t state[8];
	uint64_t bitlen;
	uint8_t data[64];
	size_t datalen;
} undo_sha256;

static uint32_t sha_rotr(uint32_t x, uint32_t n)
{
	return (x >> n) | (x << (32u - n));
}

static void sha256_transform(undo_sha256* ctx, const uint8_t data[64])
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
	uint32_t m[64];
	for (uint32_t i = 0, j = 0; i < 16; ++i, j += 4)
	{
		m[i] = ((uint32_t)data[j] << 24) | ((uint32_t)data[j + 1] << 16) | ((uint32_t)data[j + 2] << 8) |
		       ((uint32_t)data[j + 3]);
	}
	for (uint32_t i = 16; i < 64; ++i)
	{
		uint32_t s0 = sha_rotr(m[i - 15], 7) ^ sha_rotr(m[i - 15], 18) ^ (m[i - 15] >> 3);
		uint32_t s1 = sha_rotr(m[i - 2], 17) ^ sha_rotr(m[i - 2], 19) ^ (m[i - 2] >> 10);
		m[i] = m[i - 16] + s0 + m[i - 7] + s1;
	}
	uint32_t a = ctx->state[0];
	uint32_t b = ctx->state[1];
	uint32_t c = ctx->state[2];
	uint32_t d = ctx->state[3];
	uint32_t e = ctx->state[4];
	uint32_t f = ctx->state[5];
	uint32_t g = ctx->state[6];
	uint32_t h = ctx->state[7];
	for (uint32_t i = 0; i < 64; ++i)
	{
		uint32_t s1 = sha_rotr(e, 6) ^ sha_rotr(e, 11) ^ sha_rotr(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t temp1 = h + s1 + ch + k[i] + m[i];
		uint32_t s0 = sha_rotr(a, 2) ^ sha_rotr(a, 13) ^ sha_rotr(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t temp2 = s0 + maj;
		h = g;
		g = f;
		f = e;
		e = d + temp1;
		d = c;
		c = b;
		b = a;
		a = temp1 + temp2;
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

static void sha256_init(undo_sha256* ctx)
{
	ctx->datalen = 0;
	ctx->bitlen = 0;
	ctx->state[0] = 0x6a09e667u;
	ctx->state[1] = 0xbb67ae85u;
	ctx->state[2] = 0x3c6ef372u;
	ctx->state[3] = 0xa54ff53au;
	ctx->state[4] = 0x510e527fu;
	ctx->state[5] = 0x9b05688cu;
	ctx->state[6] = 0x1f83d9abu;
	ctx->state[7] = 0x5be0cd19u;
}

static void sha256_update(undo_sha256* ctx, dd_view_u8 bytes)
{
	for (size_t i = 0; i < bytes.len; ++i)
	{
		ctx->data[ctx->datalen] = bytes.p[i];
		ctx->datalen += 1;
		if (ctx->datalen == 64)
		{
			sha256_transform(ctx, ctx->data);
			ctx->bitlen += 512;
			ctx->datalen = 0;
		}
	}
}

static void sha256_final(undo_sha256* ctx, uint8_t hash[IW3_SHA256_BYTES])
{
	size_t i = ctx->datalen;
	if (ctx->datalen < 56)
	{
		ctx->data[i++] = 0x80;
		while (i < 56)
		{
			ctx->data[i++] = 0x00;
		}
	}
	else
	{
		ctx->data[i++] = 0x80;
		while (i < 64)
		{
			ctx->data[i++] = 0x00;
		}
		sha256_transform(ctx, ctx->data);
		memset(ctx->data, 0, 56);
	}
	ctx->bitlen += (uint64_t)ctx->datalen * 8u;
	for (uint32_t j = 0; j < 8; ++j)
	{
		ctx->data[63u - j] = (uint8_t)(ctx->bitlen >> (j * 8u));
	}
	sha256_transform(ctx, ctx->data);
	for (uint32_t j = 0; j < 8; ++j)
	{
		hash[j * 4u + 0u] = (uint8_t)((ctx->state[j] >> 24) & 0xffu);
		hash[j * 4u + 1u] = (uint8_t)((ctx->state[j] >> 16) & 0xffu);
		hash[j * 4u + 2u] = (uint8_t)((ctx->state[j] >> 8) & 0xffu);
		hash[j * 4u + 3u] = (uint8_t)(ctx->state[j] & 0xffu);
	}
}

/* ---- Global history state ------------------------------------------------------------------------------------ */

static uint32_t unique_counter = 0;
static uintptr_t configured_history = 0; /* iw3_undo_history*, atomic */
static sys_mutex live_init_mutex;
static iw3_undo_history* live_history = NULL;

static void set_err(dd_slice_u8 err_out, const char* msg)
{
	if (err_out.len > 0 && msg != NULL)
	{
		iw3_text_copy(err_out, iw3_cs(msg));
	}
}

static dd_string unique_id(dd_slice_u8 buf)
{
	uint64_t t = sys_monotonic_ns();
	uint32_t seq = sys_atomic_add_u32(&unique_counter, 1);
	int n = snprintf((char*)buf.p, buf.len, "%012" PRIx64 "%04" PRIx32, t & UINT64_C(0xffffffffffff), seq & 0xffffu);
	if (n <= 0)
	{
		return iw3_string_empty();
	}
	return dd_string_make((const uint8_t*)buf.p, (size_t)n);
}

static dd_string join_path(dd_string base, dd_string rel, dd_slice_u8 out)
{
	return iw3_path_combine(base, rel, out);
}

static dd_string normalize_path(dd_string path, dd_slice_u8 out)
{
	const uint8_t sep = iw3_path_separator();
	dd_string copied = iw3_text_copy(out, path);
	for (size_t i = 0; i < copied.len; ++i)
	{
		if (out.p[i] == '/' || out.p[i] == '\\')
		{
			out.p[i] = sep;
		}
	}
	const size_t min_len = (sep == '\\') ? 3u : 1u;
	while (copied.len > min_len && out.p[copied.len - 1] == sep)
	{
		copied.len -= 1;
		out.p[copied.len] = '\0';
	}
	return copied;
}

static bool path_equal(dd_string a, dd_string b)
{
	return iw3_path_equal(a, b);
}

static uint64_t path_hash(dd_string path)
{
	return sys_environment_facts_now().family == SYS_FAMILY_LINUX ? iw3_hash_string(path)
	                                                              : iw3_hash_string_nocase(path);
}

static bool path_contains(dd_string folder, dd_string child)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc_process(), 4096);
	bool contains = false;
	(void)sys_path_contains(folder, child, &scratch, &contains);
	dd_arena_free(&scratch);
	return contains;
}

/* ---- Snapshots & fingerprints -------------------------------------------------------------------------------- */

typedef struct undo_snapshot
{
	bool exists;
	bool directory;
	bool reparse;
	bool read_only;
	uint64_t size;
	int64_t modified;
	uint64_t volume;
	uint64_t identity;
} undo_snapshot;

typedef struct undo_member
{
	dd_string relative; /* interned; empty for root */
	undo_snapshot snapshot;
	uint8_t digest[IW3_SHA256_BYTES];
	dd_string actual_name; /* interned */
} undo_member;

static bool snapshot_eq(const undo_snapshot* a, const undo_snapshot* b)
{
	return a->exists == b->exists && a->directory == b->directory && a->reparse == b->reparse &&
	       a->read_only == b->read_only && a->size == b->size && a->modified == b->modified && a->volume == b->volume &&
	       a->identity == b->identity;
}

static bool member_eq(const undo_member* a, const undo_member* b)
{
	return path_equal(a->relative, b->relative) && snapshot_eq(&a->snapshot, &b->snapshot) &&
	       memcmp(a->digest, b->digest, IW3_SHA256_BYTES) == 0 && dd_string_eq(a->actual_name, b->actual_name);
}

static bool fingerprint_eq(const iw3_array* a, const iw3_array* b)
{
	if (a->count != b->count)
	{
		return false;
	}
	for (size_t i = 0; i < a->count; ++i)
	{
		const undo_member* ma = (const undo_member*)iw3_array_at(a, i);
		const undo_member* mb = (const undo_member*)iw3_array_at(b, i);
		if (!member_eq(ma, mb))
		{
			return false;
		}
	}
	return true;
}

static bool same_content(const iw3_array* a, const iw3_array* b)
{
	if (a->count != b->count)
	{
		return false;
	}
	for (size_t i = 0; i < a->count; ++i)
	{
		const undo_member* ma = (const undo_member*)iw3_array_at(a, i);
		const undo_member* mb = (const undo_member*)iw3_array_at(b, i);
		if (!path_equal(ma->relative, mb->relative) || ma->snapshot.exists != mb->snapshot.exists ||
		    ma->snapshot.directory != mb->snapshot.directory || ma->snapshot.reparse != mb->snapshot.reparse ||
		    (!ma->snapshot.directory && ma->snapshot.size != mb->snapshot.size) ||
		    memcmp(ma->digest, mb->digest, IW3_SHA256_BYTES) != 0)
		{
			return false;
		}
	}
	return true;
}

static bool snapshot_file(dd_string path, undo_snapshot* out)
{
	memset(out, 0, sizeof *out);
	sys_path_state st;
	memset(&st, 0, sizeof st);
	dd_error err = {0};
	if (sys_path_state_get(path, &st, &err) != DD_OK)
	{
		return false;
	}
	if (st.presence == SYS_PRESENCE_NOT_FOUND)
	{
		out->exists = false;
		return true;
	}
	if (st.presence != SYS_PRESENCE_FOUND)
	{
		return false;
	}
	out->exists = true;
	out->directory = (st.flags & SYS_STATE_DIRECTORY) != 0;
	out->reparse = (st.flags & SYS_STATE_LINK) != 0;
	out->read_only = (st.flags & SYS_STATE_READ_ONLY) != 0;
	out->size = st.size;
	out->modified = st.modified;
	out->volume = st.volume;
	out->identity = st.index;
	return true;
}

static bool no_links(dd_string path, dd_slice_u8 err_out)
{
	char cur_buf[IW3_PATH_CAP];
	dd_string cur = normalize_path(path, dd_slice_of(cur_buf, sizeof cur_buf));
	while (cur.len > 0)
	{
		undo_snapshot st;
		if (!snapshot_file(cur, &st))
		{
			set_err(err_out, "Cannot inspect an undo path or parent.");
			return false;
		}
		if (st.reparse)
		{
			set_err(err_out, "Undo does not follow symbolic links or reparse points.");
			return false;
		}
		dd_string parent = sys_path_folder(cur);
		if (parent.len == 0 || parent.len == cur.len)
		{
			break;
		}
		cur = normalize_path(parent, dd_slice_of(cur_buf, sizeof cur_buf));
	}
	return true;
}

static bool digest_file(dd_string path, uint8_t out_digest[IW3_SHA256_BYTES], dd_slice_u8 err_out)
{
	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;
	mode.sequential = true;

	sys_file f;
	memset(&f, 0, sizeof f);
	dd_error err = {0};
	if (sys_file_open(path, mode, &f, &err) != DD_OK)
	{
		set_err(err_out, "Cannot verify file content.");
		return false;
	}

	undo_sha256 sha;
	sha256_init(&sha);
	uint8_t buf[4096];
	uint64_t offset = 0;
	for (;;)
	{
		size_t got = 0;
		if (sys_file_read_at(&f, offset, dd_slice_of(buf, sizeof buf), &got, &err) != DD_OK)
		{
			sys_file_close(&f);
			set_err(err_out, "Cannot verify file content.");
			return false;
		}
		if (got == 0)
		{
			break;
		}
		sha256_update(&sha, dd_view_of(buf, got));
		offset += got;
	}
	sys_file_close(&f);
	sha256_final(&sha, out_digest);
	return true;
}

static int32_t cmp_members(void* ctx, const void* a_ptr, const void* b_ptr)
{
	(void)ctx;
	const undo_member* a = (const undo_member*)a_ptr;
	const undo_member* b = (const undo_member*)b_ptr;
	return txt_icmp(a->relative, b->relative);
}

static bool collect_tree_members(dd_string root, dd_string rel_prefix, iw3_array* out, dd_slice_u8 err_out)
{
	char folder_buf[IW3_PATH_CAP];
	dd_string folder = join_path(root, rel_prefix, dd_slice_of(folder_buf, sizeof folder_buf));

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc_process(), 4096);
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc_process();
	const dd_block* listing = NULL;
	dd_error err = {0};
	dd_status st = sys_listing_list(folder, true, &scratch, &pack, &listing, &err);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		set_err(err_out, "A protected folder changed while it was inspected.");
		return false;
	}

	size_t count = 0;
	const sys_entry* entries = sys_listing_entries(listing, &count);
	for (size_t i = 0; i < count; ++i)
	{
		dd_string name = sys_listing_name(listing, &entries[i]);
		char rel_buf[IW3_PATH_CAP];
		dd_string rel = join_path(rel_prefix, name, dd_slice_of(rel_buf, sizeof rel_buf));
		char full_buf[IW3_PATH_CAP];
		dd_string full = join_path(root, rel, dd_slice_of(full_buf, sizeof full_buf));

		if (!no_links(full, err_out))
		{
			if (pack.allocated)
			{
				dd_block_free(listing, pack.alloc);
			}
			return false;
		}
		undo_snapshot snap;
		if (!snapshot_file(full, &snap) || !snap.exists)
		{
			if (pack.allocated)
			{
				dd_block_free(listing, pack.alloc);
			}
			set_err(err_out, "A protected folder changed while it was inspected.");
			return false;
		}
		undo_member* m = (undo_member*)iw3_array_push(out);
		if (m == NULL)
		{
			if (pack.allocated)
			{
				dd_block_free(listing, pack.alloc);
			}
			set_err(err_out, "Out of memory inspecting folder.");
			return false;
		}
		memset(m, 0, sizeof *m);
		m->relative = iw3_intern(rel);
		m->snapshot = snap;
		m->actual_name = iw3_intern(name);
		if (!snap.directory)
		{
			if (!digest_file(full, m->digest, err_out))
			{
				if (pack.allocated)
				{
					dd_block_free(listing, pack.alloc);
				}
				return false;
			}
		}
		else
		{
			if (!collect_tree_members(root, m->relative, out, err_out))
			{
				if (pack.allocated)
				{
					dd_block_free(listing, pack.alloc);
				}
				return false;
			}
		}
	}
	if (pack.allocated)
	{
		dd_block_free(listing, pack.alloc);
	}
	return true;
}

static dd_string stored_file_name(dd_string path, dd_slice_u8 out)
{
	dd_string fallback = sys_path_file_name(path);
	dd_string parent = sys_path_folder(path);
	if (parent.len == 0 || fallback.len == 0)
	{
		return iw3_text_copy(out, fallback);
	}
	sys_dir_iter it = {0};
	if (sys_dir_open(parent, &it, NULL) != DD_OK)
	{
		return iw3_text_copy(out, fallback);
	}
	sys_dir_entry entries[32];
	uint8_t names[8192];
	size_t count = 0;
	dd_string found = iw3_string_empty();
	while (found.len == 0 &&
	       sys_dir_next(&it, (sys_dir_entries){entries, 32}, dd_slice_of(names, sizeof names), &count, NULL) == DD_OK &&
	       count > 0)
	{
		for (size_t i = 0; i < count; ++i)
		{
			if (path_equal(entries[i].name, fallback))
			{
				found = iw3_text_copy(out, entries[i].name);
				break;
			}
		}
	}
	sys_dir_close(&it);
	return found.len > 0 ? found : iw3_text_copy(out, fallback);
}

static bool compute_fingerprint(dd_string path, bool recursive, iw3_array* out, dd_slice_u8 err_out)
{
	iw3_array_init(out, sizeof(undo_member));
	if (!no_links(path, err_out))
	{
		return false;
	}
	undo_snapshot root_snap;
	if (!snapshot_file(path, &root_snap))
	{
		set_err(err_out, "Cannot inspect a protected path.");
		return false;
	}
	undo_member* root = (undo_member*)iw3_array_push(out);
	if (root == NULL)
	{
		set_err(err_out, "Out of memory.");
		return false;
	}
	memset(root, 0, sizeof *root);
	root->relative = iw3_string_empty();
	root->snapshot = root_snap;
	if (!root_snap.exists)
	{
		return true;
	}
	{
		uint8_t name_buf[IW3_PATH_CAP];
		root->actual_name = iw3_intern(stored_file_name(path, dd_slice_of(name_buf, sizeof name_buf)));
	}
	if (!root_snap.directory)
	{
		if (!digest_file(path, root->digest, err_out))
		{
			iw3_array_free(out);
			return false;
		}
	}
	else if (recursive)
	{
		if (!collect_tree_members(path, iw3_string_empty(), out, err_out))
		{
			iw3_array_free(out);
			return false;
		}
		if (out->count > 2)
		{
			iw3_array tail;
			iw3_array_init(&tail, sizeof(undo_member));
			(void)iw3_array_append(&tail,
			                       dd_view_of(out->p + sizeof(undo_member), (out->count - 1) * sizeof(undo_member)));
			(void)iw3_array_sort(&tail, cmp_members, NULL);
			memcpy(out->p + sizeof(undo_member), tail.p, tail.count * sizeof(undo_member));
			iw3_array_free(&tail);
		}
	}
	undo_snapshot verify;
	if (!snapshot_file(path, &verify) || !snapshot_eq(&verify, &root_snap))
	{
		iw3_array_free(out);
		set_err(err_out, "A protected path changed while it was inspected.");
		return false;
	}
	return true;
}

static bool flush_file(dd_string path, dd_slice_u8 err_out)
{
	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_WRITE;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;
	sys_file f;
	memset(&f, 0, sizeof f);
	dd_error err = {0};
	if (sys_file_open(path, mode, &f, &err) != DD_OK)
	{
		set_err(err_out, "Cannot flush a recovery copy to disk; the operation was refused.");
		return false;
	}
	dd_status st = sys_file_flush(&f, &err);
	sys_file_close(&f);
	if (st != DD_OK)
	{
		set_err(err_out, "Cannot flush a recovery copy to disk; the operation was refused.");
		return false;
	}
	return true;
}

static bool copy_one_file(dd_string from, dd_string to, dd_slice_u8 err_out)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	sys_transfer_options opts;
	memset(&opts, 0, sizeof opts);
	opts.fail_if_exists = true;
	sys_transfer_result res;
	memset(&res, 0, sizeof res);
	dd_error err = {0};
	dd_status st = sys_copy_file(from, to, &opts, &scratch, &res, &err);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		set_err(err_out, "Cannot secure an undo copy.");
		return false;
	}
	if (sys_path_set_attributes(to, 0, &err) != DD_OK)
	{
		set_err(err_out, "Cannot prepare the recovery copy for durable flushing.");
		return false;
	}
	return flush_file(to, err_out);
}

static bool copy_tree(dd_string source, dd_string destination, const iw3_array* expected, dd_slice_u8 err_out)
{
	const undo_member* root = (const undo_member*)iw3_array_at(expected, 0);
	if (!root->snapshot.directory)
	{
		if (!copy_one_file(source, destination, err_out))
		{
			return false;
		}
	}
	else
	{
		dd_error err = {0};
		if (sys_dir_create(destination, &err) != DD_OK)
		{
			set_err(err_out, "The recovery folder name was taken.");
			return false;
		}
		for (size_t i = 1; i < expected->count; ++i)
		{
			const undo_member* m = (const undo_member*)iw3_array_at(expected, i);
			char dst_buf[IW3_PATH_CAP];
			dd_string target = join_path(destination, m->relative, dd_slice_of(dst_buf, sizeof dst_buf));
			if (m->snapshot.directory)
			{
				if (sys_dir_create(target, &err) != DD_OK)
				{
					set_err(err_out, "A folder appeared in the destination during recovery.");
					return false;
				}
			}
			else
			{
				char src_buf[IW3_PATH_CAP];
				dd_string src = join_path(source, m->relative, dd_slice_of(src_buf, sizeof src_buf));
				if (!copy_one_file(src, target, err_out))
				{
					return false;
				}
			}
		}
	}

	iw3_array check;
	if (!compute_fingerprint(destination, true, &check, err_out))
	{
		return false;
	}
	bool match = same_content(expected, &check);
	iw3_array_free(&check);
	if (!match)
	{
		set_err(err_out, "The recovery copy does not match the original.");
		return false;
	}
	return true;
}

static bool restore_metadata(dd_string path, const iw3_array* original, dd_slice_u8 err_out)
{
	for (size_t rev = original->count; rev > 0; --rev)
	{
		const undo_member* m = (const undo_member*)iw3_array_at(original, rev - 1);
		char target_buf[IW3_PATH_CAP];
		dd_string target = m->relative.len == 0
		                       ? path
		                       : join_path(path, m->relative, dd_slice_of(target_buf, sizeof target_buf));
		dd_error err = {0};
		uint32_t attrs = m->snapshot.read_only ? SYS_ATTR_READ_ONLY : 0u;
		if (sys_path_set_times(target, SYS_TIME_UNSET, m->snapshot.modified, SYS_TIME_UNSET, &err) != DD_OK ||
		    sys_path_set_attributes(target, attrs, &err) != DD_OK)
		{
			set_err(err_out, "Content was restored, but the original attributes could not be restored.");
			return false;
		}
	}
	return true;
}

static bool write_record(dd_string folder, dd_string text, dd_slice_u8 err_out)
{
	char id_buf[32];
	dd_string id = unique_id(dd_slice_of(id_buf, sizeof id_buf));
	char name_buf[64];
	int n = snprintf(name_buf, sizeof name_buf, "record-%.*s.txt", (int)id.len, (const char*)id.p);
	if (n <= 0)
	{
		set_err(err_out, "Cannot create a durable undo recovery record.");
		return false;
	}
	char path_buf[IW3_PATH_CAP];
	dd_string path = join_path(folder, dd_string_make((const uint8_t*)name_buf, (size_t)n),
	                           dd_slice_of(path_buf, sizeof path_buf));

	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_WRITE;
	mode.disposition = SYS_CREATE_NEW;
	mode.share = SYS_SHARE_READ;
	sys_file f;
	memset(&f, 0, sizeof f);
	dd_error err = {0};
	if (sys_file_open(path, mode, &f, &err) != DD_OK)
	{
		set_err(err_out, "Cannot create a durable undo recovery record.");
		return false;
	}

	static const char header[] =
		"ImageWalker 3.0 recovery record (UTF-8)\r\n"
		"Automatic Undo is available only in the creating session. Never replay this record automatically.\r\n"
		"Recovery copies are retained without automatic deletion. Check current files before manual recovery.\r\n";
	size_t done = 0;
	dd_status st = sys_file_write_at(&f, 0, dd_view_of((const uint8_t*)header, sizeof(header) - 1), &done, &err);
	if (st == DD_OK && text.len > 0)
	{
		st = sys_file_write_at(&f, sizeof(header) - 1, dd_view_of(text.p, text.len), &done, &err);
	}
	if (st == DD_OK)
	{
		st = sys_file_flush(&f, &err);
	}
	sys_file_close(&f);
	if (st != DD_OK)
	{
		set_err(err_out, "Cannot flush the undo recovery record; no new mutation is permitted.");
		return false;
	}
	return true;
}

/* ---- Slots, entries, history --------------------------------------------------------------------------------- */

typedef struct undo_slot
{
	dd_string path;   /* interned */
	dd_string backup; /* interned */
	dd_string parent; /* interned */
	undo_snapshot parent_state;
	iw3_array before; /* undo_member */
	iw3_array after;  /* undo_member */
	bool directory_only;
	bool restored;
} undo_slot;

typedef struct undo_group
{
	iw3_array indices; /* size_t */
} undo_group;

typedef struct undo_entry
{
	dd_string description; /* interned */
	dd_string folder;      /* interned */
	iw3_array slots;       /* undo_slot */
	iw3_array groups;      /* undo_group */
} undo_entry;

struct iw3_undo_history
{
	dd_string root; /* interned */
	sys_mutex mutex;
	iw3_array entries; /* undo_entry* */
	bool active;
};

struct iw3_undo_batch
{
	iw3_shared shared; /* IW3_SHARED_UNDO_BATCH */
	iw3_undo_history* history;
	undo_entry* entry;
	iw3_hash lookup; /* path hash -> slot index */
	bool finished;
	bool started;
};

static void slot_free(undo_slot* s)
{
	iw3_array_free(&s->before);
	iw3_array_free(&s->after);
}

static void entry_destroy(undo_entry* e)
{
	if (e == NULL)
	{
		return;
	}
	for (size_t i = 0; i < e->slots.count; ++i)
	{
		slot_free((undo_slot*)iw3_array_at(&e->slots, i));
	}
	iw3_array_free(&e->slots);
	for (size_t i = 0; i < e->groups.count; ++i)
	{
		undo_group* g = (undo_group*)iw3_array_at(&e->groups, i);
		iw3_array_free(&g->indices);
	}
	iw3_array_free(&e->groups);
	dd_free(iw3_alloc_process(), e, sizeof(undo_entry));
}

void iw3_undo_report_init(iw3_undo_report* report)
{
	memset(report, 0, sizeof *report);
	iw3_array_init(&report->details, sizeof(dd_string));
	iw3_array_init(&report->folders, sizeof(dd_string));
}

void iw3_undo_report_free(iw3_undo_report* report)
{
	iw3_array_free(&report->details);
	iw3_array_free(&report->folders);
}

dd_string iw3_undo_report_summary(const iw3_undo_report* report, dd_slice_u8 out)
{
	if (out.len == 0)
	{
		return iw3_string_empty();
	}
	char buf[IW3_LINE_CAP];
	int n = snprintf(buf, sizeof buf, "%zu paths restored, %zu conflicting bundles, %zu failed bundles.",
	                 report->restored, report->conflicts, report->failed);
	dd_string res = n > 0 ? iw3_text_copy(out, dd_string_make((const uint8_t*)buf, (size_t)n)) : iw3_string_empty();
	for (size_t i = 0; i < report->details.count; ++i)
	{
		const dd_string* d = (const dd_string*)iw3_array_at(&report->details, i);
		res = iw3_text_append(out, iw3_cs("\r\n"));
		res = iw3_text_append(out, *d);
	}
	return res;
}

iw3_undo_history* iw3_undo_history_create(dd_string root, dd_error* error)
{
	(void)error;
	if (root.len == 0)
	{
		return NULL;
	}
	char norm_buf[IW3_PATH_CAP];
	dd_string norm = normalize_path(root, dd_slice_of(norm_buf, sizeof norm_buf));
	iw3_undo_history* h = (iw3_undo_history*)dd_alloc(iw3_alloc_process(), sizeof(iw3_undo_history));
	if (h == NULL)
	{
		return NULL;
	}
	memset(h, 0, sizeof *h);
	h->root = iw3_intern(norm);
	iw3_array_init(&h->entries, sizeof(undo_entry*));
	return h;
}

void iw3_undo_history_destroy(iw3_undo_history* history)
{
	if (history == NULL)
	{
		return;
	}
	for (size_t i = 0; i < history->entries.count; ++i)
	{
		undo_entry** ep = (undo_entry**)iw3_array_at(&history->entries, i);
		entry_destroy(*ep);
	}
	iw3_array_free(&history->entries);
	dd_free(iw3_alloc_process(), history, sizeof(iw3_undo_history));
}

static void batch_release_fn(iw3_shared* s)
{
	iw3_undo_batch* b = (iw3_undo_batch*)s;
	if (!b->finished && b->started)
	{
		char err[IW3_LINE_CAP];
		if (!iw3_undo_batch_finish(b, dd_slice_of(err, sizeof err)))
		{
			iw3_log(iw3_cs("undo"), iw3_cs(err));
		}
	}
	iw3_hash_free(&b->lookup);
	if (b->entry != NULL)
	{
		entry_destroy(b->entry);
		b->entry = NULL;
	}
}

iw3_undo_batch* iw3_undo_history_begin(iw3_undo_history* history, dd_string description)
{
	if (history == NULL)
	{
		return NULL;
	}
	iw3_undo_batch* b = (iw3_undo_batch*)iw3_shared_alloc(sizeof(iw3_undo_batch), IW3_SHARED_UNDO_BATCH,
	                                                      batch_release_fn);
	if (b == NULL)
	{
		return NULL;
	}
	b->entry = (undo_entry*)dd_alloc(iw3_alloc_process(), sizeof(undo_entry));
	if (b->entry == NULL)
	{
		iw3_shared_release(&b->shared);
		return NULL;
	}
	memset(b->entry, 0, sizeof *b->entry);
	b->entry->description = iw3_intern(description);
	iw3_array_init(&b->entry->slots, sizeof(undo_slot));
	iw3_array_init(&b->entry->groups, sizeof(undo_group));
	iw3_hash_init(&b->lookup);
	b->history = history;
	return b;
}

const iw3_undo_batch* iw3_undo_batch_retain(const iw3_undo_batch* batch)
{
	return batch != NULL ? (const iw3_undo_batch*)iw3_shared_retain(&batch->shared) : NULL;
}

void iw3_undo_batch_release(const iw3_undo_batch* batch)
{
	if (batch != NULL)
	{
		iw3_shared_release(&batch->shared);
	}
}

dd_string iw3_undo_batch_recovery_folder(const iw3_undo_batch* batch)
{
	return (batch != NULL && batch->entry != NULL) ? batch->entry->folder : iw3_string_empty();
}

static bool protect_impl(iw3_undo_batch* b, dd_view_string targets, bool directory_only, dd_slice_u8 err_out)
{
	if (b == NULL || b->finished)
	{
		set_err(err_out, "Undo protection failed before writing: This undo batch has already finished.");
		return false;
	}
	if (!b->started)
	{
		sys_mutex_lock_exclusive(&b->history->mutex);
		if (b->history->active)
		{
			sys_mutex_unlock_exclusive(&b->history->mutex);
			set_err(err_out, "Undo protection failed before writing: Another file operation or Undo is still active.");
			return false;
		}
		if (!no_links(b->history->root, err_out))
		{
			sys_mutex_unlock_exclusive(&b->history->mutex);
			return false;
		}
		dd_error err = {0};
		if (sys_dir_create_chain(b->history->root, &err) != DD_OK)
		{
			sys_mutex_unlock_exclusive(&b->history->mutex);
			set_err(err_out, "Undo protection failed before writing: Cannot create the undo root folder.");
			return false;
		}
		char id_buf[32];
		dd_string id = unique_id(dd_slice_of(id_buf, sizeof id_buf));
		char op_buf[64];
		int n = snprintf(op_buf, sizeof op_buf, "operation-%.*s", (int)id.len, (const char*)id.p);
		char folder_buf[IW3_PATH_CAP];
		dd_string folder = join_path(b->history->root, dd_string_make((const uint8_t*)op_buf, (size_t)n),
		                             dd_slice_of(folder_buf, sizeof folder_buf));
		if (sys_dir_create(folder, &err) != DD_OK)
		{
			sys_mutex_unlock_exclusive(&b->history->mutex);
			set_err(err_out, "Undo protection failed before writing: Cannot create the undo recovery folder.");
			return false;
		}
		b->entry->folder = iw3_intern(folder);
		char rec_buf[IW3_LINE_CAP];
		iw3_text_copy(dd_slice_of(rec_buf, sizeof rec_buf), iw3_cs("Begin: "));
		dd_string rec = iw3_text_append(dd_slice_of(rec_buf, sizeof rec_buf), b->entry->description);
		rec = iw3_text_append(dd_slice_of(rec_buf, sizeof rec_buf), iw3_cs("\r\n"));
		if (!write_record(b->entry->folder, rec, err_out))
		{
			sys_mutex_unlock_exclusive(&b->history->mutex);
			return false;
		}
		b->history->active = true;
		b->started = true;
		sys_mutex_unlock_exclusive(&b->history->mutex);
	}

	for (size_t i = 0; i < targets.len; ++i)
	{
		char norm_buf[IW3_PATH_CAP];
		dd_string path = normalize_path(targets.p[i], dd_slice_of(norm_buf, sizeof norm_buf));
		uint64_t key = path_hash(path);
		uint64_t existing = 0;
		if (iw3_hash_get(&b->lookup, key, &existing))
		{
			const undo_slot* s = (const undo_slot*)iw3_array_at(&b->entry->slots, (size_t)existing);
			if (s->directory_only != directory_only)
			{
				set_err(err_out, "A path cannot be recorded as both a directory node and a complete tree.");
				return false;
			}
			continue;
		}
		if (path_equal(path, b->history->root) || path_contains(path, b->history->root) ||
		    path_contains(b->history->root, path))
		{
			set_err(err_out, "An operation cannot change the application undo storage.");
			return false;
		}

		undo_slot slot;
		memset(&slot, 0, sizeof slot);
		slot.path = iw3_intern(path);
		slot.directory_only = directory_only;
		if (!compute_fingerprint(slot.path, !directory_only, &slot.before, err_out))
		{
			return false;
		}
		const undo_member* root = (const undo_member*)iw3_array_at(&slot.before, 0);
		if (directory_only && root->snapshot.exists && !root->snapshot.directory)
		{
			slot_free(&slot);
			set_err(err_out, "A directory node is occupied by a file.");
			return false;
		}
		iw3_array_init(&slot.after, sizeof(undo_member));
		if (iw3_array_copy(&slot.after, &slot.before) != DD_OK)
		{
			slot_free(&slot);
			set_err(err_out, "Out of memory.");
			return false;
		}
		if (root->snapshot.exists)
		{
			char name_buf[64];
			int n = snprintf(name_buf, sizeof name_buf, "%zu-original", b->entry->slots.count);
			char bak_buf[IW3_PATH_CAP];
			dd_string bak = join_path(b->entry->folder, dd_string_make((const uint8_t*)name_buf, (size_t)n),
			                          dd_slice_of(bak_buf, sizeof bak_buf));
			slot.backup = iw3_intern(bak);
			if (!copy_tree(slot.path, slot.backup, &slot.before, err_out))
			{
				slot_free(&slot);
				return false;
			}
			iw3_array check;
			if (!compute_fingerprint(slot.path, !directory_only, &check, err_out))
			{
				slot_free(&slot);
				return false;
			}
			bool same = fingerprint_eq(&check, &slot.before);
			iw3_array_free(&check);
			if (!same)
			{
				slot_free(&slot);
				set_err(err_out, "An original changed while its recovery copy was secured.");
				return false;
			}
		}

		if (!write_record(b->entry->folder, iw3_cs("Prepared before mutation\r\n"), err_out))
		{
			slot_free(&slot);
			return false;
		}
		size_t idx = b->entry->slots.count;
		undo_slot* pushed = (undo_slot*)iw3_array_push(&b->entry->slots);
		if (pushed == NULL || iw3_hash_put(&b->lookup, key, (uint64_t)idx) != DD_OK)
		{
			slot_free(&slot);
			set_err(err_out, "Out of memory.");
			return false;
		}
		*pushed = slot;
	}
	return true;
}

bool iw3_undo_batch_protect(iw3_undo_batch* batch, dd_view_string paths, dd_slice_u8 err_out)
{
	return protect_impl(batch, paths, false, err_out);
}

bool iw3_undo_batch_protect_directory(iw3_undo_batch* batch, dd_string path, dd_slice_u8 err_out)
{
	dd_view_string v;
	v.p = &path;
	v.len = 1;
	return protect_impl(batch, v, true, err_out);
}

static bool remove_empty_directory(dd_string path, const undo_snapshot* expected, dd_slice_u8 err_out)
{
	if (!no_links(path, err_out))
	{
		return false;
	}
	undo_snapshot current;
	if (!snapshot_file(path, &current) || !current.exists || !current.directory || current.volume != expected->volume ||
	    current.identity != expected->identity || current.read_only != expected->read_only)
	{
		set_err(err_out, "The directory changed before removal; it was retained.");
		return false;
	}
	dd_error err = {0};
	if (sys_dir_remove(path, &err) != DD_OK)
	{
		set_err(err_out, "Directory retained (it may contain unrelated or conflicting files).");
		return false;
	}
	return true;
}

bool iw3_undo_batch_remove_directory(iw3_undo_batch* batch, dd_string path, dd_slice_u8 err_out)
{
	if (!iw3_undo_batch_protect_directory(batch, path, err_out))
	{
		return false;
	}
	char norm_buf[IW3_PATH_CAP];
	dd_string norm = normalize_path(path, dd_slice_of(norm_buf, sizeof norm_buf));
	uint64_t idx = 0;
	if (!iw3_hash_get(&batch->lookup, path_hash(norm), &idx))
	{
		set_err(err_out, "The directory was not protected.");
		return false;
	}
	const undo_slot* slot = (const undo_slot*)iw3_array_at(&batch->entry->slots, (size_t)idx);
	const undo_member* root = (const undo_member*)iw3_array_at(&slot->before, 0);
	if (!root->snapshot.exists)
	{
		set_err(err_out, "The source directory was not present when protected.");
		return false;
	}
	if (!remove_empty_directory(slot->path, &root->snapshot, err_out))
	{
		return false;
	}
	dd_view_string v;
	v.p = &slot->path;
	v.len = 1;
	return iw3_undo_batch_completed(batch, v, err_out);
}

static bool validate_impl(const iw3_undo_batch* b, dd_view_string paths, bool completed_state, dd_slice_u8 err_out)
{
	if (b == NULL)
	{
		return false;
	}
	for (size_t i = 0; i < paths.len; ++i)
	{
		char norm_buf[IW3_PATH_CAP];
		dd_string norm = normalize_path(paths.p[i], dd_slice_of(norm_buf, sizeof norm_buf));
		uint64_t idx = 0;
		if (!iw3_hash_get(&b->lookup, path_hash(norm), &idx))
		{
			set_err(err_out, "The file was not protected before mutation.");
			return false;
		}
		const undo_slot* slot = (const undo_slot*)iw3_array_at(&b->entry->slots, (size_t)idx);
		iw3_array cur;
		if (!compute_fingerprint(slot->path, !slot->directory_only, &cur, err_out))
		{
			return false;
		}
		bool same = fingerprint_eq(&cur, completed_state ? &slot->after : &slot->before);
		iw3_array_free(&cur);
		if (!same)
		{
			set_err(err_out, "A protected file changed; the operation was refused.");
			return false;
		}
		if (completed_state)
		{
			undo_snapshot parent;
			if (!snapshot_file(slot->parent, &parent) || !parent.exists || !parent.directory ||
			    parent.volume != slot->parent_state.volume || parent.identity != slot->parent_state.identity)
			{
				set_err(err_out, "A completed file's parent changed; the operation was refused.");
				return false;
			}
		}
	}
	return true;
}

bool iw3_undo_batch_validate_before(const iw3_undo_batch* batch, dd_view_string paths, dd_slice_u8 err_out)
{
	return validate_impl(batch, paths, false, err_out);
}

bool iw3_undo_batch_validate_completed(const iw3_undo_batch* batch, dd_view_string paths, dd_slice_u8 err_out)
{
	return validate_impl(batch, paths, true, err_out);
}

static bool array_contains_size(const iw3_array* a, size_t val)
{
	for (size_t i = 0; i < a->count; ++i)
	{
		if (*(const size_t*)iw3_array_at(a, i) == val)
		{
			return true;
		}
	}
	return false;
}

bool iw3_undo_batch_completed(iw3_undo_batch* batch, dd_view_string paths, dd_slice_u8 err_out)
{
	return iw3_undo_batch_completed_mutated(batch, paths, paths, err_out);
}

bool iw3_undo_batch_completed_mutated(iw3_undo_batch* batch, dd_view_string bundle_paths, dd_view_string mutated_paths,
                                      dd_slice_u8 err_out)
{
	if (batch == NULL || !batch->started || batch->finished)
	{
		set_err(err_out, "No prepared undo batch exists.");
		return false;
	}
	iw3_array group;
	iw3_array_init(&group, sizeof(size_t));
	iw3_array mutated;
	iw3_array_init(&mutated, sizeof(size_t));

	for (size_t i = 0; i < bundle_paths.len; ++i)
	{
		char norm_buf[IW3_PATH_CAP];
		dd_string norm = normalize_path(bundle_paths.p[i], dd_slice_of(norm_buf, sizeof norm_buf));
		uint64_t idx = 0;
		if (!iw3_hash_get(&batch->lookup, path_hash(norm), &idx))
		{
			iw3_array_free(&group);
			iw3_array_free(&mutated);
			set_err(err_out, "A completed path was not protected before mutation.");
			return false;
		}
		if (!array_contains_size(&group, (size_t)idx))
		{
			size_t* p = (size_t*)iw3_array_push(&group);
			if (p != NULL)
			{
				*p = (size_t)idx;
			}
		}
	}
	for (size_t i = 0; i < mutated_paths.len; ++i)
	{
		char norm_buf[IW3_PATH_CAP];
		dd_string norm = normalize_path(mutated_paths.p[i], dd_slice_of(norm_buf, sizeof norm_buf));
		uint64_t idx = 0;
		if (!iw3_hash_get(&batch->lookup, path_hash(norm), &idx))
		{
			iw3_array_free(&group);
			iw3_array_free(&mutated);
			set_err(err_out, "A completed path was not protected before mutation.");
			return false;
		}
		if (!array_contains_size(&group, (size_t)idx))
		{
			size_t* p = (size_t*)iw3_array_push(&group);
			if (p != NULL)
			{
				*p = (size_t)idx;
			}
		}
		if (!array_contains_size(&mutated, (size_t)idx))
		{
			size_t* p = (size_t*)iw3_array_push(&mutated);
			if (p != NULL)
			{
				*p = (size_t)idx;
			}
		}
	}

	if (group.count > 1)
	{
		for (size_t i = 0; i < group.count; ++i)
		{
			size_t idx = *(const size_t*)iw3_array_at(&group, i);
			const undo_slot* s = (const undo_slot*)iw3_array_at(&batch->entry->slots, idx);
			if (s->directory_only)
			{
				iw3_array_free(&group);
				iw3_array_free(&mutated);
				set_err(err_out, "Directory nodes must be completed separately from file bundles.");
				return false;
			}
		}
	}

	for (size_t i = 0; i < mutated.count; ++i)
	{
		size_t idx = *(const size_t*)iw3_array_at(&mutated, i);
		undo_slot* slot = (undo_slot*)iw3_array_at(&batch->entry->slots, idx);
		iw3_array next_after;
		if (!compute_fingerprint(slot->path, !slot->directory_only, &next_after, err_out))
		{
			iw3_array_free(&group);
			iw3_array_free(&mutated);
			return false;
		}
		iw3_array_free(&slot->after);
		slot->after = next_after;

		const undo_member* b0 = (const undo_member*)iw3_array_at(&slot->before, 0);
		const undo_member* a0 = (const undo_member*)iw3_array_at(&slot->after, 0);
		if (slot->directory_only && b0->snapshot.exists == a0->snapshot.exists)
		{
			iw3_array_free(&group);
			iw3_array_free(&mutated);
			set_err(err_out, "Directory-node undo records only creation or removal, not a merged tree.");
			return false;
		}

		char par_buf[IW3_PATH_CAP];
		dd_string par = normalize_path(sys_path_folder(slot->path), dd_slice_of(par_buf, sizeof par_buf));
		undo_snapshot psnap;
		bool ok = snapshot_file(par, &psnap);
		while (ok && !psnap.exists)
		{
			dd_string next_par = sys_path_folder(par);
			if (next_par.len == 0 || next_par.len == par.len)
			{
				break;
			}
			par = normalize_path(next_par, dd_slice_of(par_buf, sizeof par_buf));
			ok = snapshot_file(par, &psnap);
		}
		if (!ok || !psnap.exists || !psnap.directory)
		{
			iw3_array_free(&group);
			iw3_array_free(&mutated);
			set_err(err_out, "Cannot verify a completed file's parent folder.");
			return false;
		}
		slot->parent = iw3_intern(par);
		slot->parent_state = psnap;
	}
	iw3_array_free(&mutated);

	if (group.count > 0)
	{
		undo_group* g = (undo_group*)iw3_array_push(&batch->entry->groups);
		if (g != NULL)
		{
			*g = (undo_group){group};
		}
		else
		{
			iw3_array_free(&group);
		}
	}
	else
	{
		iw3_array_free(&group);
	}
	return write_record(batch->entry->folder, iw3_cs("Bundle completed; current-session Undo candidate.\r\n"), err_out);
}

static uint32_t group_phase(const undo_entry* entry, const undo_group* g)
{
	size_t idx = *(const size_t*)iw3_array_at(&g->indices, 0);
	const undo_slot* s = (const undo_slot*)iw3_array_at(&entry->slots, idx);
	if (!s->directory_only)
	{
		return 1;
	}
	const undo_member* b0 = (const undo_member*)iw3_array_at(&s->before, 0);
	return b0->snapshot.exists ? 0u : 2u;
}

static int32_t cmp_groups(void* ctx, const void* a_ptr, const void* b_ptr)
{
	const undo_entry* entry = (const undo_entry*)ctx;
	const undo_group* a = (const undo_group*)a_ptr;
	const undo_group* b = (const undo_group*)b_ptr;
	uint32_t pa = group_phase(entry, a);
	uint32_t pb = group_phase(entry, b);
	if (pa != pb)
	{
		return pa < pb ? -1 : 1;
	}
	size_t ia = *(const size_t*)iw3_array_at(&a->indices, 0);
	size_t ib = *(const size_t*)iw3_array_at(&b->indices, 0);
	size_t la = ((const undo_slot*)iw3_array_at(&entry->slots, ia))->path.len;
	size_t lb = ((const undo_slot*)iw3_array_at(&entry->slots, ib))->path.len;
	if (pa == 0)
	{
		return la < lb ? -1 : (la > lb ? 1 : 0);
	}
	return la > lb ? -1 : (la < lb ? 1 : 0);
}

bool iw3_undo_batch_finish(iw3_undo_batch* batch, dd_slice_u8 err_out)
{
	if (batch == NULL || batch->finished)
	{
		return true;
	}
	batch->finished = true;
	if (!batch->started)
	{
		return true;
	}

	sys_mutex_lock_exclusive(&batch->history->mutex);
	batch->history->active = false;
	undo_entry* entry = batch->entry;

	for (size_t i = 0; i < entry->groups.count; ++i)
	{
		for (size_t j = i + 1; j < entry->groups.count;)
		{
			undo_group* gi = (undo_group*)iw3_array_at(&entry->groups, i);
			undo_group* gj = (undo_group*)iw3_array_at(&entry->groups, j);
			bool shared = false;
			for (size_t k = 0; k < gj->indices.count; ++k)
			{
				size_t idx = *(const size_t*)iw3_array_at(&gj->indices, k);
				if (array_contains_size(&gi->indices, idx))
				{
					shared = true;
					break;
				}
			}
			if (!shared)
			{
				++j;
				continue;
			}
			for (size_t k = 0; k < gj->indices.count; ++k)
			{
				size_t idx = *(const size_t*)iw3_array_at(&gj->indices, k);
				if (!array_contains_size(&gi->indices, idx))
				{
					size_t* p = (size_t*)iw3_array_push(&gi->indices);
					if (p != NULL)
					{
						*p = idx;
					}
				}
			}
			iw3_array_free(&gj->indices);
			iw3_array_remove(&entry->groups, j);
			j = i + 1;
		}
	}

	for (size_t i = 0; i < entry->groups.count;)
	{
		undo_group* g = (undo_group*)iw3_array_at(&entry->groups, i);
		bool all_unchanged = true;
		for (size_t k = 0; k < g->indices.count; ++k)
		{
			size_t idx = *(const size_t*)iw3_array_at(&g->indices, k);
			const undo_slot* s = (const undo_slot*)iw3_array_at(&entry->slots, idx);
			if (!fingerprint_eq(&s->before, &s->after))
			{
				all_unchanged = false;
				break;
			}
		}
		if (all_unchanged)
		{
			iw3_array_free(&g->indices);
			iw3_array_remove(&entry->groups, i);
		}
		else
		{
			++i;
		}
	}

	for (size_t i = 0; i < entry->slots.count; ++i)
	{
		undo_slot* s = (undo_slot*)iw3_array_at(&entry->slots, i);
		s->restored = fingerprint_eq(&s->before, &s->after);
	}

	(void)iw3_array_sort(&entry->groups, cmp_groups, entry);
	if (entry->groups.count > 0)
	{
		undo_entry** pushed = (undo_entry**)iw3_array_push(&batch->history->entries);
		if (pushed != NULL)
		{
			*pushed = entry;
			batch->entry = NULL;
		}
	}
	bool ok = write_record(entry->folder,
	                       iw3_cs("Batch finished; failed/unreached bundles are not eligible for Undo.\r\n"), err_out);
	sys_mutex_unlock_exclusive(&batch->history->mutex);
	return ok;
}

/* ---- Transfer file ------------------------------------------------------------------------------------------- */

iw3_undo_transfer_result iw3_undo_transfer_file(iw3_undo_batch* batch, dd_string source, dd_string destination,
                                                bool move, bool overwrite, iw3_undo_guard_fn before_commit,
                                                void* before_commit_ctx, iw3_undo_guard_fn before_source_delete,
                                                void* before_source_delete_ctx)
{
	iw3_undo_transfer_result res;
	memset(&res, 0, sizeof res);
	res.status = DD_OK;

	dd_string prot[2] = {source, destination};
	dd_view_string prot_view = {prot, move ? 2u : 1u};
	if (!move)
	{
		prot[0] = destination;
	}
	if (!iw3_undo_batch_protect(batch, prot_view, dd_slice_of(res.detail, sizeof res.detail)))
	{
		res.status = DD_REFUSED;
		return res;
	}

	undo_snapshot orig, src_par, dst_par;
	if (!snapshot_file(source, &orig) || !orig.exists || orig.directory ||
	    !snapshot_file(sys_path_folder(source), &src_par) || !src_par.exists ||
	    !snapshot_file(sys_path_folder(destination), &dst_par) || !dst_par.exists)
	{
		res.status = DD_NOT_FOUND;
		iw3_text_copy(dd_slice_of(res.detail, sizeof res.detail),
		              iw3_cs("A transfer file or parent cannot be inspected."));
		return res;
	}

	bool copy_then_delete = move && (before_source_delete != NULL || orig.volume != dst_par.volume);

	undo_snapshot cur_orig, cur_src_par, cur_dst_par;
	if (!snapshot_file(source, &cur_orig) || !snapshot_eq(&cur_orig, &orig) ||
	    !snapshot_file(sys_path_folder(source), &cur_src_par) || cur_src_par.volume != src_par.volume ||
	    cur_src_par.identity != src_par.identity || !snapshot_file(sys_path_folder(destination), &cur_dst_par) ||
	    cur_dst_par.volume != dst_par.volume || cur_dst_par.identity != dst_par.identity)
	{
		res.status = DD_CHANGED;
		iw3_text_copy(dd_slice_of(res.detail, sizeof res.detail),
		              iw3_cs("A transfer source or parent changed before commit."));
		return res;
	}
	if (before_commit != NULL && !before_commit(before_commit_ctx))
	{
		res.status = DD_CANCELLED;
		return res;
	}
	if (!iw3_undo_batch_validate_before(batch, prot_view, dd_slice_of(res.detail, sizeof res.detail)))
	{
		res.status = DD_CHANGED;
		return res;
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	sys_transfer_options opts;
	memset(&opts, 0, sizeof opts);
	opts.fail_if_exists = !overwrite;
	sys_transfer_result tr;
	memset(&tr, 0, sizeof tr);
	dd_error err = {0};
	res.status = (move && !copy_then_delete) ? sys_move_item(source, destination, &opts, &scratch, &tr, &err)
	                                         : sys_copy_file(source, destination, &opts, &scratch, &tr, &err);
	dd_arena_free(&scratch);
	if (res.status != DD_OK)
	{
		iw3_text_copy(dd_slice_of(res.detail, sizeof res.detail), iw3_cs(err.text));
		return res;
	}

	res.destination_completed = true;
	res.source_removed = move && !copy_then_delete;
	dd_view_string comp = res.source_removed ? prot_view : (dd_view_string){&destination, 1u};
	if (!iw3_undo_batch_completed(batch, comp, dd_slice_of(res.detail, sizeof res.detail)))
	{
		res.status = DD_IO;
		return res;
	}

	if (copy_then_delete)
	{
		if (before_source_delete != NULL && !before_source_delete(before_source_delete_ctx))
		{
			res.status = DD_CANCELLED;
			iw3_text_copy(dd_slice_of(res.detail, sizeof res.detail),
			              iw3_cs("The destination was copied, but removing the source was refused."));
			return res;
		}
		uint8_t from_d[IW3_SHA256_BYTES], to_d[IW3_SHA256_BYTES];
		undo_snapshot par_now;
		dd_view_string src_v = {&source, 1u};
		dd_view_string dst_v = {&destination, 1u};
		if (!digest_file(source, from_d, dd_slice_of(res.detail, sizeof res.detail)) ||
		    !digest_file(destination, to_d, dd_slice_of(res.detail, sizeof res.detail)) ||
		    memcmp(from_d, to_d, IW3_SHA256_BYTES) != 0 || !snapshot_file(sys_path_folder(source), &par_now) ||
		    par_now.volume != src_par.volume || par_now.identity != src_par.identity ||
		    !iw3_undo_batch_validate_before(batch, src_v, dd_slice_of(res.detail, sizeof res.detail)) ||
		    !iw3_undo_batch_validate_completed(batch, dst_v, dd_slice_of(res.detail, sizeof res.detail)))
		{
			res.status = DD_CHANGED;
			iw3_text_copy(dd_slice_of(res.detail, sizeof res.detail),
			              iw3_cs("The destination was copied, but the source or completed destination changed before "
			                     "source removal."));
			return res;
		}
		if (sys_path_delete(source, &err) != DD_OK)
		{
			res.status = DD_IO;
			iw3_text_copy(dd_slice_of(res.detail, sizeof res.detail),
			              iw3_cs("The destination was copied, but the source could not be removed."));
			return res;
		}
		res.source_removed = true;
		if (!iw3_undo_batch_completed_mutated(batch, prot_view, src_v, dd_slice_of(res.detail, sizeof res.detail)))
		{
			res.status = DD_IO;
		}
	}
	return res;
}

/* ---- History undo -------------------------------------------------------------------------------------------- */

bool iw3_undo_history_can_undo(const iw3_undo_history* history)
{
	if (history == NULL)
	{
		return false;
	}
	if (!sys_mutex_try_lock_exclusive((sys_mutex*)(uintptr_t)&history->mutex))
	{
		return false;
	}
	bool res = !history->active && history->entries.count > 0;
	sys_mutex_unlock_exclusive((sys_mutex*)(uintptr_t)&history->mutex);
	return res;
}

bool iw3_undo_history_matches_last(const iw3_undo_history* history, dd_string recovery_folder)
{
	if (history == NULL || recovery_folder.len == 0 ||
	    !sys_mutex_try_lock_exclusive((sys_mutex*)(uintptr_t)&history->mutex))
	{
		return false;
	}
	bool match = false;
	if (history->entries.count > 0)
	{
		const undo_entry* entry = *(const undo_entry* const*)iw3_array_last(&history->entries);
		match = iw3_path_equal(entry->folder, recovery_folder);
	}
	sys_mutex_unlock_exclusive((sys_mutex*)(uintptr_t)&history->mutex);
	return match;
}

dd_string iw3_undo_history_description(const iw3_undo_history* history, dd_slice_u8 out)
{
	if (out.len == 0)
	{
		return iw3_string_empty();
	}
	out.p[0] = '\0';
	if (history == NULL)
	{
		return iw3_string_empty();
	}
	if (!sys_mutex_try_lock_exclusive((sys_mutex*)(uintptr_t)&history->mutex))
	{
		return iw3_string_empty();
	}
	dd_string res = iw3_string_empty();
	if (history->entries.count > 0)
	{
		const undo_entry* e = *(const undo_entry* const*)iw3_array_last(&history->entries);
		res = iw3_text_copy(out, e->description);
	}
	sys_mutex_unlock_exclusive((sys_mutex*)(uintptr_t)&history->mutex);
	return res;
}

dd_string iw3_undo_history_root(const iw3_undo_history* history)
{
	return history != NULL ? history->root : iw3_string_empty();
}

static bool verified_restoration(const iw3_array* original, const iw3_array* restored)
{
	if (original->count != restored->count)
	{
		return false;
	}
	for (size_t i = 0; i < original->count; ++i)
	{
		undo_member exp = *(const undo_member*)iw3_array_at(original, i);
		const undo_member* got = (const undo_member*)iw3_array_at(restored, i);
		exp.snapshot.identity = got->snapshot.identity;
		if (!member_eq(&exp, got))
		{
			return false;
		}
	}
	return true;
}

static dd_string relative_below(dd_string parent, dd_string child)
{
	if (parent.len == 0)
	{
		return child;
	}
	if (child.len <= parent.len)
	{
		return iw3_string_empty();
	}
	size_t off = parent.len;
	while (off < child.len && (child.p[off] == '/' || child.p[off] == '\\'))
	{
		++off;
	}
	return dd_string_make(child.p + off, child.len - off);
}

static void subtree(const iw3_array* tree, dd_string relative, iw3_array* out)
{
	iw3_array_init(out, sizeof(undo_member));
	if (relative.len == 0)
	{
		(void)iw3_array_copy(out, tree);
		return;
	}
	const undo_member* root = NULL;
	for (size_t i = 0; i < tree->count; ++i)
	{
		const undo_member* m = (const undo_member*)iw3_array_at(tree, i);
		if (path_equal(m->relative, relative))
		{
			root = m;
			break;
		}
	}
	if (root == NULL)
	{
		undo_member empty;
		memset(&empty, 0, sizeof empty);
		(void)iw3_array_push(out);
		if (out->count > 0)
		{
			*(undo_member*)iw3_array_at(out, 0) = empty;
		}
		return;
	}
	undo_member first = *root;
	first.actual_name = iw3_intern(sys_path_file_name(root->relative));
	first.relative = iw3_string_empty();
	undo_member* pushed = (undo_member*)iw3_array_push(out);
	if (pushed == NULL)
	{
		return;
	}
	*pushed = first;
	if (root->snapshot.directory)
	{
		for (size_t i = 0; i < tree->count; ++i)
		{
			const undo_member* m = (const undo_member*)iw3_array_at(tree, i);
			if (path_equal(root->relative, m->relative) || !path_contains(root->relative, m->relative))
			{
				continue;
			}
			undo_member child = *m;
			child.relative = iw3_intern(relative_below(root->relative, m->relative));
			undo_member* cp = (undo_member*)iw3_array_push(out);
			if (cp != NULL)
			{
				*cp = child;
			}
		}
	}
}

static void rebase_restored_slot(undo_slot* earlier, const undo_slot* restored_slot, const iw3_array* restored)
{
	if (earlier->restored)
	{
		return;
	}
	const bool exact = path_equal(earlier->path, restored_slot->path);
	const undo_member* rb0 = (const undo_member*)iw3_array_at(&restored_slot->before, 0);
	if (!exact && (!rb0->snapshot.directory || !path_contains(restored_slot->path, earlier->path)))
	{
		return;
	}
	const dd_string relative = exact ? iw3_string_empty() : relative_below(restored_slot->path, earlier->path);
	iw3_array original_child;
	iw3_array restored_child;
	subtree(&restored_slot->before, relative, &original_child);
	subtree(restored, relative, &restored_child);

	if (earlier->directory_only)
	{
		if (earlier->after.count != 1 || original_child.count == 0 || restored_child.count == 0)
		{
			iw3_array_free(&original_child);
			iw3_array_free(&restored_child);
			return;
		}
		undo_member exp_node = *(const undo_member*)iw3_array_at(&earlier->after, 0);
		undo_member orig_node = *(const undo_member*)iw3_array_at(&original_child, 0);
		undo_member rest_node = *(const undo_member*)iw3_array_at(&restored_child, 0);
		undo_member* nodes[3] = {&exp_node, &orig_node, &rest_node};
		for (size_t i = 0; i < 3; ++i)
		{
			if (nodes[i]->snapshot.exists && !nodes[i]->snapshot.directory)
			{
				iw3_array_free(&original_child);
				iw3_array_free(&restored_child);
				return;
			}
			nodes[i]->snapshot.modified = 0;
			nodes[i]->snapshot.size = 0;
		}
		undo_member orig_cmp = orig_node;
		orig_cmp.snapshot.identity = rest_node.snapshot.identity;
		if (!member_eq(&exp_node, &orig_node) || !member_eq(&orig_cmp, &rest_node))
		{
			iw3_array_free(&original_child);
			iw3_array_free(&restored_child);
			return;
		}
		restored_child.count = 1;
	}
	else if (!fingerprint_eq(&earlier->after, &original_child) ||
	         !verified_restoration(&original_child, &restored_child))
	{
		iw3_array_free(&original_child);
		iw3_array_free(&restored_child);
		return;
	}
	iw3_array_free(&original_child);

	if (path_equal(earlier->parent, restored_slot->path) || path_contains(restored_slot->path, earlier->parent))
	{
		const dd_string parent_rel = relative_below(restored_slot->path, earlier->parent);
		iw3_array old_parent;
		iw3_array new_parent;
		subtree(&restored_slot->before, parent_rel, &old_parent);
		subtree(restored, parent_rel, &new_parent);
		const undo_snapshot* orig_p = &((const undo_member*)iw3_array_at(&old_parent, 0))->snapshot;
		const bool p_ok = orig_p->exists && orig_p->directory && earlier->parent_state.volume == orig_p->volume &&
		                  earlier->parent_state.identity == orig_p->identity &&
		                  verified_restoration(&old_parent, &new_parent);
		if (p_ok && new_parent.count > 0)
		{
			earlier->parent_state = ((const undo_member*)iw3_array_at(&new_parent, 0))->snapshot;
		}
		iw3_array_free(&old_parent);
		iw3_array_free(&new_parent);
		if (!p_ok)
		{
			iw3_array_free(&restored_child);
			return;
		}
	}

	iw3_array_free(&earlier->after);
	earlier->after = restored_child;
}

static void rebase_parent_in_entry(undo_entry* e, const undo_slot* node, undo_snapshot restored)
{
	const undo_member* b0 = (const undo_member*)iw3_array_at(&node->before, 0);
	for (size_t i = 0; i < e->slots.count; ++i)
	{
		undo_slot* pending = (undo_slot*)iw3_array_at(&e->slots, i);
		if (!pending->restored && path_equal(pending->parent, node->path) &&
		    pending->parent_state.volume == b0->snapshot.volume &&
		    pending->parent_state.identity == b0->snapshot.identity)
		{
			pending->parent_state = restored;
		}
	}
}

static void add_report_detail(iw3_undo_report* r, dd_string msg)
{
	dd_string* p = (dd_string*)iw3_array_push(&r->details);
	if (p != NULL)
	{
		*p = iw3_intern(msg);
	}
}

void iw3_undo_history_undo(iw3_undo_history* history, iw3_undo_report* out_report)
{
	if (history == NULL || out_report == NULL)
	{
		return;
	}
	sys_mutex_lock_exclusive(&history->mutex);
	if (history->active || history->entries.count == 0)
	{
		add_report_detail(out_report, history->active ? iw3_cs("A file operation is still active.")
		                                              : iw3_cs("No current-session operation can be undone."));
		sys_mutex_unlock_exclusive(&history->mutex);
		return;
	}

	undo_entry* entry = *(undo_entry**)iw3_array_last(&history->entries);
	for (size_t gi = 0; gi < entry->groups.count; ++gi)
	{
		const undo_group* group = (const undo_group*)iw3_array_at(&entry->groups, gi);
		size_t first_idx = *(const size_t*)iw3_array_at(&group->indices, 0);
		undo_slot* node = (undo_slot*)iw3_array_at(&entry->slots, first_idx);

		if (node->directory_only)
		{
			if (node->restored)
			{
				continue;
			}
			char err_buf[IW3_LINE_CAP];
			iw3_array cur;
			if (!compute_fingerprint(node->path, false, &cur, dd_slice_of(err_buf, sizeof err_buf)))
			{
				out_report->failed += 1;
				add_report_detail(out_report, iw3_cs(err_buf));
				continue;
			}
			undo_member* c0 = (undo_member*)iw3_array_at(&cur, 0);
			const undo_member* a0 = (const undo_member*)iw3_array_at(&node->after, 0);
			if (c0->snapshot.exists && a0->snapshot.exists)
			{
				c0->snapshot.modified = a0->snapshot.modified;
				c0->snapshot.size = a0->snapshot.size;
			}
			undo_snapshot par;
			bool same = fingerprint_eq(&cur, &node->after) && snapshot_file(node->parent, &par) && par.exists &&
			            par.directory && par.volume == node->parent_state.volume &&
			            par.identity == node->parent_state.identity;
			iw3_array_free(&cur);
			if (!same)
			{
				out_report->conflicts += 1;
				add_report_detail(out_report, iw3_cs("Directory not restored: its identity or parent changed."));
				continue;
			}
			const undo_member* b0 = (const undo_member*)iw3_array_at(&node->before, 0);
			bool ok = true;
			if (b0->snapshot.exists)
			{
				dd_error err = {0};
				ok = sys_dir_create(node->path, &err) == DD_OK &&
				     restore_metadata(node->path, &node->before, dd_slice_of(err_buf, sizeof err_buf));
				if (ok)
				{
					undo_snapshot restored_dir;
					if (snapshot_file(node->path, &restored_dir))
					{
						rebase_parent_in_entry(entry, node, restored_dir);
						for (size_t pi = 0; pi + 1 < history->entries.count; ++pi)
						{
							undo_entry* prev = *(undo_entry**)iw3_array_at(&history->entries, pi);
							rebase_parent_in_entry(prev, node, restored_dir);
						}
					}
				}
			}
			else
			{
				ok = remove_empty_directory(node->path, &a0->snapshot, dd_slice_of(err_buf, sizeof err_buf));
			}
			if (!ok)
			{
				out_report->failed += 1;
				add_report_detail(out_report, iw3_cs(err_buf));
				continue;
			}
			node->restored = true;
			out_report->restored += 1;
			dd_string* fp = (dd_string*)iw3_array_push(&out_report->folders);
			if (fp != NULL)
			{
				*fp = iw3_intern(sys_path_folder(node->path));
			}
			continue;
		}

		bool conflict = false;
		bool failed = false;
		char err_buf[IW3_LINE_CAP];
		err_buf[0] = '\0';

		for (size_t k = 0; k < group->indices.count; ++k)
		{
			size_t idx = *(const size_t*)iw3_array_at(&group->indices, k);
			const undo_slot* slot = (const undo_slot*)iw3_array_at(&entry->slots, idx);
			if (slot->restored)
			{
				continue;
			}
			undo_snapshot par;
			iw3_array cur;
			if (!snapshot_file(slot->parent, &par) || !par.exists || !par.directory ||
			    par.volume != slot->parent_state.volume || par.identity != slot->parent_state.identity ||
			    !compute_fingerprint(slot->path, !slot->directory_only, &cur, dd_slice_of(err_buf, sizeof err_buf)))
			{
				conflict = true;
				break;
			}
			bool match = fingerprint_eq(&cur, &slot->after);
			iw3_array_free(&cur);
			if (!match)
			{
				conflict = true;
				break;
			}
			if (slot->backup.len > 0)
			{
				iw3_array bak;
				if (!compute_fingerprint(slot->backup, true, &bak, dd_slice_of(err_buf, sizeof err_buf)))
				{
					failed = true;
					break;
				}
				bool bak_ok = same_content(&slot->before, &bak);
				iw3_array_free(&bak);
				if (!bak_ok)
				{
					failed = true;
					iw3_text_copy(dd_slice_of(err_buf, sizeof err_buf),
					              iw3_cs("An original recovery copy changed or is unreadable."));
					break;
				}
			}
		}

		if (conflict)
		{
			out_report->conflicts += 1;
			add_report_detail(out_report, iw3_cs("Not restored: the completed file or destination changed."));
			continue;
		}
		if (failed)
		{
			out_report->failed += 1;
			add_report_detail(out_report, iw3_cs(err_buf));
			continue;
		}

		for (size_t k = 0; k < group->indices.count; ++k)
		{
			size_t idx = *(const size_t*)iw3_array_at(&group->indices, k);
			undo_slot* slot = (undo_slot*)iw3_array_at(&entry->slots, idx);
			if (slot->restored)
			{
				continue;
			}
			const undo_member* a0 = (const undo_member*)iw3_array_at(&slot->after, 0);
			if (a0->snapshot.exists)
			{
				char id_buf[32];
				dd_string id = unique_id(dd_slice_of(id_buf, sizeof id_buf));
				char out_name[64];
				int n = snprintf(out_name, sizeof out_name, "completed-%.*s", (int)id.len, (const char*)id.p);
				char retained_buf[IW3_PATH_CAP];
				dd_string retained = join_path(entry->folder, dd_string_make((const uint8_t*)out_name, (size_t)n),
				                               dd_slice_of(retained_buf, sizeof retained_buf));
				dd_error err = {0};
				if (sys_path_rename(slot->path, retained, &err) != DD_OK)
				{
					if (!copy_tree(slot->path, retained, &slot->after, dd_slice_of(err_buf, sizeof err_buf)))
					{
						failed = true;
						break;
					}
					if (a0->snapshot.directory)
					{
						iw3_array del_arr;
						iw3_array_init(&del_arr, sizeof(dd_string));
						dd_string* dp = (dd_string*)iw3_array_push(&del_arr);
						if (dp != NULL)
						{
							*dp = slot->path;
						}
						dd_arena sc;
						uint8_t sb[1024];
						dd_arena_init(&sc, dd_slice_of(sb, sizeof sb));
						sys_transfer_result tr;
						dd_status dst = sys_delete_items((dd_view_string){(const dd_string*)del_arr.p, del_arr.count},
						                                 SYS_DELETE_PERMANENT, NULL, &sc, &tr, &err);
						dd_arena_free(&sc);
						iw3_array_free(&del_arr);
						if (dst != DD_OK)
						{
							failed = true;
							iw3_text_copy(dd_slice_of(err_buf, sizeof err_buf), iw3_cs(err.text));
							break;
						}
					}
					else if (sys_path_delete(slot->path, &err) != DD_OK)
					{
						failed = true;
						iw3_text_copy(dd_slice_of(err_buf, sizeof err_buf), iw3_cs(err.text));
						break;
					}
				}
			}
			if (slot->backup.len > 0)
			{
				if (!copy_tree(slot->backup, slot->path, &slot->before, dd_slice_of(err_buf, sizeof err_buf)) ||
				    !restore_metadata(slot->path, &slot->before, dd_slice_of(err_buf, sizeof err_buf)))
				{
					failed = true;
					break;
				}
			}
			iw3_array restored_fp;
			if (!compute_fingerprint(slot->path, !slot->directory_only, &restored_fp,
			                         dd_slice_of(err_buf, sizeof err_buf)) ||
			    !verified_restoration(&slot->before, &restored_fp))
			{
				iw3_array_free(&restored_fp);
				failed = true;
				break;
			}
			for (size_t pi = 0; pi + 1 < history->entries.count; ++pi)
			{
				undo_entry* prev = *(undo_entry**)iw3_array_at(&history->entries, pi);
				for (size_t si = 0; si < prev->slots.count; ++si)
				{
					undo_slot* earlier = (undo_slot*)iw3_array_at(&prev->slots, si);
					rebase_restored_slot(earlier, slot, &restored_fp);
				}
			}
			iw3_array_free(&restored_fp);
			slot->restored = true;
			out_report->restored += 1;
			dd_string* fp = (dd_string*)iw3_array_push(&out_report->folders);
			if (fp != NULL)
			{
				*fp = iw3_intern(sys_path_folder(slot->path));
			}
		}

		if (failed)
		{
			out_report->failed += 1;
			add_report_detail(out_report, iw3_cs(err_buf));
		}
	}

	bool all_done = true;
	for (size_t gi = 0; gi < entry->groups.count && all_done; ++gi)
	{
		const undo_group* group = (const undo_group*)iw3_array_at(&entry->groups, gi);
		for (size_t k = 0; k < group->indices.count; ++k)
		{
			size_t idx = *(const size_t*)iw3_array_at(&group->indices, k);
			const undo_slot* s = (const undo_slot*)iw3_array_at(&entry->slots, idx);
			if (!s->restored)
			{
				all_done = false;
				break;
			}
		}
	}
	if (all_done)
	{
		entry_destroy(entry);
		iw3_array_remove(&history->entries, history->entries.count - 1);
	}
	sys_mutex_unlock_exclusive(&history->mutex);
}

dd_status iw3_undo_initialize_live_history(dd_string folder, dd_error* error)
{
	sys_mutex_lock_exclusive(&live_init_mutex);
	if (live_history != NULL)
	{
		sys_mutex_unlock_exclusive(&live_init_mutex);
		return DD_OK;
	}
	char base_buf[IW3_PATH_CAP];
	dd_string base = folder;
	if (base.len == 0)
	{
		if (sys_folder_path(SYS_FOLDER_EXECUTABLE, dd_slice_of(base_buf, sizeof base_buf), &base, error) != DD_OK)
		{
			sys_mutex_unlock_exclusive(&live_init_mutex);
			return DD_IO;
		}
	}
	char root_buf[IW3_PATH_CAP];
	dd_string root = join_path(base, iw3_cs("imagewalker30.undo"), dd_slice_of(root_buf, sizeof root_buf));
	iw3_undo_history* h = iw3_undo_history_create(root, error);
	if (h == NULL)
	{
		sys_mutex_unlock_exclusive(&live_init_mutex);
		return DD_NO_MEMORY;
	}
	uintptr_t expected = 0;
	if (!sys_atomic_compare_exchange_uptr(&configured_history, &expected, (uintptr_t)h))
	{
		iw3_undo_history_destroy(h);
		sys_mutex_unlock_exclusive(&live_init_mutex);
		return DD_EXISTS;
	}
	live_history = h;
	sys_mutex_unlock_exclusive(&live_init_mutex);
	return DD_OK;
}

iw3_undo_history* iw3_undo_history_instance(void)
{
	return (iw3_undo_history*)sys_atomic_load_uptr(&configured_history);
}

iw3_undo_history* iw3_undo_set_history(iw3_undo_history* value)
{
	return (iw3_undo_history*)sys_atomic_exchange_uptr(&configured_history, (uintptr_t)value);
}
