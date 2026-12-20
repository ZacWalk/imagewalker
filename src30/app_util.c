// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Implements path comparison, Explorer-style natural ordering, file-name validation, known folders (Paths.cpp),
// and layout geometry helpers.

#include "app_util.h"

#include "files.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/compare.h"
#include "view_rename.h"

#include <float.h>
#include <math.h>
#include <stdio.h>

ld_rect iw3_fit_centered(ld_size source, ld_rect bounds)
{
	if (source.width <= 0 || source.height <= 0 || bounds.right <= bounds.left || bounds.bottom <= bounds.top)
	{
		return (ld_rect){bounds.left, bounds.top, bounds.left, bounds.top};
	}

	const int32_t bw = bounds.right - bounds.left;
	const int32_t bh = bounds.bottom - bounds.top;
	const double sx = (double)bw / (double)source.width;
	const double sy = (double)bh / (double)source.height;
	const double scale = sx < sy ? sx : sy;

	const int32_t w = iw3_max_i32(1, (int32_t)llround((double)source.width * scale));
	const int32_t h = iw3_max_i32(1, (int32_t)llround((double)source.height * scale));
	const int32_t x = bounds.left + (bw - w) / 2;
	const int32_t y = bounds.top + (bh - h) / 2;
	return (ld_rect){x, y, x + w, y + h};
}

enum
{
	IW3_COLLAGE_MAX_CELLS = 24
};

static double weight_sum(const double* weights, size_t start, size_t end)
{
	double total = 0.0;
	for (size_t i = start; i < end; i++)
	{
		total += weights[i];
	}
	return total;
}

static void place_collage(const double* weights, size_t start, size_t end, ld_rect area, ld_rect* results)
{
	if (end - start == 1u)
	{
		results[start] = area;
		return;
	}

	const double total = weight_sum(weights, start, end);
	size_t divide = start + 1u;
	double best_balance = DBL_MAX;

	for (size_t cand = start + 1u; cand < end; cand++)
	{
		const double offset = fabs(weight_sum(weights, start, cand) / total - 0.5);
		if (offset < best_balance)
		{
			best_balance = offset;
			divide = cand;
		}
	}

	const double fraction = total > 0.0 ? weight_sum(weights, start, divide) / total : 0.5;
	const int32_t w = area.right - area.left;
	const int32_t h = area.bottom - area.top;

	if (w > 1 && (w >= h || h <= 1))
	{
		const int32_t x = iw3_clamp_i32(area.left + (int32_t)llround((double)w * fraction), area.left + 1,
		                                area.right - 1);
		place_collage(weights, start, divide, (ld_rect){area.left, area.top, x, area.bottom}, results);
		place_collage(weights, divide, end, (ld_rect){x, area.top, area.right, area.bottom}, results);
	}
	else if (h > 1)
	{
		const int32_t y = iw3_clamp_i32(area.top + (int32_t)llround((double)h * fraction), area.top + 1,
		                                area.bottom - 1);
		place_collage(weights, start, divide, (ld_rect){area.left, area.top, area.right, y}, results);
		place_collage(weights, divide, end, (ld_rect){area.left, y, area.right, area.bottom}, results);
	}
	else
	{
		for (size_t i = start; i < end; i++)
		{
			results[i] = area;
		}
	}
}

size_t iw3_layout_collage(ld_rect bounds, iw3_size_view dimensions, iw3_rect_slice out_rects)
{
	const int32_t bw = bounds.right - bounds.left;
	const int32_t bh = bounds.bottom - bounds.top;
	size_t count = iw3_min_size(dimensions.len, IW3_COLLAGE_MAX_CELLS);
	count = iw3_min_size(count, out_rects.len);
	if (count == 0 || bw <= 0 || bh <= 0)
	{
		return 0;
	}

	if (count == 1u)
	{
		out_rects.p[0] = bounds;
		return 1u;
	}

	double aspects[IW3_COLLAGE_MAX_CELLS];
	for (size_t i = 0; i < count; i++)
	{
		const ld_size ext = dimensions.p[i];
		aspects[i] = (ext.width > 0 && ext.height > 0) ? (double)ext.width / (double)ext.height : 1.0;
	}

	const double canvas_aspect = (double)bw / (double)bh;
	size_t feature = 0;
	double best_diff = DBL_MAX;
	for (size_t i = 0; i < count; i++)
	{
		const double diff = fabs(log(aspects[i] / canvas_aspect));
		if (diff < best_diff)
		{
			best_diff = diff;
			feature = i;
		}
	}

	const double golden_ratio = 1.6180339887498948482;
	double weights[IW3_COLLAGE_MAX_CELLS];
	for (size_t i = 0; i < count; i++)
	{
		weights[i] = 1.0;
	}
	weights[feature] = golden_ratio * golden_ratio;
	if (count >= 6u)
	{
		weights[(feature + count / 2u) % count] = golden_ratio;
	}

	place_collage(weights, 0, count, bounds, out_rects.p);
	return count;
}

int32_t iw3_icompare(dd_string left, dd_string right)
{
	return txt_icmp(left, right);
}

bool iw3_iequals(dd_string left, dd_string right)
{
	return iw3_text_ieq(left, right);
}

int32_t iw3_natural_compare(dd_string left, dd_string right)
{
	return txt_natural_cmp(left, right);
}

int32_t iw3_path_compare(dd_string left, dd_string right)
{
	uint8_t buf[IW3_PATH_CAP * 2];
	dd_arena arena = {0};
	dd_arena_init(&arena, dd_slice_of(buf, sizeof buf));
	dd_string kl = iw3_string_empty();
	dd_string kr = iw3_string_empty();
	if (sys_path_key(left, &arena, &kl) != DD_OK || sys_path_key(right, &arena, &kr) != DD_OK)
	{
		return txt_icmp(left, right);
	}
	const size_t min_len = kl.len < kr.len ? kl.len : kr.len;
	const int cmp = min_len > 0 ? memcmp(kl.p, kr.p, min_len) : 0;
	if (cmp != 0)
	{
		return cmp < 0 ? -1 : 1;
	}
	return kl.len < kr.len ? -1 : (kl.len > kr.len ? 1 : 0);
}

bool iw3_path_equal(dd_string left, dd_string right)
{
	return iw3_path_compare(left, right) == 0;
}

bool iw3_path_contains(dd_string folder, dd_string candidate)
{
	if (folder.len == 0 || candidate.len <= folder.len)
	{
		return false;
	}
	uint8_t buf[IW3_PATH_CAP * 2];
	dd_arena scratch = {0};
	dd_arena_init(&scratch, dd_slice_of(buf, sizeof buf));
	bool contains = false;
	if (sys_path_contains(folder, candidate, &scratch, &contains) != DD_OK)
	{
		return false;
	}
	return contains && !iw3_path_equal(folder, candidate);
}

dd_status iw3_outside_folder(dd_view_string paths, dd_string folder, iw3_array* out_paths)
{
	LD_CHECK(out_paths != NULL);
	for (size_t i = 0; i < paths.len; i++)
	{
		const dd_string parent = sys_path_folder(paths.p[i]);
		if (!iw3_path_equal(parent, folder))
		{
			const dd_string interned = iw3_intern(paths.p[i]);
			dd_string* dst = (dd_string*)iw3_array_push(out_paths);
			if (dst == NULL)
			{
				return DD_NO_MEMORY;
			}
			*dst = interned;
		}
	}
	return DD_OK;
}

dd_string iw3_lowercase_extension(dd_string path, dd_slice_u8 out)
{
	const dd_string ext = sys_path_extension(path);
	if (ext.len == 0 || out.len == 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	size_t written = 0;
	for (size_t i = 0; i < ext.len && written + 1u < out.len; i++)
	{
		const uint8_t ch = ext.p[i];
		out.p[written++] = (ch >= 'A' && ch <= 'Z') ? (uint8_t)(ch - 'A' + 'a') : ch;
	}
	out.p[written] = 0;
	return (dd_string){out.p, written};
}

static bool is_reserved_stem(dd_string stem)
{
	static const char* const reserved[] = {"CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4",
	                                       "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3",
	                                       "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
	for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; i++)
	{
		if (iw3_text_ieq(stem, iw3_cs(reserved[i])))
		{
			return true;
		}
	}
	return false;
}

iw3_name_problem iw3_validate_file_name(dd_string name)
{
	if (name.len == 0)
	{
		return IW3_NAME_EMPTY;
	}
	if (dd_string_eq(name, iw3_cs(".")) || dd_string_eq(name, iw3_cs("..")))
	{
		return IW3_NAME_RESERVED;
	}

	for (size_t i = 0; i < name.len; i++)
	{
		const uint8_t ch = name.p[i];
		if (ch == '\\' || ch == '/')
		{
			return IW3_NAME_SEPARATOR;
		}
		if (ch < 0x20u)
		{
			return IW3_NAME_ILLEGAL_CHARACTER;
		}
		if (ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '|' || ch == '?' || ch == '*')
		{
			return IW3_NAME_ILLEGAL_CHARACTER;
		}
	}

	const uint8_t last = name.p[name.len - 1u];
	if (last == '.' || last == ' ')
	{
		return IW3_NAME_TRAILING_DOT_OR_SPACE;
	}

	size_t dot = name.len;
	for (size_t i = 0; i < name.len; i++)
	{
		if (name.p[i] == '.')
		{
			dot = i;
			break;
		}
	}
	const dd_string stem = {name.p, dot};
	if (is_reserved_stem(stem))
	{
		return IW3_NAME_RESERVED;
	}
	return IW3_NAME_OK;
}

dd_string iw3_describe_name_problem(iw3_name_problem problem)
{
	switch (problem)
	{
	case IW3_NAME_OK: return iw3_string_empty();
	case IW3_NAME_EMPTY: return iw3_cs("Enter a name for the file.");
	case IW3_NAME_ILLEGAL_CHARACTER:
		return iw3_cs("A file name cannot contain any of these characters:\n< > : \" | ? *");
	case IW3_NAME_RESERVED: return iw3_cs("That name is reserved by Windows. Choose a different name.");
	case IW3_NAME_TRAILING_DOT_OR_SPACE: return iw3_cs("A file name cannot end with a space or a period.");
	case IW3_NAME_SEPARATOR: return iw3_cs("Enter a file name without a folder path.");
	}
	return iw3_string_empty();
}

dd_string iw3_module_folder(dd_slice_u8 out)
{
	dd_string folder = iw3_string_empty();
	if (sys_folder_path(SYS_FOLDER_EXECUTABLE, out, &folder, NULL) == DD_OK && folder.len > 0)
	{
		return folder;
	}
	if (sys_folder_path(SYS_FOLDER_CURRENT, out, &folder, NULL) == DD_OK)
	{
		return folder;
	}
	return iw3_text_copy(out, iw3_string_empty());
}

dd_string iw3_known_folder(sys_known_folder folder, dd_slice_u8 out)
{
	dd_string path = iw3_string_empty();
	if (sys_known_folder_path(folder, out, &path, NULL) != DD_OK || path.len == 0)
	{
		return iw3_string_empty();
	}
	sys_file_info info;
	if (sys_path_info(path, &info, NULL) != DD_OK || info.kind != SYS_KIND_DIRECTORY)
	{
		return iw3_string_empty();
	}
	return path;
}

dd_status iw3_places(iw3_array* out_places)
{
	LD_CHECK(out_places != NULL);
	static const sys_known_folder place_folders[] = {SYS_KNOWN_PICTURES,  SYS_KNOWN_VIDEO,   SYS_KNOWN_MUSIC,
	                                                 SYS_KNOWN_DOCUMENTS, SYS_KNOWN_DESKTOP, SYS_KNOWN_DOWNLOADS};

	for (size_t i = 0; i < sizeof place_folders / sizeof place_folders[0]; i++)
	{
		char buf[IW3_PATH_CAP];
		const dd_string path = iw3_known_folder(place_folders[i], dd_slice_of(buf, sizeof buf));
		if (path.len == 0)
		{
			continue;
		}
		bool dup = false;
		for (size_t j = 0; j < out_places->count; j++)
		{
			const iw3_place* existing = (const iw3_place*)iw3_array_at(out_places, j);
			if (iw3_path_equal(existing->path, path))
			{
				dup = true;
				break;
			}
		}
		if (dup)
		{
			continue;
		}
		iw3_place* p = (iw3_place*)iw3_array_push(out_places);
		if (p == NULL)
		{
			return DD_NO_MEMORY;
		}
		p->folder = place_folders[i];
		p->path = iw3_intern(path);
	}
	return DD_OK;
}

/* ---- Rename planning ----------------------------------------------------------------------------------------- */

static uint64_t path_hash_nocase(dd_string path)
{
	return iw3_hash_string_nocase(path);
}

static bool unique_paths_contains(const iw3_hash* h, dd_string path)
{
	return iw3_hash_get(h, path_hash_nocase(path), NULL);
}

static dd_status unique_paths_add(iw3_hash* h, dd_string path)
{
	return iw3_hash_put(h, path_hash_nocase(path), 1);
}

static dd_string rename_path_key(dd_string path, dd_arena* arena)
{
	dd_string key = {NULL, 0};
	if (sys_path_key(path, arena, &key) == DD_OK)
	{
		return key;
	}
	return path;
}

static bool rename_path_exists(dd_string path, bool is_folder)
{
	sys_file_info info;
	if (sys_path_info(path, &info, NULL) != DD_OK)
	{
		return false;
	}
	return is_folder ? (info.kind == SYS_KIND_DIRECTORY) : (info.kind == SYS_KIND_FILE);
}

static dd_string make_file_path(dd_string folder, dd_string stem, dd_string ext, dd_slice_u8 out)
{
	char name_buf[IW3_NAME_CAP];
	const int n = snprintf(name_buf, sizeof name_buf, "%.*s%.*s", (int)stem.len, (const char*)stem.p, (int)ext.len,
	                       (const char*)ext.p);
	if (n <= 0 || (size_t)n >= sizeof name_buf)
	{
		return iw3_string_empty();
	}
	return iw3_path_combine(folder, dd_string_make((const uint8_t*)name_buf, (size_t)n), out);
}

static dd_string rename_destination(const iw3_rename_source* item, dd_string name, dd_slice_u8 out)
{
	const dd_string folder = sys_path_folder(item->source);
	if (item->is_folder)
	{
		return iw3_path_combine(folder, name, out);
	}
	const dd_string ext = sys_path_extension(item->source);
	return make_file_path(folder, name, ext, out);
}

bool iw3_unchanged_since_analysis(dd_string path, int64_t modified, uint64_t size)
{
	sys_file_info current;
	if (sys_path_info(path, &current, NULL) != DD_OK)
	{
		return false;
	}
	return current.kind == SYS_KIND_FILE && current.modified == modified && current.size == size;
}

dd_string iw3_format_collision_summary(iw3_collision_policy policy, int32_t count, dd_slice_u8 out)
{
	if (count <= 0 || out.p == NULL || out.len == 0)
	{
		if (out.p != NULL && out.len > 0)
		{
			out.p[0] = '\0';
		}
		return iw3_string_empty();
	}

	int n = 0;
	switch (policy)
	{
	case IW3_COLLISION_SKIP:
		n = snprintf((char*)out.p, out.len, "%" PRId32 " item(s) will be skipped because the destination exists.",
		             count);
		break;
	case IW3_COLLISION_REPLACE:
		n = snprintf((char*)out.p, out.len, "%" PRId32 " item(s) will be replaced.", count);
		break;
	case IW3_COLLISION_AUTO_RENAME:
		n = snprintf((char*)out.p, out.len, "%" PRId32 " item(s) will be given a new name to avoid a collision.",
		             count);
		break;
	case IW3_COLLISION_BLOCK: n = snprintf((char*)out.p, out.len, "%" PRId32 " collision(s) block run", count); break;
	}
	if (n <= 0)
	{
		out.p[0] = '\0';
		return iw3_string_empty();
	}
	const size_t len = (size_t)n < out.len ? (size_t)n : out.len - 1u;
	out.p[len] = '\0';
	return dd_string_make(out.p, len);
}

dd_status iw3_snapshot_rename_sources(const iw3_item_set* items, iw3_array* out_sources)
{
	const size_t n = iw3_item_set_count(items);
	const dd_status st = iw3_array_reserve(out_sources, n);
	if (st != DD_OK)
	{
		return st;
	}

	for (size_t i = 0; i < n; i++)
	{
		const iw3_item* item = iw3_item_set_at(items, i);
		iw3_rename_source* src = (iw3_rename_source*)iw3_array_push(out_sources);
		if (src == NULL)
		{
			return DD_NO_MEMORY;
		}
		iw3_array_init(&src->sidecars, sizeof(dd_string));

		src->source = item->path;
		src->is_folder = iw3_item_is_folder(item);
		const dd_string base_name = src->is_folder ? item->name : iw3_path_stem(item->path);
		src->original_name = iw3_intern(base_name);
		src->media_created = item->media_created;
		if (base_name.len > 0 && src->original_name.len == 0)
		{
			return DD_NO_MEMORY;
		}

		if (!src->is_folder)
		{
			src->metadata = iw3_read_metadata(item->path);
			src->has_metadata = true;
			const dd_status sst = iw3_sidecar_paths(item->path, &src->sidecars);
			if (sst != DD_OK)
			{
				return sst;
			}
		}
		else
		{
			src->has_metadata = false;
			src->metadata = iw3_item_metadata_empty();
		}
	}

	return DD_OK;
}

void iw3_rename_sources_free(iw3_array* sources)
{
	if (sources == NULL)
	{
		return;
	}
	for (size_t i = 0; i < sources->count; i++)
	{
		iw3_rename_source* s = (iw3_rename_source*)iw3_array_at(sources, i);
		iw3_array_free(&s->sidecars);
	}
	iw3_array_free(sources);
}

static dd_status assign_shared_rename_sidecars(iw3_array* items)
{
	iw3_hash owner;
	iw3_hash_init(&owner);

	for (size_t row = 0; row < items->count; row++)
	{
		const iw3_rename_source* src = (const iw3_rename_source*)iw3_array_at(items, row);
		for (size_t s = 0; s < src->sidecars.count; s++)
		{
			const dd_string sc = *(const dd_string*)iw3_array_at(&src->sidecars, s);
			const uint64_t k = path_hash_nocase(sc);
			if (iw3_hash_get(&owner, k, NULL))
			{
				continue;
			}
			const dd_status put = iw3_hash_put(&owner, k, (uint64_t)row);
			if (put != DD_OK)
			{
				iw3_hash_free(&owner);
				return put;
			}
		}
	}

	for (size_t row = 0; row < items->count; row++)
	{
		iw3_rename_source* src = (iw3_rename_source*)iw3_array_at(items, row);
		size_t kept = 0;
		for (size_t s = 0; s < src->sidecars.count; s++)
		{
			const dd_string sc = *(const dd_string*)iw3_array_at(&src->sidecars, s);
			uint64_t owner_row = 0;
			if (iw3_hash_get(&owner, path_hash_nocase(sc), &owner_row) && (size_t)owner_row == row)
			{
				if (kept != s)
				{
					*(dd_string*)iw3_array_at(&src->sidecars, kept) = sc;
				}
				kept += 1;
			}
		}
		src->sidecars.count = kept;
	}

	iw3_hash_free(&owner);
	return DD_OK;
}

static dd_status assign_rename_sidecars(iw3_rename_item* rename, const iw3_rename_source* src, dd_string primary)
{
	iw3_array_clear(&rename->sidecars);
	if (src->is_folder)
	{
		return DD_OK;
	}

	char dst_buf[IW3_PATH_CAP];
	for (size_t s = 0; s < src->sidecars.count; s++)
	{
		const dd_string sc_src = *(const dd_string*)iw3_array_at(&src->sidecars, s);
		const dd_string sc_dst = iw3_rename_sidecar_destination(sc_src, src->source, primary,
		                                                        dd_slice_of(dst_buf, sizeof dst_buf));

		iw3_rename_sidecar* entry = (iw3_rename_sidecar*)iw3_array_push(&rename->sidecars);
		if (entry == NULL)
		{
			return DD_NO_MEMORY;
		}
		entry->source = sc_src;
		entry->destination = iw3_intern(sc_dst);
		if (sc_dst.len > 0 && entry->destination.len == 0)
		{
			return DD_NO_MEMORY;
		}
		memset(&entry->source_attributes, 0, sizeof entry->source_attributes);
		(void)sys_path_info(sc_src, &entry->source_attributes, NULL);
		memset(&entry->destination_attributes, 0, sizeof entry->destination_attributes);
		entry->destination_exists = (sys_path_info(entry->destination, &entry->destination_attributes, NULL) == DD_OK);
	}
	return DD_OK;
}

/* Whether every sidecar has a destination: a name too long for one of them would part it from its file. */
static bool sidecars_placed(const iw3_rename_item* rename)
{
	for (size_t s = 0; s < rename->sidecars.count; s++)
	{
		if (((const iw3_rename_sidecar*)iw3_array_at(&rename->sidecars, s))->destination.len == 0)
		{
			return false;
		}
	}
	return true;
}

static bool rename_group_collides(iw3_rename_item* rename, const iw3_hash* vacated, dd_arena* scratch)
{
	const dd_string src_key = rename_path_key(rename->source, scratch);
	const dd_string dst_key = rename_path_key(rename->destination, scratch);

	rename->destination_exists = rename_path_exists(rename->destination, rename->is_folder);
	if (!rename->is_folder)
	{
		memset(&rename->destination_attributes, 0, sizeof rename->destination_attributes);
		(void)sys_path_info(rename->destination, &rename->destination_attributes, NULL);
	}

	if (!dd_string_eq(src_key, dst_key) && rename->destination_exists && !unique_paths_contains(vacated, dst_key))
	{
		return true;
	}

	for (size_t s = 0; s < rename->sidecars.count; s++)
	{
		const iw3_rename_sidecar* sc = (const iw3_rename_sidecar*)iw3_array_at(&rename->sidecars, s);
		const dd_string sc_dst_key = rename_path_key(sc->destination, scratch);
		if (!iw3_path_equal(sc->source, sc->destination) && sc->destination_exists &&
		    !unique_paths_contains(vacated, sc_dst_key))
		{
			return true;
		}
	}

	return false;
}

static dd_status push_stalled(iw3_array* stalled, size_t index)
{
	size_t* slot = (size_t*)iw3_array_push(stalled);
	if (slot == NULL)
	{
		return DD_NO_MEMORY;
	}
	*slot = index;
	return DD_OK;
}

dd_status iw3_calc_item_renames_from_sources(iw3_rename_source_view sources, dd_string template_name, int32_t start,
                                             iw3_collision_policy policy, iw3_array* out_renames)
{
	iw3_array items;
	iw3_array_init(&items, sizeof(iw3_rename_source));
	dd_status status = iw3_array_reserve(&items, sources.len);

	for (size_t i = 0; i < sources.len && status == DD_OK; i++)
	{
		iw3_rename_source* dst = (iw3_rename_source*)iw3_array_push(&items);
		if (dst == NULL)
		{
			status = DD_NO_MEMORY;
			break;
		}
		*dst = sources.p[i];
		iw3_array_init(&dst->sidecars, sizeof(dd_string));
		status = iw3_array_copy(&dst->sidecars, &sources.p[i].sidecars);
	}

	if (status == DD_OK)
	{
		status = assign_shared_rename_sidecars(&items);
	}
	if (status != DD_OK)
	{
		iw3_rename_sources_free(&items);
		return status;
	}

	iw3_hash vacated;
	iw3_hash_init(&vacated);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384);
	int32_t seq = start;

	char tok_buf[IW3_NAME_CAP];
	char dst_buf[IW3_PATH_CAP];

	/* A plan missing a sidecar or a destination would orphan the one or overwrite with the other: every allocation
	   is checked, and the first refused ends the plan with its status. */
	for (size_t i = 0; i < items.count && status == DD_OK; i++)
	{
		const iw3_rename_source* src = (const iw3_rename_source*)iw3_array_at(&items, i);
		const dd_string name = iw3_expand_tokens(template_name, src->has_metadata ? &src->metadata : NULL, src->source,
		                                         seq, dd_slice_of(tok_buf, sizeof tok_buf));

		iw3_rename_item* rename = (iw3_rename_item*)iw3_array_push(out_renames);
		if (rename == NULL)
		{
			status = DD_NO_MEMORY;
			break;
		}

		memset(rename, 0, sizeof *rename);
		iw3_array_init(&rename->sidecars, sizeof(iw3_rename_sidecar));
		rename->source = src->source;
		rename->is_folder = src->is_folder;
		if (!src->is_folder)
		{
			(void)sys_path_info(src->source, &rename->source_attributes, NULL);
		}
		rename->policy = policy;
		rename->original_name = src->original_name;
		rename->new_name = iw3_intern(name);
		const dd_string destination = rename_destination(src, name, dd_slice_of(dst_buf, sizeof dst_buf));
		rename->destination = iw3_intern(destination);
		if ((name.len > 0 && rename->new_name.len == 0) || (destination.len > 0 && rename->destination.len == 0))
		{
			status = DD_NO_MEMORY;
			break;
		}

		const dd_string src_key = rename_path_key(rename->source, &scratch);
		const dd_string dst_key = rename_path_key(rename->destination, &scratch);
		rename->noop = dd_string_eq(src_key, dst_key);

		status = assign_rename_sidecars(rename, src, rename->destination);

		if (status == DD_OK && !dd_string_eq(src_key, dst_key))
		{
			status = unique_paths_add(&vacated, src_key);
			for (size_t s = 0; s < rename->sidecars.count && status == DD_OK; s++)
			{
				const iw3_rename_sidecar* sc = (const iw3_rename_sidecar*)iw3_array_at(&rename->sidecars, s);
				if (!iw3_path_equal(sc->source, sc->destination))
				{
					status = unique_paths_add(&vacated, rename_path_key(sc->source, &scratch));
				}
			}
		}

		/* Whether the name can be used at all: the collision pass narrows it to the verdict. */
		rename->valid = iw3_validate_file_name(name) == IW3_NAME_OK && rename->destination.len > 0 &&
		                sidecars_placed(rename);
		seq += 1;
	}

	for (size_t index = 0; index < out_renames->count && status == DD_OK; index++)
	{
		iw3_rename_item* rename = (iw3_rename_item*)iw3_array_at(out_renames, index);
		const iw3_rename_source* src = (const iw3_rename_source*)iw3_array_at(&items, index);

		rename->collides = rename_group_collides(rename, &vacated, &scratch);

		if (rename->collides && policy == IW3_COLLISION_AUTO_RENAME)
		{
			const dd_string base_name = rename->new_name;
			const dd_string base_destination = rename->destination;
			const dd_string folder = sys_path_folder(base_destination);
			const dd_string ext = sys_path_extension(base_destination);

			for (int32_t suffix = 2; suffix < 10000 && status == DD_OK; suffix++)
			{
				char cand_name[IW3_NAME_CAP];
				const int cn = snprintf(cand_name, sizeof cand_name, "%.*s (%d)", (int)base_name.len,
				                        (const char*)base_name.p, suffix);
				if (cn <= 0 || (size_t)cn >= sizeof cand_name)
				{
					break;
				}
				const dd_string cand_stem = {(const uint8_t*)cand_name, (size_t)cn};
				const dd_string cand_path = rename->is_folder ? iw3_path_combine(folder, cand_stem,
				                                                                 dd_slice_of(dst_buf, sizeof dst_buf))
				                                              : make_file_path(folder, cand_stem, ext,
				                                                               dd_slice_of(dst_buf, sizeof dst_buf));
				if (cand_path.len == 0)
				{
					break; /* too long for a path: the name stays a collision */
				}
				rename->destination = iw3_intern(cand_path);
				status = rename->destination.len > 0 ? assign_rename_sidecars(rename, src, rename->destination)
				                                     : DD_NO_MEMORY;
				if (status == DD_OK && !sidecars_placed(rename))
				{
					break; /* longer still for a companion: the name stays a collision */
				}

				if (status == DD_OK && !rename_group_collides(rename, &vacated, &scratch))
				{
					rename->new_name = iw3_intern(cand_stem);
					status = rename->new_name.len > 0 ? DD_OK : DD_NO_MEMORY;
					rename->renamed_to_avoid_collision = true;
					rename->collides = false;
					break;
				}
			}

			if (status == DD_OK && rename->collides)
			{
				rename->destination = base_destination;
				status = assign_rename_sidecars(rename, src, rename->destination);
			}
		}
		else if (rename->collides && policy == IW3_COLLISION_SKIP)
		{
			rename->skipped = true;
			rename->noop = true;
			rename->collides = false;
		}

		rename->valid = rename->valid && (!rename->collides || policy == IW3_COLLISION_REPLACE);
	}

	if (status == DD_OK && policy == IW3_COLLISION_SKIP)
	{
		iw3_hash wanted;
		iw3_hash_init(&wanted);

		for (size_t index = 0; index < out_renames->count && status == DD_OK; index++)
		{
			const iw3_rename_item* r = (const iw3_rename_item*)iw3_array_at(out_renames, index);
			const dd_string dk = rename_path_key(r->destination, &scratch);
			status = iw3_hash_put(&wanted, path_hash_nocase(dk), (uint64_t)(index + 1));
			for (size_t s = 0; s < r->sidecars.count && status == DD_OK; s++)
			{
				const iw3_rename_sidecar* sc = (const iw3_rename_sidecar*)iw3_array_at(&r->sidecars, s);
				const dd_string sc_dk = rename_path_key(sc->destination, &scratch);
				status = iw3_hash_put(&wanted, path_hash_nocase(sc_dk), (uint64_t)(index + 1));
			}
		}

		iw3_array stalled;
		iw3_array_init(&stalled, sizeof(size_t));
		for (size_t index = 0; index < out_renames->count && status == DD_OK; index++)
		{
			const iw3_rename_item* r = (const iw3_rename_item*)iw3_array_at(out_renames, index);
			if (r->skipped)
			{
				status = push_stalled(&stalled, index);
			}
		}

		while (status == DD_OK && stalled.count > 0)
		{
			const size_t stalled_idx = *(const size_t*)iw3_array_last(&stalled);
			iw3_array_remove(&stalled, stalled.count - 1);

			const iw3_rename_item* sr = (const iw3_rename_item*)iw3_array_at(out_renames, stalled_idx);
			const dd_string sk = rename_path_key(sr->source, &scratch);

			uint64_t w_idx = 0;
			if (iw3_hash_remove(&vacated, path_hash_nocase(sk)) && iw3_hash_get(&wanted, path_hash_nocase(sk), &w_idx))
			{
				iw3_rename_item* blocked = (iw3_rename_item*)iw3_array_at(out_renames, (size_t)(w_idx - 1));
				if (!blocked->noop)
				{
					blocked->skipped = true;
					blocked->noop = true;
					status = push_stalled(&stalled, (size_t)(w_idx - 1));
				}
			}

			for (size_t s = 0; s < sr->sidecars.count && status == DD_OK; s++)
			{
				const iw3_rename_sidecar* sc = (const iw3_rename_sidecar*)iw3_array_at(&sr->sidecars, s);
				const dd_string sc_sk = rename_path_key(sc->source, &scratch);
				if (iw3_hash_remove(&vacated, path_hash_nocase(sc_sk)) &&
				    iw3_hash_get(&wanted, path_hash_nocase(sc_sk), &w_idx))
				{
					iw3_rename_item* blocked = (iw3_rename_item*)iw3_array_at(out_renames, (size_t)(w_idx - 1));
					if (!blocked->noop)
					{
						blocked->skipped = true;
						blocked->noop = true;
						status = push_stalled(&stalled, (size_t)(w_idx - 1));
					}
				}
			}
		}

		iw3_array_free(&stalled);
		iw3_hash_free(&wanted);
	}

	iw3_hash dest_counts;
	iw3_hash_init(&dest_counts);

	for (size_t i = 0; i < out_renames->count && status == DD_OK; i++)
	{
		const iw3_rename_item* r = (const iw3_rename_item*)iw3_array_at(out_renames, i);
		const dd_string dk = rename_path_key(r->destination, &scratch);
		uint64_t cnt = 0;
		(void)iw3_hash_get(&dest_counts, path_hash_nocase(dk), &cnt);
		status = iw3_hash_put(&dest_counts, path_hash_nocase(dk), cnt + 1);

		for (size_t s = 0; s < r->sidecars.count && status == DD_OK; s++)
		{
			const iw3_rename_sidecar* sc = (const iw3_rename_sidecar*)iw3_array_at(&r->sidecars, s);
			const dd_string sc_dk = rename_path_key(sc->destination, &scratch);
			cnt = 0;
			(void)iw3_hash_get(&dest_counts, path_hash_nocase(sc_dk), &cnt);
			status = iw3_hash_put(&dest_counts, path_hash_nocase(sc_dk), cnt + 1);
		}
	}

	for (size_t i = 0; i < out_renames->count && status == DD_OK; i++)
	{
		iw3_rename_item* r = (iw3_rename_item*)iw3_array_at(out_renames, i);
		const dd_string dk = rename_path_key(r->destination, &scratch);
		uint64_t cnt = 0;
		(void)iw3_hash_get(&dest_counts, path_hash_nocase(dk), &cnt);
		bool dup = cnt > 1;

		for (size_t s = 0; s < r->sidecars.count && !dup; s++)
		{
			const iw3_rename_sidecar* sc = (const iw3_rename_sidecar*)iw3_array_at(&r->sidecars, s);
			const dd_string sc_dk = rename_path_key(sc->destination, &scratch);
			cnt = 0;
			(void)iw3_hash_get(&dest_counts, path_hash_nocase(sc_dk), &cnt);
			if (cnt > 1)
			{
				dup = true;
			}
		}

		if (dup)
		{
			r->valid = false;
			r->collides = true;
			r->skipped = false;
			r->renamed_to_avoid_collision = false;
		}
	}

	iw3_hash_free(&dest_counts);
	/* A key the scratch refused fell back to the path itself, which compares unlike the keys around it. */
	if (status == DD_OK && scratch.failed)
	{
		status = DD_NO_MEMORY;
	}
	dd_arena_free(&scratch);
	iw3_hash_free(&vacated);
	iw3_rename_sources_free(&items);
	return status;
}

void iw3_rename_items_free(iw3_array* renames)
{
	if (renames == NULL)
	{
		return;
	}
	for (size_t i = 0; i < renames->count; i++)
	{
		iw3_rename_item* r = (iw3_rename_item*)iw3_array_at(renames, i);
		iw3_array_free(&r->sidecars);
	}
	iw3_array_free(renames);
}

bool iw3_can_rename_items(iw3_rename_item_view renames)
{
	if (renames.len == 0)
	{
		return false;
	}
	bool any_active = false;
	for (size_t i = 0; i < renames.len; i++)
	{
		if (!renames.p[i].valid)
		{
			return false;
		}
		if (!renames.p[i].noop)
		{
			any_active = true;
		}
	}
	return any_active;
}

int32_t iw3_count_rename_collisions(iw3_rename_item_view renames, iw3_collision_policy policy)
{
	int32_t count = 0;
	for (size_t i = 0; i < renames.len; i++)
	{
		const iw3_rename_item* item = &renames.p[i];
		switch (policy)
		{
		case IW3_COLLISION_SKIP:
			if (item->skipped)
			{
				count += 1;
			}
			break;
		case IW3_COLLISION_AUTO_RENAME:
			if (item->renamed_to_avoid_collision)
			{
				count += 1;
			}
			break;
		case IW3_COLLISION_REPLACE:
		case IW3_COLLISION_BLOCK:
			if (item->collides)
			{
				count += 1;
			}
			break;
		}
	}
	return count;
}
