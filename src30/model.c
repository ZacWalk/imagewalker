// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Implements ImageWalker 3.0's view state, navigation history, loading model, display form/facts,
// work progress reports, and recent state.
// Navigation, load quality and display facts carry forward NavigationHistory.h, LoadingModel.h and Display.cpp.

#include "model.h"

#include "app.h"
#include "app_util.h"
#include "av_format.h"
#include "av_player.h"
#include "av_sid.h"
#include "av_tracker.h"
#include "lib64/host/session.h"
#include "lib64/listing.h"
#include "lib64/roms.h"
#include "lib64/sid_render.h"
#include "libdesktop/platform/system.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/date.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/text/wildcard.h"
#include "model_display.h"
#include "metadata.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- Grading vocabulary -------------------------------------------------------------------------------------- */

const iw3_model_rate_label_def iw3_model_rate_label_defs[IW3_MODEL_RATE_LABEL_DEF_COUNT] = {
	{DD_STR(""), UINT32_C(0xFF2B1CE0), IW3_ICON_CLOSE},      {DD_STR("Select"), UINT32_C(0xFF6064FD), IW3_ICON_CHECK},
	{DD_STR("Second"), UINT32_C(0xFF51CCF2), IW3_ICON_STAR}, {DD_STR("Approved"), UINT32_C(0xFF58C96F), IW3_ICON_CHECK},
	{DD_STR("Review"), UINT32_C(0xFFF2B752), IW3_ICON_INFO}, {DD_STR("To Do"), UINT32_C(0xFFE08CD0), IW3_ICON_TIME},
};

const iw3_model_rate_label_def* iw3_model_find_rate_label_def(dd_string label)
{
	if (label.len == 0)
	{
		return NULL;
	}
	for (size_t i = 0; i < IW3_MODEL_RATE_LABEL_DEF_COUNT; ++i)
	{
		if (iw3_model_rate_label_defs[i].key.len > 0 && iw3_text_ieq(label, iw3_model_rate_label_defs[i].key))
		{
			return &iw3_model_rate_label_defs[i];
		}
	}
	return NULL;
}

/* ---- Texture and sampler helpers ----------------------------------------------------------------------------- */

ld_size iw3_calc_draw_shape(ld_size oriented_texture_extent, ld_size display_dimensions, bool is_video)
{
	if (is_video && display_dimensions.width > 0 && display_dimensions.height > 0)
	{
		return display_dimensions;
	}
	if (oriented_texture_extent.width > 0 && oriented_texture_extent.height > 0)
	{
		return oriented_texture_extent;
	}
	return display_dimensions;
}

draw_sampler iw3_calc_sampler(ld_size draw_extent, ld_size texture_extent, dd_orientation orientation, bool interactive,
                              bool provisional)
{
	(void)provisional;
	const bool swapped = dd_orientation_swaps_axes(orientation);
	const int32_t tex_w = swapped ? texture_extent.height : texture_extent.width;
	const int32_t tex_h = swapped ? texture_extent.width : texture_extent.height;

	if (draw_extent.width <= 0 || draw_extent.height <= 0 || tex_w <= 0 || tex_h <= 0)
	{
		return DRAW_SAMPLER_BILINEAR;
	}
	if (draw_extent.width == tex_w && draw_extent.height == tex_h)
	{
		return DRAW_SAMPLER_POINT;
	}
	if (interactive)
	{
		return DRAW_SAMPLER_BILINEAR;
	}
	if (draw_extent.width > tex_w * 2 || draw_extent.height > tex_h * 2)
	{
		return DRAW_SAMPLER_POINT;
	}
	return DRAW_SAMPLER_BICUBIC;
}

draw_sampler iw3_calc_video_sampler(ld_size picture_extent, ld_size texture_extent, dd_orientation orientation,
                                    bool interactive)
{
	const bool swapped = dd_orientation_swaps_axes(orientation);
	const int32_t tex_w = swapped ? texture_extent.height : texture_extent.width;
	const int32_t tex_h = swapped ? texture_extent.width : texture_extent.height;
	if (picture_extent.width < tex_w || picture_extent.height < tex_h)
	{
		return DRAW_SAMPLER_BILINEAR;
	}
	return iw3_calc_sampler(picture_extent, texture_extent, orientation, interactive, false);
}

/* ---- Work progress reports ----------------------------------------------------------------------------------- */

void iw3_work_progress_reports_init(iw3_work_progress_reports* self)
{
	if (self != NULL)
	{
		memset(self, 0, sizeof *self);
	}
}

void iw3_work_progress_reports_update(iw3_work_progress_reports* self, const void* source, int64_t done, int64_t total)
{
	if (self == NULL || source == NULL)
	{
		return;
	}
	for (size_t i = 0; i < self->count; ++i)
	{
		if (self->items[i].source == source)
		{
			for (size_t j = i; j + 1 < self->count; ++j)
			{
				self->items[j] = self->items[j + 1];
			}
			self->items[self->count - 1] = (iw3_work_progress_report){source, done, total};
			return;
		}
	}
	if (self->count < IW3_MAX_WORK_PROGRESS_REPORTS)
	{
		self->items[self->count++] = (iw3_work_progress_report){source, done, total};
	}
}

bool iw3_work_progress_reports_finish(iw3_work_progress_reports* self, const void* source)
{
	if (self == NULL || source == NULL)
	{
		return false;
	}
	for (size_t i = 0; i < self->count; ++i)
	{
		if (self->items[i].source == source)
		{
			for (size_t j = i; j + 1 < self->count; ++j)
			{
				self->items[j] = self->items[j + 1];
			}
			--self->count;
			return true;
		}
	}
	return false;
}

bool iw3_work_progress_reports_latest(const iw3_work_progress_reports* self, iw3_work_progress_report* out)
{
	if (self == NULL || self->count == 0)
	{
		return false;
	}
	if (out != NULL)
	{
		*out = self->items[self->count - 1];
	}
	return true;
}

/* ---- Recent state -------------------------------------------------------------------------------------------- */

void iw3_recent_state_init(iw3_recent_state* self)
{
	if (self != NULL)
	{
		memset(self, 0, sizeof *self);
	}
}

void iw3_recent_state_add(iw3_recent_state* self, dd_string v)
{
	if (self == NULL || v.len == 0)
	{
		return;
	}
	const dd_string interned = iw3_intern(v);
	size_t existing = self->count;
	for (size_t i = 0; i < self->count; ++i)
	{
		if (iw3_text_ieq(self->items[i], interned))
		{
			existing = i;
			break;
		}
	}
	if (existing < self->count)
	{
		for (size_t i = existing; i > 0; --i)
		{
			self->items[i] = self->items[i - 1];
		}
		self->items[0] = interned;
		return;
	}
	if (self->count < IW3_RECENT_MAX_SIZE)
	{
		++self->count;
	}
	for (size_t i = self->count - 1; i > 0; --i)
	{
		self->items[i] = self->items[i - 1];
	}
	self->items[0] = interned;
}

void iw3_recent_state_read(iw3_recent_state* self, dd_string section, dd_string key, const sys_settings* properties)
{
	iw3_recent_state_init(self);
	if (self == NULL || properties == NULL)
	{
		return;
	}
	for (size_t i = 0; i < IW3_RECENT_MAX_SIZE; ++i)
	{
		char item_key[128];
		const int n = snprintf(item_key, sizeof item_key, "%.*s_%zu", (int)key.len, (const char*)key.p, i);
		if (n <= 0)
		{
			continue;
		}
		char buf[IW3_PATH_CAP];
		dd_string val = iw3_string_empty();
		if (sys_settings_get_text(properties, section, dd_string_make((const uint8_t*)item_key, (size_t)n),
		                          dd_slice_of(buf, sizeof buf), &val, NULL) == DD_OK &&
		    val.len > 0)
		{
			self->items[self->count++] = iw3_intern(val);
		}
		else
		{
			break;
		}
	}
}

void iw3_recent_state_write(const iw3_recent_state* self, dd_string section, dd_string key, sys_settings* properties)
{
	if (self == NULL || properties == NULL)
	{
		return;
	}
	for (size_t i = 0; i < self->count; ++i)
	{
		char item_key[128];
		const int n = snprintf(item_key, sizeof item_key, "%.*s_%zu", (int)key.len, (const char*)key.p, i);
		if (n > 0)
		{
			(void)sys_settings_set_text(properties, section, dd_string_make((const uint8_t*)item_key, (size_t)n),
			                            self->items[i]);
		}
	}
}

/* ---- NavigationHistory --------------------------------------------------------------------------------------- */

void iw3_history_state_init(iw3_history_state* self)
{
	if (self == NULL)
	{
		return;
	}
	memset(self, 0, sizeof *self);
	iw3_array_init(&self->entries, sizeof(dd_string));
}

void iw3_history_state_free(iw3_history_state* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_array_free(&self->entries);
	self->index = 0;
	self->previous = 0;
}

void iw3_history_state_visit(iw3_history_state* self, dd_string folder)
{
	if (self == NULL || folder.len == 0)
	{
		return;
	}
	const dd_string interned = iw3_intern(folder);
	if (self->entries.count > 0)
	{
		const dd_string* cur = (const dd_string*)iw3_array_at(&self->entries, self->index);
		if (iw3_path_equal(*cur, interned))
		{
			return;
		}
		const size_t erase_from = self->index + 1;
		if (erase_from < self->entries.count)
		{
			iw3_array_remove_range(&self->entries, erase_from, self->entries.count - erase_from);
		}
	}
	dd_string* slot = (dd_string*)iw3_array_push(&self->entries);
	if (slot == NULL)
	{
		return;
	}
	*slot = interned;
	if (self->entries.count > IW3_HISTORY_MAX_SIZE)
	{
		iw3_array_remove(&self->entries, 0);
	}
	self->index = self->entries.count - 1;
}

bool iw3_history_state_go(iw3_history_state* self, int32_t direction, dd_string* out_folder)
{
	if (self == NULL || direction == 0)
	{
		return false;
	}
	if (direction < 0 && !iw3_history_state_can_go_back(self))
	{
		return false;
	}
	if (direction > 0 && !iw3_history_state_can_go_forward(self))
	{
		return false;
	}
	self->previous = self->index;
	self->index = direction < 0 ? self->index - 1 : self->index + 1;
	if (out_folder != NULL)
	{
		*out_folder = *(const dd_string*)iw3_array_at(&self->entries, self->index);
	}
	return true;
}

void iw3_history_state_rollback(iw3_history_state* self)
{
	if (self == NULL)
	{
		return;
	}
	if (self->previous < self->entries.count)
	{
		self->index = self->previous;
	}
}

void iw3_history_state_forget(iw3_history_state* self, dd_string folder)
{
	if (self == NULL)
	{
		return;
	}
	size_t pos = 0;
	while (pos < self->entries.count)
	{
		const dd_string* entry = (const dd_string*)iw3_array_at(&self->entries, pos);
		if (!iw3_path_equal(*entry, folder))
		{
			++pos;
			continue;
		}
		iw3_array_remove(&self->entries, pos);
		if (self->index > pos || (self->index == pos && self->index + 1 >= self->entries.count))
		{
			self->index = self->index > 0 ? self->index - 1 : 0;
		}
	}
	self->previous = self->index;
}

dd_string iw3_history_state_current(const iw3_history_state* self)
{
	if (self == NULL || self->entries.count == 0)
	{
		return iw3_string_empty();
	}
	return *(const dd_string*)iw3_array_at(&self->entries, self->index);
}

bool iw3_parent_folder(dd_string folder, dd_slice_u8 out, dd_string* out_parent)
{
	if (folder.len == 0 || out.len == 0 || out_parent == NULL)
	{
		return false;
	}
	/* Trim trailing separators except root ("/" or "C:\"). */
	size_t len = folder.len;
	while (len > 1 && (folder.p[len - 1] == '\\' || folder.p[len - 1] == '/'))
	{
		if (len == 3 && folder.p[1] == ':')
		{
			return false; /* "C:\" is a root path */
		}
		--len;
	}
	if (len == 1 && (folder.p[0] == '/' || folder.p[0] == '\\'))
	{
		return false; /* "/" is root */
	}
	if (len == 2 && folder.p[1] == ':')
	{
		return false; /* "C:" drive-relative */
	}

	size_t slash = len;
	while (slash > 0 && folder.p[slash - 1] != '\\' && folder.p[slash - 1] != '/')
	{
		--slash;
	}
	if (slash == 0)
	{
		return false;
	}

	size_t parent_len = slash;
	if (parent_len == 3 && folder.p[1] == ':')
	{
		/* Keep "C:\" */
	}
	else if (parent_len > 1)
	{
		--parent_len;
	}

	if (parent_len == 2 && folder.p[1] == ':')
	{
		/* Exclude drive-relative "C:" */
		return false;
	}

	const dd_string parent = dd_string_make(folder.p, parent_len);
	if (iw3_path_equal(parent, folder))
	{
		return false;
	}
	*out_parent = iw3_text_copy(out, parent);
	return out_parent->len > 0;
}

/* ---- LoadingModel -------------------------------------------------------------------------------------------- */

static void loading_clear_satisfied_need(iw3_loading_model* self)
{
	if (self->held_width >= self->required_width && self->held_height >= self->required_height)
	{
		self->required_width = 0;
		self->required_height = 0;
	}
}

void iw3_loading_model_init(iw3_loading_model* self)
{
	if (self != NULL)
	{
		memset(self, 0, sizeof *self);
	}
}

void iw3_loading_model_begin(iw3_loading_model* self, uint64_t generation, int32_t required_width,
                             int32_t required_height, bool shaped_placeholder)
{
	if (self == NULL)
	{
		return;
	}
	self->generation = generation;
	self->phase = shaped_placeholder ? IW3_LOADING_PHASE_PLACEHOLDER : IW3_LOADING_PHASE_NONE;
	self->failure = IW3_LOADING_FAILURE_NONE;
	self->held_width = 0;
	self->held_height = 0;
	self->required_width = 0;
	self->required_height = 0;
	iw3_loading_model_require(self, required_width, required_height);
}

void iw3_loading_model_seed_thumbnail(iw3_loading_model* self, int32_t width, int32_t height)
{
	if (self == NULL || width <= 0 || height <= 0)
	{
		return;
	}
	self->phase = IW3_LOADING_PHASE_THUMBNAIL;
	self->held_width = width;
	self->held_height = height;
	loading_clear_satisfied_need(self);
}

void iw3_loading_model_require(iw3_loading_model* self, int32_t width, int32_t height)
{
	if (self == NULL)
	{
		return;
	}
	const int32_t w = width > 0 ? width : 0;
	const int32_t h = height > 0 ? height : 0;
	if (w > self->required_width)
	{
		self->required_width = w;
	}
	if (h > self->required_height)
	{
		self->required_height = h;
	}
}

void iw3_loading_model_cap_need_to_source(iw3_loading_model* self, int32_t width, int32_t height)
{
	if (self == NULL)
	{
		return;
	}
	if (width > 0 && height > 0 && self->required_width > 0 && self->required_height > 0)
	{
		const double sx = (double)self->required_width / (double)width;
		const double sy = (double)self->required_height / (double)height;
		double scale = sx < sy ? sx : sy;
		if (scale > 1.0)
		{
			scale = 1.0;
		}
		const int32_t rw = (int32_t)((double)width * scale);
		const int32_t rh = (int32_t)((double)height * scale);
		self->required_width = rw > 1 ? rw : 1;
		self->required_height = rh > 1 ? rh : 1;
	}
	else
	{
		if (width > 0 && self->required_width > width)
		{
			self->required_width = width;
		}
		if (height > 0 && self->required_height > height)
		{
			self->required_height = height;
		}
	}
	loading_clear_satisfied_need(self);
}

bool iw3_loading_model_apply(iw3_loading_model* self, uint64_t generation, iw3_loading_phase phase, int32_t width,
                             int32_t height)
{
	if (self == NULL || generation != self->generation || width <= 0 || height <= 0 || phase < self->phase)
	{
		return false;
	}
	if (phase == self->phase && (width < self->held_width || height < self->held_height ||
	                             (width == self->held_width && height == self->held_height)))
	{
		return false;
	}
	self->phase = phase;
	self->held_width = width;
	self->held_height = height;
	self->failure = IW3_LOADING_FAILURE_NONE;
	loading_clear_satisfied_need(self);
	return true;
}

bool iw3_loading_model_fail(iw3_loading_model* self, uint64_t generation, iw3_loading_failure failure)
{
	if (self == NULL || generation != self->generation)
	{
		return false;
	}
	self->failure = failure;
	return true;
}

/* ---- Display form and facts ---------------------------------------------------------------------------------- */

static bool is_media_kind(iw3_item_kind kind)
{
	return kind == IW3_ITEM_VIDEO || kind == IW3_ITEM_AUDIO;
}

iw3_icon iw3_display_kind_icon(iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_FOLDER: return IW3_ICON_FOLDER;
	case IW3_ITEM_IMAGE: return IW3_ICON_PHOTO;
	case IW3_ITEM_VIDEO: return IW3_ICON_VIDEO;
	case IW3_ITEM_AUDIO: return IW3_ICON_AUDIO;
	case IW3_ITEM_DOCUMENT:
	case IW3_ITEM_OTHER: return IW3_ICON_DOCUMENT;
	}
	return IW3_ICON_DOCUMENT;
}

bool iw3_display_comparable(iw3_item_kind first, iw3_item_kind second)
{
	return first == second && (first == IW3_ITEM_IMAGE || first == IW3_ITEM_VIDEO || first == IW3_ITEM_AUDIO);
}

iw3_display_form iw3_display_choose(iw3_item_kind_view selected)
{
	if (selected.len == 0)
	{
		return IW3_DISPLAY_FORM_NONE;
	}
	if (selected.len == 1)
	{
		switch (selected.p[0])
		{
		case IW3_ITEM_IMAGE: return IW3_DISPLAY_FORM_PHOTO;
		case IW3_ITEM_VIDEO:
		case IW3_ITEM_AUDIO: return IW3_DISPLAY_FORM_MEDIA;
		case IW3_ITEM_FOLDER: return IW3_DISPLAY_FORM_FOLDER;
		case IW3_ITEM_DOCUMENT:
		case IW3_ITEM_OTHER: return IW3_DISPLAY_FORM_FILE;
		}
	}
	if (selected.len == 2 && iw3_display_comparable(selected.p[0], selected.p[1]))
	{
		return IW3_DISPLAY_FORM_COMPARISON;
	}
	return IW3_DISPLAY_FORM_SUMMARY;
}

iw3_display_enter iw3_display_enter_action(const iw3_item_set* selected, bool fullscreen)
{
	const size_t count = iw3_item_set_count(selected);
	if (count == 0)
	{
		return IW3_DISPLAY_ENTER_SELECT_NEXT;
	}

	bool all_media = true;
	for (size_t i = 0; i < count; ++i)
	{
		const iw3_item_kind kind = iw3_item_set_at(selected, i)->kind;
		if (kind == IW3_ITEM_FOLDER)
		{
			return count == 1 ? IW3_DISPLAY_ENTER_OPEN_FOLDER : IW3_DISPLAY_ENTER_NOTHING;
		}
		all_media = all_media && (kind == IW3_ITEM_IMAGE || is_media_kind(kind));
	}
	if (all_media)
	{
		return fullscreen ? IW3_DISPLAY_ENTER_NEXT_ITEM : IW3_DISPLAY_ENTER_FULLSCREEN;
	}
	return IW3_DISPLAY_ENTER_OPEN_WITH;
}

static dd_string path_filename_view(dd_string path)
{
	size_t end = path.len;
	while (end > 0 && (path.p[end - 1] == '\\' || path.p[end - 1] == '/'))
	{
		--end;
	}
	for (size_t i = end; i > 0; --i)
	{
		if (path.p[i - 1] == '\\' || path.p[i - 1] == '/')
		{
			return dd_string_make(path.p + i, end - i);
		}
	}
	return dd_string_make(path.p, end);
}

static dd_string path_parent_view(dd_string path)
{
	size_t end = path.len;
	while (end > 0 && (path.p[end - 1] == '\\' || path.p[end - 1] == '/'))
	{
		--end;
	}
	for (size_t i = end; i > 0; --i)
	{
		if (path.p[i - 1] == '\\' || path.p[i - 1] == '/')
		{
			return dd_string_make(path.p, i - 1);
		}
	}
	return iw3_string_empty();
}

dd_string iw3_display_title_of(const iw3_folder_item* item, const iw3_item_metadata* metadata, dd_slice_u8 out)
{
	if (metadata != NULL && metadata->title.len > 0)
	{
		return iw3_text_copy(out, metadata->title);
	}
	if (item == NULL)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const dd_string name = path_filename_view(item->path);
	return iw3_text_copy(out, name.len > 0 ? name : item->path);
}

dd_string iw3_display_stars(int32_t rating, dd_slice_u8 out)
{
	if (rating < 0)
	{
		return iw3_text_copy(out, iw3_cs("Rejected"));
	}
	const int32_t filled = rating < 5 ? rating : 5;
	if (filled <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	uint8_t buf[32];
	size_t pos = 0;
	for (int32_t i = 0; i < 5 && pos + 4 <= sizeof buf; ++i)
	{
		/* UTF-8 for U+2605 (★ = E2 98 85) and U+2606 (☆ = E2 98 86) */
		buf[pos++] = 0xE2;
		buf[pos++] = 0x98;
		buf[pos++] = (uint8_t)(i < filled ? 0x85 : 0x86);
	}
	return iw3_text_copy(out, dd_string_make(buf, pos));
}

dd_string iw3_display_taken_text(int64_t seconds, dd_slice_u8 out)
{
	if (seconds <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const txt_date d = {TXT_DATE_OFFSET_1970 + (uint64_t)seconds * TXT_DATE_INTERVALS_PER_SECOND};
	const txt_day day = txt_date_to_day(d);
	if (txt_day_is_empty(day))
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	char buf[32];
	const int n = snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d", day.year, day.month, day.day, day.hour,
	                       day.minute);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	return iw3_text_copy(out, dd_string_make((const uint8_t*)buf, (size_t)n));
}

static void join_parts(dd_slice_u8 out, const dd_string* parts, size_t count, dd_string sep)
{
	iw3_text_copy(out, iw3_string_empty());
	bool any = false;
	for (size_t i = 0; i < count; ++i)
	{
		if (parts[i].len == 0)
		{
			continue;
		}
		if (any)
		{
			iw3_text_append(out, sep);
		}
		iw3_text_append(out, parts[i]);
		any = true;
	}
}

dd_string iw3_display_exposure_text(const iw3_item_metadata* metadata, dd_slice_u8 out)
{
	if (metadata == NULL)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const dd_string parts[4] = {metadata->exposure_text, metadata->aperture_text, metadata->iso_text,
	                            metadata->focal_length_text};
	join_parts(out, parts, 4, iw3_cs(" \xC2\xB7 "));
	return iw3_text_of(dd_view_u8_make(out.p, out.len));
}

dd_string iw3_display_position_text(double latitude, double longitude, dd_slice_u8 out)
{
	if (!isfinite(latitude) || !isfinite(longitude))
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	char buf[64];
	const int n = snprintf(buf, sizeof buf, "%.4f\xC2\xB0 %c, %.4f\xC2\xB0 %c", fabs(latitude),
	                       latitude < 0.0 ? 'S' : 'N', fabs(longitude), longitude < 0.0 ? 'W' : 'E');
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	return iw3_text_copy(out, dd_string_make((const uint8_t*)buf, (size_t)n));
}

static void panel_add_row(iw3_display_panel* panel, iw3_icon icon, dd_string text)
{
	if (text.len == 0 || panel->row_count >= IW3_DISPLAY_MAX_ROWS)
	{
		return;
	}
	iw3_display_row* r = &panel->rows[panel->row_count++];
	r->icon = icon;
	iw3_text_copy(dd_slice_of(r->text, sizeof r->text), text);
}

static dd_string format_modified(const iw3_folder_item* item, const iw3_item_metadata* md, dd_slice_u8 out)
{
	if (md != NULL && md->has_modified)
	{
		return iw3_format_modified(md->modified, out);
	}
	if (item != NULL && item->has_modified)
	{
		return iw3_format_modified(item->modified, out);
	}
	return iw3_text_copy(out, iw3_string_empty());
}

static dd_string format_size_str(const iw3_folder_item* item, const iw3_item_metadata* md, dd_slice_u8 out)
{
	if (item == NULL || item->kind == IW3_ITEM_FOLDER)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	if (md != NULL && md->has_size)
	{
		return iw3_format_size(md->size, out);
	}
	if (item->has_size)
	{
		return iw3_format_size(item->size, out);
	}
	return iw3_text_copy(out, iw3_string_empty());
}

static ld_size pixels_of(const iw3_folder_item* item, const iw3_item_metadata* md)
{
	if (md != NULL && md->width > 0 && md->height > 0)
	{
		return (ld_size){(int32_t)md->width, (int32_t)md->height};
	}
	if (md != NULL && md->video_width > 0 && md->video_height > 0)
	{
		return (ld_size){(int32_t)md->video_width, (int32_t)md->video_height};
	}
	if (item != NULL)
	{
		return (ld_size){(int32_t)item->width, (int32_t)item->height};
	}
	return (ld_size){0, 0};
}

static dd_string format_pixels_str(const iw3_folder_item* item, const iw3_item_metadata* md, dd_slice_u8 out)
{
	const ld_size px = pixels_of(item, md);
	if (px.width <= 0 || px.height <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	char dim_buf[64];
	const dd_string dims = iw3_format_dimensions(px.width, px.height, dd_slice_of(dim_buf, sizeof dim_buf));
	const double mp = (double)px.width * (double)px.height / 1e6;
	if (item != NULL && item->kind == IW3_ITEM_IMAGE && mp >= 0.1)
	{
		char buf[128];
		const int n = snprintf(buf, sizeof buf, "%.*s (%.1f MP)", (int)dims.len, (const char*)dims.p, mp);
		if (n > 0)
		{
			return iw3_text_copy(out, dd_string_make((const uint8_t*)buf, (size_t)n));
		}
	}
	return iw3_text_copy(out, dims);
}

static dd_string format_duration_str(const iw3_folder_item* item, const iw3_item_metadata* md, dd_slice_u8 out)
{
	if (md != NULL && md->has_duration)
	{
		return iw3_media_duration_text(md->duration, out);
	}
	if (item != NULL && item->has_duration)
	{
		return iw3_media_duration_text(item->duration, out);
	}
	return iw3_text_copy(out, iw3_string_empty());
}

static dd_string format_place_str(const iw3_item_metadata* md, dd_slice_u8 out)
{
	if (md == NULL)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	char pos_buf[64];
	dd_string pos = iw3_string_empty();
	if (iw3_item_metadata_has_gps(md))
	{
		pos = iw3_display_position_text(md->coordinate.latitude, md->coordinate.longitude,
		                                dd_slice_of(pos_buf, sizeof pos_buf));
	}
	const dd_string parts[2] = {md->location_place, pos};
	join_parts(out, parts, 2, iw3_cs(" \xC2\xB7 "));
	return iw3_text_of(dd_view_u8_make(out.p, out.len));
}

static dd_string format_tags_str(const iw3_item_metadata* md, dd_slice_u8 out)
{
	if (md == NULL || md->keywords.len == 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	iw3_text_copy(out, iw3_string_empty());
	const size_t shown = 6;
	size_t count = 0;
	size_t pos = 0;
	while (pos < md->keywords.len)
	{
		while (pos < md->keywords.len && (md->keywords.p[pos] == ' ' || md->keywords.p[pos] == '\t' ||
		                                  md->keywords.p[pos] == ';' || md->keywords.p[pos] == ','))
		{
			++pos;
		}
		if (pos >= md->keywords.len)
		{
			break;
		}
		const size_t start = pos;
		while (pos < md->keywords.len && md->keywords.p[pos] != ' ' && md->keywords.p[pos] != '\t' &&
		       md->keywords.p[pos] != ';' && md->keywords.p[pos] != ',')
		{
			++pos;
		}
		if (count < shown)
		{
			if (count > 0)
			{
				iw3_text_append(out, iw3_cs(", "));
			}
			iw3_text_append(out, dd_string_make(md->keywords.p + start, pos - start));
		}
		++count;
	}
	if (count > shown)
	{
		char more[32];
		const int n = snprintf(more, sizeof more, " +%zu", count - shown);
		if (n > 0)
		{
			iw3_text_append(out, dd_string_make((const uint8_t*)more, (size_t)n));
		}
	}
	return iw3_text_of(dd_view_u8_make(out.p, out.len));
}

static dd_string format_music_str(const iw3_item_metadata* md, dd_slice_u8 out)
{
	if (md == NULL)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	char year_buf[16];
	dd_string year_str = iw3_string_empty();
	if (md->year > 0)
	{
		const int n = snprintf(year_buf, sizeof year_buf, "%d", md->year);
		if (n > 0)
		{
			year_str = dd_string_make((const uint8_t*)year_buf, (size_t)n);
		}
	}
	const dd_string parts[4] = {md->artist, md->album, md->genre, year_str};
	join_parts(out, parts, 4, iw3_cs(" \xC2\xB7 "));
	return iw3_text_of(dd_view_u8_make(out.p, out.len));
}

void iw3_display_single(const iw3_folder_item* item, const iw3_item_metadata* metadata, bool compact,
                        iw3_display_panel* out)
{
	if (out == NULL)
	{
		return;
	}
	memset(out, 0, sizeof *out);
	if (item == NULL)
	{
		return;
	}

	const dd_string title = iw3_display_title_of(item, metadata, dd_slice_of(out->title, sizeof out->title));
	if (metadata != NULL && metadata->has_rating && metadata->rating != 0)
	{
		out->has_rating = true;
		out->rating = metadata->rating;
	}

	const dd_string name = path_filename_view(item->path);
	char taken_buf[64];
	const dd_string taken = metadata != NULL
	                            ? iw3_display_taken_text(metadata->taken, dd_slice_of(taken_buf, sizeof taken_buf))
	                            : iw3_string_empty();
	char mod_buf[64];
	const dd_string modified = format_modified(item, metadata, dd_slice_of(mod_buf, sizeof mod_buf));

	if (item->kind == IW3_ITEM_FOLDER)
	{
		panel_add_row(out, IW3_ICON_FOLDER, path_parent_view(item->path));
		if (modified.len > 0)
		{
			char row_buf[IW3_LINE_CAP];
			iw3_text_copy(dd_slice_of(row_buf, sizeof row_buf), iw3_cs("Modified "));
			panel_add_row(out, IW3_ICON_TIME, iw3_text_append(dd_slice_of(row_buf, sizeof row_buf), modified));
		}
		return;
	}

	char detail_buf[IW3_LINE_CAP];
	const dd_slice_u8 detail = dd_slice_of(detail_buf, sizeof detail_buf);
	if (compact)
	{
		panel_add_row(out, IW3_ICON_TIME, taken.len > 0 ? taken : modified);
		if (metadata != NULL)
		{
			char exp_buf[256];
			const dd_string exp = iw3_display_exposure_text(metadata, dd_slice_of(exp_buf, sizeof exp_buf));
			const dd_string cam_parts[2] = {metadata->camera, exp};
			join_parts(detail, cam_parts, 2, iw3_cs(" \xC2\xB7 "));
			panel_add_row(out, IW3_ICON_CAMERA, iw3_cs(detail_buf));

			if (is_media_kind(item->kind))
			{
				panel_add_row(out, IW3_ICON_MUSIC, format_music_str(metadata, detail));
			}
			panel_add_row(out, IW3_ICON_LOCATION, format_place_str(metadata, detail));
		}
		char px_buf[128];
		char dur_buf[64];
		char dim_row[256];
		const dd_string dim_parts[2] = {
			format_pixels_str(item, metadata, dd_slice_of(px_buf, sizeof px_buf)),
			format_duration_str(item, metadata, dd_slice_of(dur_buf, sizeof dur_buf)),
		};
		join_parts(dd_slice_of(dim_row, sizeof dim_row), dim_parts, 2, iw3_cs(" \xC2\xB7 "));
		panel_add_row(out, iw3_display_kind_icon(item->kind),
		              iw3_text_of(dd_view_u8_make((const uint8_t*)dim_row, sizeof dim_row)));
		return;
	}

	/* Non-compact single item */
	{
		char type_buf[128];
		dd_string type_str = iw3_string_empty();
		if (item->kind != IW3_ITEM_IMAGE && !is_media_kind(item->kind))
		{
			type_str = iw3_format_item_type(item->path, item->kind, dd_slice_of(type_buf, sizeof type_buf));
		}
		char sz_buf[64];
		const dd_string sz_str = format_size_str(item, metadata, dd_slice_of(sz_buf, sizeof sz_buf));
		const dd_string parts[3] = {
			dd_string_eq(title, name) ? iw3_string_empty() : name,
			type_str,
			sz_str,
		};
		char row_buf[IW3_LINE_CAP];
		join_parts(dd_slice_of(row_buf, sizeof row_buf), parts, 3, iw3_cs(" \xC2\xB7 "));
		panel_add_row(out, iw3_display_kind_icon(item->kind),
		              iw3_text_of(dd_view_u8_make((const uint8_t*)row_buf, sizeof row_buf)));
	}

	{
		char t_buf[128];
		dd_string t_str = iw3_string_empty();
		if (taken.len > 0)
		{
			iw3_text_copy(dd_slice_of(t_buf, sizeof t_buf), iw3_cs("Taken "));
			t_str = iw3_text_append(dd_slice_of(t_buf, sizeof t_buf), taken);
		}
		char m_buf[128];
		dd_string m_str = iw3_string_empty();
		if (modified.len > 0)
		{
			iw3_text_copy(dd_slice_of(m_buf, sizeof m_buf), iw3_cs("Modified "));
			m_str = iw3_text_append(dd_slice_of(m_buf, sizeof m_buf), modified);
		}
		const dd_string parts[2] = {t_str, m_str};
		char row_buf[IW3_LINE_CAP];
		join_parts(dd_slice_of(row_buf, sizeof row_buf), parts, 2, iw3_cs(" \xC2\xB7 "));
		panel_add_row(out, IW3_ICON_TIME, iw3_text_of(dd_view_u8_make((const uint8_t*)row_buf, sizeof row_buf)));
	}

	if (item->kind == IW3_ITEM_IMAGE)
	{
		char px_buf[128];
		const dd_string parts[2] = {
			format_pixels_str(item, metadata, dd_slice_of(px_buf, sizeof px_buf)),
			metadata != NULL ? metadata->color_profile : iw3_string_empty(),
		};
		char row_buf[IW3_LINE_CAP];
		join_parts(dd_slice_of(row_buf, sizeof row_buf), parts, 2, iw3_cs(" \xC2\xB7 "));
		panel_add_row(out, IW3_ICON_DIMENSIONS, iw3_text_of(dd_view_u8_make((const uint8_t*)row_buf, sizeof row_buf)));
	}
	else if (is_media_kind(item->kind))
	{
		char px_buf[128];
		char dur_buf[64];
		char fps_buf[32];
		dd_string fps_str = iw3_string_empty();
		if (metadata != NULL && metadata->frame_rate > 0.0f)
		{
			const int n = snprintf(fps_buf, sizeof fps_buf, "%.3g fps", (double)metadata->frame_rate);
			if (n > 0)
			{
				fps_str = dd_string_make((const uint8_t*)fps_buf, (size_t)n);
			}
		}
		const dd_string parts[4] = {
			format_pixels_str(item, metadata, dd_slice_of(px_buf, sizeof px_buf)),
			format_duration_str(item, metadata, dd_slice_of(dur_buf, sizeof dur_buf)),
			fps_str,
			metadata != NULL ? metadata->codec : iw3_string_empty(),
		};
		char row_buf[IW3_LINE_CAP];
		join_parts(dd_slice_of(row_buf, sizeof row_buf), parts, 4, iw3_cs(" \xC2\xB7 "));
		panel_add_row(out, IW3_ICON_DIMENSIONS, iw3_text_of(dd_view_u8_make((const uint8_t*)row_buf, sizeof row_buf)));
	}

	if (metadata != NULL)
	{
		char exp_buf[256];
		const dd_string cam_parts[3] = {
			metadata->camera,
			metadata->lens,
			iw3_display_exposure_text(metadata, dd_slice_of(exp_buf, sizeof exp_buf)),
		};
		join_parts(detail, cam_parts, 3, iw3_cs(" \xC2\xB7 "));
		panel_add_row(out, IW3_ICON_CAMERA, iw3_cs(detail_buf));

		if (is_media_kind(item->kind))
		{
			panel_add_row(out, IW3_ICON_MUSIC, format_music_str(metadata, detail));
		}
		if (metadata->audio_codec.len != 0 || metadata->audio_sample_rate > 0 || metadata->audio_channels > 0)
		{
			char rate[64], channels[64];
			const dd_string parts[] = {
				metadata->audio_codec,
				metadata->audio_sample_rate > 0 ? iw3_verbose_format_sample_rate((int32_t)metadata->audio_sample_rate,
			                                                                     dd_slice_of(rate, sizeof rate))
												: iw3_string_empty(),
				metadata->audio_channels > 0
					? iw3_verbose_format_channels(metadata->audio_channels, dd_slice_of(channels, sizeof channels))
					: iw3_string_empty(),
				metadata->audio_sample_type_text,
			};
			join_parts(detail, parts, sizeof parts / sizeof parts[0], iw3_cs(" \xC2\xB7 "));
			panel_add_row(out, IW3_ICON_MUSIC, iw3_cs(detail_buf));
		}
		panel_add_row(out, IW3_ICON_INFO, metadata->copyright_notice);
		panel_add_row(out, IW3_ICON_INFO, metadata->people);
		panel_add_row(out, IW3_ICON_LOCATION, format_place_str(metadata, detail));
		panel_add_row(out, IW3_ICON_TAG, format_tags_str(metadata, detail));
		panel_add_row(out, IW3_ICON_ERROR, metadata->media_error);
	}
}

static void compare_add_line(iw3_display_comparison* cmp, dd_string label, dd_string a, dd_string b, bool always_both)
{
	if ((a.len == 0 && b.len == 0) || cmp->line_count >= IW3_DISPLAY_MAX_COMPARE_LINES)
	{
		return;
	}
	iw3_display_compare_line* line = &cmp->lines[cmp->line_count++];
	iw3_text_copy(dd_slice_of(line->label, sizeof line->label), label);
	iw3_text_copy(dd_slice_of(line->first, sizeof line->first), a);
	if (!always_both && a.len > 0 && dd_string_eq(a, b))
	{
		iw3_text_copy(dd_slice_of(line->second, sizeof line->second), iw3_cs("="));
	}
	else
	{
		iw3_text_copy(dd_slice_of(line->second, sizeof line->second), b);
	}
}

void iw3_display_compare(const iw3_folder_item* first, const iw3_item_metadata* first_metadata,
                         const iw3_folder_item* second, const iw3_item_metadata* second_metadata,
                         iw3_display_comparison* out)
{
	if (out == NULL)
	{
		return;
	}
	memset(out, 0, sizeof *out);
	iw3_display_title_of(first, first_metadata, dd_slice_of(out->names[0], sizeof out->names[0]));
	iw3_display_title_of(second, second_metadata, dd_slice_of(out->names[1], sizeof out->names[1]));

	char a[IW3_LINE_CAP];
	char b[IW3_LINE_CAP];

	compare_add_line(out, iw3_cs("Size"), format_size_str(first, first_metadata, dd_slice_of(a, sizeof a)),
	                 format_size_str(second, second_metadata, dd_slice_of(b, sizeof b)), true);

	compare_add_line(out, iw3_cs("Taken"),
	                 first_metadata != NULL ? iw3_display_taken_text(first_metadata->taken, dd_slice_of(a, sizeof a))
	                                        : iw3_string_empty(),
	                 second_metadata != NULL ? iw3_display_taken_text(second_metadata->taken, dd_slice_of(b, sizeof b))
	                                         : iw3_string_empty(),
	                 true);

	compare_add_line(out, iw3_cs("Modified"), format_modified(first, first_metadata, dd_slice_of(a, sizeof a)),
	                 format_modified(second, second_metadata, dd_slice_of(b, sizeof b)), true);

	compare_add_line(out, iw3_cs("Dimensions"), format_pixels_str(first, first_metadata, dd_slice_of(a, sizeof a)),
	                 format_pixels_str(second, second_metadata, dd_slice_of(b, sizeof b)), true);

	compare_add_line(out, iw3_cs("Duration"), format_duration_str(first, first_metadata, dd_slice_of(a, sizeof a)),
	                 format_duration_str(second, second_metadata, dd_slice_of(b, sizeof b)), true);

	compare_add_line(out, iw3_cs("Rating"),
	                 (first_metadata != NULL && first_metadata->has_rating)
	                     ? iw3_display_stars(first_metadata->rating, dd_slice_of(a, sizeof a))
	                     : iw3_string_empty(),
	                 (second_metadata != NULL && second_metadata->has_rating)
	                     ? iw3_display_stars(second_metadata->rating, dd_slice_of(b, sizeof b))
	                     : iw3_string_empty(),
	                 false);

	compare_add_line(out, iw3_cs("Camera"), first_metadata != NULL ? first_metadata->camera : iw3_string_empty(),
	                 second_metadata != NULL ? second_metadata->camera : iw3_string_empty(), false);
	compare_add_line(out, iw3_cs("Lens"), first_metadata != NULL ? first_metadata->lens : iw3_string_empty(),
	                 second_metadata != NULL ? second_metadata->lens : iw3_string_empty(), false);
	compare_add_line(out, iw3_cs("Exposure"),
	                 first_metadata != NULL ? iw3_display_exposure_text(first_metadata, dd_slice_of(a, sizeof a))
	                                        : iw3_string_empty(),
	                 second_metadata != NULL ? iw3_display_exposure_text(second_metadata, dd_slice_of(b, sizeof b))
	                                         : iw3_string_empty(),
	                 false);
	compare_add_line(out, iw3_cs("Codec"), first_metadata != NULL ? first_metadata->codec : iw3_string_empty(),
	                 second_metadata != NULL ? second_metadata->codec : iw3_string_empty(), false);
	compare_add_line(out, iw3_cs("Location"), format_place_str(first_metadata, dd_slice_of(a, sizeof a)),
	                 format_place_str(second_metadata, dd_slice_of(b, sizeof b)), false);
	compare_add_line(out, iw3_cs("Tags"), format_tags_str(first_metadata, dd_slice_of(a, sizeof a)),
	                 format_tags_str(second_metadata, dd_slice_of(b, sizeof b)), false);
	const iw3_item_metadata empty = {0};
	const iw3_item_metadata* m1 = first_metadata != NULL ? first_metadata : &empty;
	const iw3_item_metadata* m2 = second_metadata != NULL ? second_metadata : &empty;
	const struct
	{
		const char* label;
		dd_string first;
		dd_string second;
	} fields[] = {
		{"Pixel format", m1->pixel_format, m2->pixel_format},
		{"Audio codec", m1->audio_codec, m2->audio_codec},
		{"Audio sample type", m1->audio_sample_type_text, m2->audio_sample_type_text},
		{"Album", m1->album, m2->album},
		{"Artist", m1->artist, m2->artist},
		{"Copyright", m1->copyright_notice, m2->copyright_notice},
		{"People", m1->people, m2->people},
		{"Description", m1->description, m2->description},
		{"Comment", m1->comment, m2->comment},
		{"Synopsis", m1->synopsis, m2->synopsis},
		{"Windows title", m1->windows_title, m2->windows_title},
		{"Windows subject", m1->windows_subject, m2->windows_subject},
		{"Windows comment", m1->windows_comment, m2->windows_comment},
	};
	compare_add_line(out, iw3_cs("Audio sample rate"),
	                 m1->audio_sample_rate
	                     ? iw3_format_audio_sample_rate(m1->audio_sample_rate, dd_slice_of(a, sizeof a))
	                     : iw3_string_empty(),
	                 m2->audio_sample_rate
	                     ? iw3_format_audio_sample_rate(m2->audio_sample_rate, dd_slice_of(b, sizeof b))
	                     : iw3_string_empty(),
	                 false);
	compare_add_line(out, iw3_cs("Audio channels"),
	                 m1->audio_channels ? iw3_format_audio_channels(m1->audio_channels, dd_slice_of(a, sizeof a))
	                                    : iw3_string_empty(),
	                 m2->audio_channels ? iw3_format_audio_channels(m2->audio_channels, dd_slice_of(b, sizeof b))
	                                    : iw3_string_empty(),
	                 false);
	for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i)
	{
		compare_add_line(out, iw3_cs(fields[i].label), fields[i].first, fields[i].second, false);
	}
}

static dd_string counted_str(size_t count, const char* one, const char* many, dd_slice_u8 out)
{
	if (count == 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	char buf[64];
	const int n = snprintf(buf, sizeof buf, "%zu %s", count, count == 1 ? one : many);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	return iw3_text_copy(out, dd_string_make((const uint8_t*)buf, (size_t)n));
}

void iw3_display_summary(iw3_folder_item_view items, iw3_metadata_ptr_view metadata, size_t selected,
                         iw3_display_panel* out)
{
	if (out == NULL)
	{
		return;
	}
	memset(out, 0, sizeof *out);
	snprintf(out->title, sizeof out->title, "%zu %s selected", selected, selected == 1 ? "item" : "items");

	size_t kind_counts[6] = {0, 0, 0, 0, 0, 0};
	uint64_t total_bytes = 0;
	int64_t first_taken = 0;
	int64_t last_taken = 0;
	int64_t first_mod = 0;
	int64_t last_mod = 0;
	bool has_mod = false;

	struct ext_count
	{
		char ext[16];
		size_t count;
	} exts[32];
	size_t ext_count = 0;

	for (size_t i = 0; i < items.len; ++i)
	{
		const iw3_folder_item* item = &items.p[i];
		if ((size_t)item->kind < 6)
		{
			++kind_counts[(size_t)item->kind];
		}
		if (item->kind == IW3_ITEM_FOLDER)
		{
			continue;
		}
		if (item->has_size)
		{
			total_bytes += item->size;
		}

		/* Extension upper-cased */
		const dd_string fname = path_filename_view(item->path);
		char ext_upper[16];
		size_t dot = fname.len;
		for (size_t k = fname.len; k > 0; --k)
		{
			if (fname.p[k - 1] == '.')
			{
				dot = k - 1;
				break;
			}
		}
		if (dot < fname.len && dot + 1 < fname.len)
		{
			size_t elen = fname.len - (dot + 1);
			if (elen >= sizeof ext_upper)
			{
				elen = sizeof ext_upper - 1;
			}
			for (size_t k = 0; k < elen; ++k)
			{
				uint8_t c = fname.p[dot + 1 + k];
				if (c >= 'a' && c <= 'z')
				{
					c = (uint8_t)(c - 'a' + 'A');
				}
				ext_upper[k] = (char)c;
			}
			ext_upper[elen] = '\0';
		}
		else
		{
			snprintf(ext_upper, sizeof ext_upper, "Other");
		}

		bool found_ext = false;
		for (size_t e = 0; e < ext_count; ++e)
		{
			if (strcmp(exts[e].ext, ext_upper) == 0)
			{
				++exts[e].count;
				found_ext = true;
				break;
			}
		}
		if (!found_ext && ext_count < 32)
		{
			snprintf(exts[ext_count].ext, sizeof exts[ext_count].ext, "%s", ext_upper);
			exts[ext_count].count = 1;
			++ext_count;
		}

		const iw3_item_metadata* md = i < metadata.len ? metadata.p[i] : NULL;
		if (md != NULL && md->taken > 0)
		{
			first_taken = first_taken > 0 ? (first_taken < md->taken ? first_taken : md->taken) : md->taken;
			last_taken = last_taken > md->taken ? last_taken : md->taken;
		}
		if (item->has_modified)
		{
			if (!has_mod)
			{
				first_mod = item->modified;
				last_mod = item->modified;
				has_mod = true;
			}
			else
			{
				if (item->modified < first_mod)
				{
					first_mod = item->modified;
				}
				if (item->modified > last_mod)
				{
					last_mod = item->modified;
				}
			}
		}
	}

	/* Kinds row */
	{
		char b0[64], b1[64], b2[64], b3[64], b4[64];
		const dd_string parts[5] = {
			counted_str(kind_counts[IW3_ITEM_IMAGE], "photo", "photos", dd_slice_of(b0, sizeof b0)),
			counted_str(kind_counts[IW3_ITEM_VIDEO], "video", "videos", dd_slice_of(b1, sizeof b1)),
			counted_str(kind_counts[IW3_ITEM_AUDIO], "sound", "sounds", dd_slice_of(b2, sizeof b2)),
			counted_str(kind_counts[IW3_ITEM_DOCUMENT] + kind_counts[IW3_ITEM_OTHER], "other file", "other files",
		                dd_slice_of(b3, sizeof b3)),
			counted_str(kind_counts[IW3_ITEM_FOLDER], "folder", "folders", dd_slice_of(b4, sizeof b4)),
		};
		char row_buf[IW3_LINE_CAP];
		join_parts(dd_slice_of(row_buf, sizeof row_buf), parts, 5, iw3_cs(", "));
		panel_add_row(out, IW3_ICON_SELECTION, iw3_text_of(dd_view_u8_make((const uint8_t*)row_buf, sizeof row_buf)));
	}

	/* Sort extensions descending by count (stable insertion sort) */
	for (size_t i = 1; i < ext_count; ++i)
	{
		const struct ext_count key = exts[i];
		size_t j = i;
		while (j > 0 && exts[j - 1].count < key.count)
		{
			exts[j] = exts[j - 1];
			--j;
		}
		exts[j] = key;
	}

	{
		char type_buf[IW3_LINE_CAP];
		iw3_text_copy(dd_slice_of(type_buf, sizeof type_buf), iw3_string_empty());
		for (size_t e = 0; e < ext_count; ++e)
		{
			if (e > 0)
			{
				iw3_text_append(dd_slice_of(type_buf, sizeof type_buf), iw3_cs(", "));
			}
			char entry[48];
			const int n = snprintf(entry, sizeof entry, "%zu %s", exts[e].count, exts[e].ext);
			if (n > 0)
			{
				iw3_text_append(dd_slice_of(type_buf, sizeof type_buf),
				                dd_string_make((const uint8_t*)entry, (size_t)n));
			}
		}

		char sz_buf[128];
		dd_string sz_str = iw3_string_empty();
		if (total_bytes > 0 || ext_count > 0)
		{
			char raw_sz[64];
			const dd_string raw = iw3_format_size(total_bytes, dd_slice_of(raw_sz, sizeof raw_sz));
			if (items.len < selected)
			{
				snprintf(sz_buf, sizeof sz_buf, "%.*s across the first %zu", (int)raw.len, (const char*)raw.p,
				         items.len);
			}
			else
			{
				snprintf(sz_buf, sizeof sz_buf, "%.*s in all", (int)raw.len, (const char*)raw.p);
			}
			sz_str = iw3_cs(sz_buf);
		}
		const dd_string parts[2] = {
			iw3_text_of(dd_view_u8_make((const uint8_t*)type_buf, sizeof type_buf)),
			sz_str,
		};
		char row_buf[IW3_LINE_CAP];
		join_parts(dd_slice_of(row_buf, sizeof row_buf), parts, 2, iw3_cs(" \xC2\xB7 "));
		panel_add_row(out, IW3_ICON_DOCUMENT, iw3_text_of(dd_view_u8_make((const uint8_t*)row_buf, sizeof row_buf)));
	}

	if (first_taken > 0)
	{
		char d1[32], d2[32];
		const txt_day day1 = txt_date_to_day(
			(txt_date){TXT_DATE_OFFSET_1970 + (uint64_t)first_taken * TXT_DATE_INTERVALS_PER_SECOND});
		const txt_day day2 = txt_date_to_day(
			(txt_date){TXT_DATE_OFFSET_1970 + (uint64_t)last_taken * TXT_DATE_INTERVALS_PER_SECOND});
		snprintf(d1, sizeof d1, "%04d-%02d-%02d", day1.year, day1.month, day1.day);
		snprintf(d2, sizeof d2, "%04d-%02d-%02d", day2.year, day2.month, day2.day);
		char row_buf[128];
		if (strcmp(d1, d2) == 0)
		{
			snprintf(row_buf, sizeof row_buf, "Taken %s", d1);
		}
		else
		{
			snprintf(row_buf, sizeof row_buf, "Taken %s to %s", d1, d2);
		}
		panel_add_row(out, IW3_ICON_TIME, iw3_cs(row_buf));
	}
	else if (has_mod)
	{
		char m1[64], m2[64];
		const dd_string s1 = iw3_format_modified(first_mod, dd_slice_of(m1, sizeof m1));
		const dd_string s2 = iw3_format_modified(last_mod, dd_slice_of(m2, sizeof m2));
		const size_t n1 = s1.len < 10 ? s1.len : 10;
		const size_t n2 = s2.len < 10 ? s2.len : 10;
		char row_buf[128];
		if (n1 == n2 && memcmp(s1.p, s2.p, n1) == 0)
		{
			snprintf(row_buf, sizeof row_buf, "Modified %.*s", (int)n1, (const char*)s1.p);
		}
		else
		{
			snprintf(row_buf, sizeof row_buf, "Modified %.*s to %.*s", (int)n1, (const char*)s1.p, (int)n2,
			         (const char*)s2.p);
		}
		panel_add_row(out, IW3_ICON_TIME, iw3_cs(row_buf));
	}
}

/* ---- Common display state & view state ----------------------------------------------------------------------- */

void iw3_common_display_state_init(iw3_common_display_state* self)
{
	if (self == NULL)
	{
		return;
	}
	memset(self, 0, sizeof *self);
	iw3_zoom_view_state_init(&self->zoom);
	iw3_zoom_view_state_init(&self->other_zoom);
	iw3_zoom_view_state_set_enlarge(&self->other_zoom, true);
}

void iw3_common_display_state_free(iw3_common_display_state* self)
{
	if (self == NULL)
	{
		return;
	}
	for (size_t i = 0; i < self->recent_texture_count; ++i)
	{
		if (self->recent_textures[i].texture != NULL)
		{
			iw3_shared_release(&self->recent_textures[i].texture->shared);
			self->recent_textures[i].texture = NULL;
		}
	}
	self->recent_texture_count = 0;
}

static iw3_view_state g_view_state;
static bool g_view_state_inited = false;

iw3_view_state* iw3_view_state_instance(void)
{
	if (!g_view_state_inited)
	{
		iw3_view_state_init(&g_view_state, NULL);
		g_view_state_inited = true;
	}
	return &g_view_state;
}

void iw3_view_state_reset(void)
{
	if (g_view_state_inited)
	{
		iw3_view_state_free(&g_view_state);
	}
	iw3_view_state_init(&g_view_state, NULL);
	g_view_state_inited = true;
}

void iw3_view_state_release(void)
{
	if (g_view_state_inited)
	{
		iw3_view_state_free(&g_view_state);
		g_view_state_inited = false;
	}
}

void iw3_view_state_init(iw3_view_state* self, struct iw3_av_player* player)
{
	if (self == NULL)
	{
		return;
	}
	memset(self, 0, sizeof *self);
	self->player = player;
	iw3_collection_state_init(&self->collection);
	iw3_listing_init(&self->listing);
	iw3_item_set_init(&self->display_items);
	iw3_item_set_init(&self->selected);
	iw3_common_display_state_init(&self->common_display_state);
	iw3_history_state_init(&self->history);
	iw3_recent_state_init(&self->recent_folders);
	iw3_recent_state_init(&self->recent_apps);
	iw3_work_progress_reports_init(&self->progress);
	self->view_mode = IW3_VIEW_TYPE_ITEMS;
}

void iw3_view_state_free(iw3_view_state* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_collection_state_free(&self->collection);
	iw3_listing_free(&self->listing);
	iw3_item_set_free(&self->display_items);
	iw3_item_set_free(&self->selected);
	iw3_display_state_release(self->display);
	self->display = NULL;
	iw3_common_display_state_free(&self->common_display_state);
	iw3_history_state_free(&self->history);
}

void iw3_view_state_set_view_mode(iw3_view_state* self, iw3_view_type mode)
{
	if (self == NULL || self->view_mode == mode)
	{
		return;
	}
	self->view_mode = mode;
}

void iw3_view_state_update_selection(iw3_view_state* self)
{
	iw3_item_set_clear(&self->selected);
	for (size_t pos = 0; pos < self->listing.order.count; ++pos)
	{
		const iw3_item* it = iw3_listing_at_order(&self->listing, pos);
		if (it != NULL && (it->ui_state & UI_ITEM_SELECTED) != 0)
		{
			(void)iw3_item_set_add(&self->selected, it);
		}
	}
	++self->selection_generation;
}

void iw3_view_state_select_item(iw3_view_state* self, uint64_t item_key, bool toggle, bool extend, bool focus_only)
{
	if (self == NULL || item_key == 0)
	{
		return;
	}
	iw3_item* target = iw3_listing_find(&self->listing, item_key);
	if (target == NULL)
	{
		return;
	}

	if (!focus_only)
	{
		if (extend)
		{
			uint64_t anchor_key = self->selection_anchor_key;
			if (anchor_key == 0 || iw3_listing_find(&self->listing, anchor_key) == NULL)
			{
				anchor_key = self->focus_key;
			}
			if (anchor_key == 0 || iw3_listing_find(&self->listing, anchor_key) == NULL)
			{
				anchor_key = item_key;
			}
			self->selection_anchor_key = anchor_key;

			uint64_t start_key = 0;
			uint64_t end_key = 0;
			for (size_t pos = 0; pos < self->listing.order.count; ++pos)
			{
				const iw3_item* it = iw3_listing_at_order(&self->listing, pos);
				if (it != NULL && (it->key == anchor_key || it->key == item_key))
				{
					if (start_key == 0)
					{
						start_key = it->key;
					}
					end_key = it->key;
				}
			}

			bool selecting = false;
			bool ended = false;
			for (size_t pos = 0; pos < self->listing.order.count; ++pos)
			{
				iw3_item* it = iw3_listing_at_order(&self->listing, pos);
				if (it == NULL)
				{
					continue;
				}
				if (it->key == start_key)
				{
					selecting = true;
				}
				if (selecting && !ended)
				{
					it->ui_state |= (uint8_t)UI_ITEM_SELECTED;
				}
				else if (!toggle && (it->ui_state & UI_ITEM_SELECTED) != 0 && it->key != self->pin_item_key)
				{
					it->ui_state &= (uint8_t)~UI_ITEM_SELECTED;
				}
				if (it->key == end_key)
				{
					ended = true;
				}
			}
		}
		else if (toggle)
		{
			target->ui_state ^= (uint8_t)UI_ITEM_SELECTED;
		}
		else
		{
			for (size_t i = 0; i < self->listing.items.count; ++i)
			{
				iw3_item* it = (iw3_item*)iw3_array_at(&self->listing.items, i);
				if (it->key == item_key)
				{
					it->ui_state |= (uint8_t)UI_ITEM_SELECTED;
				}
				else if (it->key != self->pin_item_key)
				{
					it->ui_state &= (uint8_t)~UI_ITEM_SELECTED;
				}
			}
		}

		if (!extend)
		{
			self->selection_anchor_key = item_key;
		}
		iw3_view_state_update_selection(self);
	}

	if (item_key != self->focus_key)
	{
		if (self->focus_key != 0)
		{
			iw3_item* prev = iw3_listing_find(&self->listing, self->focus_key);
			if (prev != NULL)
			{
				prev->ui_state &= (uint8_t)~UI_ITEM_FOCUSED;
			}
		}
		self->focus_key = item_key;
		target->ui_state |= (uint8_t)UI_ITEM_FOCUSED;
	}

	iw3_frame_invalidate_view(IW3_VIEW_INVALID_SELECTION_LIST);
}

dd_string iw3_other_screen_caption(const iw3_item* item, const iw3_item_metadata* metadata, dd_slice_u8 out)
{
	if (out.len > 0)
	{
		out.p[0] = '\0';
	}
	if (item == NULL)
	{
		return iw3_string_empty();
	}

	int64_t created = metadata != NULL ? iw3_item_metadata_created(metadata) : 0;
	if (created <= 0 && metadata != NULL && metadata->taken > 0 &&
	    (uint64_t)metadata->taken <= ((uint64_t)INT64_MAX - TXT_DATE_OFFSET_1970) / TXT_DATE_INTERVALS_PER_SECOND)
	{
		created = (int64_t)(TXT_DATE_OFFSET_1970 + (uint64_t)metadata->taken * TXT_DATE_INTERVALS_PER_SECOND);
	}
	if (created <= 0)
	{
		created = item->media_created;
	}
	const txt_day day = created > 0 ? txt_date_to_day((txt_date){(uint64_t)created}) : (txt_day){0};
	if (!txt_day_is_empty(day))
	{
		const dd_string mon = txt_month_name(NULL, day.month, true);
		char date_buf[128];
		const int n = snprintf(date_buf, sizeof date_buf, "%d %.*s %d", (int)day.day, (int)mon.len, (const char*)mon.p,
		                       (int)day.year);
		if (n > 0)
		{
			iw3_text_copy(out, dd_string_make((const uint8_t*)date_buf, (size_t)n));
		}
	}

	const dd_string title = metadata != NULL && metadata->title.len != 0 ? metadata->title : item->title;
	if (title.len > 0)
	{
		const dd_string cur = iw3_text_of(dd_view_u8_make(out.p, out.len));
		if (cur.len > 0)
		{
			iw3_text_append(out, iw3_cs(" \xC2\xB7 "));
		}
		iw3_text_append(out, title);
	}

	return iw3_text_of(dd_view_u8_make(out.p, out.len));
}

void iw3_view_state_set_filter(iw3_view_state* self, dd_string text)
{
	if (self == NULL)
	{
		return;
	}
	iw3_text_copy(dd_slice_of(self->filter_text, sizeof self->filter_text), text);
	iw3_array_clear(&self->listing.order);
	for (size_t i = 0; i < self->listing.items.count; ++i)
	{
		iw3_item* it = (iw3_item*)iw3_array_at(&self->listing.items, i);
		size_t find_at = 0;
		const bool match = text.len == 0 || txt_ifind(it->name, text, &find_at) ||
		                   txt_ifind(it->title, text, &find_at) || txt_ifind(it->path, text, &find_at);
		if (match)
		{
			it->flags |= IW3_ITEM_VISIBLE;
			uint32_t* slot = (uint32_t*)iw3_array_push(&self->listing.order);
			if (slot != NULL)
			{
				*slot = (uint32_t)i;
			}
		}
		else
		{
			it->flags &= ~(uint32_t)IW3_ITEM_VISIBLE;
		}
	}
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_GROUP_LAYOUT | IW3_VIEW_INVALID_VIEW_REDRAW);
}

static void c64_picture_ready_cb(void* ctx)
{
	(void)ctx;
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_ANIMATIONS);
}

void iw3_view_state_start_c64(const iw3_view_state* self, size_t row)
{
	struct iw3_display_state* d = self != NULL ? self->display : NULL;
	if (d == NULL || !d->is_one || d->item1_key == 0 || d->c64 != NULL)
	{
		return;
	}
	const iw3_item* item1 = iw3_listing_find(&self->listing, d->item1_key);
	if (item1 == NULL || !iw3_retro_is_commodore(item1->path))
	{
		return;
	}

	const dd_view_u8 data = iw3_array_bytes(&d->selected_item_data);
	uint8_t scratch_buf[8192];
	dd_arena scratch;
	dd_arena_init(&scratch, dd_slice_u8_make(scratch_buf, sizeof scratch_buf));
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();
	const c64_listing* listing = NULL;
	const dd_status list_st = c64_list_media(data, &scratch, &pack, &listing);
	const c64_listing_row_list rows = (list_st == DD_OK && listing != NULL) ? c64_listing_rows(listing)
	                                                                        : (c64_listing_row_list){NULL, 0};
	if (row >= rows.len)
	{
		if (listing != NULL && pack.allocated)
		{
			dd_block_free(&listing->block, iw3_alloc());
		}
		return;
	}

	const c64_listing_row* entry = &rows.p[row];
	if (entry->runs == 0)
	{
		if (listing != NULL && pack.allocated)
		{
			dd_block_free(&listing->block, iw3_alloc());
		}
		return;
	}

	const dd_view_u8 entry_name = c64_listing_row_name(listing, entry);

	memset(&d->c64_keyboard, 0, sizeof d->c64_keyboard);
	d->c64_texture = (draw_texture_ref){0, 0};
	d->c64_frame_number = 0;
	d->c64_drawn_status = C64_SESSION_STARTING;

	const iw3_settings* s = iw3_setting();
	c64_session_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.path = item1->path;
	cfg.entry = entry_name;
	cfg.roms = c64_roms_builtin();
	cfg.audio = true;
	cfg.audio_device = iw3_cs(s->sound_device);
	cfg.alloc = iw3_alloc();
	cfg.picture_ready = c64_picture_ready_cb;

	if (c64_session_create(&cfg, iw3_alloc(), &d->c64) == DD_OK && d->c64 != NULL)
	{
		const double vol = (double)iw3_clamp_i32(s->media_volume, 0, 1000) / 1000.0;
		c64_session_set_volume(d->c64, vol);
		(void)c64_session_start(d->c64);
	}

	if (listing != NULL && pack.allocated)
	{
		dd_block_free(&listing->block, iw3_alloc());
	}
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_MEDIA_ELEMENTS | IW3_VIEW_INVALID_VIEW_LAYOUT |
	                          IW3_VIEW_INVALID_SCREEN_SAVER | IW3_VIEW_INVALID_COMMAND_STATE);
}

void iw3_view_state_stop_c64(const iw3_view_state* self)
{
	struct iw3_display_state* d = self != NULL ? self->display : NULL;
	if (d == NULL || d->c64 == NULL)
	{
		return;
	}
	c64_host_keys_release_all(&d->c64_keyboard, d->c64);
	c64_session_destroy(d->c64, iw3_alloc());
	d->c64 = NULL;
	d->c64_texture = (draw_texture_ref){0, 0};

	iw3_frame_invalidate_view(IW3_VIEW_INVALID_MEDIA_ELEMENTS | IW3_VIEW_INVALID_VIEW_LAYOUT |
	                          IW3_VIEW_INVALID_SCREEN_SAVER | IW3_VIEW_INVALID_COMMAND_STATE);
}

void iw3_view_state_c64_joystick_port(const iw3_view_state* self, int32_t port)
{
	struct iw3_display_state* d = self != NULL ? self->display : NULL;
	if (d == NULL || d->c64 == NULL)
	{
		return;
	}
	c64_host_keys_release_all(&d->c64_keyboard, d->c64);
	c64_session_set_joystick_port(d->c64, (uint32_t)port);
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_REDRAW);
}

void iw3_view_state_select_sid_song(const iw3_view_state* self, int32_t song)
{
	struct iw3_display_state* d = self != NULL ? self->display : NULL;
	if (d == NULL || d->item1_key == 0 || d->sid == NULL)
	{
		return;
	}
	const iw3_item* item1 = iw3_listing_find(&self->listing, d->item1_key);
	if (item1 == NULL)
	{
		return;
	}

	const bool auto_play = d->session != NULL ? iw3_av_session_is_playing(d->session) : iw3_setting()->auto_play;
	d->sid_song = song;
	iw3_retro_show_tune(item1->path, song);

	if (self->player != NULL)
	{
		iw3_av_player_close(self->player);
		const iw3_av_open_options opt = iw3_av_open_options_default(auto_play);
		iw3_av_player_open(self->player, item1->path, &opt);
	}
}

void iw3_view_state_mix_sid_voices(const iw3_view_state* self, const struct c64_sid_voice_mix* mix)
{
	struct iw3_display_state* d = self != NULL ? self->display : NULL;
	if (d == NULL || mix == NULL)
	{
		return;
	}
	d->sid_mix = *mix;
	if (d->sid != NULL)
	{
		c64_sid_render_mix(iw3_av_sid_render_handle(d->sid), *mix);
	}
}

void iw3_view_state_mix_tracker_channels(const iw3_view_state* self, const struct iw3_tracker_channel_mix* mix)
{
	struct iw3_display_state* d = self != NULL ? self->display : NULL;
	if (d == NULL || mix == NULL)
	{
		return;
	}
	(void)iw3_tracker_channel_mix_copy(&d->tracker_mix, mix);
	if (d->tracker != NULL)
	{
		iw3_tracker_tune_render_mix(d->tracker, mix);
	}
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_REDRAW);
}
