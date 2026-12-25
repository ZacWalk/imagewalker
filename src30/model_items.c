// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0's core item records, listing and item sets, with folder and selection behavior from
// CollectionState.h and SelectionModel.h.

#include "model_items.h"

#include "app_text.h"
#include "app_util.h"
#include "libdesktop/text/compare.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- Aspect ratio and thumbnail scale ------------------------------------------------------------------------ */

iw3_aspect_ratio_group iw3_calc_aspect_ratio_group(ld_size dimensions)
{
	iw3_aspect_ratio_group result = {IW3_ASPECT_RATIO_BUCKET_OTHER, false};
	if (dimensions.width <= 0 || dimensions.height <= 0)
	{
		return result;
	}

	int32_t long_side = dimensions.width;
	int32_t short_side = dimensions.height;
	if (dimensions.height > dimensions.width)
	{
		result.is_portrait = true;
		long_side = dimensions.height;
		short_side = dimensions.width;
	}

	const double ratio = (double)long_side / (double)short_side;
	static const struct
	{
		double target;
		iw3_aspect_ratio_bucket bucket;
	} buckets[] = {
		{1.0, IW3_ASPECT_RATIO_BUCKET_SQUARE},
		{5.0 / 4.0, IW3_ASPECT_RATIO_BUCKET_FIVE_FOUR},
		{4.0 / 3.0, IW3_ASPECT_RATIO_BUCKET_FOUR_THREE},
		{3.0 / 2.0, IW3_ASPECT_RATIO_BUCKET_THREE_TWO},
		{16.0 / 10.0, IW3_ASPECT_RATIO_BUCKET_SIXTEEN_TEN},
		{16.0 / 9.0, IW3_ASPECT_RATIO_BUCKET_SIXTEEN_NINE},
		{21.0 / 9.0, IW3_ASPECT_RATIO_BUCKET_TWENTY_ONE_NINE},
	};

	double best_diff = 0.08;
	for (size_t i = 0; i < sizeof(buckets) / sizeof(buckets[0]); ++i)
	{
		const double diff = fabs(ratio - buckets[i].target);
		if (diff < best_diff)
		{
			best_diff = diff;
			result.bucket = buckets[i].bucket;
		}
	}
	return result;
}

double iw3_calc_thumb_scale(ld_sizef dimensions, ld_sizef limit, bool zoom)
{
	if (dimensions.width <= 0.0f || dimensions.height <= 0.0f || limit.width <= 0.0f || limit.height <= 0.0f)
	{
		return 1.0;
	}
	const double sx = (double)limit.width / (double)dimensions.width;
	const double sy = (double)limit.height / (double)dimensions.height;
	return zoom ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
}

/* ---- Item identity and initialization ------------------------------------------------------------------------ */

uint64_t iw3_item_key(dd_string path)
{
	if (path.len == 0)
	{
		return 0;
	}
	return iw3_hash_string_nocase(path);
}

static dd_string path_filename(dd_string path)
{
	if (path.len == 0)
	{
		return path;
	}
	size_t end = path.len;
	while (end > 0 && (path.p[end - 1] == '/' || path.p[end - 1] == '\\'))
	{
		if (end == 3 && path.p[1] == ':')
		{
			break;
		}
		if (end == 1)
		{
			break;
		}
		--end;
	}
	for (size_t i = end; i > 0; --i)
	{
		if (path.p[i - 1] == '/' || path.p[i - 1] == '\\')
		{
			return dd_string_make(path.p + i, end - i);
		}
	}
	return dd_string_make(path.p, end);
}

static dd_string path_extension_lower(dd_string name, char* buf, size_t cap)
{
	size_t dot = name.len;
	for (size_t i = name.len; i > 0; --i)
	{
		if (name.p[i - 1] == '.')
		{
			dot = i - 1;
			break;
		}
	}
	if (dot == name.len || dot + 1 >= name.len)
	{
		return iw3_string_empty();
	}
	const size_t ext_len = name.len - (dot + 1);
	const size_t n = ext_len < cap ? ext_len : cap;
	for (size_t i = 0; i < n; ++i)
	{
		uint8_t c = name.p[dot + 1 + i];
		if (c >= 'A' && c <= 'Z')
		{
			c = (uint8_t)(c - 'A' + 'a');
		}
		buf[i] = (char)c;
	}
	return iw3_intern(dd_string_make((const uint8_t*)buf, n));
}

void iw3_item_init_from_scan(iw3_item* item, const iw3_folder_item* scan)
{
	if (item == NULL)
	{
		return;
	}
	memset(item, 0, sizeof *item);
	if (scan == NULL)
	{
		return;
	}

	item->path = iw3_intern(scan->path);
	item->key = iw3_item_key(item->path);
	const dd_string fname = path_filename(item->path);
	item->name = iw3_intern(fname);
	item->title = item->name;

	char ext_buf[64];
	item->extension = path_extension_lower(fname, ext_buf, sizeof ext_buf);
	item->kind = scan->kind;

	if (scan->kind == IW3_ITEM_FOLDER)
	{
		item->flags |= IW3_ITEM_IS_FOLDER;
	}
	if (scan->has_size)
	{
		item->flags |= IW3_ITEM_HAS_SIZE;
		item->size = scan->size;
	}
	if (scan->has_modified)
	{
		item->flags |= IW3_ITEM_HAS_MODIFIED;
		item->modified = scan->modified;
	}
	if (scan->has_duration)
	{
		item->flags |= IW3_ITEM_HAS_DURATION;
		item->duration_ms = scan->duration / 10000;
	}
	if (scan->width > 0 && scan->height > 0)
	{
		item->width = (uint32_t)scan->width;
		item->height = (uint32_t)scan->height;
		item->flags |= IW3_ITEM_LAYOUT_ASPECT_KNOWN;
		uint32_t lw = (uint32_t)scan->width;
		uint32_t lh = (uint32_t)scan->height;
		if ((uint64_t)lw > (uint64_t)lh * 4u)
		{
			lw = lh * 4u;
		}
		else if ((uint64_t)lh > (uint64_t)lw * 4u)
		{
			lh = lw * 4u;
		}
		item->layout_width = lw;
		item->layout_height = lh;
	}
	item->orientation = (uint8_t)DD_ORIENTATION_TOP_LEFT;
}

bool iw3_item_set_dimensions(iw3_item* item, int32_t width, int32_t height)
{
	if (item == NULL || width < 0 || height < 0)
	{
		return false;
	}
	const uint32_t w = (uint32_t)width;
	const uint32_t h = (uint32_t)height;
	if (item->width == w && item->height == h)
	{
		return false;
	}
	item->width = w;
	item->height = h;
	if (w > 0 && h > 0)
	{
		item->flags |= IW3_ITEM_LAYOUT_ASPECT_KNOWN;
		const bool swaps = dd_orientation_swaps_axes((dd_orientation)item->orientation);
		uint32_t lw = swaps ? h : w;
		uint32_t lh = swaps ? w : h;
		if ((uint64_t)lw > (uint64_t)lh * 4u)
		{
			lw = lh * 4u;
		}
		else if ((uint64_t)lh > (uint64_t)lw * 4u)
		{
			lh = lw * 4u;
		}
		item->layout_width = lw;
		item->layout_height = lh;
	}
	else
	{
		item->layout_width = 0;
		item->layout_height = 0;
	}
	return true;
}

/* ---- Group key comparison ------------------------------------------------------------------------------------ */

static int32_t cmp_i32(int32_t a, int32_t b)
{
	return a < b ? -1 : (a > b ? 1 : 0);
}

static int32_t cmp_u32(uint32_t a, uint32_t b)
{
	return a < b ? -1 : (a > b ? 1 : 0);
}

int32_t iw3_group_key_cmp(const iw3_group_key* a, const iw3_group_key* b)
{
	int32_t c = cmp_u32(a->type, b->type);
	if (c != 0)
	{
		return c;
	}
	c = cmp_i32(a->order1, b->order1);
	if (c != 0)
	{
		return c;
	}
	c = cmp_i32(a->order2, b->order2);
	if (c != 0)
	{
		return c;
	}
	c = cmp_i32(a->order3, b->order3);
	if (c != 0)
	{
		return c;
	}
	c = txt_icmp(a->text1, b->text1);
	if (c != 0)
	{
		return c;
	}
	c = txt_icmp(a->text2, b->text2);
	if (c != 0)
	{
		return c;
	}
	return txt_icmp(a->text3, b->text3);
}

/* ---- Listing ------------------------------------------------------------------------------------------------- */

void iw3_listing_init(iw3_listing* listing)
{
	if (listing == NULL)
	{
		return;
	}
	memset(listing, 0, sizeof *listing);
	iw3_array_init(&listing->items, sizeof(iw3_item));
	iw3_hash_init(&listing->by_key);
	iw3_array_init(&listing->order, sizeof(uint32_t));
	iw3_array_init(&listing->groups, sizeof(iw3_item_group));
	listing->generation = 1;
}

void iw3_listing_free(iw3_listing* listing)
{
	if (listing == NULL)
	{
		return;
	}
	iw3_array_free(&listing->items);
	iw3_hash_free(&listing->by_key);
	iw3_array_free(&listing->order);
	iw3_array_free(&listing->groups);
	listing->generation = 0;
}

void iw3_listing_clear(iw3_listing* listing)
{
	if (listing == NULL)
	{
		return;
	}
	iw3_array_clear(&listing->items);
	iw3_hash_clear(&listing->by_key);
	iw3_array_clear(&listing->order);
	iw3_array_clear(&listing->groups);
	++listing->generation;
}

iw3_item* iw3_listing_add(iw3_listing* listing, const iw3_item* item)
{
	if (listing == NULL || item == NULL || item->key == 0)
	{
		return NULL;
	}
	uint64_t existing_idx = 0;
	if (iw3_hash_get(&listing->by_key, item->key, &existing_idx))
	{
		return (iw3_item*)iw3_array_at(&listing->items, (size_t)existing_idx);
	}

	const size_t new_idx = listing->items.count;
	iw3_item* slot = (iw3_item*)iw3_array_push(&listing->items);
	if (slot == NULL)
	{
		return NULL;
	}
	*slot = *item;

	if (iw3_hash_put(&listing->by_key, item->key, (uint64_t)new_idx) != DD_OK)
	{
		iw3_array_remove(&listing->items, new_idx);
		return NULL;
	}
	return slot;
}

iw3_item* iw3_listing_find(const iw3_listing* listing, uint64_t key)
{
	if (listing == NULL || key == 0)
	{
		return NULL;
	}
	uint64_t idx = 0;
	if (!iw3_hash_get(&listing->by_key, key, &idx))
	{
		return NULL;
	}
	if ((size_t)idx >= listing->items.count)
	{
		return NULL;
	}
	return (iw3_item*)iw3_array_at(&listing->items, (size_t)idx);
}

iw3_item* iw3_listing_find_path(const iw3_listing* listing, dd_string path)
{
	return iw3_listing_find(listing, iw3_item_key(path));
}

iw3_item* iw3_listing_at_order(const iw3_listing* listing, size_t position)
{
	if (listing == NULL || position >= listing->order.count)
	{
		return NULL;
	}
	const uint32_t* idx = (const uint32_t*)iw3_array_at(&listing->order, position);
	if ((size_t)*idx >= listing->items.count)
	{
		return NULL;
	}
	return (iw3_item*)iw3_array_at(&listing->items, (size_t)*idx);
}

/* ---- Item sets ----------------------------------------------------------------------------------------------- */

void iw3_item_set_init(iw3_item_set* set)
{
	if (set == NULL)
	{
		return;
	}
	iw3_array_init(&set->items, sizeof(iw3_item));
}

dd_status iw3_item_set_add(iw3_item_set* set, const iw3_item* item)
{
	if (set == NULL || item == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	iw3_item* dst = (iw3_item*)iw3_array_push(&set->items);
	if (dst == NULL)
	{
		return DD_NO_MEMORY;
	}
	*dst = *item;
	return DD_OK;
}

dd_status iw3_item_set_append(iw3_item_set* set, const iw3_item_set* other)
{
	if (set == NULL || other == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	if (other->items.count == 0)
	{
		return DD_OK;
	}
	return iw3_array_append(&set->items, iw3_array_bytes(&other->items));
}

dd_status iw3_item_set_copy(iw3_item_set* dst, const iw3_item_set* src)
{
	if (dst == NULL || src == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	return iw3_array_copy(&dst->items, &src->items);
}

void iw3_item_set_clear(iw3_item_set* set)
{
	if (set == NULL)
	{
		return;
	}
	iw3_array_clear(&set->items);
}

void iw3_item_set_free(iw3_item_set* set)
{
	if (set == NULL)
	{
		return;
	}
	iw3_array_free(&set->items);
}

bool iw3_item_set_eq(const iw3_item_set* a, const iw3_item_set* b)
{
	if (a == b)
	{
		return true;
	}
	if (a == NULL || b == NULL || a->items.count != b->items.count)
	{
		return false;
	}
	for (size_t i = 0; i < a->items.count; ++i)
	{
		const iw3_item* ia = iw3_item_set_at(a, i);
		const iw3_item* ib = iw3_item_set_at(b, i);
		if (ia->key != ib->key)
		{
			return false;
		}
	}
	return true;
}

/* ---- Item display info --------------------------------------------------------------------------------------- */

static iw3_icon icon_for_kind(iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_FOLDER: return IW3_ICON_FOLDER;
	case IW3_ITEM_IMAGE: return IW3_ICON_PHOTO;
	case IW3_ITEM_VIDEO: return IW3_ICON_VIDEO;
	case IW3_ITEM_AUDIO: return IW3_ICON_AUDIO;
	case IW3_ITEM_DOCUMENT: return IW3_ICON_DOCUMENT;
	case IW3_ITEM_OTHER: return IW3_ICON_DOCUMENT;
	}
	return IW3_ICON_DOCUMENT;
}

static dd_string path_parent(dd_string path)
{
	if (path.len == 0)
	{
		return iw3_string_empty();
	}
	size_t end = path.len;
	while (end > 0 && (path.p[end - 1] == '/' || path.p[end - 1] == '\\'))
	{
		--end;
	}
	for (size_t i = end; i > 0; --i)
	{
		if (path.p[i - 1] == '/' || path.p[i - 1] == '\\')
		{
			return dd_string_make(path.p, i - 1);
		}
	}
	return iw3_string_empty();
}

iw3_item_display_info iw3_item_populate_info(const iw3_item* item)
{
	iw3_item_display_info info;
	memset(&info, 0, sizeof info);
	if (item == NULL)
	{
		return info;
	}

	info.name = item->name;
	info.title = item->title.len > 0 ? item->title : item->name;
	info.folder = iw3_intern(path_parent(item->path));
	info.label = item->label;
	info.icon = icon_for_kind(item->kind);
	info.rating = item->rating;
	info.duration_ms = (int32_t)item->duration_ms;
	info.dimensions = (ld_size){(int32_t)item->width, (int32_t)item->height};
	info.size = item->size;
	info.created = item->media_created != 0 ? item->media_created : item->file_created;
	info.modified = item->modified;
	info.online_status = (iw3_item_online_status)item->online_status;

	if (item->width > 0 && item->height > 0)
	{
		snprintf(info.info, sizeof info.info, "%u x %u", item->width, item->height);
	}
	return info;
}

/* ---- CollectionState ----------------------------------------------------------------------------------------- */

static void collection_recount(iw3_collection_state* self)
{
	self->photo_count = 0;
	self->video_count = 0;
	self->audio_count = 0;
	self->folder_count = 0;

	for (size_t i = 0; i < self->items.count; ++i)
	{
		const iw3_folder_item* item = (const iw3_folder_item*)iw3_array_at(&self->items, i);
		switch (item->kind)
		{
		case IW3_ITEM_IMAGE: ++self->photo_count; break;
		case IW3_ITEM_VIDEO: ++self->video_count; break;
		case IW3_ITEM_AUDIO: ++self->audio_count; break;
		case IW3_ITEM_FOLDER: ++self->folder_count; break;
		case IW3_ITEM_DOCUMENT:
		case IW3_ITEM_OTHER: break;
		}
	}
}

static bool collection_shows(const iw3_collection_state* self, const iw3_folder_item* item)
{
	return (!self->photos_only || item->kind == IW3_ITEM_IMAGE) &&
	       (!self->videos_only || item->kind == IW3_ITEM_VIDEO) && (!self->audio_only || item->kind == IW3_ITEM_AUDIO);
}

/* The items of items the filters show, into out (initialised here): all or nothing. */
static dd_status collection_filter_into(const iw3_collection_state* self, const iw3_array* items, iw3_array* out)
{
	iw3_array_init(out, sizeof(iw3_folder_item));
	if (items->count == 0)
	{
		return DD_OK;
	}
	const dd_status st = iw3_array_reserve(out, items->count);
	if (st != DD_OK)
	{
		return st;
	}
	for (size_t i = 0; i < items->count; ++i)
	{
		const iw3_folder_item* item = (const iw3_folder_item*)iw3_array_at(items, i);
		if (collection_shows(self, item))
		{
			*(iw3_folder_item*)iw3_array_push(out) = *item;
		}
	}
	return DD_OK;
}

/* Sorts the items and refilters them, or, when memory is refused, leaves both lists as they were: the visible items
   then still match an order the items once had, never half a filter. */
static dd_status collection_sort_filter(iw3_collection_state* self, bool sort)
{
	if (sort)
	{
		const dd_status sorted = iw3_sort_items(&self->items, self->sort_field, self->sort_ascending);
		if (sorted != DD_OK)
		{
			return sorted;
		}
	}
	iw3_array visible;
	const dd_status st = collection_filter_into(self, &self->items, &visible);
	if (st != DD_OK)
	{
		iw3_array_free(&visible);
		return st;
	}
	iw3_array_free(&self->visible_items);
	self->visible_items = visible;
	return DD_OK;
}

static void collection_sort(iw3_collection_state* self)
{
	collection_recount(self);
	if (collection_sort_filter(self, true) != DD_OK)
	{
		iw3_log(iw3_cs("collection"), iw3_cs("Could not sort the items: out of memory."));
	}
}

static void collection_filter(iw3_collection_state* self)
{
	if (collection_sort_filter(self, false) != DD_OK)
	{
		iw3_log(iw3_cs("collection"), iw3_cs("Could not filter the items: out of memory."));
	}
}

void iw3_collection_state_init(iw3_collection_state* self)
{
	if (self == NULL)
	{
		return;
	}
	memset(self, 0, sizeof *self);
	iw3_array_init(&self->items, sizeof(iw3_folder_item));
	iw3_array_init(&self->visible_items, sizeof(iw3_folder_item));
	self->sort_ascending = true;
	self->sort_field = IW3_SORT_NAME;
	self->load_state = IW3_LOAD_EMPTY;
	self->load_error = DD_OK;
}

void iw3_collection_state_free(iw3_collection_state* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_array_free(&self->items);
	iw3_array_free(&self->visible_items);
}

void iw3_collection_state_clear(iw3_collection_state* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_array_clear(&self->items);
	iw3_array_clear(&self->visible_items);
	self->photo_count = 0;
	self->video_count = 0;
	self->audio_count = 0;
	self->folder_count = 0;
	self->load_state = IW3_LOAD_EMPTY;
	self->load_error = DD_OK;
}

void iw3_collection_state_begin_load(iw3_collection_state* self)
{
	if (self == NULL)
	{
		return;
	}
	self->load_state = IW3_LOAD_LOADING;
	self->load_error = DD_OK;
}

void iw3_collection_state_fail_load(iw3_collection_state* self, dd_status error)
{
	if (self == NULL)
	{
		return;
	}
	self->load_state = IW3_LOAD_FAILED;
	self->load_error = error;
}

dd_status iw3_collection_state_set_items(iw3_collection_state* self, const iw3_array* scan_items)
{
	if (self == NULL || scan_items == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	/* Built aside and swapped in whole: refused memory leaves the collection as it was. */
	iw3_array items;
	iw3_array_init(&items, sizeof(iw3_folder_item));
	iw3_array visible;
	iw3_array_init(&visible, sizeof(iw3_folder_item));
	dd_status st = iw3_array_copy(&items, scan_items);
	if (st == DD_OK)
	{
		st = iw3_sort_items(&items, self->sort_field, self->sort_ascending);
	}
	if (st == DD_OK)
	{
		st = collection_filter_into(self, &items, &visible);
	}
	if (st != DD_OK)
	{
		iw3_array_free(&items);
		iw3_array_free(&visible);
		return st;
	}
	iw3_array_free(&self->items);
	iw3_array_free(&self->visible_items);
	self->items = items;
	self->visible_items = visible;
	collection_recount(self);
	self->load_state = IW3_LOAD_READY;
	self->load_error = DD_OK;
	return DD_OK;
}

void iw3_collection_state_set_sort_field(iw3_collection_state* self, iw3_sort_field field)
{
	if (self == NULL)
	{
		return;
	}
	iw3_collection_state_set_sort(self, field, self->sort_ascending);
}

void iw3_collection_state_set_sort(iw3_collection_state* self, iw3_sort_field field, bool ascending)
{
	if (self == NULL)
	{
		return;
	}
	if (self->sort_field == field && self->sort_ascending == ascending)
	{
		return;
	}
	self->sort_field = field;
	self->sort_ascending = ascending;
	collection_sort(self);
}

void iw3_collection_state_set_photos_only(iw3_collection_state* self, bool photos_only)
{
	if (self == NULL)
	{
		return;
	}
	if (self->photos_only == photos_only && (!photos_only || (!self->videos_only && !self->audio_only)))
	{
		return;
	}
	self->photos_only = photos_only;
	if (photos_only)
	{
		self->videos_only = false;
		self->audio_only = false;
	}
	collection_filter(self);
}

void iw3_collection_state_set_videos_only(iw3_collection_state* self, bool videos_only)
{
	if (self == NULL || self->videos_only == videos_only)
	{
		return;
	}
	self->videos_only = videos_only;
	if (videos_only)
	{
		self->photos_only = false;
		self->audio_only = false;
	}
	collection_filter(self);
}

void iw3_collection_state_set_audio_only(iw3_collection_state* self, bool audio_only)
{
	if (self == NULL || self->audio_only == audio_only)
	{
		return;
	}
	self->audio_only = audio_only;
	if (audio_only)
	{
		self->photos_only = false;
		self->videos_only = false;
	}
	collection_filter(self);
}

void iw3_collection_state_clear_filters(iw3_collection_state* self)
{
	if (self == NULL || (!self->photos_only && !self->videos_only && !self->audio_only))
	{
		return;
	}
	self->photos_only = false;
	self->videos_only = false;
	self->audio_only = false;
	collection_filter(self);
}

void iw3_collection_state_resort(iw3_collection_state* self)
{
	if (self == NULL)
	{
		return;
	}
	collection_sort(self);
}

bool iw3_collection_state_set_dimensions(iw3_collection_state* self, dd_string path, int32_t width, int32_t height)
{
	if (self == NULL)
	{
		return false;
	}
	bool changed = false;
	for (size_t i = 0; i < self->items.count; ++i)
	{
		iw3_folder_item* item = (iw3_folder_item*)iw3_array_at(&self->items, i);
		if (iw3_path_equal(item->path, path))
		{
			if (item->width == width && item->height == height)
			{
				return false;
			}
			item->width = width;
			item->height = height;
			changed = true;
			break;
		}
	}
	if (!changed)
	{
		return false;
	}
	for (size_t i = 0; i < self->visible_items.count; ++i)
	{
		iw3_folder_item* vis = (iw3_folder_item*)iw3_array_at(&self->visible_items, i);
		if (iw3_path_equal(vis->path, path))
		{
			vis->width = width;
			vis->height = height;
			break;
		}
	}
	return true;
}

/* ---- SelectionModel ------------------------------------------------------------------------------------------ */

static bool sel_valid(const iw3_selection_model* self, int32_t index)
{
	return self != NULL && index >= 0 && index < self->count && (size_t)index < self->selected.count;
}

static void sel_set(iw3_selection_model* self, int32_t index, bool value)
{
	if (!sel_valid(self, index))
	{
		return;
	}
	uint8_t* slot = (uint8_t*)iw3_array_at(&self->selected, (size_t)index);
	const bool cur = (*slot != 0);
	if (cur == value)
	{
		return;
	}
	*slot = value ? 1 : 0;
	if (value)
	{
		++self->selected_count;
	}
	else
	{
		--self->selected_count;
	}
}

static void sel_clear_all(iw3_selection_model* self)
{
	if (self->selected.count > 0)
	{
		memset(self->selected.p, 0, self->selected.count);
	}
	self->selected_count = 0;
}

static void sel_only(iw3_selection_model* self, int32_t index)
{
	sel_clear_all(self);
	sel_set(self, index, true);
}

static void sel_extend_range(iw3_selection_model* self, int32_t index, bool control)
{
	if (!control)
	{
		sel_clear_all(self);
	}
	const int32_t first = self->anchor < index ? self->anchor : index;
	const int32_t last = self->anchor > index ? self->anchor : index;
	for (int32_t i = first; i <= last; ++i)
	{
		sel_set(self, i, true);
	}
}

void iw3_selection_model_init(iw3_selection_model* self)
{
	if (self == NULL)
	{
		return;
	}
	memset(self, 0, sizeof *self);
	iw3_array_init(&self->selected, sizeof(uint8_t));
	iw3_array_init(&self->marquee_base, sizeof(uint8_t));
	self->focus = -1;
	self->anchor = -1;
}

void iw3_selection_model_free(iw3_selection_model* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_array_free(&self->selected);
	iw3_array_free(&self->marquee_base);
}

void iw3_selection_model_reset(iw3_selection_model* self, int32_t count)
{
	if (self == NULL)
	{
		return;
	}
	self->count = count > 0 ? count : 0;
	iw3_array_clear(&self->selected);
	if (self->count > 0 && iw3_array_reserve(&self->selected, (size_t)self->count) == DD_OK)
	{
		memset(self->selected.p, 0, (size_t)self->count);
		self->selected.count = (size_t)self->count;
	}
	self->selected_count = 0;
	iw3_array_clear(&self->marquee_base);
	self->focus = self->count > 0 ? 0 : -1;
	self->anchor = self->focus;
}

void iw3_selection_model_click(iw3_selection_model* self, int32_t index, bool control, bool shift)
{
	if (!sel_valid(self, index))
	{
		return;
	}
	if (shift && self->anchor >= 0)
	{
		sel_extend_range(self, index, control);
	}
	else if (control)
	{
		sel_set(self, index, !iw3_selection_model_contains(self, index));
		self->anchor = index;
	}
	else
	{
		sel_only(self, index);
		self->anchor = index;
	}
	self->focus = index;
}

void iw3_selection_model_begin_marquee(iw3_selection_model* self, bool additive, int32_t origin_index)
{
	if (self == NULL)
	{
		return;
	}
	if (additive)
	{
		(void)iw3_array_copy(&self->marquee_base, &self->selected);
	}
	else
	{
		iw3_array_clear(&self->marquee_base);
		if (self->selected.count > 0 && iw3_array_reserve(&self->marquee_base, self->selected.count) == DD_OK)
		{
			memset(self->marquee_base.p, 0, self->selected.count);
			self->marquee_base.count = self->selected.count;
		}
	}
	if (sel_valid(self, origin_index))
	{
		self->focus = origin_index;
		self->anchor = origin_index;
	}
}

void iw3_selection_model_marquee(iw3_selection_model* self, iw3_index_view hit_ids)
{
	if (self == NULL)
	{
		return;
	}
	sel_clear_all(self);
	const size_t n = iw3_min_size(self->marquee_base.count, self->selected.count);
	for (size_t i = 0; i < n; ++i)
	{
		const uint8_t* base = (const uint8_t*)iw3_array_at(&self->marquee_base, i);
		if (*base != 0)
		{
			sel_set(self, (int32_t)i, true);
		}
	}
	for (size_t i = 0; i < hit_ids.len; ++i)
	{
		sel_set(self, hit_ids.p[i], true);
	}
}

static bool rects_intersect(ld_rect a, ld_rect b)
{
	return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

void iw3_selection_model_marquee_rects(iw3_selection_model* self, iw3_layout_element_bound_view items, ld_rect area)
{
	if (self == NULL)
	{
		return;
	}
	sel_clear_all(self);
	const size_t n = iw3_min_size(self->marquee_base.count, self->selected.count);
	for (size_t i = 0; i < n; ++i)
	{
		const uint8_t* base = (const uint8_t*)iw3_array_at(&self->marquee_base, i);
		if (*base != 0)
		{
			sel_set(self, (int32_t)i, true);
		}
	}
	for (size_t i = 0; i < items.len; ++i)
	{
		if (rects_intersect(items.p[i].bounds, area))
		{
			sel_set(self, items.p[i].id, true);
		}
	}
}

void iw3_selection_model_navigate(iw3_selection_model* self, int32_t index, bool control, bool shift)
{
	if (!sel_valid(self, index))
	{
		return;
	}
	if (shift && self->anchor >= 0)
	{
		sel_extend_range(self, index, control);
	}
	else if (!control)
	{
		sel_only(self, index);
		self->anchor = index;
	}
	else
	{
		self->anchor = index;
	}
	self->focus = index;
}

void iw3_selection_model_clear(iw3_selection_model* self)
{
	if (self == NULL)
	{
		return;
	}
	sel_clear_all(self);
	self->anchor = self->focus;
}

void iw3_selection_model_select_all(iw3_selection_model* self)
{
	if (self == NULL)
	{
		return;
	}
	if (self->selected.count > 0)
	{
		memset(self->selected.p, 1, self->selected.count);
	}
	self->selected_count = (size_t)self->count;
	if (self->count > 0)
	{
		self->focus = 0;
		self->anchor = 0;
	}
}

void iw3_selection_model_restore(iw3_selection_model* self, int32_t count, iw3_index_view selected, int32_t focus,
                                 int32_t fallback_focus)
{
	if (self == NULL)
	{
		return;
	}
	iw3_selection_model_reset(self, count);
	for (size_t i = 0; i < selected.len; ++i)
	{
		sel_set(self, selected.p[i], true);
	}
	if (sel_valid(self, focus))
	{
		self->focus = focus;
		self->anchor = focus;
	}
	else if (self->count > 0 && fallback_focus >= 0)
	{
		const int32_t clamped = iw3_clamp_i32(fallback_focus, 0, self->count - 1);
		self->focus = clamped;
		self->anchor = clamped;
	}
}

int32_t iw3_selection_model_move_focus(iw3_selection_model* self, int32_t delta)
{
	if (self == NULL || self->count <= 0)
	{
		return -1;
	}
	if (self->focus < 0)
	{
		self->focus = delta >= 0 ? 0 : self->count - 1;
	}
	else
	{
		self->focus = iw3_clamp_i32(self->focus + delta, 0, self->count - 1);
	}
	sel_only(self, self->focus);
	self->anchor = self->focus;
	return self->focus;
}

void iw3_selection_model_compare_select(iw3_selection_model* self, int32_t index, bool secondary)
{
	if (!sel_valid(self, index))
	{
		return;
	}
	if (!secondary || self->focus < 0)
	{
		sel_only(self, index);
		self->focus = index;
		self->anchor = index;
		return;
	}
	sel_clear_all(self);
	sel_set(self, self->focus, true);
	sel_set(self, index, true);
}

int32_t iw3_selection_model_secondary(const iw3_selection_model* self)
{
	if (self == NULL)
	{
		return -1;
	}
	for (int32_t i = 0; i < self->count; ++i)
	{
		if (i != self->focus && iw3_selection_model_contains(self, i))
		{
			return i;
		}
	}
	return -1;
}

bool iw3_selection_model_contains(const iw3_selection_model* self, int32_t index)
{
	if (!sel_valid(self, index))
	{
		return false;
	}
	const uint8_t* slot = (const uint8_t*)iw3_array_at(&self->selected, (size_t)index);
	return *slot != 0;
}

dd_status iw3_selection_model_selected(const iw3_selection_model* self, iw3_array* out_indexes)
{
	if (self == NULL || out_indexes == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	for (size_t i = 0; i < self->selected.count; ++i)
	{
		const uint8_t* slot = (const uint8_t*)iw3_array_at(&self->selected, i);
		if (*slot != 0)
		{
			int32_t* dst = (int32_t*)iw3_array_push(out_indexes);
			if (dst == NULL)
			{
				return DD_NO_MEMORY;
			}
			*dst = (int32_t)i;
		}
	}
	return DD_OK;
}

void iw3_selection_model_for_each(const iw3_selection_model* self, iw3_selection_visit_fn* fn, void* ctx)
{
	if (self == NULL || fn == NULL)
	{
		return;
	}
	for (size_t i = 0; i < self->selected.count; ++i)
	{
		const uint8_t* slot = (const uint8_t*)iw3_array_at(&self->selected, i);
		if (*slot != 0)
		{
			fn(ctx, (int32_t)i);
		}
	}
}
