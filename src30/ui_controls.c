// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Implements bar controls, task-panel control helpers, and shared control helpers declared in ui_controls.h.

#include "ui_controls.h"

#include "app.h"
#include "app_text.h"
#include "app_theme.h"
#include "app_toolbar.h"
#include "ui_view.h"

#include <math.h>
#include <string.h>

/* ---- Panel theme colours ------------------------------------------------------------------------------------- */

draw_color iw3_accent_text(void)
{
	if (!iw3_theme_dark())
	{
		return draw_color_from_color32(iw3_theme_current()->accent);
	}
	uint32_t c = iw3_theme_current()->accent;
	uint8_t r = (uint8_t)(c & 0xFFu);
	uint8_t g = (uint8_t)((c >> 8) & 0xFFu);
	uint8_t b = (uint8_t)((c >> 16) & 0xFFu);
	uint8_t a = (uint8_t)((c >> 24) & 0xFFu);
	uint8_t lr = (uint8_t)(r + (255u - r) * 35u / 100u);
	uint8_t lg = (uint8_t)(g + (255u - g) * 35u / 100u);
	uint8_t lb = (uint8_t)(b + (255u - b) * 35u / 100u);
	return draw_color_from_color32((uint32_t)lr | ((uint32_t)lg << 8) | ((uint32_t)lb << 16) | ((uint32_t)a << 24));
}

draw_color iw3_panel_background(void)
{
	return draw_color_from_color32(iw3_theme_current()->popup);
}

/* ---- Task-panel control blocks ------------------------------------------------------------------------------- */

void iw3_panel_card_set(iw3_panel_card_state* s, ui_view* view, uint32_t icon_id, uint32_t title_id, uint32_t body_id,
                        uint32_t icon, dd_string title, dd_string body)
{
	if (s == NULL)
	{
		return;
	}
	s->icon.icon = icon;
	iw3_text_copy(dd_slice_of(s->title_text, sizeof s->title_text), title);
	iw3_text_copy(dd_slice_of(s->body_text, sizeof s->body_text), body);
	if (view != NULL && ui_view_shown(view))
	{
		ui_update(view, icon_id);
		ui_update(view, title_id);
		ui_update(view, body_id);
	}
}

void iw3_panel_slider_set(iw3_panel_slider_state* s, ui_view* view, uint32_t slider_id, uint32_t number_id,
                          double value)
{
	if (s == NULL)
	{
		return;
	}
	s->slider.value = value;
	s->number.value = value;
	if (view != NULL && ui_view_shown(view))
	{
		ui_update(view, slider_id);
		ui_update(view, number_id);
	}
}

void iw3_panel_folder_set(iw3_panel_folder_state* s, ui_view* view, uint32_t edit_id, dd_string path)
{
	if (s == NULL)
	{
		return;
	}
	iw3_text_copy(dd_slice_of(s->path, sizeof s->path), path);
	if (view != NULL && ui_view_shown(view))
	{
		(void)ui_set_text(view, edit_id, path);
	}
}

void iw3_panel_text_set(iw3_panel_text_state* s, ui_view* view, uint32_t edit_id, dd_string text)
{
	if (s == NULL)
	{
		return;
	}
	iw3_text_copy(dd_slice_of(s->text, sizeof s->text), text);
	if (view != NULL && ui_view_shown(view))
	{
		(void)ui_set_text(view, edit_id, text);
	}
}

/* ---- Filter box ---------------------------------------------------------------------------------------------- */

void iw3_filter_box_init(iw3_filter_box_state* s, dd_string initial_text)
{
	if (s == NULL)
	{
		return;
	}
	memset(s, 0, sizeof *s);
	iw3_text_copy(dd_slice_of(s->text, sizeof s->text), initial_text);
	iw3_text_copy(dd_slice_of(s->original_text, sizeof s->original_text), initial_text);
}

void iw3_filter_box_focus(iw3_filter_box_state* s, bool has_focus, dd_string current_filter)
{
	if (s == NULL)
	{
		return;
	}
	if (has_focus && !s->focused)
	{
		s->focused = true;
		iw3_text_copy(dd_slice_of(s->original_text, sizeof s->original_text), current_filter);
	}
	else if (!has_focus && s->focused)
	{
		s->focused = false;
	}
}

void iw3_filter_box_on_change(iw3_filter_box_state* s, iw3_view_state* vs, dd_string text)
{
	if (s == NULL)
	{
		return;
	}
	iw3_text_copy(dd_slice_of(s->text, sizeof s->text), text);
	if (vs != NULL)
	{
		iw3_view_state_set_filter(vs, text);
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_GROUP_LAYOUT | IW3_VIEW_INVALID_VIEW_REDRAW);
	}
}

bool iw3_filter_box_on_commit(iw3_filter_box_state* s)
{
	(void)s;
	iw3_frame_focus_view();
	return true;
}

bool iw3_filter_box_on_cancel(iw3_filter_box_state* s, iw3_view_state* vs, ui_view* view, uint32_t id)
{
	if (s == NULL)
	{
		return false;
	}
	dd_string orig = iw3_text_of(dd_view_of(s->original_text, sizeof s->original_text));
	iw3_filter_box_set_text(s, view, id, orig);
	iw3_filter_box_on_change(s, vs, orig);
	iw3_frame_focus_view();
	return true;
}

void iw3_filter_box_set_text(iw3_filter_box_state* s, ui_view* view, uint32_t id, dd_string text)
{
	if (s == NULL)
	{
		return;
	}
	iw3_text_copy(dd_slice_of(s->text, sizeof s->text), text);
	if (view != NULL && ui_view_shown(view))
	{
		(void)ui_set_text(view, id, text);
	}
}

/* ---- Item size slider ---------------------------------------------------------------------------------------- */

void iw3_item_size_slider_init(iw3_item_size_slider_state* s)
{
	if (s == NULL)
	{
		return;
	}
	memset(s, 0, sizeof *s);
	s->slider.value = (double)iw3_settings_item_scale_slider_position(iw3_setting());
}

void iw3_item_size_slider_on_change(iw3_item_size_slider_state* s, double value, bool tracking)
{
	if (s == NULL)
	{
		return;
	}
	int32_t pos = (int32_t)llround(value);
	if (pos < IW3_ITEM_SIZE_SLIDER_MIN)
	{
		pos = IW3_ITEM_SIZE_SLIDER_MIN;
	}
	if (pos > IW3_ITEM_SIZE_SLIDER_MAX)
	{
		pos = IW3_ITEM_SIZE_SLIDER_MAX;
	}

	iw3_settings_set_item_scale_position(iw3_setting(), pos);
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_VIEW_LAYOUT);

	if (tracking)
	{
		s->dragging = true;
	}
	else if (s->dragging)
	{
		s->dragging = false;
		iw3_frame_focus_view();
	}
}

void iw3_item_size_slider_sync(iw3_item_size_slider_state* s, ui_view* view, uint32_t id)
{
	if (s == NULL || s->dragging)
	{
		return;
	}
	double pos = (double)iw3_settings_item_scale_slider_position(iw3_setting());
	if (s->slider.value != pos)
	{
		s->slider.value = pos;
		if (view != NULL && ui_view_shown(view))
		{
			ui_update(view, id);
		}
	}
}

/* ---- Totals label -------------------------------------------------------------------------------------------- */

/* ---- Title controls ------------------------------------------------------------------------------------------ */

void iw3_title_controls_init(iw3_title_controls_state* s)
{
	if (s == NULL)
	{
		return;
	}
	memset(s, 0, sizeof *s);
}

iw3_icon iw3_volume_icon(int32_t media_volume)
{
	if (media_volume <= 0)
	{
		return IW3_ICON_MUTE;
	}
	if (media_volume <= 250)
	{
		return IW3_ICON_VOLUME_LOWEST;
	}
	if (media_volume <= 500)
	{
		return IW3_ICON_VOLUME_LOW;
	}
	return IW3_ICON_VOLUME;
}

/* ---- Shared control helpers ---------------------------------------------------------------------------------- */

dd_string iw3_orientation_to_string(dd_orientation o)
{
	switch (o)
	{
	case DD_ORIENTATION_TOP_LEFT: return iw3_cs("Top left");
	case DD_ORIENTATION_TOP_RIGHT: return iw3_cs("Top right");
	case DD_ORIENTATION_BOTTOM_RIGHT: return iw3_cs("Bottom right");
	case DD_ORIENTATION_BOTTOM_LEFT: return iw3_cs("Bottom left");
	case DD_ORIENTATION_LEFT_TOP: return iw3_cs("Left top");
	case DD_ORIENTATION_RIGHT_TOP: return iw3_cs("Right top");
	case DD_ORIENTATION_RIGHT_BOTTOM: return iw3_cs("Right bottom");
	case DD_ORIENTATION_LEFT_BOTTOM: return iw3_cs("Left bottom");
	case DD_ORIENTATION_NONE: break;
	}
	return (dd_string){NULL, 0};
}

int32_t iw3_rating_from_point(ld_rectf rating_bounds, ld_pointf loc)
{
	float cell_w = rating_bounds.width / (float)IW3_RATING_STAR_COUNT;
	if (cell_w < 1.0f)
	{
		cell_w = 1.0f;
	}
	int32_t star = (int32_t)floorf((loc.x - rating_bounds.x) / cell_w) + 1;
	if (star < 1)
	{
		star = 1;
	}
	if (star > IW3_RATING_STAR_COUNT)
	{
		star = IW3_RATING_STAR_COUNT;
	}
	return star;
}

int32_t iw3_rating_edit_cell_to_rating(int32_t cell)
{
	return cell <= 0 ? -1 : cell;
}

ld_rectf iw3_scrubber_track_bounds(ld_rectf logical_bounds, float time_width)
{
	if (logical_bounds.width <= 0.0f || logical_bounds.height <= 0.0f)
	{
		return (ld_rectf){0.0f, 0.0f, 0.0f, 0.0f};
	}
	if (logical_bounds.width <= time_width * 3.0f)
	{
		return (ld_rectf){logical_bounds.x, logical_bounds.y, logical_bounds.width, logical_bounds.height * 0.5f};
	}
	return (ld_rectf){logical_bounds.x + time_width, logical_bounds.y, logical_bounds.width - time_width * 2.0f,
	                  logical_bounds.height};
}

float iw3_scrubber_x_of_time(ld_rectf track, double t, double media_start, double media_end)
{
	double length = media_end - media_start;
	if (length <= 0.0)
	{
		return track.x;
	}
	double x = (double)track.x + (t - media_start) * (double)track.width / length;
	if (x < (double)track.x)
	{
		x = (double)track.x;
	}
	if (x > (double)(track.x + track.width))
	{
		x = (double)(track.x + track.width);
	}
	return (float)x;
}

double iw3_scrubber_time_moved(double t, float dx, float track_width, double media_start, double media_end)
{
	if (track_width <= 0.0f || media_end <= media_start)
	{
		return t;
	}
	double next = t + (double)dx * (media_end - media_start) / (double)track_width;
	if (next < media_start)
	{
		next = media_start;
	}
	if (next > media_end)
	{
		next = media_end;
	}
	return next;
}

void iw3_scrubber_kept_range(double trim_start, double trim_end, double media_start, double media_end,
                             double* out_start, double* out_end)
{
	double max_end = media_end > media_start ? media_end : media_start;
	double start = trim_start;
	if (start < media_start)
	{
		start = media_start;
	}
	if (start > max_end)
	{
		start = max_end;
	}

	double end = media_end;
	if (trim_end > 0.0)
	{
		end = trim_end;
		if (end < start)
		{
			end = start;
		}
		if (end > max_end)
		{
			end = max_end;
		}
	}

	if (out_start != NULL)
	{
		*out_start = start;
	}
	if (out_end != NULL)
	{
		*out_end = end;
	}
}
