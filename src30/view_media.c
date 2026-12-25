// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Secondary-screen presentation view (OtherScreen) in ImageWalker 3.0: full screen on black,
// independent photo zoom with its navigator, video subtitles, mutual framing of zoomed photo regions, and fade-in
// Close button (OtherScreen.cpp).

#include "view_media.h"

#include "app.h"
#include "app_command_ids.h"
#include "app_commands.h"
#include "app_icons.h"
#include "model_display.h"
#include "model_zoom.h"
#include "ui_c64.h"
#include "ui_music.h"
#include "ui_sid.h"
#include "ui_tracker.h"
#include "view_items.h"

#include "libdesktop/draw/list.h"
#include "libdesktop/platform/system.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/window.h"

#include <math.h>
#include <string.h>

enum
{
	IW3_PRES_TIMER_TICK = 1001,
	IW3_ID_PRES_CLOSE = 1,
	IW3_ID_PRES_CAPTION = 2,
	IW3_ID_PRES_SWITCH = 3,
	IW3_ID_PRES_VIEWER = 4,
	IW3_ID_PRES_VIDEO = 5,
	IW3_ID_PRES_MONITOR = 6
};

static const double IW3_CLOSE_REST_SECONDS = 3.0;

typedef struct iw3_presentation_view_block
{
	ui_view view;
	ui_button_state pres_close;
	ui_label_state pres_caption;
	char pres_caption_buf[IW3_MESSAGE_CAP];
	ui_switch_state pres_switch;
	ui_viewer_state pres_viewer;
	ui_picture_state pres_video;
	ui_canvas_state pres_monitor;
} iw3_presentation_view_block;

typedef struct iw3_presentation_view_state
{
	iw3_presentation_view_block block;
	iw3_view_state* model;
	uint32_t active_kind; /* iw3_media_presentation_kind */
	bool close_shown;
	double pointer_moved_at;
	double idle_seconds;
	bool has_window_shown;
	iw3_rectd window_shown;
	iw3_zoom_view_state drag_from;
	ld_size extent;
	ld_sizef port;
	draw_texture_ref picture;
	iw3_zoom_nav zoom_nav;
	iw3_av_visualizer_frame spectrum;
	iw3_sid_monitor_state sid;
	iw3_tracker_monitor_state tracker;
	iw3_c64_screen_state c64_screen;
} iw3_presentation_view_state;

/* Close floats over the picture's top right, so showing it as the pointer moves never moves the picture; the zoom
   navigator lies below it. */
enum
{
	IW3_PRES_CLOSE_DIP = 36
};

static const ui_def presentation_def[] = {{.kind = UI_DOCK, .children = 3, .flags = UI_POINTER},
                                          {.kind = UI_LABEL,
                                           .id = IW3_ID_PRES_CAPTION,
                                           .dock = UI_BOTTOM,
                                           .pad = 8,
                                           .style = UI_TEXT_HEADING,
                                           .motion = UI_MOTION_FADE,
                                           .flags = UI_HIDDEN,
                                           .state = offsetof(iw3_presentation_view_block, pres_caption),
                                           .buffer = offsetof(iw3_presentation_view_block, pres_caption_buf),
                                           .capacity = sizeof(((iw3_presentation_view_block*)0)->pres_caption_buf)},
                                          {.kind = UI_SWITCH,
                                           .children = 3,
                                           .id = IW3_ID_PRES_SWITCH,
                                           .dock = UI_FILL,
                                           .state = offsetof(iw3_presentation_view_block, pres_switch)},
                                          {.kind = UI_VIEWER,
                                           .id = IW3_ID_PRES_VIEWER,
                                           .style = UI_VIEWER_CLICK_ZOOM | UI_VIEWER_WHEEL_ZOOM,
                                           .state = offsetof(iw3_presentation_view_block, pres_viewer)},
                                          {.kind = UI_PICTURE,
                                           .id = IW3_ID_PRES_VIDEO,
                                           .style = UI_PICTURE_VIDEO,
                                           .state = offsetof(iw3_presentation_view_block, pres_video)},
                                          {.kind = UI_CANVAS,
                                           .id = IW3_ID_PRES_MONITOR,
                                           .state = offsetof(iw3_presentation_view_block, pres_monitor)},
                                          {.kind = UI_ROW, .children = 1, .dock = UI_OVER, .align = UI_JUSTIFY_END},
                                          {.kind = UI_BUTTON,
                                           .id = IW3_ID_PRES_CLOSE,
                                           .width = IW3_PRES_CLOSE_DIP,
                                           .height = IW3_PRES_CLOSE_DIP,
                                           .align = UI_ALIGN_START,
                                           .style = UI_BUTTON_ICON,
                                           .icon = IW3_ICON_CLOSE,
                                           .motion = UI_MOTION_FADE,
                                           .flags = UI_HIDDEN,
                                           .state = offsetof(iw3_presentation_view_block, pres_close)}};

/* The view's rows are its own from the start: its controls take updates before any window shows it. */
static iw3_presentation_view_state pres_state = {
	.block = {.view = {.def = presentation_def,
                       .count = (uint32_t)(sizeof presentation_def / sizeof presentation_def[0]),
                       .size = (uint32_t)sizeof(iw3_presentation_view_block),
                       .name = DD_STR("presentation")}},
};

void iw3_draw_shown_frame(const ui_paint_event* p, ld_rect bounds)
{
	if (p == NULL || p->rec == NULL || bounds.right <= bounds.left || bounds.bottom <= bounds.top)
	{
		return;
	}
	const float scale = p->scale > 0.0f ? p->scale : 1.0f;
	const int32_t line = iw3_max_i32(1, iw3_round_i32(2.0 * (double)scale));
	const int32_t edge = iw3_max_i32(1, iw3_round_i32((double)scale));
	const draw_color white = draw_color_rgba8(255u, 255u, 255u, 230u);
	const draw_color black = draw_color_rgba8(0u, 0u, 0u, 128u);

	const ld_rect inner = {bounds.left + edge, bounds.top + edge, bounds.right - edge, bounds.bottom - edge};
	const ld_rect mid = {bounds.left - line, bounds.top - line, bounds.right + line, bounds.bottom + line};
	const ld_rect outer = {mid.left - edge, mid.top - edge, mid.right + edge, mid.bottom + edge};

	draw_list_fill_border(p->rec, inner, bounds, black, black);
	draw_list_fill_border(p->rec, bounds, mid, white, white);
	draw_list_fill_border(p->rec, mid, outer, black, black);
}

static inline draw_texture_ref iw3_display_primary_texture(const iw3_display_state* d)
{
	if (d == NULL || d->selected_texture1 == NULL)
	{
		return (draw_texture_ref){0};
	}
	return d->selected_texture1->vid_tex.generation != 0 ? d->selected_texture1->vid_tex : d->selected_texture1->tex;
}

static inline ld_size iw3_display_primary_size(const iw3_display_state* d)
{
	return (d != NULL && d->selected_texture1 != NULL) ? d->selected_texture1->display_dimensions : (ld_size){0, 0};
}

static inline dd_orientation iw3_display_primary_orientation(const iw3_display_state* d)
{
	return (d != NULL && d->selected_texture1 != NULL) ? d->selected_texture1->display_orientation
	                                                   : DD_ORIENTATION_NONE;
}

static inline draw_texture_ref iw3_display_secondary_texture(const iw3_display_state* d)
{
	if (d == NULL || d->selected_texture2 == NULL)
	{
		return (draw_texture_ref){0};
	}
	return d->selected_texture2->vid_tex.generation != 0 ? d->selected_texture2->vid_tex : d->selected_texture2->tex;
}

static inline ld_size iw3_display_secondary_size(const iw3_display_state* d)
{
	return (d != NULL && d->selected_texture2 != NULL) ? d->selected_texture2->display_dimensions : (ld_size){0, 0};
}

static inline dd_orientation iw3_display_secondary_orientation(const iw3_display_state* d)
{
	return (d != NULL && d->selected_texture2 != NULL) ? d->selected_texture2->display_orientation
	                                                   : DD_ORIENTATION_NONE;
}

static inline bool iw3_display_is_pending(const iw3_display_state* d)
{
	return d != NULL && d->selected_texture1 != NULL && !d->selected_texture1->photo_loaded;
}

static inline bool iw3_display_is_comparison(const iw3_display_state* d)
{
	return iw3_display_state_is_comparison(d);
}

static inline bool iw3_display_is_split_compare(const iw3_display_state* d)
{
	(void)d;
	return false;
}

static inline double iw3_display_split_pos(const iw3_display_state* d)
{
	(void)d;
	return 0.5;
}

static void sync_viewer_from_display(ui_viewer_state* v, const iw3_zoom_view_state* zs,
                                     const struct iw3_display_state* d)
{
	v->texture = iw3_display_primary_texture(d);
	v->size = iw3_display_primary_size(d);
	v->orientation = (uint32_t)iw3_display_primary_orientation(d);
	v->other = iw3_display_secondary_texture(d);
	v->other_size = iw3_display_secondary_size(d);
	v->other_orientation = (uint32_t)iw3_display_secondary_orientation(d);
	v->pending = iw3_display_is_pending(d) ? 1u : 0u;
	v->smooth = 1u;

	if (iw3_display_is_comparison(d))
	{
		v->compare = iw3_display_is_split_compare(d) ? UI_COMPARE_SPLIT : UI_COMPARE_SIDE;
		v->split = (float)iw3_display_split_pos(d);
	}
	else
	{
		v->compare = UI_COMPARE_NONE;
	}

	switch (zs->mode)
	{
	case IW3_ZOOM_SCALE_FIT: v->fit = UI_VIEWER_FIT; break;
	case IW3_ZOOM_SCALE_FIT_WIDTH:
	case IW3_ZOOM_SCALE_FILL: v->fit = UI_VIEWER_FILL; break;
	case IW3_ZOOM_SCALE_EXPLICIT: v->fit = UI_VIEWER_ZOOM; break;
	}
	v->zoom = (float)zs->scale;
	v->centre = zs->center;
	v->projection = UI_PROJECT_FLAT;
}

/* The size the platform reports for the other screen, in dips, while its view has not been laid out. */
static ld_size presentation_screen_extent(void)
{
	pf_window_info wi = {0};
	if (pf_window_get(IW3_WINDOW_OTHER_SCREEN, &wi) != DD_OK || wi.size.width <= 0 || wi.size.height <= 0)
	{
		return (ld_size){0, 0};
	}
	const double scale = wi.scale > 0.0 ? wi.scale : 1.0;
	return (ld_size){iw3_round_i32((double)wi.size.width / scale), iw3_round_i32((double)wi.size.height / scale)};
}

/* The other screen's viewer in pixels: its bounds once laid out, else the screen's client area. */
static ld_sizef presentation_port(void)
{
	const ui_control* ctl = &pres_state.block.pres_viewer.control;
	if ((ctl->bounds.width > 0.0f && ctl->bounds.height > 0.0f) || pres_state.extent.width <= 0 ||
	    pres_state.extent.height <= 0)
	{
		return iw3_view_viewer_port(&pres_state.block.view, ctl);
	}
	const float scale = pres_state.block.view.scale > 0.0f ? pres_state.block.view.scale : 1.0f;
	return (ld_sizef){floorf((float)pres_state.extent.width * scale + 0.5f),
	                  floorf((float)pres_state.extent.height * scale + 0.5f)};
}

static bool port_moved(ld_sizef was, ld_sizef now)
{
	return now.width > 0.0f && now.height > 0.0f &&
	       (fabsf(now.width - was.width) > 0.5f || fabsf(now.height - was.height) > 0.5f);
}

/* The other screen's photo as it is shown, turned as its viewer turns it: the other zoom's source. */
static ld_sizef presentation_shown(void)
{
	const ui_viewer_state* v = &pres_state.block.pres_viewer;
	const bool sideways = dd_orientation_swaps_axes((dd_orientation)v->orientation);
	return (ld_sizef){(float)(sideways ? v->size.height : v->size.width),
	                  (float)(sideways ? v->size.width : v->size.height)};
}

/* The other zoom's fit in the other screen's pixels, if it shows a photo: a viewer never enlarges a picture to fit
   it. */
static bool presentation_fit(double* out_fit)
{
	const ld_sizef shown = presentation_shown();
	const ld_sizef port = presentation_port();
	if (pres_state.active_kind != (uint32_t)IW3_MEDIA_PRES_PHOTO || shown.width <= 0.0f || shown.height <= 0.0f ||
	    port.width <= 0.0f || port.height <= 0.0f)
	{
		return false;
	}
	*out_fit = iw3_zoom_fit_scale(shown, port, false);
	return true;
}

/* What the other screen shows of its photo while it magnifies it, for the window: fractions of the photo as shown. */
static void tell_window_shown(const iw3_view_state* s)
{
	double fit = 1.0;
	if (s != NULL && presentation_fit(&fit) &&
	    iw3_zoom_view_state_is_magnified(&s->common_display_state.other_zoom, fit))
	{
		const iw3_zoom_view_state* oz = &s->common_display_state.other_zoom;
		const ld_sizef shown = presentation_shown();
		const ld_sizef port = presentation_port();
		const double eff = iw3_zoom_view_state_effective_scale(oz, fit);
		const float w = fminf(1.0f, (float)((double)port.width / (eff * (double)shown.width)));
		const float h = fminf(1.0f, (float)((double)port.height / (eff * (double)shown.height)));
		const float x = fminf(fmaxf(oz->center.x - w * 0.5f, 0.0f), 1.0f - w);
		const float y = fminf(fmaxf(oz->center.y - h * 0.5f, 0.0f), 1.0f - h);
		iw3_view_items_other_shown_set((ld_rectf){x, y, w, h}, true);
		return;
	}
	iw3_view_items_other_shown_set((ld_rectf){0.0f, 0.0f, 0.0f, 0.0f}, false);
}

/* The other screen's photo at that screen's own zoom: the window's picture, laid out for the other screen's pixels.
   Until the picture is uploaded, its viewer waits at the item's size. */
static void sync_presentation_picture(iw3_view_state* s, const iw3_item* item)
{
	ui_viewer_state* v = &pres_state.block.pres_viewer;
	draw_texture_ref tex = {0};
	ld_size size = {0, 0};
	uint32_t orientation = (uint32_t)DD_ORIENTATION_NONE;
	if (!iw3_view_items_presented_picture(item->path, &tex, &size, &orientation))
	{
		tex = (draw_texture_ref){0};
		size = (ld_size){(int32_t)item->width, (int32_t)item->height};
		orientation = (uint32_t)DD_ORIENTATION_NONE;
	}
	v->texture = tex;
	v->size = size;
	v->orientation = orientation;
	v->other = (draw_texture_ref){0};
	v->other_size = (ld_size){0, 0};
	v->other_orientation = (uint32_t)DD_ORIENTATION_NONE;
	v->compare = UI_COMPARE_NONE;
	v->projection = UI_PROJECT_FLAT;
	v->pending = tex.generation == 0 && size.width > 0 && size.height > 0 ? 1u : 0u;
	v->smooth = 1u;
	pres_state.picture = tex;
	pres_state.port = presentation_port();

	iw3_zoom_view_state* oz = &s->common_display_state.other_zoom;
	const ld_sizef shown = presentation_shown();
	double fit = 1.0;
	const bool has_fit = presentation_fit(&fit);
	if (has_fit)
	{
		iw3_zoom_view_state_update_source(oz, shown, fit);
	}
	if (iw3_zoom_view_state_is_fit(oz) || iw3_zoom_view_state_is_carried_fit(oz))
	{
		v->fit = UI_VIEWER_FIT;
		v->zoom = (float)oz->scale;
	}
	else
	{
		v->fit = UI_VIEWER_ZOOM;
		v->zoom = (float)iw3_zoom_view_state_effective_scale(oz, fit);
	}
	v->centre = (ld_pointf){oz->center.x * shown.width, oz->center.y * shown.height};
	iw3_zoom_nav_sync(&pres_state.zoom_nav, &pres_state.block.view, IW3_ID_PRES_VIEWER, v, tex.generation != 0,
	                  has_fit && iw3_zoom_view_state_is_magnified(oz, fit), false, true, (float)IW3_PRES_CLOSE_DIP);
	ui_update(&pres_state.block.view, IW3_ID_PRES_VIEWER);
}

/* No photo: the viewer lets the last one go. */
static void clear_presentation_picture(void)
{
	ui_viewer_state* v = &pres_state.block.pres_viewer;
	iw3_zoom_nav_clear(&pres_state.zoom_nav, v);
	if (v->texture.generation != 0 || v->size.width > 0 || pres_state.picture.generation != 0)
	{
		v->texture = (draw_texture_ref){0};
		v->size = (ld_size){0, 0};
		v->pending = 0u;
		pres_state.picture = (draw_texture_ref){0};
		iw3_view_items_drop_presented_picture();
		ui_update(&pres_state.block.view, IW3_ID_PRES_VIEWER);
	}
}

static void clear_presentation_video(void)
{
	pres_state.block.pres_video.texture = (draw_texture_ref){0};
	pres_state.block.pres_video.size = (ld_size){0};
	pres_state.block.pres_video.pending = 1u;
}

static void sync_presentation_caption(const iw3_view_state* s)
{
	const iw3_item* item = iw3_view_items_presentation_item(s);
	if (item != NULL)
	{
		switch (item->kind)
		{
		case IW3_ITEM_IMAGE:
			if (pres_state.active_kind != IW3_MEDIA_PRES_PHOTO || pres_state.picture.generation == 0)
			{
				item = NULL;
			}
			break;
		case IW3_ITEM_VIDEO:
			if (iw3_view_items_presented_video(s) == NULL)
			{
				item = NULL;
			}
			break;
		case IW3_ITEM_AUDIO:
			if (iw3_view_items_presented_audio(s) == NULL)
			{
				item = NULL;
			}
			break;
		case IW3_ITEM_FOLDER:
		case IW3_ITEM_DOCUMENT:
		case IW3_ITEM_OTHER: item = NULL; break;
		}
	}
	char text[sizeof pres_state.block.pres_caption_buf];
	const dd_string caption = iw3_view_items_presentation_caption(item, dd_slice_of(text, sizeof text));
	if (!dd_string_eq(caption, iw3_cs(pres_state.block.pres_caption_buf)))
	{
		iw3_text_copy(dd_slice_of(pres_state.block.pres_caption_buf, sizeof pres_state.block.pres_caption_buf),
		              caption);
		ui_update(&pres_state.block.view, IW3_ID_PRES_CAPTION);
	}
	const bool show = caption.len != 0 &&
	                  (pres_state.idle_seconds < 5.0 || (item != NULL && item->kind != IW3_ITEM_IMAGE &&
	                                                     iw3_view_items_presentation_paused(item->path)));
	ui_show(&pres_state.block.view, IW3_ID_PRES_CAPTION, show);
}

static void sync_presentation_view(iw3_view_state* s)
{
	if (s == NULL)
	{
		return;
	}
	if (pres_state.extent.width <= 0 || pres_state.extent.height <= 0)
	{
		pres_state.extent = presentation_screen_extent();
	}
	struct iw3_display_state* d = s->display;
	const iw3_media_presentation pres = iw3_classify_media_presentation(s, d, true);
	const ui_picture_state* video = iw3_view_items_presented_video(s);
	const iw3_av_visualizer_frame* audio = video == NULL ? iw3_view_items_presented_audio(s) : NULL;
	const uint32_t previous = pres_state.block.pres_switch.shown;
	pres_state.active_kind = (uint32_t)pres.kind;
	if (video != NULL)
	{
		clear_presentation_picture();
		pres_state.active_kind = (uint32_t)IW3_MEDIA_PRES_VIDEO;
		pres_state.block.pres_switch.shown = 1u;
		pres_state.block.pres_video.texture = video->texture;
		pres_state.block.pres_video.overlay = true;
		pres_state.block.pres_video.size = video->size;
		pres_state.block.pres_video.pending = video->pending;
		ui_update(&pres_state.block.view, IW3_ID_PRES_VIDEO);
	}
	else if (audio != NULL)
	{
		clear_presentation_picture();
		clear_presentation_video();
		pres_state.active_kind = (uint32_t)IW3_MEDIA_PRES_AUDIO;
		pres_state.block.pres_switch.shown = 2u;
		pres_state.block.pres_monitor.wants = UI_CANVAS_SNAPSHOT;
		pres_state.spectrum = *audio;
		ui_update(&pres_state.block.view, IW3_ID_PRES_MONITOR);
	}
	else if (d == NULL ||
	         (d->c64 == NULL && d->sid == NULL && d->tracker == NULL && iw3_display_primary_texture(d).generation == 0))
	{
		clear_presentation_video();
		pres_state.block.pres_switch.shown = 0u;
		const iw3_item* first = s->selected.items.count > 0 ? iw3_item_set_at(&s->selected, 0) : NULL;
		if (first != NULL && first->kind == IW3_ITEM_IMAGE)
		{
			pres_state.active_kind = (uint32_t)IW3_MEDIA_PRES_PHOTO;
			sync_presentation_picture(s, first);
		}
		else
		{
			clear_presentation_picture();
		}
	}
	else
	{
		iw3_zoom_nav_clear(&pres_state.zoom_nav, &pres_state.block.pres_viewer);
		if (pres.kind == IW3_MEDIA_PRES_VIDEO)
		{
			pres_state.block.pres_switch.shown = 1u;
			pres_state.block.pres_video.texture = iw3_display_primary_texture(d);
			pres_state.block.pres_video.overlay = true;
			pres_state.block.pres_video.size = iw3_display_primary_size(d);
			pres_state.block.pres_video.pending = iw3_display_is_pending(d) ? 1u : 0u;
			ui_update(&pres_state.block.view, IW3_ID_PRES_VIDEO);
		}
		else if (pres.picture && pres.kind != IW3_MEDIA_PRES_C64_RUNNING)
		{
			clear_presentation_video();
			pres_state.block.pres_switch.shown = 0u;
			sync_viewer_from_display(&pres_state.block.pres_viewer, &s->common_display_state.other_zoom, d);
			ui_update(&pres_state.block.view, IW3_ID_PRES_VIEWER);
		}
		else
		{
			clear_presentation_video();
			pres_state.block.pres_switch.shown = 2u;
			pres_state.block.pres_monitor.wants = UI_CANVAS_STEP | UI_CANVAS_SNAPSHOT;
			pres_state.block.pres_monitor.updates += 1;
			ui_update(&pres_state.block.view, IW3_ID_PRES_MONITOR);
		}
	}
	if (pres_state.block.pres_switch.shown != previous)
	{
		ui_update(&pres_state.block.view, IW3_ID_PRES_SWITCH);
	}

	sync_presentation_caption(s);
	tell_window_shown(s);
}

/* The window's picture arrives or changes, or the other screen's size changes: its photo follows. */
static void follow_presentation_picture(iw3_view_state* s)
{
	const ui_control* ctl = &pres_state.block.pres_viewer.control;
	if (ctl->bounds.width <= 0.0f || ctl->bounds.height <= 0.0f)
	{
		return;
	}
	draw_texture_ref tex = {0};
	ld_size size = {0, 0};
	uint32_t orientation = (uint32_t)DD_ORIENTATION_NONE;
	const iw3_item* first = s != NULL && s->selected.items.count > 0 ? iw3_item_set_at(&s->selected, 0) : NULL;
	if (first == NULL || !iw3_view_items_presented_picture(first->path, &tex, &size, &orientation))
	{
		tex = (draw_texture_ref){0};
	}
	if (tex.index != pres_state.picture.index || tex.generation != pres_state.picture.generation ||
	    port_moved(pres_state.port, presentation_port()))
	{
		sync_presentation_view(s);
	}
}

static void paint_presentation_monitor(uint32_t kind, const ui_paint_event* p, const iw3_view_state* s)
{
	struct iw3_display_state* d = s != NULL ? s->display : NULL;
	switch ((iw3_media_presentation_kind)kind)
	{
	case IW3_MEDIA_PRES_SID:
		if (pres_state.sid.display != d)
		{
			iw3_sid_monitor_init(&pres_state.sid, d, false, true);
		}
		iw3_sid_monitor_paint(&pres_state.sid, &pres_state.block.view, p);
		break;
	case IW3_MEDIA_PRES_TRACKER:
		if (pres_state.tracker.display != d)
		{
			iw3_tracker_monitor_destroy(&pres_state.tracker);
			iw3_tracker_monitor_init(&pres_state.tracker, d, false);
		}
		iw3_tracker_monitor_paint(&pres_state.tracker, &pres_state.block.view, p);
		break;
	case IW3_MEDIA_PRES_AUDIO:
	{
		if (iw3_view_items_presented_audio(s) != NULL)
		{
			iw3_music_visualizer_paint(&pres_state.spectrum, p, false);
		}
		break;
	}
	case IW3_MEDIA_PRES_NONE:
	case IW3_MEDIA_PRES_PHOTO:
	case IW3_MEDIA_PRES_VIDEO:
	case IW3_MEDIA_PRES_COMPARISON:
	case IW3_MEDIA_PRES_COLLAGE:
	case IW3_MEDIA_PRES_C64_RUNNING:
	case IW3_MEDIA_PRES_C64_CARTRIDGE:
	case IW3_MEDIA_PRES_C64_DISK:
	case IW3_MEDIA_PRES_ARCHIVE:
	case IW3_MEDIA_PRES_DOCUMENT: break;
	}
}

static uint32_t presentation_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	iw3_view_state* s = pres_state.model != NULL ? pres_state.model : iw3_view_state_instance();

	switch (e->type)
	{
	case UI_EV_OPENED: (void)ui_view_timer(&pres_state.block.view, IW3_PRES_TIMER_TICK, 100); return UI_DONE;

	case UI_EV_CLOSED:
		clear_presentation_video();
		iw3_zoom_nav_clear(&pres_state.zoom_nav, &pres_state.block.pres_viewer);
		iw3_tracker_monitor_destroy(&pres_state.tracker);
		return UI_DONE;

	case UI_EV_RESIZED:
	case UI_EV_SCALE:
		if (e->type == UI_EV_RESIZED)
		{
			pres_state.extent = (ld_size){iw3_round_i32((double)e->in.size.width),
			                              iw3_round_i32((double)e->in.size.height)};
		}
		if (s != NULL && pres_state.active_kind == (uint32_t)IW3_MEDIA_PRES_PHOTO &&
		    pres_state.block.pres_switch.shown == 0u)
		{
			sync_presentation_view(s);
		}
		return e->type == UI_EV_RESIZED ? UI_DONE : UI_DEFAULT;

	case UI_EV_TIMER:
		if (e->id == IW3_PRES_TIMER_TICK)
		{
			iw3_view_presentation_tick(s, (double)iw3_now_ms() / 1000.0, pf_idle_seconds());
			if (s != NULL && pres_state.active_kind == (uint32_t)IW3_MEDIA_PRES_PHOTO &&
			    pres_state.block.pres_switch.shown == 0u)
			{
				iw3_zoom_nav_tick(&pres_state.zoom_nav, &pres_state.block.view, IW3_ID_PRES_VIEWER,
				                  &pres_state.block.pres_viewer);
				follow_presentation_picture(s);
			}
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_POINTER:
	{
		/* The navigator's own pointer; its moving off it is no leaving the screen. */
		const ld_pointf centre = s != NULL ? s->common_display_state.other_zoom.center : (ld_pointf){0.0f, 0.0f};
		const bool held = e->id == IW3_ID_PRES_VIEWER && s != NULL &&
		                  iw3_zoom_nav_pointer(&pres_state.zoom_nav, view, IW3_ID_PRES_VIEWER,
		                                       &pres_state.block.pres_viewer, s, &e->in.input);
		if (held && (s->common_display_state.other_zoom.center.x != centre.x ||
		             s->common_display_state.other_zoom.center.y != centre.y))
		{
			sync_presentation_view(s);
		}
		if (e->in.input.kind == UI_IN_POINTER_MOVE)
		{
			pres_state.pointer_moved_at = (double)iw3_now_ms() / 1000.0;
			if (!pres_state.close_shown)
			{
				pres_state.close_shown = true;
				ui_show(&pres_state.block.view, IW3_ID_PRES_CLOSE, true);
			}
		}
		else if (!held && e->in.input.kind == UI_IN_POINTER_DOWN && e->in.input.button == UI_POINTER_LEFT &&
		         e->in.input.clicks == 1 && pres_state.close_shown &&
		         pres_state.block.pres_close.control.bounds.width <= 0.0f && pres_state.extent.width > 0 &&
		         e->in.input.at.x >= (float)pres_state.extent.width - 56.0f && e->in.input.at.y <= 56.0f)
		{
			iw3_frame_invoke(IW3_CMD_OTHER_SCREEN);
			return UI_DONE;
		}
		else if (e->in.input.kind == UI_IN_POINTER_LEAVE && !held)
		{
			pres_state.close_shown = false;
			ui_show(&pres_state.block.view, IW3_ID_PRES_CLOSE, false);
		}
		return held ? UI_DONE : UI_DEFAULT;
	}

	case UI_EV_PRESS:
		if (e->id == IW3_ID_PRES_CLOSE)
		{
			iw3_frame_invoke(IW3_CMD_OTHER_SCREEN);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_VIEW:
		if (e->id == IW3_ID_PRES_VIEWER && s != NULL)
		{
			/* An inspect shows the picture at full size until it ends; what it ends at is the other screen's zoom. */
			if (!ui_viewer_inspecting(view, IW3_ID_PRES_VIEWER))
			{
				(void)iw3_view_zoom_from_viewer(&s->common_display_state.other_zoom, &pres_state.block.pres_viewer);
			}
			sync_presentation_view(s);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_PAINT:
		if (e->id == IW3_ID_PRES_VIEWER)
		{
			iw3_zoom_nav_paint(&pres_state.zoom_nav, &e->in.paint, &pres_state.block.pres_viewer,
			                   iw3_view_presentation_zoom_percent(s));
			return UI_DONE;
		}
		if (e->id == IW3_ID_PRES_VIDEO)
		{
			iw3_view_items_paint_subtitle(&e->in.paint);
			return UI_DONE;
		}
		if (e->id == IW3_ID_PRES_MONITOR)
		{
			paint_presentation_monitor(pres_state.active_kind, &e->in.paint, s);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_STEP:
		if (e->id == IW3_ID_PRES_MONITOR)
		{
			switch ((iw3_media_presentation_kind)pres_state.active_kind)
			{
			case IW3_MEDIA_PRES_SID: return iw3_sid_monitor_step(&pres_state.sid, &pres_state.block.view, &e->in.step);
			case IW3_MEDIA_PRES_TRACKER:
				return iw3_tracker_monitor_step(&pres_state.tracker, &pres_state.block.view, &e->in.step);
			case IW3_MEDIA_PRES_AUDIO:
			case IW3_MEDIA_PRES_NONE:
			case IW3_MEDIA_PRES_PHOTO:
			case IW3_MEDIA_PRES_VIDEO:
			case IW3_MEDIA_PRES_COMPARISON:
			case IW3_MEDIA_PRES_COLLAGE:
			case IW3_MEDIA_PRES_C64_RUNNING:
			case IW3_MEDIA_PRES_C64_CARTRIDGE:
			case IW3_MEDIA_PRES_C64_DISK:
			case IW3_MEDIA_PRES_ARCHIVE:
			case IW3_MEDIA_PRES_DOCUMENT: break;
			}
		}
		return UI_DEFAULT;

	case UI_Q_SNAPSHOT:
		if (e->id == IW3_ID_PRES_MONITOR)
		{
			switch ((iw3_media_presentation_kind)pres_state.active_kind)
			{
			case IW3_MEDIA_PRES_SID: return iw3_sid_monitor_snapshot(&pres_state.sid, reply);
			case IW3_MEDIA_PRES_TRACKER: return iw3_tracker_monitor_snapshot(&pres_state.tracker, reply);
			case IW3_MEDIA_PRES_AUDIO:
			{
				const iw3_av_visualizer_frame* frame = iw3_view_items_presented_audio(s);
				return frame != NULL
				           ? iw3_music_visualizer_snapshot(frame, pres_state.block.pres_monitor.control.bounds, reply)
				           : UI_DEFAULT;
			}
			case IW3_MEDIA_PRES_NONE:
			case IW3_MEDIA_PRES_PHOTO:
			case IW3_MEDIA_PRES_VIDEO:
			case IW3_MEDIA_PRES_COMPARISON:
			case IW3_MEDIA_PRES_COLLAGE:
			case IW3_MEDIA_PRES_C64_RUNNING:
			case IW3_MEDIA_PRES_C64_CARTRIDGE:
			case IW3_MEDIA_PRES_C64_DISK:
			case IW3_MEDIA_PRES_ARCHIVE:
			case IW3_MEDIA_PRES_DOCUMENT: break;
			}
		}
		return UI_DEFAULT;

	default: return UI_DEFAULT;
	}
}

static ui_view* presentation_view_ptr(void)
{
	return &pres_state.block.view;
}

static void presentation_activate(iw3_view_state* s, ld_size extent)
{
	pres_state.extent = extent;
	pres_state.model = s;
	sync_presentation_view(s);
}

static void presentation_update_media_elements(iw3_view_state* s)
{
	pres_state.model = s;
	sync_presentation_view(s);
}

void iw3_view_presentation_tick(iw3_view_state* state, double time_now, double idle_seconds)
{
	if (pres_state.active_kind == IW3_MEDIA_PRES_AUDIO)
	{
		const iw3_av_visualizer_frame* frame = iw3_view_items_presented_audio(state);
		if (frame != NULL && memcmp(frame->data, pres_state.spectrum.data, sizeof frame->data) != 0)
		{
			pres_state.spectrum = *frame;
			ui_changed(&pres_state.block.view, IW3_ID_PRES_MONITOR, 0);
		}
	}
	else if (pres_state.active_kind == IW3_MEDIA_PRES_VIDEO)
	{
		ui_update(&pres_state.block.view, IW3_ID_PRES_VIDEO);
	}
	if (pres_state.close_shown && time_now - pres_state.pointer_moved_at > IW3_CLOSE_REST_SECONDS)
	{
		pres_state.close_shown = false;
		ui_show(&pres_state.block.view, IW3_ID_PRES_CLOSE, false);
	}
	pres_state.idle_seconds = idle_seconds;
	sync_presentation_caption(state);
}

void iw3_view_presentation_window_shown(bool has_part, iw3_rectd part)
{
	pres_state.has_window_shown = has_part;
	pres_state.window_shown = part;
	if (ui_view_shown(&pres_state.block.view))
	{
		ui_update(&pres_state.block.view, IW3_ID_PRES_VIEWER);
	}
}

void iw3_view_presentation_move_shown(iw3_view_state* state, iw3_pointd delta, bool begin)
{
	const ld_sizef src = presentation_shown();
	const ld_sizef port = presentation_port();
	if (state == NULL || src.width <= 0.0f || src.height <= 0.0f || port.width <= 0.0f || port.height <= 0.0f)
	{
		return;
	}
	iw3_zoom_view_state* zs = &state->common_display_state.other_zoom;
	if (begin)
	{
		iw3_zoom_view_state_init(&pres_state.drag_from);
		pres_state.drag_from.source = src;
		pres_state.drag_from.scale = zs->scale;
		pres_state.drag_from.center = zs->center;
		pres_state.drag_from.mode = zs->mode;
	}
	iw3_zoom_view_state z = pres_state.drag_from;
	const ld_rectf view_rf = {0.0f, 0.0f, port.width, port.height};
	const double fit = iw3_zoom_fit_scale(z.source, port, false);
	const double eff = iw3_zoom_view_state_effective_scale(&z, fit);
	const ld_rectf dest = iw3_zoom_view_state_destination(&z, view_rf, eff);
	iw3_zoom_view_state_pan_pixels(&z, view_rf, -iw3_round_i32(delta.x * (double)dest.width),
	                               -iw3_round_i32(delta.y * (double)dest.height));
	zs->scale = z.scale;
	zs->center = z.center;
	zs->mode = z.mode;
	sync_presentation_view(state);
}

int32_t iw3_view_presentation_zoom_percent(const iw3_view_state* state)
{
	double fit = 1.0;
	if (state == NULL || !presentation_fit(&fit))
	{
		return 0;
	}
	return iw3_round_i32(iw3_zoom_view_state_effective_scale(&state->common_display_state.other_zoom, fit) * 100.0);
}

bool iw3_view_presentation_zoomed_in(const iw3_view_state* state)
{
	double fit = 1.0;
	return state != NULL && presentation_fit(&fit) &&
	       iw3_zoom_view_state_is_magnified(&state->common_display_state.other_zoom, fit);
}

bool iw3_view_presentation_frames_window(const iw3_view_state* state)
{
	(void)state;
	return pres_state.active_kind == (uint32_t)IW3_MEDIA_PRES_PHOTO && pres_state.has_window_shown;
}

bool iw3_view_presentation_close_at(iw3_pointd* out_at)
{
	if (out_at == NULL)
	{
		return false;
	}
	if (pres_state.extent.width < 1 || pres_state.extent.height < 1)
	{
		pres_state.extent = presentation_screen_extent();
	}
	if (pres_state.extent.width < 1 || pres_state.extent.height < 1)
	{
		return false;
	}
	const ld_rectf b = pres_state.block.pres_close.control.bounds;
	if (b.width <= 0.0f || b.height <= 0.0f)
	{
		const double half = (double)IW3_PRES_CLOSE_DIP * 0.5;
		out_at->x = ((double)pres_state.extent.width - half) / (double)pres_state.extent.width;
		out_at->y = half / (double)pres_state.extent.height;
		return true;
	}
	const double cx = (double)b.x + (double)b.width * 0.5;
	const double cy = (double)b.y + (double)b.height * 0.5;
	out_at->x = cx / (double)pres_state.extent.width;
	out_at->y = cy / (double)pres_state.extent.height;
	return true;
}

const iw3_zoom_nav* iw3_view_presentation_zoom_nav_for_tests(void)
{
	return &pres_state.zoom_nav;
}

ld_rectf iw3_view_presentation_viewer_bounds_for_tests(void)
{
	return pres_state.block.pres_viewer.control.bounds;
}

void iw3_view_presentation_close_for_tests(bool* out_shown, ld_rectf* out_bounds)
{
	if (out_shown != NULL)
	{
		*out_shown = pres_state.close_shown;
	}
	if (out_bounds != NULL)
	{
		*out_bounds = pres_state.block.pres_close.control.bounds;
	}
}

static void presentation_deactivate(iw3_view_state* s)
{
	(void)s;
	iw3_zoom_nav_clear(&pres_state.zoom_nav, &pres_state.block.pres_viewer);
	pres_state.model = NULL;
}

const iw3_view_ops iw3_view_presentation_ops = {
	.type = IW3_VIEW_TYPE_MEDIA,
	.view = presentation_view_ptr,
	.fn = presentation_view_fn,
	.activate = presentation_activate,
	.deactivate = presentation_deactivate,
	.update_media_elements = presentation_update_media_elements,
	.display_changed = presentation_update_media_elements,
};

void iw3_other_screen_hide(void)
{
	if (pf_window_exists(IW3_WINDOW_OTHER_SCREEN))
	{
		(void)pf_window_close(IW3_WINDOW_OTHER_SCREEN);
	}
	iw3_zoom_nav_clear(&pres_state.zoom_nav, &pres_state.block.pres_viewer);
	pres_state.block.pres_viewer.texture = (draw_texture_ref){0};
	pres_state.picture = (draw_texture_ref){0};
	iw3_view_items_drop_presented_picture();
	iw3_view_items_other_shown_set((ld_rectf){0.0f, 0.0f, 0.0f, 0.0f}, false);
	pres_state.model = NULL;
	pres_state.has_window_shown = false;
	memset(&pres_state.window_shown, 0, sizeof pres_state.window_shown);
}

bool iw3_other_screen_show(uint32_t main_window_id, ld_rect bounds)
{
	pf_window_desc desc;
	memset(&desc, 0, sizeof desc);
	desc.kind = PF_WINDOW_PRESENTATION;
	desc.owner = main_window_id;
	desc.flags = PF_WINDOW_NO_FOCUS | PF_WINDOW_GPU;
	desc.placement.bounds = bounds;
	desc.placement.valid = true;

	if (pf_window_exists(IW3_WINDOW_OTHER_SCREEN))
	{
		(void)pf_window_close(IW3_WINDOW_OTHER_SCREEN);
	}
	if (pf_window_open(IW3_WINDOW_OTHER_SCREEN, &desc) != DD_OK)
	{
		return false;
	}

	ui_window* const ow = pf_window_ui(IW3_WINDOW_OTHER_SCREEN);
	if (ow == NULL)
	{
		(void)pf_window_close(IW3_WINDOW_OTHER_SCREEN);
		return false;
	}

	iw3_view_state* const vs = iw3_view_state_instance();
	static const ui_slot other_slots[] = {{.slot = IW3_SLOT_CLIENT, .dock = UI_FILL}};
	ui_window_set_slots(ow, (ui_slot_list){other_slots, 1});
	(void)ui_window_set_view(ow, IW3_SLOT_CLIENT, iw3_view_presentation_ops.view(), iw3_view_presentation_ops.fn, vs);
	if (iw3_view_presentation_ops.update_media_elements != NULL)
	{
		iw3_view_presentation_ops.update_media_elements(vs);
	}
	return true;
}
