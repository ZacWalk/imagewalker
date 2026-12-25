// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Items view core, layout, and thumbnails. Binds the folder listing to UI_TILES with
// grouped thumbnail/detail displays and minimap scrollbar, answers UI_Q_PICTURE from a budgeted
// thumbnail texture cache fed by IW3_QUEUE_THUMBNAIL, manages primary/comparison image decoding
// and retained image caching, multi-selection collage layout, zoom and its navigator, and second-screen
// presentation sync.
// Canvas lifecycle, layout and thumbnail behavior carry forward ImageCanvas.cpp, ImageCanvasLayout.cpp and
// ImageCanvasThumbs.cpp.

#include "view_items.h"
#include "view_items_internal.h"
#include "av_sid.h"

#include "app.h"
#include "app_colors.h"
#include "app_commands.h"
#include "app_internal.h"
#include "app_settings.h"
#include "app_text.h"
#include "app_theme.h"
#include "app_util.h"
#include "av_format.h"
#include "av_player.h"
#include "files.h"
#include "iw3_async.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/platform/system.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/ui/theme.h"
#include "model_display.h"
#include "model_property.h"
#include "ui_elements.h"
#include "ui_music.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static inline ld_rectf rect_to_rectf(ld_rect r)
{
	return (ld_rectf){(float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top)};
}

static inline ld_sizef rect_sizef(ld_rect r)
{
	return (ld_sizef){(float)(r.right - r.left), (float)(r.bottom - r.top)};
}

static inline double zoom_fit_scale_rect(const iw3_zoom_view_state* z, ld_rect bounds)
{
	return iw3_zoom_fit_scale(z->source, rect_sizef(bounds), z->enlarge);
}

static inline double zoom_effective_scale_rect(const iw3_zoom_view_state* z, ld_rect bounds)
{
	return iw3_zoom_view_state_effective_scale(z, zoom_fit_scale_rect(z, bounds));
}

static inline ld_rect zoom_destination_rect(const iw3_zoom_view_state* z, ld_rect bounds)
{
	const double scale = zoom_effective_scale_rect(z, bounds);
	const ld_rectf d = iw3_zoom_view_state_destination(z, rect_to_rectf(bounds), scale);
	return (ld_rect){
		(int32_t)llround((double)d.x),
		(int32_t)llround((double)d.y),
		(int32_t)llround((double)(d.x + d.width)),
		(int32_t)llround((double)(d.y + d.height)),
	};
}

static inline void zoom_set_source_rect(iw3_zoom_view_state* z, ld_size src, ld_rect bounds)
{
	const ld_sizef sf = {(float)src.width, (float)src.height};
	const double fit = iw3_zoom_fit_scale(sf, rect_sizef(bounds), z->enlarge);
	iw3_zoom_view_state_update_source(z, sf, fit);
}

static draw_textures* s_test_textures;

draw_textures* iw3_items_textures(void)
{
	return s_test_textures != NULL ? s_test_textures : pf_textures();
}

dd_status iw3_items_put_video_frame(draw_texture_ref* tex, const iw3_image* picture)
{
	draw_textures* textures = iw3_items_textures();
	if (textures == NULL)
	{
		return DD_NOT_FOUND;
	}
	return iw3_av_set_video_texture(textures, picture, tex);
}

static draw_texture_ref upload_texture_helper(dd_image_view iv)
{
	draw_texture_ref ref = {0};
	draw_textures* textures = iw3_items_textures();
	if (textures != NULL && iv.width > 0 && iv.height > 0 && iv.pixels != NULL)
	{
		(void)draw_textures_put(textures, iv, &ref);
	}
	return ref;
}

static void free_texture_helper(draw_texture_ref tex)
{
	draw_textures* textures = iw3_items_textures();
	if (textures != NULL && tex.generation != 0)
	{
		draw_textures_remove(textures, tex);
	}
}

static iw3_display_form current_display_form(const iw3_view_state* s)
{
	if (s == NULL || s->selected.items.count == 0)
	{
		return IW3_DISPLAY_FORM_NONE;
	}
	const iw3_item* pa = NULL;
	const iw3_item* pb = NULL;
	if (iw3_items_active_pair(s, &pa, &pb))
	{
		const iw3_item_kind pair_kinds[2] = {pa->kind, pb->kind};
		return iw3_display_choose((iw3_item_kind_view){pair_kinds, 2});
	}
	iw3_item_kind kinds[3];
	const size_t n = s->selected.items.count < 3 ? s->selected.items.count : 3;
	for (size_t i = 0; i < n; ++i)
	{
		const iw3_item* it = iw3_item_set_at(&s->selected, i);
		kinds[i] = it != NULL ? it->kind : IW3_ITEM_OTHER;
	}
	return iw3_display_choose((iw3_item_kind_view){kinds, n});
}

static dd_string item_kind_name(iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_FOLDER: return iw3_cs("Folder");
	case IW3_ITEM_IMAGE: return iw3_cs("Image");
	case IW3_ITEM_DOCUMENT: return iw3_cs("Document");
	case IW3_ITEM_VIDEO: return iw3_cs("Video");
	case IW3_ITEM_AUDIO: return iw3_cs("Audio");
	case IW3_ITEM_OTHER: break;
	}
	return iw3_cs("Other");
}

/* ---- Module state -------------------------------------------------------------------------------------------- */

/* Defined, with its view's definition, after it. */
static iw3_view_items_state state;
static void clear_video_previews(bool pair);
static void retry_video_previews(void);
static void clear_retained_images(void);

iw3_view_items_state* iw3_items_state(void)
{
	return &state;
}

static void validate_selection_pin(iw3_view_state* s)
{
	if (s != NULL && s->pin_item_key != 0)
	{
		const iw3_item* pin = iw3_listing_find(&s->listing, s->pin_item_key);
		if (pin == NULL || (pin->ui_state & UI_ITEM_SELECTED) == 0)
		{
			s->pin_item_key = 0;
			state.pinned_path = iw3_string_empty();
			state.split_compare = false;
		}
	}
	state.block.tiles.selection_pin = s != NULL ? s->pin_item_key : 0;
}

bool iw3_items_active_pair(const iw3_view_state* s, const iw3_item** out_a, const iw3_item** out_b)
{
	if (s == NULL || s->selected.items.count != 2)
	{
		return false;
	}
	const iw3_item* a = iw3_item_set_at(&s->selected, 0);
	const iw3_item* b = iw3_item_set_at(&s->selected, 1);
	const bool pinned_second = b->key == s->pin_item_key;
	*out_a = pinned_second ? b : a;
	*out_b = pinned_second ? a : b;
	return true;
}

static bool comparing_kind(const iw3_view_state* s, iw3_item_kind kind)
{
	const iw3_item* a;
	const iw3_item* b;
	return iw3_items_active_pair(s, &a, &b) && a->kind == kind && b->kind == kind;
}

static iw3_view_state* items_vs(void)
{
	return state.view_state != NULL ? state.view_state : iw3_view_state_instance();
}

/* ---- Detail columns (ImageCanvasInternal.h) ------------------------------------------------------------------ */

static const iw3_detail_column s_cols_folder[] = {
	IW3_DETAIL_COL_NAME,
	IW3_DETAIL_COL_MODIFIED,
	IW3_DETAIL_COL_TYPE,
};

static const iw3_detail_column s_cols_image[] = {
	IW3_DETAIL_COL_NAME, IW3_DETAIL_COL_DIMENSIONS, IW3_DETAIL_COL_SIZE, IW3_DETAIL_COL_MODIFIED, IW3_DETAIL_COL_TYPE,
};

static const iw3_detail_column s_cols_video[] = {
	IW3_DETAIL_COL_NAME, IW3_DETAIL_COL_DURATION, IW3_DETAIL_COL_DIMENSIONS,
	IW3_DETAIL_COL_SIZE, IW3_DETAIL_COL_MODIFIED, IW3_DETAIL_COL_TYPE,
};

static const iw3_detail_column s_cols_audio[] = {
	IW3_DETAIL_COL_NAME, IW3_DETAIL_COL_DURATION, IW3_DETAIL_COL_SIZE, IW3_DETAIL_COL_MODIFIED, IW3_DETAIL_COL_TYPE,
};

static const iw3_detail_column s_cols_other[] = {
	IW3_DETAIL_COL_NAME,
	IW3_DETAIL_COL_SIZE,
	IW3_DETAIL_COL_MODIFIED,
	IW3_DETAIL_COL_TYPE,
};

static iw3_detail_column_list iw3_detail_columns(iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_FOLDER:
		return (iw3_detail_column_list){s_cols_folder, sizeof s_cols_folder / sizeof s_cols_folder[0]};
	case IW3_ITEM_IMAGE: return (iw3_detail_column_list){s_cols_image, sizeof s_cols_image / sizeof s_cols_image[0]};
	case IW3_ITEM_VIDEO: return (iw3_detail_column_list){s_cols_video, sizeof s_cols_video / sizeof s_cols_video[0]};
	case IW3_ITEM_AUDIO: return (iw3_detail_column_list){s_cols_audio, sizeof s_cols_audio / sizeof s_cols_audio[0]};
	case IW3_ITEM_DOCUMENT:
	case IW3_ITEM_OTHER: return (iw3_detail_column_list){s_cols_other, sizeof s_cols_other / sizeof s_cols_other[0]};
	}
	return (iw3_detail_column_list){s_cols_other, sizeof s_cols_other / sizeof s_cols_other[0]};
}

/* ---- View definition ----------------------------------------------------------------------------------------- */

enum
{
	ITEMS_MEDIA_PAD = 8
};

static const ui_def items_def[] =
	{{.kind = UI_DOCK, .children = 2, .flags = UI_POINTER, .state = offsetof(iw3_items_view_block, root_dock)},
     {.kind = UI_SWITCH, .children = 2, .id = ID_ROOT_SWITCH, .state = offsetof(iw3_items_view_block, root_switch)},

     /* Child 0: Normal split view (media pane | items pane) */
     {.kind = UI_SPLIT,
      .children = 2,
      .id = ID_ITEMS_SPLIT,
      .style = UI_SPLIT_ROW,
      .flags = UI_SPLIT_RATIO,
      .state = offsetof(iw3_items_view_block, items_split)},

     /* Left pane: the reader and the picture share the same scroll-fit space. */
     {.kind = UI_SCROLL,
      .children = 1,
      .id = ID_MEDIA_SCROLL,
      .style = UI_SCROLL_VERTICAL,
      .flags = UI_SCROLL_SPLIT_RAIL,
      .state = offsetof(iw3_items_view_block, media_scroll)},
     {.kind = UI_COLUMN, .children = 5, .pad = ITEMS_MEDIA_PAD, .gap = IW3_GAP_CONTROL, .align = UI_JUSTIFY_CENTRE},
     {.kind = UI_COLUMN,
      .children = 2,
      .id = ID_BELOW_SECTION,
      .gap = IW3_GAP_COMPACT,
      .grow = 1,
      .flags = UI_HIDDEN | UI_SCROLL_FIT,
      .state = offsetof(iw3_items_view_block, below_section)},
     {.kind = UI_ROW, .children = 7, .gap = 4},
     {.kind = UI_BUTTON,
      .id = ID_DOC_BACK,
      .text = DD_STR("Back"),
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, doc_back)},
     {.kind = UI_LABEL,
      .id = ID_DOC_TITLE,
      .grow = 1,
      .state = offsetof(iw3_items_view_block, doc_title),
      .buffer = offsetof(iw3_items_view_block, doc_caption),
      .capacity = sizeof(((iw3_items_view_block*)0)->doc_caption)},
     {.kind = UI_BUTTON,
      .id = ID_DOC_RENDER,
      .text = DD_STR("Preview"),
      .state = offsetof(iw3_items_view_block, doc_render)},
     {.kind = UI_BUTTON, .id = ID_DOC_TEXT, .text = DD_STR("Text"), .state = offsetof(iw3_items_view_block, doc_text)},
     {.kind = UI_BUTTON, .id = ID_DOC_HEX, .text = DD_STR("Hex"), .state = offsetof(iw3_items_view_block, doc_hex)},
     {.kind = UI_BUTTON, .id = ID_DOC_WRAP, .text = DD_STR("Wrap"), .state = offsetof(iw3_items_view_block, doc_wrap)},
     {.kind = UI_BUTTON,
      .id = ID_DOC_EXPAND,
      .command = IW3_CMD_FULLSCREEN,
      .style = UI_BUTTON_ICON,
      .icon = IW3_ICON_FULLSCREEN,
      .state = offsetof(iw3_items_view_block, doc_expand)},
     {.kind = UI_SWITCH,
      .children = 5,
      .id = ID_BELOW_SWITCH,
      .grow = 1,
      .state = offsetof(iw3_items_view_block, below_switch)},
     {.kind = UI_SPACER, .id = ID_BELOW_NONE},
     {.kind = UI_CODE,
      .id = ID_BELOW_CODE,
      .min_height = 200,
      .flags = UI_READ_ONLY | UI_FOCUSABLE,
      .buffer = offsetof(iw3_items_view_block, doc_find),
      .capacity = 256,
      .state = offsetof(iw3_items_view_block, below_code)},
     {.kind = UI_HEX,
      .id = ID_BELOW_HEX,
      .min_height = 280,
      .flags = UI_READ_ONLY | UI_FOCUSABLE,
      .state = offsetof(iw3_items_view_block, below_hex)},
     {.kind = UI_TABLE,
      .id = ID_BELOW_LIST,
      .min_height = 320,
      .flags = UI_FOCUSABLE,
      .state = offsetof(iw3_items_view_block, below_list)},
     {.kind = UI_SCROLL,
      .children = 1,
      .id = ID_DOC_SCROLL,
      .style = UI_SCROLL_VERTICAL,
      .min_height = 280,
      .state = offsetof(iw3_items_view_block, doc_scroll)},
     {.kind = UI_MARKDOWN,
      .id = ID_DOC_MARKDOWN,
      .flags = UI_SELECTABLE | UI_FOCUSABLE,
      .state = offsetof(iw3_items_view_block, doc_markdown)},

     {.kind = UI_SWITCH,
      .children = 5,
      .id = ID_MEDIA_SWITCH,
      .min_height = 64,
      .flags = UI_SCROLL_FIT,
      .state = offsetof(iw3_items_view_block, media_switch)},
     {.kind = UI_SPACER, .id = ID_MEDIA_NONE},
     /* Reserve the scroll-fit budget before either video frame arrives. */
     {.kind = UI_DOCK, .children = 2},
     {.kind = UI_SPACER,
      .id = ID_VIDEO_PAIR_SPACE,
      .height = INT16_MAX,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, video_pair_space)},
     {.kind = UI_VIEWER,
      .id = ID_MEDIA_VIEWER,
      .gap = 16,
      .dock = UI_OVER,
      .style = UI_VIEWER_CLICK_ZOOM | UI_VIEWER_WHEEL_PASS,
      .flags = UI_FOCUSABLE,
      .state = offsetof(iw3_items_view_block, media_viewer)},
     {.kind = UI_PICTURE,
      .id = ID_MEDIA_VIDEO,
      .style = UI_PICTURE_VIDEO,
      .state = offsetof(iw3_items_view_block, media_video)},
     {.kind = UI_CANVAS,
      .id = ID_MEDIA_COLLAGE,
      .min_height = 120,
      .state = offsetof(iw3_items_view_block, media_collage)},
     {.kind = UI_CANVAS,
      .id = ID_MEDIA_MONITOR,
      .flags = UI_FOCUSABLE | UI_TOOLTIP,
      .min_height = 120,
      .state = offsetof(iw3_items_view_block, media_monitor)},

     {.kind = UI_COLUMN,
      .children = 7,
      .id = ID_SELECTION_PANEL,
      .pad = 8,
      .gap = IW3_GAP_CONTROL,
      .flags = UI_PANEL | UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, selection_panel)},
     {.kind = UI_ROW,
      .children = 4,
      .id = ID_VIDEO_TRANSPORT,
      .height = 32,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, video_transport)},
     {.kind = UI_SPACER,
      .id = ID_AUDIO_LEFT,
      .grow = 3,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, audio_left)},
     {.kind = UI_ROW,
      .children = 5,
      .gap = 4,
      .grow = 4,
      .align = UI_ALIGN_CENTRE,
      .id = ID_TRANSPORT_ROW,
      .motion = UI_MOTION_FADE,
      .state = offsetof(iw3_items_view_block, transport_row)},
     {.kind = UI_BUTTON,
      .id = ID_VIDEO_PLAY_PAUSE,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .icon = IW3_ICON_PLAY,
      .state = offsetof(iw3_items_view_block, video_play_pause)},
     {.kind = UI_LABEL,
      .id = ID_VIDEO_ELAPSED,
      .style = UI_TEXT_SMALL,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, video_elapsed),
      .buffer = offsetof(iw3_items_view_block, video_elapsed_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->video_elapsed_buf)},
     {.kind = UI_SLIDER,
      .id = ID_VIDEO_SCRUBBER,
      .grow = 1,
      .style = UI_SLIDER_TIMELINE,
      .flags = UI_TOOLTIP,
      .min = 0.0,
      .max = 1000.0,
      .step = 1.0,
      .state = offsetof(iw3_items_view_block, video_scrubber)},
     {.kind = UI_LABEL,
      .id = ID_VIDEO_TOTAL,
      .style = UI_TEXT_SMALL,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, video_total),
      .buffer = offsetof(iw3_items_view_block, video_total_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->video_total_buf)},
     {.kind = UI_BUTTON,
      .id = ID_VIDEO_OPTIONS,
      .text = DD_STR("Playback options"),
      .style = UI_BUTTON_MENU,
      .flags = UI_TOOLTIP | UI_BUTTON_ICON_ONLY,
      .icon = IW3_ICON_MEDIA_OPTIONS,
      .group = IW3_MENU_PLAYBACK,
      .state = offsetof(iw3_items_view_block, video_options)},
     {.kind = UI_ROW,
      .children = 1,
      .id = ID_AUDIO_RIGHT,
      .grow = 3,
      .align = UI_JUSTIFY_END,
      .flags = UI_HIDDEN,
      .motion = UI_MOTION_FADE,
      .state = offsetof(iw3_items_view_block, audio_right)},
     {.kind = UI_BUTTON,
      .id = ID_AUDIO_INFO,
      .width = 32,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_FULLSCREEN_PROPERTIES,
      .flags = UI_TOOLTIP,
      .icon = IW3_ICON_INFO,
      .state = offsetof(iw3_items_view_block, audio_info)},
     {.kind = UI_BUTTON,
      .id = ID_AUDIO_COMPACT_INFO,
      .width = 32,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_FULLSCREEN_PROPERTIES,
      .flags = UI_HIDDEN | UI_TOOLTIP,
      .motion = UI_MOTION_FADE,
      .icon = IW3_ICON_INFO,
      .state = offsetof(iw3_items_view_block, audio_compact_info)},

     {.kind = UI_ROW,
      .children = 2,
      .id = ID_FILE_HEADING,
      .gap = 4,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, file_heading)},
     {.kind = UI_LABEL,
      .id = ID_FILE_TITLE,
      .style = UI_TEXT_HEADING,
      .grow = 1,
      .state = offsetof(iw3_items_view_block, file_title),
      .buffer = offsetof(iw3_items_view_block, selection_form_title_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->selection_form_title_buf)},
     {.kind = UI_BUTTON,
      .id = ID_FILE_PIN,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_PIN,
      .flags = UI_TOOLTIP,
      .state = offsetof(iw3_items_view_block, file_pin)},
     {.kind = UI_ROW, .children = 3, .gap = 4, .align = UI_JUSTIFY_BETWEEN, .flags = UI_WRAP},
     {.kind = UI_LABEL,
      .id = ID_SELECTION_FORM_TITLE,
      .min_width = 64,
      .style = UI_TEXT_HEADING,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, selection_form_title),
      .buffer = offsetof(iw3_items_view_block, selection_form_title_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->selection_form_title_buf)},

     {.kind = UI_ROW,
      .children = 4,
      .id = ID_SELECTION_VIEWING,
      .gap = 2,
      .flags = UI_HIDDEN | UI_WRAP,
      .state = offsetof(iw3_items_view_block, selection_viewing)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_ZOOM,
      .width = 28,
      .text = DD_STR("Zoom presets"),
      .style = UI_BUTTON_MENU,
      .icon = IW3_ICON_ZOOM_IN,
      .group = IW3_MENU_ZOOM,
      .flags = UI_TOOLTIP | UI_BUTTON_ICON_ONLY,
      .state = offsetof(iw3_items_view_block, selection_zoom)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_SLIDESHOW,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_SLIDESHOW,
      .flags = UI_TOOLTIP,
      .state = offsetof(iw3_items_view_block, selection_slideshow)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_PIN,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_PIN,
      .flags = UI_TOOLTIP,
      .state = offsetof(iw3_items_view_block, selection_pin)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_FULLSCREEN,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_FULLSCREEN,
      .flags = UI_TOOLTIP,
      .state = offsetof(iw3_items_view_block, selection_fullscreen)},
     {.kind = UI_ROW,
      .children = 5,
      .id = ID_SELECTION_ACTIONS,
      .gap = 4,
      .align = UI_ALIGN_CENTRE,
      .flags = UI_HIDDEN | UI_WRAP,
      .state = offsetof(iw3_items_view_block, selection_actions)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_ROTATE_LEFT,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_ROTATE_LEFT,
      .icon = IW3_ICON_ROTATE_ANTICLOCKWISE,
      .flags = UI_TOOLTIP,
      .state = offsetof(iw3_items_view_block, selection_rotate_left)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_ROTATE_RIGHT,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_ROTATE_RIGHT,
      .icon = IW3_ICON_ROTATE_CLOCKWISE,
      .flags = UI_TOOLTIP,
      .state = offsetof(iw3_items_view_block, selection_rotate_right)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_EDIT,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .flags = UI_TOOLTIP,
      .command = IW3_CMD_EDIT,
      .state = offsetof(iw3_items_view_block, selection_edit)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_OPEN_WITH,
      .style = UI_BUTTON_FLAT,
      .text = DD_STR("Open with"),
      .command = IW3_CMD_OPEN_WITH,
      .state = offsetof(iw3_items_view_block, selection_open_with)},
     {.kind = UI_BUTTON,
      .id = ID_SELECTION_TOOLS,
      .style = UI_BUTTON_MENU,
      .text = DD_STR("Tools"),
      .group = IW3_MENU_TOOLS,
      .state = offsetof(iw3_items_view_block, selection_tools)},

     {.kind = UI_SEPARATOR,
      .id = ID_SELECTION_RULE,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, selection_rule)},
     {.kind = UI_PROPERTIES,
      .id = ID_SELECTION_PROPS,
      .style = UI_PROPERTIES_INLINE,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, selection_props)},

     {.kind = UI_ROW,
      .children = 9,
      .id = ID_COMPARE_ACTIONS,
      .gap = 6,
      .align = UI_ALIGN_CENTRE,
      .flags = UI_HIDDEN | UI_WRAP,
      .state = offsetof(iw3_items_view_block, compare_actions)},
     {.kind = UI_BUTTON,
      .id = ID_COMPARE_PIN_A,
      .style = UI_BUTTON_TOGGLE,
      .icon = IW3_ICON_PIN,
      .text = DD_STR("Pin A"),
      .state = offsetof(iw3_items_view_block, compare_pin_a)},
     {.kind = UI_BUTTON,
      .id = ID_COMPARE_UNSELECT_A,
      .style = UI_BUTTON_FLAT,
      .text = DD_STR("Unselect A"),
      .state = offsetof(iw3_items_view_block, compare_unselect_a)},
     {.kind = UI_BUTTON,
      .id = ID_COMPARE_DELETE_A,
      .style = UI_BUTTON_FLAT,
      .text = DD_STR("Delete A"),
      .state = offsetof(iw3_items_view_block, compare_delete_a)},
     {.kind = UI_BUTTON,
      .id = ID_COMPARE_PIN_B,
      .style = UI_BUTTON_TOGGLE,
      .icon = IW3_ICON_PIN,
      .text = DD_STR("Pin B"),
      .state = offsetof(iw3_items_view_block, compare_pin_b)},
     {.kind = UI_BUTTON,
      .id = ID_COMPARE_UNSELECT_B,
      .style = UI_BUTTON_FLAT,
      .text = DD_STR("Unselect B"),
      .state = offsetof(iw3_items_view_block, compare_unselect_b)},
     {.kind = UI_BUTTON,
      .id = ID_COMPARE_DELETE_B,
      .style = UI_BUTTON_FLAT,
      .text = DD_STR("Delete B"),
      .state = offsetof(iw3_items_view_block, compare_delete_b)},
     {.kind = UI_BUTTON,
      .id = ID_COMPARE_FLIP,
      .style = UI_BUTTON_FLAT,
      .icon = IW3_ICON_CONVERT,
      .text = DD_STR("Flip"),
      .state = offsetof(iw3_items_view_block, compare_flip)},
     {.kind = UI_BUTTON,
      .id = ID_COMPARE_SPLIT,
      .style = UI_BUTTON_TOGGLE,
      .icon = IW3_ICON_COMPARE,
      .command = IW3_CMD_SPLIT_COMPARE,
      .state = offsetof(iw3_items_view_block, compare_split)},
     {.kind = UI_LABEL,
      .id = ID_COMPARE_EQUALITY,
      .style = UI_TEXT_SMALL,
      .state = offsetof(iw3_items_view_block, compare_equality),
      .buffer = offsetof(iw3_items_view_block, compare_equality_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->compare_equality_buf)},

     {.kind = UI_TABLE,
      .id = ID_COMPARISON_TABLE,
      .min_height = 96,
      .flags = UI_HIDDEN | UI_READ_ONLY,
      .state = offsetof(iw3_items_view_block, comparison_table)},

     {.kind = UI_COLUMN,
      .children = 2,
      .id = ID_DESC_SECTION,
      .gap = IW3_GAP_CONTROL,
      .pad = 12,
      .flags = UI_HIDDEN | UI_PANEL,
      .state = offsetof(iw3_items_view_block, desc_section)},
     {.kind = UI_ROW, .children = 4, .gap = 6, .align = UI_ALIGN_CENTRE},
     {.kind = UI_LABEL,
      .id = ID_DESC_TITLE,
      .style = UI_TEXT_HEADING,
      .text = DD_STR("Description"),
      .state = offsetof(iw3_items_view_block, desc_title)},
     {.kind = UI_LABEL,
      .id = ID_DESC_URLS,
      .grow = 1,
      .style = UI_TEXT_SMALL,
      .state = offsetof(iw3_items_view_block, desc_urls),
      .buffer = offsetof(iw3_items_view_block, desc_urls_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->desc_urls_buf)},
     {.kind = UI_BUTTON,
      .id = ID_DESC_COPY,
      .style = UI_BUTTON_ICON,
      .icon = IW3_ICON_COPY,
      .state = offsetof(iw3_items_view_block, desc_copy)},
     {.kind = UI_BUTTON,
      .id = ID_DESC_EDIT,
      .style = UI_BUTTON_ICON,
      .icon = IW3_ICON_EDIT,
      .state = offsetof(iw3_items_view_block, desc_edit)},
     {.kind = UI_LABEL,
      .id = ID_DESC_BODY,
      .flags = UI_WRAP | UI_SELECTABLE | UI_FOCUSABLE,
      .state = offsetof(iw3_items_view_block, desc_body),
      .buffer = offsetof(iw3_items_view_block, desc_body_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->desc_body_buf)},

     {.kind = UI_COLUMN,
      .children = 2,
      .id = ID_VERBOSE_SECTION,
      .gap = IW3_GAP_CONTROL,
      .flags = UI_HIDDEN | UI_SCROLL_DETAIL,
      .state = offsetof(iw3_items_view_block, verbose_section)},
     {.kind = UI_COLUMN,
      .children = 2,
      .id = ID_VERBOSE_PANEL,
      .gap = IW3_GAP_CONTROL,
      .pad = 8,
      .flags = UI_HIDDEN | UI_PANEL,
      .state = offsetof(iw3_items_view_block, verbose_panel)},
     {.kind = UI_ROW, .children = 2, .gap = 6, .align = UI_ALIGN_CENTRE},
     {.kind = UI_LABEL,
      .style = UI_TEXT_HEADING,
      .text = DD_STR("Metadata"),
      .grow = 1,
      .state = offsetof(iw3_items_view_block, verbose_title)},
     {.kind = UI_BUTTON,
      .id = ID_VERBOSE_COPY,
      .text = DD_STR("Copy to clipboard"),
      .style = UI_BUTTON_ICON,
      .icon = IW3_ICON_COPY,
      .flags = UI_TOOLTIP | UI_BUTTON_ICON_ONLY,
      .state = offsetof(iw3_items_view_block, verbose_copy)},
     {.kind = UI_LIST,
      .id = ID_VERBOSE_TREE,
      .style = UI_LIST_TREE,
      .flags = UI_SCROLL_CONTENT | UI_WRAP,
      .state = offsetof(iw3_items_view_block, verbose_tree)},
     {.kind = UI_ROW, .children = 1, .align = UI_JUSTIFY_CENTRE},
     {.kind = UI_BUTTON,
      .id = ID_VERBOSE_TOGGLE,
      .style = UI_BUTTON_LINK,
      .icon = IW3_ICON_INFO,
      .command = IW3_CMD_VERBOSE_METADATA,
      .state = offsetof(iw3_items_view_block, verbose_toggle),
      .buffer = offsetof(iw3_items_view_block, verbose_toggle_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->verbose_toggle_buf)},

     /* Right pane: grouped tiles/details, empty message and footer */
     {.kind = UI_COLUMN,
      .children = 3,
      .id = ID_ITEMS_PANE,
      .pad = 4,
      .gap = 4,
      .state = offsetof(iw3_items_view_block, items_pane)},

     {.kind = UI_TILES,
      .id = ID_ITEMS_TILES,
      .grow = 1,
      .gap = 3,
      .style = UI_TILES_JUSTIFIED | UI_TILES_MINIMAP_TOOLTIP,
      .flags = UI_DROP | UI_DRAG | UI_TOOLTIP | UI_TILE_CAPTIONS | UI_POINTER | UI_READ_ONLY,
      .state = offsetof(iw3_items_view_block, tiles),
      .buffer = offsetof(iw3_items_view_block, rename_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->rename_buf),
      .extra = offsetof(iw3_items_view_block, rename_undo),
      .extra_capacity = sizeof(((iw3_items_view_block*)0)->rename_undo)},

     {.kind = UI_LABEL,
      .id = ID_ITEMS_EMPTY_LABEL,
      .align = UI_ALIGN_CENTRE | UI_JUSTIFY_CENTRE,
      .flags = UI_HIDDEN | UI_WRAP,
      .state = offsetof(iw3_items_view_block, items_empty_label),
      .buffer = offsetof(iw3_items_view_block, items_empty_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->items_empty_buf)},

     {.kind = UI_COLUMN,
      .children = 3,
      .id = ID_FOOTER_COL,
      .pad_x = 8,
      .pad_y = 6,
      .gap = IW3_GAP_CONTROL,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, footer_col)},
     {.kind = UI_SEPARATOR, .id = ID_FOOTER_SEP, .state = offsetof(iw3_items_view_block, footer_sep)},
     {.kind = UI_LABEL,
      .id = ID_FOOTER_STATUS,
      .style = UI_TEXT_SMALL,
      .flags = UI_WRAP,
      .state = offsetof(iw3_items_view_block, footer_status),
      .buffer = offsetof(iw3_items_view_block, footer_status_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->footer_status_buf)},
     {.kind = UI_REPEAT,
      .children = 1,
      .id = ID_FOOTER_ACTIONS,
      .style = UI_REPEAT_ROW,
      .gap = 6,
      .flags = UI_WRAP,
      .extra = offsetof(iw3_items_view_block, footer_action_items),
      .extra_capacity = (uint32_t)sizeof(((iw3_items_view_block*)0)->footer_action_items),
      .stride = sizeof(iw3_footer_action_item),
      .state = offsetof(iw3_items_view_block, footer_actions)},
     {.kind = UI_BUTTON,
      .id = ID_FOOTER_ACTION_BTN,
      .style = UI_BUTTON_FLAT,
      .state = (uint32_t)offsetof(iw3_items_view_block, footer_action_items[0].btn),
      .buffer = (uint32_t)offsetof(iw3_items_view_block, footer_action_items[0].text),
      .capacity = (uint32_t)sizeof(((iw3_items_view_block*)0)->footer_action_items[0].text)},

     /* Child 1: Full-client photo or video. The overlay also serves the normal pane's audio monitor. */
     {.kind = UI_SWITCH,
      .children = 2,
      .id = ID_FULLSCREEN_MEDIA,
      .state = offsetof(iw3_items_view_block, fullscreen_media)},
     {.kind = UI_VIEWER,
      .id = ID_ZOOM_VIEWER,
      .style = UI_VIEWER_CLICK_ZOOM | UI_VIEWER_WHEEL_PASS,
      .flags = UI_FOCUSABLE,
      .state = offsetof(iw3_items_view_block, zoom_viewer)},
     {.kind = UI_PICTURE,
      .id = ID_FULLSCREEN_VIDEO,
      .style = UI_PICTURE_VIDEO,
      .flags = UI_FOCUSABLE,
      .state = offsetof(iw3_items_view_block, fullscreen_video)},

     {.kind = UI_ROW, .children = 3, .dock = UI_OVER, .pad = 12, .gap = 12},
     {.kind = UI_DOCK, .children = 1, .grow = 3, .align = UI_ALIGN_STRETCH},
     {.kind = UI_DOCK, .children = 2, .dock = UI_BOTTOM},
     {.kind = UI_CANVAS,
      .id = ID_FULLSCREEN_LEFT_GROUND,
      .dock = UI_OVER,
      .flags = UI_DECORATIVE | UI_HIDDEN,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_left_ground)},
     {.kind = UI_COLUMN, .children = 1, .dock = UI_FILL, .pad = 16},
     {.kind = UI_LABEL,
      .id = ID_FULLSCREEN_DESC,
      .style = UI_TEXT_BODY,
      .max_height = 180,
      .flags = UI_HIDDEN | UI_WRAP,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_desc),
      .buffer = offsetof(iw3_items_view_block, desc_body_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->desc_body_buf)},

     {.kind = UI_DOCK, .children = 1, .grow = 4, .align = UI_ALIGN_STRETCH},
     {.kind = UI_DOCK, .children = 2, .dock = UI_BOTTOM},
     {.kind = UI_CANVAS,
      .id = ID_FULLSCREEN_CENTRE_GROUND,
      .dock = UI_OVER,
      .flags = UI_DECORATIVE | UI_HIDDEN,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_centre_ground)},
     {.kind = UI_COLUMN, .children = 3, .pad = 12, .gap = IW3_GAP_COMPACT},
     {.kind = UI_ROW, .children = 5, .gap = 4},
     {.kind = UI_BUTTON,
      .id = ID_FULLSCREEN_PLAY,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .icon = IW3_ICON_PLAY,
      .flags = UI_HIDDEN,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_play)},
     {.kind = UI_LABEL,
      .id = ID_FULLSCREEN_TIME,
      .style = UI_TEXT_SMALL,
      .flags = UI_HIDDEN,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_time),
      .buffer = offsetof(iw3_items_view_block, video_elapsed_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->video_elapsed_buf)},
     {.kind = UI_SLIDER,
      .id = ID_FULLSCREEN_SCRUBBER,
      .style = UI_SLIDER_TIMELINE,
      .grow = 1,
      .max = 1000.0,
      .step = 1.0,
      .flags = UI_HIDDEN | UI_TOOLTIP,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_scrubber)},
     {.kind = UI_LABEL,
      .id = ID_FULLSCREEN_TOTAL,
      .style = UI_TEXT_SMALL,
      .flags = UI_HIDDEN,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_total),
      .buffer = offsetof(iw3_items_view_block, video_total_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->video_total_buf)},
     {.kind = UI_BUTTON,
      .id = ID_FULLSCREEN_OPTIONS,
      .width = 28,
      .text = DD_STR("Playback options"),
      .style = UI_BUTTON_MENU,
      .icon = IW3_ICON_MEDIA_OPTIONS,
      .group = IW3_MENU_PLAYBACK,
      .flags = UI_HIDDEN | UI_TOOLTIP | UI_BUTTON_ICON_ONLY,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_options)},

     {.kind = UI_ROW, .children = 3, .gap = 4, .flags = UI_WRAP},
     {.kind = UI_LABEL,
      .id = ID_FULLSCREEN_TITLE,
      .min_width = 64,
      .style = UI_TEXT_HEADING,
      .flags = UI_HIDDEN,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_title),
      .buffer = offsetof(iw3_items_view_block, selection_form_title_buf),
      .capacity = sizeof(((iw3_items_view_block*)0)->selection_form_title_buf)},
     {.kind = UI_ROW, .children = 4, .gap = 2, .align = UI_ALIGN_CENTRE},
     {.kind = UI_BUTTON,
      .id = ID_FULLSCREEN_INFO,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_FULLSCREEN_PROPERTIES,
      .flags = UI_HIDDEN | UI_TOOLTIP,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .icon = IW3_ICON_INFO,
      .state = offsetof(iw3_items_view_block, fullscreen_info)},
     {.kind = UI_BUTTON,
      .id = ID_FULLSCREEN_ZOOM,
      .width = 28,
      .text = DD_STR("Zoom presets"),
      .style = UI_BUTTON_MENU,
      .icon = IW3_ICON_ZOOM_IN,
      .group = IW3_MENU_ZOOM,
      .flags = UI_HIDDEN | UI_TOOLTIP | UI_BUTTON_ICON_ONLY,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_zoom)},
     {.kind = UI_BUTTON,
      .id = ID_FULLSCREEN_SLIDESHOW,
      .width = 28,
      .text = DD_STR("Slideshow"),
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_SLIDESHOW,
      .flags = UI_HIDDEN | UI_TOOLTIP,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_slideshow)},
     {.kind = UI_BUTTON,
      .id = ID_FULLSCREEN_EXIT,
      .width = 28,
      .text = DD_STR("Exit full screen"),
      .style = UI_BUTTON_ICON,
      .icon = IW3_ICON_FULLSCREEN_EXIT,
      .command = IW3_CMD_FULLSCREEN,
      .flags = UI_HIDDEN | UI_TOOLTIP,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_exit)},
     {.kind = UI_ROW, .children = 2, .gap = 2, .align = UI_ALIGN_CENTRE},
     {.kind = UI_BUTTON,
      .id = ID_FULLSCREEN_ROTATE_LEFT,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_ROTATE_LEFT,
      .icon = IW3_ICON_ROTATE_ANTICLOCKWISE,
      .flags = UI_HIDDEN | UI_TOOLTIP,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_rotate_left)},
     {.kind = UI_BUTTON,
      .id = ID_FULLSCREEN_ROTATE_RIGHT,
      .width = 28,
      .style = UI_BUTTON_ICON,
      .command = IW3_CMD_ROTATE_RIGHT,
      .icon = IW3_ICON_ROTATE_CLOCKWISE,
      .flags = UI_HIDDEN | UI_TOOLTIP,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_rotate_right)},
     {.kind = UI_PROPERTIES,
      .id = ID_FULLSCREEN_PROPS,
      .style = UI_PROPERTIES_INLINE,
      .max_height = 154,
      .flags = UI_HIDDEN,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_props)},
     {.kind = UI_DOCK, .children = 1, .grow = 3, .align = UI_ALIGN_STRETCH},
     {.kind = UI_SPLIT,
      .id = ID_FULLSCREEN_SPLIT,
      .children = 2,
      .dock = UI_BOTTOM,
      .height = 270,
      .style = UI_SPLIT_COLUMN,
      .min = 64,
      .flags = UI_HIDDEN,
      .state = offsetof(iw3_items_view_block, fullscreen_split)},
     {.kind = UI_SPACER, .height = 204},
     {.kind = UI_DOCK, .children = 1},
     {.kind = UI_TILES,
      .id = ID_FULLSCREEN_STRIP,
      .style = UI_TILES_STRIP,
      .gap = 3,
      .flags = UI_HIDDEN | UI_READ_ONLY,
      .motion = UI_MOTION_FADE,
      .duration = IW3_FULLSCREEN_FADE_MS,
      .state = offsetof(iw3_items_view_block, fullscreen_strip)}};

/* The view's rows are its own from the start: its controls take updates before any window shows it. Its pictures
   start fitted and centred, as iw3_zoom_view_state_init leaves them. */
static iw3_view_items_state state = {
	.block = {.view = {.def = items_def,
                       .count = (uint32_t)(sizeof items_def / sizeof items_def[0]),
                       .size = (uint32_t)sizeof(iw3_items_view_block),
                       .name = DD_STR("items")}},
	.thumbnail_size = 128,
	.sort_ascending = true,
	.properties_expanded = true,
	.comparison_properties_expanded = true,
	.playback = {.volume = 100, .resume = true, .repeat = IW3_REPEAT_NONE},
	.primary_view = {.zoom = {.mode = IW3_ZOOM_SCALE_FIT,
                              .scale = 1.0,
                              .center = {.x = 0.5f, .y = 0.5f},
                              .last_explicit_center = {.x = 0.5f, .y = 0.5f},
                              .restore_mode = IW3_ZOOM_SCALE_EXPLICIT}},
	.comparison_view = {.zoom = {.mode = IW3_ZOOM_SCALE_FIT,
                                 .scale = 1.0,
                                 .center = {.x = 0.5f, .y = 0.5f},
                                 .last_explicit_center = {.x = 0.5f, .y = 0.5f},
                                 .restore_mode = IW3_ZOOM_SCALE_EXPLICIT}},
};

static void unbind_fullscreen_strip(void);
static void cancel_fullscreen_capture(void);
static void selection_changed(iw3_view_state* s);
static void fullscreen_visibility(void);

enum
{
	IW3_GALLERY_TITLE_FIELD = 2,
	IW3_GALLERY_ASPECT_FIELD = 3,
	IW3_GALLERY_NAME_FIELD = 6,
	IW3_GALLERY_SIZE_FIELD = 7,
	IW3_GALLERY_DURATION_FIELD = 8,
	IW3_GALLERY_DIMENSIONS_FIELD = 9,
	IW3_GALLERY_MODIFIED_FIELD = 10,
	IW3_GALLERY_TYPE_FIELD = 11,
	IW3_GALLERY_DETAIL = 2
};

static const struct
{
	uint32_t field;
	iw3_sort_field sort;
	uint16_t weight;
} detail_fields[IW3_DETAIL_COL_COUNT] = {
	[IW3_DETAIL_COL_NAME] = {IW3_GALLERY_NAME_FIELD, IW3_SORT_NAME, 28},
	[IW3_DETAIL_COL_MODIFIED] = {IW3_GALLERY_MODIFIED_FIELD, IW3_SORT_MODIFIED, 20},
	[IW3_DETAIL_COL_TYPE] = {IW3_GALLERY_TYPE_FIELD, IW3_SORT_TYPE, 14},
	[IW3_DETAIL_COL_SIZE] = {IW3_GALLERY_SIZE_FIELD, IW3_SORT_SIZE, 12},
	[IW3_DETAIL_COL_DIMENSIONS] = {IW3_GALLERY_DIMENSIONS_FIELD, IW3_SORT_DIMENSIONS, 14},
	[IW3_DETAIL_COL_DURATION] = {IW3_GALLERY_DURATION_FIELD, IW3_SORT_DURATION, 12},
};

static struct
{
	ui_tiles_details header;
	ui_tiles_detail_column columns[IW3_DETAIL_COL_COUNT];
} detail_headers[IW3_ITEM_OTHER + 1];

static const ui_def gallery_tile_rows[] = {{.kind = UI_COLUMN, .children = 1, .pad = 1, .align = UI_ALIGN_STRETCH},
                                           {.kind = UI_PICTURE, .grow = 1, .field = IW3_GALLERY_ASPECT_FIELD}};

#define IW3_DETAIL_NAME                                                                                                \
	{.kind = UI_PICTURE,                                                                                               \
	 .style = UI_PICTURE_ICON_FALLBACK,                                                                                \
	 .field = IW3_GALLERY_ASPECT_FIELD,                                                                                \
	 .width = 24,                                                                                                      \
	 .height = 22},                                                                                                    \
		{.kind = UI_LABEL, .field = IW3_GALLERY_NAME_FIELD, .grow = 1}
#define IW3_DETAIL_LABEL(id) {.kind = UI_LABEL, .field = (id), .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_END}

static const ui_def gallery_folder_rows[] =
	{{.kind = UI_ROW, .children = 4, .pad_x = 4, .gap = 8, .align = UI_ALIGN_CENTRE},
     IW3_DETAIL_NAME,
     IW3_DETAIL_LABEL(IW3_GALLERY_MODIFIED_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_TYPE_FIELD)};
static const ui_def gallery_image_rows[] =
	{{.kind = UI_ROW, .children = 6, .pad_x = 4, .gap = 8, .align = UI_ALIGN_CENTRE},
     IW3_DETAIL_NAME,
     IW3_DETAIL_LABEL(IW3_GALLERY_DIMENSIONS_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_SIZE_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_MODIFIED_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_TYPE_FIELD)};
static const ui_def gallery_video_rows[] =
	{{.kind = UI_ROW, .children = 7, .pad_x = 4, .gap = 8, .align = UI_ALIGN_CENTRE},
     IW3_DETAIL_NAME,
     IW3_DETAIL_LABEL(IW3_GALLERY_DURATION_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_DIMENSIONS_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_SIZE_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_MODIFIED_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_TYPE_FIELD)};
static const ui_def gallery_audio_rows[] =
	{{.kind = UI_ROW, .children = 6, .pad_x = 4, .gap = 8, .align = UI_ALIGN_CENTRE},
     IW3_DETAIL_NAME,
     IW3_DETAIL_LABEL(IW3_GALLERY_DURATION_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_SIZE_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_MODIFIED_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_TYPE_FIELD)};
static const ui_def gallery_other_rows[] =
	{{.kind = UI_ROW, .children = 5, .pad_x = 4, .gap = 8, .align = UI_ALIGN_CENTRE},
     IW3_DETAIL_NAME,
     IW3_DETAIL_LABEL(IW3_GALLERY_SIZE_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_MODIFIED_FIELD),
     IW3_DETAIL_LABEL(IW3_GALLERY_TYPE_FIELD)};

#define IW3_DETAIL_TEMPLATE(rows) {(rows), (uint32_t)(sizeof(rows) / sizeof((rows)[0])), 0, 28}
static const ui_template gallery_templates[] = {
	{gallery_tile_rows, 2, 100, 100},
	[IW3_GALLERY_DETAIL + IW3_ITEM_FOLDER - 1] = IW3_DETAIL_TEMPLATE(gallery_folder_rows),
	[IW3_GALLERY_DETAIL + IW3_ITEM_IMAGE - 1] = IW3_DETAIL_TEMPLATE(gallery_image_rows),
	[IW3_GALLERY_DETAIL + IW3_ITEM_VIDEO - 1] = IW3_DETAIL_TEMPLATE(gallery_video_rows),
	[IW3_GALLERY_DETAIL + IW3_ITEM_AUDIO - 1] = IW3_DETAIL_TEMPLATE(gallery_audio_rows),
	[IW3_GALLERY_DETAIL + IW3_ITEM_DOCUMENT - 1] = IW3_DETAIL_TEMPLATE(gallery_other_rows),
	[IW3_GALLERY_DETAIL + IW3_ITEM_OTHER - 1] = IW3_DETAIL_TEMPLATE(gallery_other_rows),
};
#undef IW3_DETAIL_TEMPLATE
#undef IW3_DETAIL_LABEL
#undef IW3_DETAIL_NAME

static const ui_field items_fields[] =
	{{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_item, key)},
     [IW3_GALLERY_TITLE_FIELD -
      1] = {.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_item, title), .flags = UI_FIELD_EDIT},
     [IW3_GALLERY_ASPECT_FIELD -
      1] = {.use = UI_USE_ASPECT, .type = UI_TYPE_WH32, .at = offsetof(iw3_item, layout_width)},
     {.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = offsetof(iw3_item, ui_state)},
     {.use = UI_USE_RATING, .type = UI_TYPE_I32, .at = offsetof(iw3_item, rating)},
     {.use = UI_USE_COLUMN,
      .type = UI_TYPE_STRING,
      .at = offsetof(iw3_item, name),
      .text = DD_STR("Name"),
      .flags = UI_FIELD_SORT},
     {.use = UI_USE_COLUMN,
      .type = UI_TYPE_BYTES,
      .at = offsetof(iw3_item, size),
      .text = DD_STR("Size"),
      .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
     {.use = UI_USE_COLUMN,
      .type = UI_TYPE_DURATION,
      .at = offsetof(iw3_item, duration_ms),
      .text = DD_STR("Duration"),
      .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
     {.use = UI_USE_COLUMN,
      .type = UI_TYPE_WH32,
      .at = offsetof(iw3_item, width),
      .text = DD_STR("Dimensions"),
      .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
     {.use = UI_USE_COLUMN,
      .type = UI_TYPE_QUERY,
      .at = 0,
      .text = DD_STR("Date modified"),
      .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
     {.use = UI_USE_COLUMN, .type = UI_TYPE_QUERY, .at = 1, .text = DD_STR("Type"), .flags = UI_FIELD_SORT},
     {.use = UI_USE_COLOR, .type = UI_TYPE_COLOR, .at = offsetof(iw3_item, gallery_color)}};

/* ---- Helpers ------------------------------------------------------------------------------------------------- */

static bool item_has_thumbnail(iw3_item_kind kind)
{
	return kind == IW3_ITEM_IMAGE || kind == IW3_ITEM_VIDEO;
}

iw3_canvas_image_view* iw3_items_active_view(iw3_view_items_state* st)
{
	return st->active_comparison ? &st->comparison_view : &st->primary_view;
}

const iw3_image* iw3_items_displayed_image(const iw3_view_items_state* st)
{
	const bool needs_full = st->temporary_zoom || !iw3_zoom_view_state_is_fit(&st->primary_view.zoom);
	if (needs_full && st->full_image != NULL)
	{
		return st->full_image;
	}
	const double scale = zoom_effective_scale_rect(&st->primary_view.zoom, st->primary_view.bounds);
	const int32_t needed_w = iw3_max_i32(1, (int32_t)llround((double)st->primary_view.source_width * scale));
	const int32_t needed_h = iw3_max_i32(1, (int32_t)llround((double)st->primary_view.source_height * scale));
	const iw3_image* candidates[4] = {st->quarter_image, st->half_image, st->initial_image, st->full_image};
	for (size_t i = 0; i < 4; ++i)
	{
		const iw3_image* c = candidates[i];
		if (c != NULL && c->pixels.width >= needed_w && c->pixels.height >= needed_h)
		{
			return c;
		}
	}
	const iw3_image* largest = NULL;
	const iw3_image* order[4] = {st->initial_image, st->quarter_image, st->half_image, st->full_image};
	for (size_t i = 0; i < 4; ++i)
	{
		const iw3_image* c = order[i];
		if (c != NULL && (largest == NULL || (size_t)c->pixels.width * (size_t)c->pixels.height >
		                                         (size_t)largest->pixels.width * (size_t)largest->pixels.height))
		{
			largest = c;
		}
	}
	return largest;
}

static void key_white_background(iw3_image* img)
{
	if (img == NULL || img->pixels.pixels == NULL || img->pixels.width <= 0 || img->pixels.height <= 0 ||
	    img->pixels.format != DD_PIXEL_BGRA8)
	{
		return;
	}
	const int32_t w = img->pixels.width;
	const int32_t h = img->pixels.height;
	const size_t total = (size_t)w * (size_t)h;
	if (total > 65536u)
	{
		return;
	}
	uint8_t* const visited = dd_alloc(iw3_alloc(), total);
	int32_t* const queue = dd_alloc(iw3_alloc(), total * sizeof *queue);
	if (visited == NULL || queue == NULL)
	{
		if (visited != NULL) dd_free(iw3_alloc(), visited, total);
		if (queue != NULL) dd_free(iw3_alloc(), queue, total * sizeof *queue);
		return;
	}
	memset(visited, 0, total);
	size_t head = 0;
	size_t tail = 0;
	const int32_t seeds[4][2] = {{0, 0}, {w - 1, 0}, {0, h - 1}, {w - 1, h - 1}};
	for (size_t s = 0; s < 4; ++s)
	{
		const int32_t sx = seeds[s][0];
		const int32_t sy = seeds[s][1];
		const size_t idx = (size_t)sy * (size_t)w + (size_t)sx;
		uint8_t* const px = img->pixels.pixels + (size_t)sy * (size_t)img->pixels.stride + (size_t)sx * 4u;
		if (!visited[idx] && px[0] >= 246u && px[1] >= 246u && px[2] >= 246u)
		{
			visited[idx] = 1;
			queue[tail++] = (int32_t)idx;
		}
	}
	while (head < tail)
	{
		const int32_t cur = queue[head++];
		const int32_t cx = cur % w;
		const int32_t cy = cur / w;
		uint8_t* const px = img->pixels.pixels + (size_t)cy * (size_t)img->pixels.stride + (size_t)cx * 4u;
		px[0] = 0;
		px[1] = 0;
		px[2] = 0;
		px[3] = 0;
		const int32_t dirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
		for (size_t d = 0; d < 4; ++d)
		{
			const int32_t nx = cx + dirs[d][0];
			const int32_t ny = cy + dirs[d][1];
			if (nx < 0 || nx >= w || ny < 0 || ny >= h)
			{
				continue;
			}
			const size_t nidx = (size_t)ny * (size_t)w + (size_t)nx;
			if (visited[nidx])
			{
				continue;
			}
			uint8_t* const npx = img->pixels.pixels + (size_t)ny * (size_t)img->pixels.stride + (size_t)nx * 4u;
			if (npx[0] >= 246u && npx[1] >= 246u && npx[2] >= 246u)
			{
				visited[nidx] = 1;
				queue[tail++] = (int32_t)nidx;
			}
		}
	}
	dd_free(iw3_alloc(), queue, total * sizeof *queue);
	dd_free(iw3_alloc(), visited, total);
}

static void ensure_type_icons(void)
{
	if (state.type_icons_loaded)
	{
		return;
	}
	static const char* const s_res_names[IW3_TYPE_ICON_COUNT] = {"folder.bmp", "photo.bmp", "document.bmp",
	                                                             "video.bmp",  "audio.bmp", "other.bmp"};
	for (size_t i = 0; i < IW3_TYPE_ICON_COUNT; ++i)
	{
		bool has_alpha = false;
		iw3_image* const icon = iw3_embedded_bitmap(iw3_cs(s_res_names[i]), &has_alpha);
		key_white_background(icon);
		state.type_icons[i] = icon;
		state.type_icon_alpha[i] = true;
	}
	state.type_icons_loaded = true;
}

static void release_type_icons(void)
{
	for (size_t i = 0; i < IW3_TYPE_ICON_COUNT; ++i)
	{
		iw3_image_release(state.type_icons[i]);
		state.type_icons[i] = NULL;
	}
	state.type_icons_loaded = false;
}

/* ---- Media presentation classification ----------------------------------------------------------------------- */

iw3_media_presentation iw3_classify_media_presentation(const iw3_view_state* s, const iw3_display_state* display,
                                                       bool fullscreen)
{
	iw3_media_presentation out;
	memset(&out, 0, sizeof out);
	if (display == NULL)
	{
		return out;
	}

	if (iw3_display_state_is_comparison(display))
	{
		out.kind = IW3_MEDIA_PRES_COMPARISON;
		out.picture = !comparing_kind(s, IW3_ITEM_AUDIO);
		return out;
	}
	if (iw3_display_state_is_multi(display))
	{
		out.kind = IW3_MEDIA_PRES_COLLAGE;
		return out;
	}
	if (iw3_display_state_is_one(display))
	{
		const iw3_item* item = s != NULL ? iw3_listing_find(&s->listing, display->item1_key) : NULL;
		if (item == NULL && s != NULL && s->selected.items.count > 0)
		{
			item = iw3_item_set_at(&s->selected, 0);
		}
		if (item != NULL)
		{
			switch (item->kind)
			{
			case IW3_ITEM_IMAGE:
				out.kind = IW3_MEDIA_PRES_PHOTO;
				out.picture = true;
				break;
			case IW3_ITEM_AUDIO: out.kind = IW3_MEDIA_PRES_AUDIO; break;
			case IW3_ITEM_VIDEO:
				out.kind = IW3_MEDIA_PRES_VIDEO;
				out.picture = true;
				break;
			case IW3_ITEM_FOLDER:
			case IW3_ITEM_DOCUMENT:
			case IW3_ITEM_OTHER:
				out.kind = IW3_MEDIA_PRES_DOCUMENT;
				out.scrolls = true;
				break;
			}
		}
	}

	(void)fullscreen;
	return out;
}

bool iw3_items_comparison_active(const iw3_view_state* s)
{
	return current_display_form(s) == IW3_DISPLAY_FORM_COMPARISON;
}

bool iw3_items_comparing_videos(const iw3_view_state* s)
{
	return comparing_kind(s, IW3_ITEM_VIDEO);
}

bool iw3_items_collage_active(const iw3_view_state* s)
{
	if (s == NULL || s->selected.items.count < 3)
	{
		return false;
	}
	for (size_t i = 0; i < s->selected.items.count; ++i)
	{
		if (iw3_item_set_at(&s->selected, i)->kind == IW3_ITEM_FOLDER)
		{
			return false;
		}
	}
	return true;
}

static bool photo_selection(const iw3_view_state* s)
{
	return s != NULL && ((s->selected.items.count == 1 && iw3_item_set_at(&s->selected, 0)->kind == IW3_ITEM_IMAGE) ||
	                     comparing_kind(s, IW3_ITEM_IMAGE));
}

bool iw3_items_immersive_zoom(const iw3_view_items_state* st)
{
	return photo_selection(st->view_state) &&
	       (st->temporary_zoom || !iw3_zoom_view_state_is_fit(&st->primary_view.zoom));
}

/* ---- Thumbnail texture cache --------------------------------------------------------------------------------- */

static void thumb_cache_evict_entry(iw3_thumb_cache_entry* e)
{
	if (!e->occupied)
	{
		return;
	}
	if (e->tex.generation != 0)
	{
		free_texture_helper(e->tex);
	}
	if (state.thumb_cache_bytes >= e->bytes)
	{
		state.thumb_cache_bytes -= e->bytes;
	}
	else
	{
		state.thumb_cache_bytes = 0;
	}
	memset(e, 0, sizeof *e);
}

static bool thumb_cache_key_visible(uint64_t key)
{
	const iw3_item* item = state.view_state != NULL ? iw3_listing_find(&state.view_state->listing, key) : NULL;
	return item != NULL && (item->flags & IW3_ITEM_VISIBLE) != 0;
}

static bool thumb_cache_evict_lru(void)
{
	iw3_thumb_cache_entry* victim = NULL;
	uint64_t oldest = UINT64_MAX;
	for (size_t i = 0; i < state.thumb_cache.count; ++i)
	{
		iw3_thumb_cache_entry* entry = iw3_array_at(&state.thumb_cache, i);
		if (entry->occupied && entry->last_used < oldest && !thumb_cache_key_visible(entry->key))
		{
			oldest = entry->last_used;
			victim = entry;
		}
	}
	if (victim != NULL)
	{
		thumb_cache_evict_entry(victim);
	}
	return victim != NULL;
}

static size_t thumb_cache_trim(size_t extra_bytes, size_t extra_slots)
{
	size_t occupied = 0;
	for (size_t i = 0; i < state.thumb_cache.count; ++i)
	{
		const iw3_thumb_cache_entry* entry = iw3_array_at(&state.thumb_cache, i);
		occupied += entry->occupied ? 1u : 0u;
	}
	while (state.thumb_cache_bytes + extra_bytes > IW3_THUMB_CACHE_BUDGET ||
	       occupied + extra_slots > IW3_THUMB_CACHE_SLOTS)
	{
		if (!thumb_cache_evict_lru())
		{
			break;
		}
		--occupied;
	}
	return occupied;
}

static void thumb_cache_mark_range(ui_range range, bool visible)
{
	iw3_view_state* const s = state.view_state;
	if (s == NULL || range.first >= s->listing.order.count)
	{
		return;
	}
	const size_t count = iw3_min_size(range.count, s->listing.order.count - range.first);
	for (size_t i = 0; i < count; ++i)
	{
		iw3_item* item = iw3_listing_at_order(&s->listing, range.first + i);
		if (item != NULL)
		{
			if (visible)
			{
				item->flags |= IW3_ITEM_VISIBLE;
			}
			else
			{
				item->flags &= ~(uint32_t)IW3_ITEM_VISIBLE;
			}
		}
	}
}

static void thumb_cache_set_ranges(ui_range gallery, ui_range strip)
{
	thumb_cache_mark_range(state.thumb_gallery_range, false);
	thumb_cache_mark_range(state.thumb_strip_range, false);
	state.thumb_gallery_range = gallery;
	state.thumb_strip_range = strip;
	if (state.block.root_switch.shown == 0 && (state.block.items_pane.control.flags & UI_HIDDEN) == 0)
	{
		thumb_cache_mark_range(gallery, true);
	}
	if (state.fullscreen_strip_bound && (state.block.fullscreen_strip.control.flags & UI_HIDDEN) == 0)
	{
		thumb_cache_mark_range(strip, true);
	}
	(void)thumb_cache_trim(0, 0);
}

const iw3_thumb_cache_entry* iw3_items_thumb_lookup(uint64_t key, int64_t timestamp)
{
	for (size_t i = 0; i < state.thumb_cache.count; ++i)
	{
		iw3_thumb_cache_entry* e = iw3_array_at(&state.thumb_cache, i);
		if (e->occupied && e->key == key && e->timestamp == timestamp && e->tex.generation != 0)
		{
			e->last_used = ++state.thumb_use_clock;
			return e;
		}
	}
	return NULL;
}

static bool thumb_cache_store(uint64_t key, int64_t timestamp, draw_texture_ref tex, ld_size sz, size_t bytes)
{
	if (state.thumb_cache.stride == 0)
	{
		iw3_array_init(&state.thumb_cache, sizeof(iw3_thumb_cache_entry));
	}
	for (size_t i = 0; i < state.thumb_cache.count; ++i)
	{
		iw3_thumb_cache_entry* entry = iw3_array_at(&state.thumb_cache, i);
		if (entry->occupied && entry->key == key)
		{
			thumb_cache_evict_entry(entry);
			break;
		}
	}
	const size_t occupied = thumb_cache_trim(bytes, 1);
	if (!thumb_cache_key_visible(key) &&
	    (state.thumb_cache_bytes + bytes > IW3_THUMB_CACHE_BUDGET || occupied >= IW3_THUMB_CACHE_SLOTS))
	{
		free_texture_helper(tex);
		return false;
	}
	iw3_thumb_cache_entry* e = NULL;
	for (size_t i = 0; i < state.thumb_cache.count; ++i)
	{
		iw3_thumb_cache_entry* entry = iw3_array_at(&state.thumb_cache, i);
		if (!entry->occupied)
		{
			e = entry;
			break;
		}
	}
	if (e == NULL)
	{
		e = iw3_array_push(&state.thumb_cache);
	}
	if (e == NULL)
	{
		iw3_log(iw3_cs("thumbnail cache"), dd_status_name(DD_NO_MEMORY));
		free_texture_helper(tex);
		return false;
	}
	e->key = key;
	e->timestamp = timestamp;
	e->tex = tex;
	e->size = sz;
	e->bytes = bytes;
	e->last_used = ++state.thumb_use_clock;
	e->occupied = true;
	state.thumb_cache_bytes += bytes;
	return true;
}

void iw3_view_items_drop_textures(void)
{
	clear_video_previews(false);
	for (size_t i = 0; i < state.thumb_cache.count; ++i)
	{
		thumb_cache_evict_entry(iw3_array_at(&state.thumb_cache, i));
	}
	iw3_array_free(&state.thumb_cache);
	if (state.primary_tex.generation != 0)
	{
		free_texture_helper(state.primary_tex);
		state.primary_tex = (draw_texture_ref){0};
	}
	iw3_image_release(state.primary_tex_image);
	state.primary_tex_image = NULL;
	if (state.comparison_tex.generation != 0)
	{
		free_texture_helper(state.comparison_tex);
		state.comparison_tex = (draw_texture_ref){0};
	}
	iw3_image_release(state.comparison_tex_image);
	state.comparison_tex_image = NULL;
	free_texture_helper(state.presented_tex);
	state.presented_tex = (draw_texture_ref){0};
	iw3_image_release(state.presented_tex_image);
	state.presented_tex_image = NULL;
	for (size_t i = 0; i < IW3_MAX_COLLAGE_CELLS; ++i)
	{
		if (state.collage_tex[i].generation != 0)
		{
			free_texture_helper(state.collage_tex[i]);
			state.collage_tex[i] = (draw_texture_ref){0};
		}
	}
}

void iw3_view_items_free_graphics_resources(void)
{
	clear_video_previews(true);
	state.fullscreen_overlay = false;
	state.fullscreen_transport = false;
	state.fullscreen_overlay_visible = false;
	state.fullscreen_properties_bound = false;
	unbind_fullscreen_strip();
	ui_unbind(&state.block.view, ID_ITEMS_TILES);
	thumb_cache_set_ranges((ui_range){0}, (ui_range){0});
	ui_unbind(&state.block.view, ID_SELECTION_PROPS);
	ui_unbind(&state.block.view, ID_FULLSCREEN_PROPS);
	ui_unbind(&state.block.view, ID_COMPARISON_TABLE);
	iw3_array_free(&state.sections);
	iw3_array_free(&state.sel_props);
	iw3_items_media_reset();
	iw3_view_items_drop_textures();
}

void iw3_view_items_reset_for_test(void)
{
	iw3_view_items_release();
}

void iw3_view_items_release(void)
{
	iw3_items_media_reset();
	iw3_view_items_free_graphics_resources();
	clear_retained_images();
	iw3_image_release(state.initial_image);
	iw3_image_release(state.full_image);
	iw3_image_release(state.half_image);
	iw3_image_release(state.quarter_image);
	iw3_image_release(state.comparison_image);
	state.initial_image = NULL;
	state.full_image = NULL;
	state.half_image = NULL;
	state.quarter_image = NULL;
	state.comparison_image = NULL;
	state.comparison_full = false;
	iw3_view_items_drop_presented_picture();
	iw3_image_release(state.presented_image);
	state.presented_image = NULL;
	state.presented_photo_path = iw3_string_empty();
	state.presented_key = 0;
	state.temporary_zoom = false;
	iw3_zoom_nav_clear(&state.zoom_nav, &state.block.zoom_viewer);
	state.block.media_viewer.texture = (draw_texture_ref){0};
	state.block.media_viewer.other = (draw_texture_ref){0};
	state.block.zoom_viewer.texture = (draw_texture_ref){0};
	state.block.zoom_viewer.other = (draw_texture_ref){0};
	release_type_icons();
	for (size_t i = 0; i < state.collage_count; ++i)
	{
		iw3_image_release(state.collage[i].image);
		state.collage[i].image = NULL;
	}
	state.collage_count = 0;
	iw3_array_free(&state.sel_props);
	iw3_array_free(&state.verbose_rows);
}

void iw3_view_items_reflow_gallery(void)
{
	ui_view* const view = &state.block.view;
	if (!ui_view_shown(view))
	{
		return;
	}

	const ui_scroller* const scroll = &state.block.tiles.items.scroll;
	if (scroll->offset.y != state.gallery_reveal_offset)
	{
		state.gallery_reveal_key = 0;
	}
	ui_changed(view, ID_ITEMS_TILES, 0);
	ui_update(view, ID_ITEMS_TILES);
	if (state.gallery_reveal_key != 0)
	{
		ui_reveal(view, ID_ITEMS_TILES, state.gallery_reveal_key);
		state.gallery_reveal_offset = scroll->offset.y;
	}
}

static void free_thumb_stage(void* block)
{
	iw3_thumb_stage_task* task = block;
	iw3_image_release(task->image);
	dd_free(iw3_alloc(), task, sizeof *task);
}

static void thumb_stage_done(iw3_ui_parcel* parcel)
{
	iw3_thumb_stage_task* res = (iw3_thumb_stage_task*)((uint8_t*)parcel - offsetof(iw3_thumb_stage_task, parcel));

	iw3_view_state* s = state.view_state;
	if (s != NULL && res->view_generation == state.block.view.generation &&
	    res->listing_generation == s->listing.generation)
	{
		iw3_item* item = iw3_listing_find(&s->listing, res->item_key);
		if (item != NULL)
		{
			item->thumbnail_state &= ~(uint32_t)(IW3_THUMBNAIL_LOADING | IW3_THUMBNAIL_STAGING_REQUESTED);
			if (res->image != NULL)
			{
				const dd_image_view iv = iw3_image_view(res->image);
				if (iv.width > 0 && iv.height > 0)
				{
					const bool aspect_changed = (item->width == 0 || item->height == 0) &&
					                            iw3_item_set_dimensions(item, iv.width, iv.height);
					const draw_texture_ref tex = upload_texture_helper(iv);
					const size_t bytes = (size_t)iv.width * (size_t)iv.height * 4u;
					const bool cached = tex.generation != 0 && thumb_cache_store(item->key, res->timestamp, tex,
					                                                             (ld_size){iv.width, iv.height}, bytes);
					if (cached)
					{
						item->thumbnail_state |= IW3_THUMBNAIL_SURFACE_CACHED;
						item->flags |= IW3_ITEM_HAS_THUMBNAIL;
					}
					if (aspect_changed)
					{
						iw3_view_items_reflow_gallery();
					}
					else if (cached)
					{
						ui_changed(&state.block.view, ID_ITEMS_TILES, item->key);
					}
					if (cached)
					{
						if (state.fullscreen_strip_bound)
						{
							ui_changed(&state.block.view, ID_FULLSCREEN_STRIP, item->key);
						}
						ui_tooltip_refresh(&state.block.view, ID_ITEMS_TILES);
					}
				}
			}
			else
			{
				item->thumbnail_state |= IW3_THUMBNAIL_LOAD_FAILED;
			}
		}
	}

	free_thumb_stage(res);
}

static void thumb_stage_worker(void* block)
{
	iw3_thumb_stage_task* task = block;
	if (!iw3_async_exiting())
	{
		const int32_t w = iw3_clamp_i32(task->wanted.width, 64, 512);
		const int32_t h = iw3_clamp_i32(task->wanted.height, 64, 512);
		task->image = iw3_load_thumbnail(task->path, w, h);
	}

	iw3_ui_post_parcel(&task->parcel, thumb_stage_done);
}

void iw3_items_request_thumbnail_stage(iw3_view_state* s, iw3_item* item, ld_size wanted)
{
	if (s == NULL || item == NULL || !item_has_thumbnail(item->kind))
	{
		return;
	}
	if ((item->thumbnail_state &
	     (IW3_THUMBNAIL_LOADING | IW3_THUMBNAIL_LOAD_FAILED | IW3_THUMBNAIL_STAGING_REQUESTED)) != 0)
	{
		return;
	}
	iw3_thumb_stage_task* task = (iw3_thumb_stage_task*)dd_alloc(iw3_alloc(), sizeof *task);
	if (task == NULL)
	{
		iw3_log(iw3_cs("thumbnail stage"), dd_status_name(DD_NO_MEMORY));
		return;
	}
	memset(task, 0, sizeof *task);
	task->item_key = item->key;
	task->listing_generation = s->listing.generation;
	task->view_generation = state.block.view.generation;
	task->path = item->path;
	task->timestamp = item->thumbnail_timestamp;
	task->wanted = wanted;

	item->thumbnail_state |= IW3_THUMBNAIL_LOADING | IW3_THUMBNAIL_STAGING_REQUESTED;
	if (iw3_async_post_owned(IW3_QUEUE_THUMBNAIL, thumb_stage_worker, task, free_thumb_stage) != DD_OK)
	{
		item->thumbnail_state &= ~(uint32_t)(IW3_THUMBNAIL_LOADING | IW3_THUMBNAIL_STAGING_REQUESTED);
	}
}

/* ---- Retained image cache & primary/comparison decode -------------------------------------------------------- */

static uint64_t image_pixel_count(const iw3_image* img)
{
	if (img == NULL || img->pixels.width <= 0 || img->pixels.height <= 0)
	{
		return 0;
	}
	return (uint64_t)img->pixels.width * (uint64_t)img->pixels.height;
}

static void release_retained_entry(iw3_retained_image* e)
{
	iw3_image_release(e->initial);
	iw3_image_release(e->full);
	iw3_image_release(e->half);
	iw3_image_release(e->quarter);
	memset(e, 0, sizeof *e);
}

static void clear_retained_images(void)
{
	for (size_t i = 0; i < state.retained_count; ++i)
	{
		release_retained_entry(&state.retained[i]);
	}
	state.retained_count = 0;
}

static void trim_retained_images(void)
{
	uint64_t total = 0;
	for (size_t i = 0; i < state.retained_count; ++i)
	{
		total += image_pixel_count(state.retained[i].initial) + image_pixel_count(state.retained[i].full) +
		         image_pixel_count(state.retained[i].half) + image_pixel_count(state.retained[i].quarter);
	}
	while (total > IW3_RETAINED_PIXEL_BUDGET && state.retained_count > 1)
	{
		total -= image_pixel_count(state.retained[0].initial) + image_pixel_count(state.retained[0].full) +
		         image_pixel_count(state.retained[0].half) + image_pixel_count(state.retained[0].quarter);
		release_retained_entry(&state.retained[0]);
		if (state.retained_count > 1)
		{
			memmove(&state.retained[0], &state.retained[1], (state.retained_count - 1) * sizeof state.retained[0]);
		}
		--state.retained_count;
	}
}

static void retain_displayed_image(void)
{
	if (state.displayed_path.len == 0 || state.displayed_kind != IW3_ITEM_IMAGE ||
	    (state.initial_image == NULL && state.full_image == NULL))
	{
		return;
	}
	for (size_t i = 0; i < state.retained_count; ++i)
	{
		if (iw3_text_ieq(state.retained[i].path, state.displayed_path))
		{
			release_retained_entry(&state.retained[i]);
			if (i + 1 < state.retained_count)
			{
				memmove(&state.retained[i], &state.retained[i + 1],
				        (state.retained_count - i - 1) * sizeof state.retained[0]);
			}
			--state.retained_count;
			break;
		}
	}
	if (state.retained_count >= IW3_RETAINED_IMAGE_LIMIT)
	{
		release_retained_entry(&state.retained[0]);
		memmove(&state.retained[0], &state.retained[1], (IW3_RETAINED_IMAGE_LIMIT - 1) * sizeof state.retained[0]);
		--state.retained_count;
	}
	iw3_retained_image* slot = &state.retained[state.retained_count++];
	slot->path = state.displayed_path;
	slot->initial = state.initial_image;
	slot->full = state.full_image;
	slot->half = state.half_image;
	slot->quarter = state.quarter_image;
	state.initial_image = NULL;
	state.full_image = NULL;
	state.half_image = NULL;
	state.quarter_image = NULL;
	trim_retained_images();
}

static bool restore_retained_image(dd_string path, uint64_t generation)
{
	for (size_t i = 0; i < state.retained_count; ++i)
	{
		if (iw3_text_ieq(state.retained[i].path, path))
		{
			state.initial_image = state.retained[i].initial;
			state.full_image = state.retained[i].full;
			state.half_image = state.retained[i].half;
			state.quarter_image = state.retained[i].quarter;
			memset(&state.retained[i], 0, sizeof state.retained[i]);
			if (i + 1 < state.retained_count)
			{
				memmove(&state.retained[i], &state.retained[i + 1],
				        (state.retained_count - i - 1) * sizeof state.retained[0]);
			}
			--state.retained_count;

			const iw3_image* best = state.full_image != NULL ? state.full_image : state.initial_image;
			if (best != NULL)
			{
				state.primary_view.source_width = best->pixels.width;
				state.primary_view.source_height = best->pixels.height;
				zoom_set_source_rect(&state.primary_view.zoom, (ld_size){best->pixels.width, best->pixels.height},
				                     state.primary_view.bounds);
				iw3_loading_model_apply(&state.primary_loading, generation, IW3_LOADING_PHASE_SOURCE,
				                        best->pixels.width, best->pixels.height);
			}
			return true;
		}
	}
	return false;
}

static void clear_displayed_image(iw3_view_state* s)
{
	(void)iw3_view_items_stop_media(s);
	for (size_t i = 0; i < state.retained_count; ++i)
	{
		if (iw3_text_ieq(state.retained[i].path, state.displayed_path))
		{
			release_retained_entry(&state.retained[i]);
			if (i + 1 < state.retained_count)
			{
				memmove(&state.retained[i], &state.retained[i + 1],
				        (state.retained_count - i - 1) * sizeof state.retained[0]);
			}
			--state.retained_count;
			break;
		}
	}
	iw3_image_release(state.initial_image);
	iw3_image_release(state.full_image);
	iw3_image_release(state.half_image);
	iw3_image_release(state.quarter_image);
	state.initial_image = NULL;
	state.full_image = NULL;
	state.half_image = NULL;
	state.quarter_image = NULL;
	++state.image_generation;
	state.has_pending_image = false;
	state.decode_pending = false;
	state.decode_failed = false;
	state.displayed_path = (dd_string){NULL, 0};
	state.primary_view.source_width = 0;
	state.primary_view.source_height = 0;
	zoom_set_source_rect(&state.primary_view.zoom, (ld_size){0, 0}, state.primary_view.bounds);
}

static void pump_image(void);

static void free_image_result(iw3_image_result* res)
{
	iw3_image_release(res->image);
	iw3_image_release(res->half);
	iw3_image_release(res->quarter);
	dd_free(iw3_alloc(), res, sizeof *res);
}

static void image_done(iw3_ui_parcel* parcel)
{
	iw3_image_result* res = (iw3_image_result*)((uint8_t*)parcel - offsetof(iw3_image_result, parcel));

	state.image_in_flight = false;
	const bool comparison = res->comparison;
	if (res->full_size && !comparison)
	{
		state.full_size_pending = false;
	}

	bool changed = false;
	iw3_view_state* s = state.view_state;

	if (!comparison && res->generation == state.image_generation)
	{
		if (res->image == NULL)
		{
			if (iw3_loading_model_fail(&state.primary_loading, res->generation, IW3_LOADING_FAILURE_UNREADABLE))
			{
				state.decode_pending = false;
				state.decode_failed = true;
				changed = true;
			}
		}
		else
		{
			const int32_t iw = res->image->pixels.width;
			const int32_t ih = res->image->pixels.height;
			iw3_loading_model_cap_need_to_source(&state.primary_loading, iw, ih);
			if (!iw3_loading_model_apply(&state.primary_loading, res->generation, IW3_LOADING_PHASE_SOURCE, iw, ih))
			{
				free_image_result(res);
				pump_image();
				return;
			}
			state.decode_pending = iw3_loading_model_needs_more(&state.primary_loading);
			state.decode_failed = false;
			if (res->full_size)
			{
				iw3_image_release(state.full_image);
				iw3_image_release(state.half_image);
				iw3_image_release(state.quarter_image);
				state.full_image = res->image;
				state.half_image = res->half;
				state.quarter_image = res->quarter;
			}
			else
			{
				iw3_image_release(state.initial_image);
				state.initial_image = res->image;
				iw3_image_release(res->half);
				iw3_image_release(res->quarter);
			}
			res->image = NULL;
			res->half = NULL;
			res->quarter = NULL;

			const iw3_image* dim_src = state.full_image != NULL ? state.full_image : state.initial_image;
			if (dim_src != NULL)
			{
				state.primary_view.source_width = dim_src->pixels.width;
				state.primary_view.source_height = dim_src->pixels.height;
				zoom_set_source_rect(&state.primary_view.zoom,
				                     (ld_size){state.primary_view.source_width, state.primary_view.source_height},
				                     state.primary_view.bounds);
			}
			state.displayed_path = res->path;
			if (s != NULL)
			{
				if (iw3_view_items_set_item_dimensions(s, state.displayed_path, state.primary_view.source_width,
				                                       state.primary_view.source_height))
				{
					iw3_view_items_reflow_gallery();
				}
				iw3_items_rebuild_properties(s);
			}
			changed = true;
			if (!iw3_zoom_view_state_is_fit(&state.primary_view.zoom) || state.temporary_zoom)
			{
				iw3_items_request_full_image(s);
			}
		}
	}
	else if (comparison && res->generation == state.comparison_generation)
	{
		if (res->image == NULL)
		{
			changed = iw3_loading_model_fail(&state.comparison_loading, res->generation,
			                                 IW3_LOADING_FAILURE_UNREADABLE);
		}
		else
		{
			const int32_t iw = res->image->pixels.width;
			const int32_t ih = res->image->pixels.height;
			iw3_loading_model_cap_need_to_source(&state.comparison_loading, iw, ih);
			if (iw3_loading_model_apply(&state.comparison_loading, res->generation, IW3_LOADING_PHASE_SOURCE, iw, ih))
			{
				iw3_image_release(state.comparison_image);
				state.comparison_image = res->image;
				state.comparison_full = res->full_size;
				res->image = NULL;
				state.comparison_view.source_width = iw;
				state.comparison_view.source_height = ih;
				zoom_set_source_rect(&state.comparison_view.zoom, (ld_size){iw, ih}, state.comparison_view.bounds);
				changed = true;
			}
		}
	}

	free_image_result(res);

	pump_image();
	if (changed && s != NULL)
	{
		if (iw3_items_comparison_active(s))
		{
			iw3_items_update_compare_pixel_equality(s);
		}
		iw3_items_rebuild_layout(s);
		iw3_items_update_presentation(s);
		iw3_items_update_shown(s);
	}
}

/* An image task that will not run: its block goes, and the UI thread is not told. */
static void discard_image_job(void* block)
{
	free_image_result((iw3_image_result*)block);
}

static void image_worker(void* block)
{
	iw3_image_result* res = block;
	if (!iw3_async_exiting())
	{
		if (iw3_classify(res->path, false) == IW3_ITEM_VIDEO)
		{
			res->image = iw3_load_thumbnail(res->path, res->width, res->height);
		}
		else
		{
			res->image = res->full_size ? iw3_load_shown_image(res->path, 0, 0)
			                            : iw3_load_shown_image(res->path, res->width, res->height);
		}
		if (res->full_size && !res->comparison && res->image != NULL && res->image->pixels.width > 0 &&
		    res->image->pixels.height > 0)
		{
			const double fit_s = fmin((double)res->width / (double)res->image->pixels.width,
			                          (double)res->height / (double)res->image->pixels.height);
			if (fit_s <= 0.25)
			{
				const iw3_image* half = iw3_downsample_bgra_2x(res->image);
				if (half != NULL)
				{
					res->quarter = iw3_downsample_bgra_2x(half);
					iw3_image_release(half);
				}
			}
			else if (fit_s <= 0.5)
			{
				res->half = iw3_downsample_bgra_2x(res->image);
			}
		}
	}
	iw3_ui_post_parcel(&res->parcel, image_done);
}

/* Puts back a request that could not be sent, unless a newer one of its kind waits: the next pump sends it. */
static void keep_image_request(const iw3_image_request* req)
{
	if (req->comparison)
	{
		if (!state.has_pending_comparison)
		{
			state.pending_comparison = *req;
			state.has_pending_comparison = true;
		}
	}
	else if (!state.has_pending_image)
	{
		state.pending_image = *req;
		state.has_pending_image = true;
	}
}

static void pump_image(void)
{
	if (state.image_in_flight)
	{
		return;
	}
	iw3_image_request req;
	if (state.has_pending_image)
	{
		req = state.pending_image;
		state.has_pending_image = false;
	}
	else if (state.has_pending_comparison)
	{
		req = state.pending_comparison;
		state.has_pending_comparison = false;
	}
	else
	{
		return;
	}

	/* The result is made here, so the worker answers without allocating, through a parcel that always arrives. */
	iw3_image_result* job = (iw3_image_result*)dd_alloc(iw3_alloc(), sizeof *job);
	if (job == NULL)
	{
		keep_image_request(&req);
		return;
	}
	memset(job, 0, sizeof *job);
	job->path = req.path;
	job->generation = req.generation;
	job->width = req.width;
	job->height = req.height;
	job->full_size = req.full_size;
	job->comparison = req.comparison;
	state.image_in_flight = true;
	if (iw3_async_post_owned(IW3_QUEUE_IMAGE, image_worker, job, discard_image_job) != DD_OK)
	{
		state.image_in_flight = false;
		keep_image_request(&req);
	}
}

static void request_image(iw3_image_request req)
{
	if (req.comparison)
	{
		state.pending_comparison = req;
		state.has_pending_comparison = true;
	}
	else
	{
		state.pending_image = req;
		state.has_pending_image = true;
	}
	pump_image();
}

void iw3_items_request_full_image(iw3_view_state* s)
{
	(void)s;
	if (state.displayed_path.len == 0 || state.full_image != NULL || state.full_size_pending)
	{
		return;
	}
	iw3_loading_model_require(&state.primary_loading, state.primary_view.source_width,
	                          state.primary_view.source_height);
	state.full_size_pending = true;
	const int32_t w = iw3_max_i32(1, state.primary_view.bounds.right - state.primary_view.bounds.left);
	const int32_t h = iw3_max_i32(1, state.primary_view.bounds.bottom - state.primary_view.bounds.top);
	request_image((iw3_image_request){
		.path = state.displayed_path,
		.generation = state.image_generation,
		.width = w,
		.height = h,
		.full_size = true,
		.comparison = false,
	});
}

void iw3_items_request_comparison_image(iw3_view_state* s, uint64_t key)
{
	if (s == NULL)
	{
		return;
	}
	const iw3_item* item = iw3_listing_find(&s->listing, key);
	if (item == NULL || !item_has_thumbnail(item->kind))
	{
		return;
	}
	const bool same_file = iw3_text_ieq(item->path, state.comparison_path);
	const bool needs_full = iw3_items_immersive_zoom(&state);
	if (same_file && state.comparison_image != NULL && (!needs_full || state.comparison_full))
	{
		return;
	}
	if (!same_file)
	{
		iw3_image_release(state.comparison_image);
		state.comparison_image = NULL;
		state.comparison_full = false;
	}
	state.comparison_path = item->path;
	const uint64_t req_gen = ++state.comparison_generation;
	const ld_rectf view = state.block.view.bounds;
	const int32_t w = view.width > 1.0f ? (int32_t)ceilf(view.width * 0.5f) : 640;
	const int32_t h = view.height > 1.0f ? (int32_t)ceilf(view.height) : 480;
	iw3_loading_model_begin(&state.comparison_loading, req_gen, w, h,
	                        state.comparison_view.source_width > 0 && state.comparison_view.source_height > 0);
	request_image((iw3_image_request){
		.path = state.comparison_path,
		.generation = req_gen,
		.width = w,
		.height = h,
		.full_size = needs_full,
		.comparison = true,
	});
}

bool iw3_items_load(iw3_view_state* s, dd_string path)
{
	ensure_type_icons();
	if (!iw3_text_ieq(state.displayed_path, path))
	{
		(void)iw3_view_items_stop_media(s);
	}
	retain_displayed_image();

	const iw3_item* item = s != NULL ? iw3_listing_find_path(&s->listing, path) : NULL;
	state.displayed_kind = item != NULL ? item->kind : iw3_classify(path, false);

	const ld_rectf pane = state.block.media_scroll.control.bounds;
	const ld_rectf view = state.block.view.bounds;
	const float width = pane.width > 16.0f ? pane.width - 16.0f : view.width * 0.5f;
	const float height = pane.height > 16.0f ? pane.height - 16.0f : view.height;
	const int32_t w = width > 1.0f ? (int32_t)ceilf(width) : 640;
	const int32_t h = height > 1.0f ? (int32_t)ceilf(height) : 480;

	iw3_image_release(state.initial_image);
	iw3_image_release(state.full_image);
	iw3_image_release(state.half_image);
	iw3_image_release(state.quarter_image);
	state.initial_image = NULL;
	state.full_image = NULL;
	state.half_image = NULL;
	state.quarter_image = NULL;
	state.full_size_pending = false;
	state.decode_pending = false;
	state.decode_failed = false;
	state.media_has_poster = false;
	state.displayed_path = iw3_intern(path);

	iw3_items_show_retro(s);

	state.primary_view.source_width = item != NULL ? (int32_t)item->width : 0;
	state.primary_view.source_height = item != NULL ? (int32_t)item->height : 0;
	iw3_zoom_view_state_carry_to_source(&state.primary_view.zoom,
	                                    (ld_sizef){(float)state.primary_view.source_width,
	                                               (float)state.primary_view.source_height},
	                                    rect_sizef(state.primary_view.bounds));

	if (state.displayed_kind != IW3_ITEM_IMAGE)
	{
		++state.image_generation;
		state.has_pending_image = false;
		const size_t kidx = (size_t)state.displayed_kind;
		if (kidx < IW3_TYPE_ICON_COUNT && state.type_icons[kidx] != NULL)
		{
			state.initial_image = iw3_image_retain(state.type_icons[kidx]);
		}
		if (state.initial_image != NULL)
		{
			state.primary_view.source_width = state.initial_image->pixels.width;
			state.primary_view.source_height = state.initial_image->pixels.height;
			zoom_set_source_rect(&state.primary_view.zoom,
			                     (ld_size){state.primary_view.source_width, state.primary_view.source_height},
			                     state.primary_view.bounds);
		}
		const bool single = s != NULL && iw3_display_state_is_one(s->display);
		if ((single || iw3_items_comparison_active(s)) && iw3_items_media_preview(&state))
		{
			iw3_zoom_view_state_fit(&state.primary_view.zoom);
		}
		iw3_items_rebuild_properties(s);
		iw3_items_rebuild_layout(s);
		iw3_items_open_player(s, iw3_items_plays_on_open(&state));
		iw3_items_update_presentation(s);
		return state.initial_image != NULL;
	}

	const uint64_t req_gen = ++state.image_generation;
	iw3_loading_model_begin(&state.primary_loading, req_gen, w, h,
	                        state.primary_view.source_width > 0 && state.primary_view.source_height > 0);
	iw3_loading_model_cap_need_to_source(&state.primary_loading, state.primary_view.source_width,
	                                     state.primary_view.source_height);
	(void)restore_retained_image(state.displayed_path, req_gen);
	iw3_items_rebuild_properties(s);

	state.decode_pending = iw3_loading_model_needs_more(&state.primary_loading);
	if (state.decode_pending)
	{
		request_image((iw3_image_request){
			.path = state.displayed_path,
			.generation = req_gen,
			.width = w,
			.height = h,
			.full_size = false,
			.comparison = false,
		});
	}
	iw3_items_rebuild_layout(s);
	iw3_items_update_presentation(s);
	return true;
}

/* ---- Collage ------------------------------------------------------------------------------------------------- */

static void arrange_collage(void);

static void free_collage_task(void* block)
{
	iw3_collage_task* task = block;
	iw3_image_release(task->image);
	dd_free(iw3_alloc(), task, sizeof *task);
}

static void collage_done(iw3_ui_parcel* parcel)
{
	iw3_collage_task* res = (iw3_collage_task*)((uint8_t*)parcel - offsetof(iw3_collage_task, parcel));

	state.collage_in_flight = false;
	if (res->view_generation == state.block.view.generation && res->generation == state.collage_generation &&
	    res->cell_index < state.collage_count)
	{
		iw3_collage_cell* cell = &state.collage[res->cell_index];
		if (res->image != NULL)
		{
			iw3_image_release(cell->image);
			cell->image = res->image;
			res->image = NULL;
			cell->source = (ld_size){cell->image->pixels.width, cell->image->pixels.height};
			cell->state = IW3_THUMB_STATE_RESIDENT;
		}
		else
		{
			cell->state = IW3_THUMB_STATE_SKIPPED;
		}
	}

	free_collage_task(res);
	arrange_collage();
}

static void collage_worker(void* block)
{
	iw3_collage_task* task = block;
	if (!iw3_async_exiting())
	{
		task->image = iw3_load_thumbnail(task->path, task->request_size, task->request_size);
	}
	iw3_ui_post_parcel(&task->parcel, collage_done);
}

static void rebuild_collage(iw3_view_state* s)
{
	for (size_t i = 0; i < state.collage_count; ++i)
	{
		free_texture_helper(state.collage_tex[i]);
		state.collage_tex[i] = (draw_texture_ref){0};
		iw3_image_release(state.collage[i].image);
		state.collage[i].image = NULL;
	}
	state.collage_count = 0;
	state.collage_overflow = 0;
	state.collage_remainder = (ld_rectf){0};
	++state.collage_generation;

	if (s == NULL || !iw3_items_collage_active(s))
	{
		state.collage_decode_size = 0;
		return;
	}

	const iw3_item* pin = s->pin_item_key != 0 ? iw3_listing_find(&s->listing, s->pin_item_key) : NULL;
	for (size_t i = 0; i <= s->selected.items.count && state.collage_count < IW3_MAX_COLLAGE_CELLS; ++i)
	{
		const iw3_item* it = i == 0 ? pin : iw3_item_set_at(&s->selected, i - 1);
		if (it == NULL || (i != 0 && it->key == s->pin_item_key) || !item_has_thumbnail(it->kind))
		{
			continue;
		}
		iw3_collage_cell* c = &state.collage[state.collage_count++];
		memset(c, 0, sizeof *c);
		c->path = it->path;
		c->item_key = it->key;
	}
}

static ld_rectf collage_bounds(ld_rect cell)
{
	const float gap = cell.right - cell.left > 4 && cell.bottom - cell.top > 4 ? 2.0f : 0.0f;
	return (ld_rectf){(float)cell.left + gap, (float)cell.top + gap, (float)(cell.right - cell.left) - 2 * gap,
	                  (float)(cell.bottom - cell.top) - 2 * gap};
}

static void arrange_collage(void)
{
	if (state.view_state == NULL || state.block.media_switch.shown != 3u)
	{
		return;
	}
	const ld_rectf area = state.block.media_collage.control.bounds;
	const ld_rect bounds = {8, 8, (int32_t)lroundf(area.width) - 8, (int32_t)lroundf(area.height) - 8};
	if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
	{
		return;
	}

	const size_t total = state.view_state->selected.items.count;
	const size_t pixels = (size_t)(bounds.right - bounds.left) * (size_t)(bounds.bottom - bounds.top);
	const size_t capacity = iw3_min_size(IW3_MAX_COLLAGE_CELLS, iw3_max_size(6, pixels / (96 * 96)));
	const size_t limit = total > capacity ? capacity - 1 : total;
	ld_size dims[IW3_MAX_COLLAGE_CELLS];
	ld_rect cells[IW3_MAX_COLLAGE_CELLS];
	size_t shown = 0;
	for (size_t i = 0; i < state.collage_count && shown < limit; ++i)
	{
		const iw3_collage_cell* cell = &state.collage[i];
		if (cell->image == NULL)
		{
			continue;
		}
		if (state.collage_tex[i].generation == 0)
		{
			state.collage_tex[i] = upload_texture_helper(iw3_image_view(cell->image));
		}
		if (state.collage_tex[i].generation != 0)
		{
			dims[shown++] = dd_orientation_swaps_axes(cell->image->orientation)
			                    ? (ld_size){cell->source.height, cell->source.width}
			                    : cell->source;
		}
	}
	const size_t count = shown + (total > shown ? 1u : 0u);
	if (total > shown)
	{
		dims[shown] = shown == 0 ? (ld_size){1, 1} : dims[shown - 1];
	}
	const size_t placed = iw3_layout_collage(bounds, (iw3_size_view){dims, count}, (iw3_rect_slice){cells, count});
	const ld_rectf remainder = placed > shown ? collage_bounds(cells[shown]) : (ld_rectf){0};
	bool changed = state.collage_overflow != total - shown ||
	               memcmp(&state.collage_remainder, &remainder, sizeof remainder) != 0;
	state.collage_overflow = total - shown;
	state.collage_remainder = remainder;
	size_t next = 0;
	for (size_t i = 0; i < state.collage_count; ++i)
	{
		const ld_rectf cell_bounds = next < shown && next < placed && state.collage_tex[i].generation != 0
		                                 ? collage_bounds(cells[next++])
		                                 : (ld_rectf){0};
		const ld_rectf previous = state.collage[i].bounds;
		changed |= cell_bounds.x != previous.x || cell_bounds.y != previous.y || cell_bounds.width != previous.width ||
		           cell_bounds.height != previous.height;
		state.collage[i].bounds = cell_bounds;
	}
	if (changed)
	{
		ui_update(&state.block.view, ID_MEDIA_COLLAGE);
	}

	if (shown >= limit || state.collage_in_flight)
	{
		return;
	}
	const int32_t ceiling = state.collage_count <= 4 ? 1024 : (state.collage_count <= 9 ? 640 : 384);
	const int32_t longest = iw3_max_i32(bounds.right - bounds.left, bounds.bottom - bounds.top);
	const int32_t decode_size = iw3_clamp_i32(longest, 192, ceiling);
	state.collage_decode_size = decode_size;

	for (size_t i = 0; i < state.collage_count; ++i)
	{
		if (state.collage[i].state == IW3_THUMB_STATE_NONE)
		{
			/* Retried by the tick when the allocation or the post fails. */
			iw3_collage_task* task = (iw3_collage_task*)dd_alloc(iw3_alloc(), sizeof *task);
			if (task == NULL)
			{
				break;
			}
			memset(task, 0, sizeof *task);
			task->generation = state.collage_generation;
			task->view_generation = state.block.view.generation;
			task->cell_index = i;
			task->path = state.collage[i].path;
			task->request_size = decode_size;
			state.collage[i].state = IW3_THUMB_STATE_QUEUED;
			state.collage_in_flight = true;
			if (iw3_async_post_owned(IW3_QUEUE_THUMBNAIL, collage_worker, task, free_collage_task) != DD_OK)
			{
				state.collage[i].state = IW3_THUMB_STATE_NONE;
				state.collage_in_flight = false;
			}
			break;
		}
	}
}

void iw3_items_paint_collage(const ui_paint_event* p, const iw3_view_items_state* st)
{
	if (p == NULL || st == NULL)
	{
		return;
	}
	for (size_t i = 0; i < st->collage_count; ++i)
	{
		const iw3_collage_cell* c = &st->collage[i];
		if (c->image == NULL || st->collage_tex[i].generation == 0 || c->bounds.width <= 0 || c->bounds.height <= 0)
		{
			continue;
		}
		const ld_rect r = {
			p->pixels.left + (int32_t)lroundf(c->bounds.x * p->scale),
			p->pixels.top + (int32_t)lroundf(c->bounds.y * p->scale),
			p->pixels.left + (int32_t)lroundf((c->bounds.x + c->bounds.width) * p->scale),
			p->pixels.top + (int32_t)lroundf((c->bounds.y + c->bounds.height) * p->scale),
		};
		if (r.right <= r.left || r.bottom <= r.top)
		{
			continue;
		}
		const bool sideways = dd_orientation_swaps_axes(c->image->orientation);
		const double w = sideways ? r.bottom - r.top : r.right - r.left;
		const double h = sideways ? r.right - r.left : r.bottom - r.top;
		const double scale = fmin(c->source.width / w, c->source.height / h);
		const int32_t sw = iw3_max_i32(1, (int32_t)lround(w * scale));
		const int32_t sh = iw3_max_i32(1, (int32_t)lround(h * scale));
		const int32_t x = (c->source.width - sw) / 2;
		const int32_t y = (c->source.height - sh) / 2;
		draw_list_image(p->rec, st->collage_tex[i], r, (ld_rect){x, y, x + sw, y + sh}, 0, 1.0f,
		                iw3_calc_sampler((ld_size){r.right - r.left, r.bottom - r.top}, (ld_size){sw, sh},
		                                 c->image->orientation, false, false));
		if (st->view_state != NULL && c->item_key == st->view_state->pin_item_key)
		{
			const float side = fminf(24.0f, fminf(c->bounds.width, c->bounds.height));
			iw3_draw_pin_badge(p, iw3_theme_current(), iw3_monitor_font_icon(p->text, p->scale),
			                   (ld_rectf){c->bounds.x, c->bounds.y, side, side}, 1.0f);
		}
	}
	if (st->collage_overflow != 0)
	{
		char label[48];
		const bool empty = st->view_state != NULL && st->collage_overflow == st->view_state->selected.items.count;
		(void)snprintf(label, sizeof label, empty ? "%zu items" : "+%zu", st->collage_overflow);
		iw3_draw_fill(p, st->collage_remainder, iw3_theme_draw_color(IW3_ROLE_FACE));
		iw3_draw_text_boxed(p, iw3_monitor_font_dialog(p->text, p->scale), iw3_cs(label), st->collage_remainder,
		                    iw3_theme_draw_color(IW3_ROLE_WINDOW_TEXT), IW3_TEXT_CENTER | IW3_TEXT_VCENTER);
	}
}

/* ---- Video pair comparison ----------------------------------------------------------------------------------- */

typedef struct video_preview_request
{
	dd_string paths[2];
	uint64_t generation;
	uint64_t key; /* zero for the comparison */
	int64_t timestamp;
	double fraction;
	bool pair;
	bool tooltip;
} video_preview_request;

typedef struct video_preview_result
{
	video_preview_request request;
	iw3_image* frames[2];
	int64_t durations[2];
	iw3_ui_parcel parcel; /* the answer, which must arrive so the slot is free again */
} video_preview_result;

typedef struct video_preview_slot
{
	video_preview_request wanted;
	uint64_t cancelled_generation;
	bool busy;
	bool unsent; /* the wanted frame could not be queued; the tick tries again */
} video_preview_slot;

static void free_video_preview(void* block)
{
	video_preview_result* result = block;
	iw3_image_release(result->frames[0]);
	iw3_image_release(result->frames[1]);
	dd_free(iw3_alloc(), result, sizeof *result);
}

static video_preview_slot hover_preview;
static video_preview_slot timeline_preview;
static video_preview_slot pair_preview;
static draw_texture_ref hover_video_tex;
static ld_size hover_video_size;
static draw_texture_ref timeline_video_tex;
static ld_size timeline_video_size;
static const iw3_image* pair_video_frames[2];

static void queue_video_preview(video_preview_slot* slot);

static void clear_video_previews(bool pair)
{
	hover_preview.wanted.paths[0] = (dd_string){0};
	hover_preview.wanted.key = 0;
	hover_preview.cancelled_generation = ++hover_preview.wanted.generation;
	timeline_preview.wanted.paths[0] = (dd_string){0};
	timeline_preview.wanted.key = 0;
	++timeline_preview.wanted.generation;
	free_texture_helper(hover_video_tex);
	free_texture_helper(timeline_video_tex);
	hover_video_tex = (draw_texture_ref){0};
	timeline_video_tex = (draw_texture_ref){0};
	if (pair)
	{
		pair_preview.wanted.paths[0] = (dd_string){0};
		++pair_preview.wanted.generation;
		for (size_t i = 0; i < 2; ++i)
		{
			iw3_image_release(pair_video_frames[i]);
			pair_video_frames[i] = NULL;
			state.compare_video_duration[i] = 0;
		}
	}
}

static void video_preview_done(iw3_ui_parcel* parcel)
{
	video_preview_result* result = (video_preview_result*)((uint8_t*)parcel - offsetof(video_preview_result, parcel));
	const video_preview_request* req = &result->request;
	video_preview_slot* slot = req->pair ? &pair_preview : req->tooltip ? &timeline_preview : &hover_preview;
	slot->busy = false;
	iw3_view_state* s = state.view_state;
	const bool newer = req->generation != slot->wanted.generation;
	const bool same_hover = slot == &hover_preview && req->generation > slot->cancelled_generation;
	if ((!newer || same_hover) && s != NULL && ui_view_shown(&state.block.view))
	{
		if (req->pair)
		{
			const iw3_item* a;
			const iw3_item* b;
			if (result->frames[0] != NULL && result->frames[1] != NULL && iw3_items_active_pair(s, &a, &b) &&
			    dd_string_eq(a->path, req->paths[0]) && dd_string_eq(b->path, req->paths[1]))
			{
				for (size_t i = 0; i < 2; ++i)
				{
					iw3_image_release(pair_video_frames[i]);
					pair_video_frames[i] = result->frames[i];
					result->frames[i] = NULL;
					state.compare_video_duration[i] = result->durations[i];
				}
				iw3_items_rebuild_layout(s);
				iw3_items_update_transport(s);
			}
		}
		else
		{
			const iw3_item* item = iw3_listing_find(&s->listing, req->key);
			if (item != NULL && item->thumbnail_timestamp == req->timestamp &&
			    dd_string_eq(item->path, req->paths[0]) && result->frames[0] != NULL)
			{
				const iw3_image* frame = result->frames[0];
				const draw_texture_ref tex = upload_texture_helper(iw3_image_view(frame));
				if (tex.generation != 0)
				{
					const ld_size size = {frame->pixels.width, frame->pixels.height};
					if (req->tooltip && dd_string_eq(req->paths[0], state.displayed_path))
					{
						free_texture_helper(timeline_video_tex);
						timeline_video_tex = tex;
						timeline_video_size = size;
						ui_tooltip_refresh(&state.block.view,
						                   state.fullscreen_overlay ? ID_FULLSCREEN_SCRUBBER : ID_VIDEO_SCRUBBER);
					}
					else if (!req->tooltip)
					{
						free_texture_helper(hover_video_tex);
						hover_video_tex = tex;
						hover_video_size = size;
						ui_changed(&state.block.view, ID_ITEMS_TILES, req->key);
					}
					else
					{
						free_texture_helper(tex);
					}
				}
			}
		}
	}
	free_video_preview(result);
	if (newer)
	{
		queue_video_preview(slot);
	}
}

static void video_preview_worker(void* block)
{
	video_preview_result* result = block;
	const video_preview_request* req = &result->request;
	const size_t count = req->pair ? 2u : 1u;
	iw3_av_format_decoder* decoders[2] = {0};
	double starts[2] = {0};
	double durations[2] = {0};
	for (size_t i = 0; i < count && !iw3_async_exiting(); ++i)
	{
		decoders[i] = iw3_av_format_decoder_create();
		if (decoders[i] != NULL &&
		    iw3_av_format_decoder_open_path(decoders[i], req->paths[i], IW3_MEDIA_INTENT_THUMBNAIL))
		{
			iw3_av_format_decoder_init_streams(decoders[i], -1, -1, false, true, false);
			starts[i] = iw3_av_format_decoder_start_time(decoders[i]);
			durations[i] = fmax(0.0, iw3_av_format_decoder_end_time(decoders[i]) - starts[i]);
			result->durations[i] = (int64_t)(durations[i] * (double)IW3_TICKS_PER_SECOND);
		}
	}
	const double elapsed = req->fraction * fmax(durations[0], durations[1]);
	for (size_t i = 0; i < count; ++i)
	{
		if (durations[i] > 0.0 && !iw3_async_exiting())
		{
			const double target = starts[i] + fmin(elapsed, durations[i]);
			const ld_size limit = req->pair ? (ld_size){1280, 960} : (ld_size){384, 384};
			if (!iw3_av_format_decoder_extract_frame_at(decoders[i], &result->frames[i], limit, target,
			                                            req->pair ? 0.0 : durations[i] * 0.02, NULL, 0))
			{
				iw3_log(iw3_cs("video preview"), iw3_cs("Could not decode the requested frame."));
			}
		}
		if (decoders[i] != NULL)
		{
			iw3_av_format_decoder_destroy(decoders[i]);
		}
	}
	iw3_ui_post_parcel(&result->parcel, video_preview_done);
}

static void queue_video_preview(video_preview_slot* slot)
{
	slot->unsent = false;
	if (!slot->busy && slot->wanted.paths[0].len != 0)
	{
		video_preview_result* job = dd_alloc(iw3_alloc(), sizeof *job);
		if (job == NULL)
		{
			slot->unsent = true;
			iw3_log(iw3_cs("video preview"), dd_status_name(DD_NO_MEMORY));
			return;
		}
		*job = (video_preview_result){.request = slot->wanted};
		slot->busy = true;
		const dd_status status = iw3_async_post_owned(IW3_QUEUE_IMAGE, video_preview_worker, job, free_video_preview);
		if (status != DD_OK)
		{
			slot->busy = false;
			slot->unsent = true;
			iw3_log(iw3_cs("video preview"), dd_status_name(status));
		}
	}
}

/* Queues again the frames a full queue or a failed allocation held back. UI thread (tick). */
static void retry_video_previews(void)
{
	video_preview_slot* slots[] = {&hover_preview, &timeline_preview, &pair_preview};
	for (size_t i = 0; i < sizeof(slots) / sizeof(slots[0]); ++i)
	{
		if (slots[i]->unsent)
		{
			queue_video_preview(slots[i]);
		}
	}
}

static void hover_video(iw3_view_state* s, uint64_t key, double fraction, bool tooltip)
{
	const iw3_item* item = s != NULL ? iw3_listing_find(&s->listing, key) : NULL;
	video_preview_slot* slot = tooltip ? &timeline_preview : &hover_preview;
	video_preview_request* req = &slot->wanted;
	req->tooltip = tooltip;
	if (item == NULL || item->kind != IW3_ITEM_VIDEO)
	{
		key = 0;
		item = NULL;
	}
	const int64_t timestamp = item != NULL ? item->thumbnail_timestamp : 0;
	const dd_string path = item != NULL ? item->path : (dd_string){0};
	const bool new_item = req->key != key || req->timestamp != timestamp || !dd_string_eq(req->paths[0], path);
	if (!new_item && (item == NULL || req->fraction == fraction))
	{
		return;
	}
	if (new_item)
	{
		const uint64_t previous = req->key;
		slot->cancelled_generation = req->generation;
		draw_texture_ref* texture = tooltip ? &timeline_video_tex : &hover_video_tex;
		free_texture_helper(*texture);
		*texture = (draw_texture_ref){0};
		req->key = key;
		req->timestamp = timestamp;
		req->paths[0] = path;
		if (!tooltip && previous != 0 && ui_view_shown(&state.block.view))
		{
			ui_changed(&state.block.view, ID_ITEMS_TILES, previous);
		}
	}
	else if (tooltip && timeline_video_tex.generation != 0)
	{
		free_texture_helper(timeline_video_tex);
		timeline_video_tex = (draw_texture_ref){0};
	}
	req->fraction = fraction;
	++req->generation;
	queue_video_preview(slot);
}

void iw3_items_restart_compared_videos(iw3_view_state* s)
{
	const iw3_item* a = NULL;
	const iw3_item* b = NULL;
	const bool pair = iw3_items_comparing_videos(s) && iw3_items_active_pair(s, &a, &b);
	video_preview_request* req = &pair_preview.wanted;
	if ((pair && dd_string_eq(a->path, req->paths[0]) && dd_string_eq(b->path, req->paths[1])) ||
	    (!pair && req->paths[0].len == 0))
	{
		return;
	}
	for (size_t i = 0; i < 2; ++i)
	{
		iw3_image_release(pair_video_frames[i]);
		pair_video_frames[i] = NULL;
		state.compare_video_duration[i] = 0;
	}
	req->paths[0] = pair ? a->path : (dd_string){0};
	req->paths[1] = pair ? b->path : (dd_string){0};
	req->pair = true;
	state.compare_video_pos = 0.0;
	req->fraction = 0.0;
	++req->generation;
	queue_video_preview(&pair_preview);
	iw3_items_rebuild_layout(s);
	iw3_items_update_transport(s);
}

void iw3_items_request_compare_video_frames(iw3_view_state* s, double position)
{
	if (!iw3_items_comparing_videos(s))
	{
		return;
	}
	iw3_items_restart_compared_videos(s);
	if (pair_preview.wanted.paths[0].len == 0)
	{
		return;
	}
	state.compare_video_pos = iw3_clamp_f64(position, 0.0, 1.0);
	if (state.compare_video_pos != pair_preview.wanted.fraction)
	{
		pair_preview.wanted.fraction = state.compare_video_pos;
		++pair_preview.wanted.generation;
		queue_video_preview(&pair_preview);
	}
	iw3_items_update_transport(s);
}

double iw3_view_items_compare_video_position(void)
{
	return state.compare_video_pos;
}

void iw3_view_items_scrub_compared_videos(iw3_view_state* s, double position)
{
	iw3_items_request_compare_video_frames(s, position);
}

dd_string iw3_view_items_video_time_text(void)
{
	return iw3_text_of(dd_view_of(state.block.video_time_buf, sizeof state.block.video_time_buf));
}

/* ---- Compare chrome ------------------------------------------------------------------------------------------ */

static bool photo_compare_available(const iw3_view_state* s)
{
	const iw3_item* a;
	const iw3_item* b;
	return !state.split_compare && iw3_items_active_pair(s, &a, &b) && !s->is_full_screen &&
	       a->kind == IW3_ITEM_IMAGE && b->kind == IW3_ITEM_IMAGE && iw3_text_ieq(a->path, state.displayed_path) &&
	       iw3_text_ieq(b->path, state.comparison_path) && iw3_items_displayed_image(&state) != NULL &&
	       state.comparison_image != NULL;
}

static float photo_compare_split_at(void)
{
	const ld_rectf b = state.block.view.bounds;
	const float x = state.photo_compare_pointer.x - b.x;
	return b.width > 2.0f ? fminf(fmaxf(x, 1.0f), b.width - 1.0f) / b.width : 0.5f;
}

static void release_photo_compare_capture(ui_view* view)
{
	if (view->window != NULL && view->capture == ID_MEDIA_VIEWER)
	{
		const ui_input lost = {.kind = UI_IN_CAPTURE_LOST};
		(void)ui_window_input(view->window, &lost);
	}
}

void iw3_items_paint_compare_chrome(const ui_paint_event* p, const iw3_view_state* s)
{
	if (p == NULL || !iw3_items_comparison_active(s))
	{
		return;
	}
	if (state.split_compare && !iw3_items_immersive_zoom(&state))
	{
		const int32_t w = p->pixels.right - p->pixels.left;
		const int32_t split_x = p->pixels.left +
		                        (int32_t)llround(iw3_clamp_f64(state.split_compare_pos, 0.0, 1.0) * (double)w);
		draw_list_fill_rect(p->rec, (ld_rect){split_x - 1, p->pixels.top, split_x + 1, p->pixels.bottom},
		                    draw_color_from_color32(UINT32_C(0xD8000000)));
	}
}

/* ---- Second-screen presentation sync ------------------------------------------------------------------------- */

void iw3_items_note_media_presentation(const iw3_image* image)
{
	state.presented_key = image != NULL ? iw3_hash_combine((uint64_t)(uintptr_t)image, state.image_generation) | 2u
	                                    : 0u;
	iw3_image_release(state.presented_image);
	state.presented_image = NULL;
	state.presented_photo_path = iw3_string_empty();
	iw3_frame_presentation_changed(image, false);
}

void iw3_items_update_presentation(iw3_view_state* s)
{
	if (s == NULL)
	{
		return;
	}
	const bool is_pic = state.displayed_kind == IW3_ITEM_IMAGE || state.displayed_kind == IW3_ITEM_VIDEO;
	const iw3_image* img = NULL;
	if (is_pic && !iw3_items_collage_active(s))
	{
		img = iw3_items_displayed_image(&state);
		if (state.displayed_kind == IW3_ITEM_IMAGE && state.full_image != NULL)
		{
			img = state.full_image;
		}
	}
	const uint64_t key = img != NULL ? iw3_hash_combine((uint64_t)(uintptr_t)img, state.image_generation) | 2u : 0u;
	if (key == state.presented_key)
	{
		return;
	}
	state.presented_key = key;
	const iw3_image* presented = state.displayed_kind == IW3_ITEM_IMAGE ? iw3_image_retain(img) : NULL;
	iw3_image_release(state.presented_image);
	state.presented_image = presented;
	state.presented_photo_path = presented != NULL ? state.displayed_path : iw3_string_empty();
	iw3_frame_presentation_changed(img, state.displayed_kind == IW3_ITEM_IMAGE);
	if (state.displayed_kind == IW3_ITEM_IMAGE && img != NULL && img != state.full_image)
	{
		iw3_items_request_full_image(s);
	}
}

const iw3_item* iw3_view_items_presentation_item(const iw3_view_state* s)
{
	const iw3_item* item = s != NULL && s->selected.items.count == 1 ? iw3_item_set_at(&s->selected, 0) : NULL;
	if (item == NULL || item->kind != state.displayed_kind || state.displayed_path.len == 0 ||
	    !iw3_text_ieq(item->path, state.displayed_path) ||
	    (item->kind == IW3_ITEM_IMAGE && !iw3_text_ieq(item->path, state.presented_photo_path)))
	{
		return NULL;
	}
	const iw3_item* live = iw3_listing_find(&s->listing, item->key);
	return live != NULL && live->kind == item->kind && iw3_text_ieq(live->path, item->path) ? live : item;
}

/* The window's own texture when it shows the same picture; else one of the presented picture's own, made once. */
bool iw3_view_items_presented_picture(dd_string source, draw_texture_ref* out_texture, ld_size* out_size,
                                      uint32_t* out_orientation)
{
	const iw3_image* img = state.presented_image;
	if (img == NULL || !iw3_text_ieq(source, state.presented_photo_path) ||
	    !iw3_text_ieq(source, state.displayed_path) || out_texture == NULL || out_size == NULL ||
	    out_orientation == NULL)
	{
		return false;
	}
	draw_texture_ref tex = {0};
	if (state.primary_tex_image == img && state.primary_tex.generation != 0)
	{
		iw3_view_items_drop_presented_picture();
		tex = state.primary_tex;
	}
	else
	{
		if (state.presented_tex_image != img || state.presented_tex.generation == 0)
		{
			iw3_view_items_drop_presented_picture();
			state.presented_tex = upload_texture_helper(iw3_image_view(img));
			state.presented_tex_image = state.presented_tex.generation != 0 ? iw3_image_retain(img) : NULL;
		}
		tex = state.presented_tex;
	}
	if (tex.generation == 0)
	{
		return false;
	}
	*out_texture = tex;
	*out_size = (ld_size){img->pixels.width, img->pixels.height};
	*out_orientation = (uint32_t)img->orientation;
	return true;
}

void iw3_view_items_drop_presented_picture(void)
{
	free_texture_helper(state.presented_tex);
	state.presented_tex = (draw_texture_ref){0};
	iw3_image_release(state.presented_tex_image);
	state.presented_tex_image = NULL;
}

void iw3_items_update_shown(iw3_view_state* s)
{
	(void)s;
	const bool shows_photo = state.displayed_kind == IW3_ITEM_IMAGE && iw3_items_displayed_image(&state) != NULL &&
	                         !iw3_items_media_preview(&state) && !iw3_items_retro_in_place(&state);
	ld_rectf shown = {0};
	bool has_shown = false;
	if (shows_photo && !iw3_zoom_view_state_is_fit(&state.primary_view.zoom))
	{
		const ld_rect dest = zoom_destination_rect(&state.primary_view.zoom, state.primary_view.bounds);
		const int32_t dw = dest.right - dest.left;
		const int32_t dh = dest.bottom - dest.top;
		if (dw > 0 && dh > 0)
		{
			const int32_t l = iw3_max_i32(state.primary_view.bounds.left, dest.left);
			const int32_t t = iw3_max_i32(state.primary_view.bounds.top, dest.top);
			const int32_t r = iw3_min_i32(state.primary_view.bounds.right, dest.right);
			const int32_t b = iw3_min_i32(state.primary_view.bounds.bottom, dest.bottom);
			if (r - l < dw - 1 || b - t < dh - 1)
			{
				shown = (ld_rectf){
					(float)(l - dest.left) / (float)dw,
					(float)(t - dest.top) / (float)dh,
					(float)iw3_max_i32(0, r - l) / (float)dw,
					(float)iw3_max_i32(0, b - t) / (float)dh,
				};
				has_shown = true;
			}
		}
	}
	const bool same = (has_shown == state.has_shown_told) &&
	                  (!has_shown ||
	                   (shown.x == state.shown_told.x && shown.y == state.shown_told.y &&
	                    shown.width == state.shown_told.width && shown.height == state.shown_told.height));
	if (same)
	{
		return;
	}
	state.has_shown_told = has_shown;
	state.shown_told = shown;
	iw3_frame_shown_changed(shown, has_shown);
}

void iw3_view_items_other_shown_set(ld_rectf part, bool has_part)
{
	state.other_shown = part;
	state.has_other_shown = has_part;
	if (ui_view_shown(&state.block.view))
	{
		ui_update(&state.block.view, ID_MEDIA_VIEWER);
	}
}

ld_rectf iw3_view_items_other_shown_frame(void)
{
	if (!state.has_other_shown || state.displayed_kind != IW3_ITEM_IMAGE)
	{
		return (ld_rectf){0};
	}
	const ld_rect dest = zoom_destination_rect(&state.primary_view.zoom, state.primary_view.bounds);
	const float dw = (float)(dest.right - dest.left);
	const float dh = (float)(dest.bottom - dest.top);
	return (ld_rectf){
		(float)dest.left + state.other_shown.x * dw,
		(float)dest.top + state.other_shown.y * dh,
		state.other_shown.width * dw,
		state.other_shown.height * dh,
	};
}

/* ---- Binding listing to UI_TILES ----------------------------------------------------------------------------- */

static const ui_tiles_details* gallery_detail_header(const iw3_listing* listing, iw3_item_kind kind)
{
	const iw3_detail_column_list wanted = iw3_detail_columns(kind);
	ui_tiles_details* const header = &detail_headers[kind].header;
	ui_tiles_detail_column* const columns = detail_headers[kind].columns;
	*header = (ui_tiles_details){.columns = columns,
	                             .count = (uint32_t)wanted.len,
	                             .descending = state.sort_ascending ? 0u : 1u,
	                             .height = 28,
	                             .flags = UI_TILES_DETAILS_WEIGHTED};
	for (size_t i = 0; i < wanted.len; ++i)
	{
		const iw3_detail_column col = wanted.p[i];
		const uint32_t field = detail_fields[col].field;
		uint64_t key = (UINT64_C(1) << 62) | ((uint64_t)kind << 4) | ((uint64_t)col + 1u);
		/* Item keys are full-width hashes. Keep this column's low bits when avoiding a record key. */
		while (iw3_hash_get(&listing->by_key, key, NULL))
		{
			key += UINT64_C(256);
		}
		columns[i] = (ui_tiles_detail_column){.key = key,
		                                      .field = field,
		                                      .children = col == IW3_DETAIL_COL_NAME ? 2 : 1,
		                                      .min_width = col == IW3_DETAIL_COL_NAME ? 180 : 84,
		                                      .weight = detail_fields[col].weight,
		                                      .flags = UI_TILES_DETAIL_SORT};
		if (detail_fields[col].sort == state.sort_field)
		{
			header->sort_field = field;
		}
	}
	return header;
}

static uint32_t gallery_color(iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_FOLDER: return UINT32_C(0xFF54D9FF);
	case IW3_ITEM_IMAGE: return UINT32_C(0xFF94DC80);
	case IW3_ITEM_VIDEO: return UINT32_C(0xFFFFB877);
	case IW3_ITEM_AUDIO: return UINT32_C(0xFFFF9FD2);
	case IW3_ITEM_DOCUMENT:
	case IW3_ITEM_OTHER:
	default: return UINT32_C(0xFFCCCCCC);
	}
}

static void rebuild_sections_and_bind(iw3_view_state* s)
{
	state.gallery_reveal_key = 0;
	unbind_fullscreen_strip();
	ui_unbind(&state.block.view, ID_ITEMS_TILES);
	if (state.sections.stride == 0)
	{
		iw3_array_init(&state.sections, sizeof(ui_section));
	}
	iw3_array_clear(&state.sections);

	const size_t group_count = s->listing.groups.count;
	for (size_t i = 0; i < group_count; ++i)
	{
		const iw3_item_group* g = (const iw3_item_group*)iw3_array_at(&s->listing.groups, i);
		const uint32_t bit = UINT32_C(1) << g->key.type;
		const bool is_detail = (state.detail_kinds & bit) != 0;
		ui_section* sec = iw3_array_push(&state.sections);
		if (sec == NULL)
		{
			iw3_log(iw3_cs("gallery sections"), dd_status_name(DD_NO_MEMORY));
			return;
		}
		*sec = (ui_section){.first = g->first,
		                    .count = g->count,
		                    .title = g->title,
		                    .icon = g->icon,
		                    .detail_template = is_detail ? IW3_GALLERY_DETAIL + g->key.type : 0,
		                    .key = (uint64_t)i + 1u,
		                    .details = is_detail ? gallery_detail_header(&s->listing, (iw3_item_kind)g->key.type)
		                                         : NULL};
		sec->actions[0] = (ui_section_action){.key = (UINT64_C(1) << 63) | sec->key,
		                                      .name = DD_STR("Toggle details"),
		                                      .icon = is_detail ? IW3_ICON_PHOTO : IW3_ICON_DETAILS,
		                                      .flags = UI_SECTION_ACTION_CHECKABLE |
		                                               (is_detail ? UI_SECTION_ACTION_CHECKED : 0)};
	}

	for (size_t i = 0; i < s->listing.items.count; ++i)
	{
		iw3_item* item = (iw3_item*)iw3_array_at(&s->listing.items, i);
		item->gallery_color = gallery_color(item->kind);
		if ((item->flags & IW3_ITEM_LAYOUT_ASPECT_KNOWN) != 0 && item->width > 0 && item->height > 0)
		{
			const bool swaps = dd_orientation_swaps_axes((dd_orientation)item->orientation);
			uint32_t lw = swaps ? item->height : item->width;
			uint32_t lh = swaps ? item->width : item->height;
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
	}

	state.block.tiles.zoom = (float)state.thumbnail_size;
	state.block.tiles.minimap = UI_TILES_MINIMAP_ADAPTIVE;
	state.block.tiles.gallery_selection = true;
	state.block.tiles.selection_pin_icon = IW3_ICON_PIN;
	state.block.tiles.selection_pin = s->pin_item_key;
	state.block.tiles.items.focus = s->focus_key;
	state.block.tiles.items.anchor = s->selection_anchor_key;

	ui_binding b;
	memset(&b, 0, sizeof b);
	b.fields = items_fields;
	b.field_count = (uint32_t)(sizeof items_fields / sizeof items_fields[0]);
	b.records = s->listing.items.p;
	b.count = (uint32_t)s->listing.items.count;
	b.stride = (uint32_t)sizeof(iw3_item);
	b.order = (const uint32_t*)s->listing.order.p;
	b.order_count = (uint32_t)s->listing.order.count;
	b.sections = (const ui_section*)state.sections.p;
	b.section_count = (uint32_t)state.sections.count;
	b.templates = gallery_templates;
	b.template_count = (uint32_t)(sizeof gallery_templates / sizeof gallery_templates[0]);
	b.generation = (uint32_t)s->listing.generation;

	const dd_status bound = ui_bind(&state.block.view, ID_ITEMS_TILES, b);
	if (bound != DD_OK)
	{
		iw3_log(iw3_cs("gallery binding"), dd_status_name(bound));
	}

	const bool empty = s->listing.order.count == 0;
	if (empty)
	{
		iw3_text_copy(dd_slice_of(state.block.items_empty_buf, sizeof state.block.items_empty_buf),
		              iw3_cs("empty folder"));
	}
	if (ui_view_shown(&state.block.view))
	{
		ui_show(&state.block.view, ID_ITEMS_EMPTY_LABEL, empty);
		ui_show(&state.block.view, ID_ITEMS_TILES, !empty);
	}
}

/* A viewer lays its picture out in its pixels, each edge rounded as the viewer rounds it: the zoom's fit and anchors
   are in the same pixels, from the viewer's top-left. Before the viewer is laid out, the view's whole area. */
ld_sizef iw3_view_viewer_port(const ui_view* view, const ui_control* ctl)
{
	if (view == NULL || ctl == NULL)
	{
		return (ld_sizef){0.0f, 0.0f};
	}
	const float scale = view->scale > 0.0f ? view->scale : 1.0f;
	ld_rectf b = ctl->bounds;
	if (b.width <= 0.0f || b.height <= 0.0f)
	{
		b = (ld_rectf){0.0f, 0.0f, view->bounds.width > 0.0f ? view->bounds.width : 1280.0f,
		               view->bounds.height > 0.0f ? view->bounds.height : 720.0f};
	}
	const float width = floorf((b.x + b.width) * scale + 0.5f) - floorf(b.x * scale + 0.5f);
	const float height = floorf((b.y + b.height) * scale + 0.5f) - floorf(b.y * scale + 0.5f);
	return (ld_sizef){width, height};
}

/* A viewer's state as a zoom: Fit, or its scale about its centre, which it keeps in the picture's pixels as shown. */
bool iw3_view_zoom_from_viewer(iw3_zoom_view_state* z, const ui_viewer_state* v)
{
	if (z == NULL || v == NULL || v->size.width <= 0 || v->size.height <= 0)
	{
		return false;
	}
	const bool sideways = dd_orientation_swaps_axes((dd_orientation)v->orientation);
	const float w = (float)(sideways ? v->size.height : v->size.width);
	const float h = (float)(sideways ? v->size.width : v->size.height);
	if (v->fit == UI_VIEWER_FIT)
	{
		iw3_zoom_view_state_fit(z);
	}
	else
	{
		iw3_zoom_view_state_set_explicit(z, v->fit == UI_VIEWER_ACTUAL ? 1.0 : (double)v->zoom,
		                                 (ld_pointf){v->centre.x / w, v->centre.y / h});
	}
	return true;
}

static ld_rect viewer_port(const ui_control* ctl)
{
	const ld_sizef port = iw3_view_viewer_port(&state.block.view, ctl);
	return (ld_rect){0, 0, (int32_t)port.width, (int32_t)port.height};
}

/* The pictures' viewports: the zoom viewer's across the view while zoomed, else the media pane's. A viewport that
   moved keeps each zoom's fit for its picture there. Whether either moved. */
static bool sync_view_bounds(bool zoomed)
{
	const ld_rect normal = viewer_port(&state.block.media_viewer.control);
	const ld_rect bounds = zoomed ? viewer_port(&state.block.zoom_viewer.control) : normal;
	iw3_canvas_image_view* const views[] = {&state.primary_view, &state.comparison_view};
	bool moved = false;
	for (size_t i = 0; i < sizeof views / sizeof views[0]; ++i)
	{
		iw3_canvas_image_view* v = views[i];
		if (!zoomed)
		{
			v->normal_bounds = normal;
		}
		if (memcmp(&v->bounds, &bounds, sizeof bounds) != 0)
		{
			v->bounds = bounds;
			moved = true;
			if (v->source_width > 0 && v->source_height > 0)
			{
				zoom_set_source_rect(&v->zoom, (ld_size){v->source_width, v->source_height}, bounds);
			}
		}
	}
	return moved;
}

static float monitor_height_limit(void)
{
	const float height = state.block.view.bounds.height;
	return fmaxf(180.0f, height * 0.5f - 24.0f);
}

static float audio_monitor_ratio(float width)
{
	if (iw3_items_retro_in_place(&state))
	{
		const float target = width > 0.0f ? fminf(0.85f, fmaxf(320.0f, monitor_height_limit()) / width) : 0.75f;
		return target > 0.45f ? target : 0.75f;
	}
	const float aspect = 9.0f / 16.0f;
	return width > 0.0f ? fminf(aspect, monitor_height_limit() / width) : aspect;
}

static void sync_monitor_fit(const iw3_view_state* s)
{
	float ratio = 0.0f;
	state.block.media_monitor.height_extra = 0.0f;
	if (iw3_retro_is_commodore(state.displayed_path))
	{
		ratio = 1.0f;
		state.block.media_monitor.height_extra = state.block.view.bounds.height;
	}
	else if (s != NULL && s->is_full_screen)
	{
		ratio = 9.0f / 16.0f;
		if (state.displayed_kind == IW3_ITEM_AUDIO)
		{
			state.block.media_monitor.height_extra = state.block.view.bounds.height;
		}
	}
	else if (state.block.media_switch.shown == 4u &&
	         (state.displayed_kind == IW3_ITEM_AUDIO || iw3_items_retro_in_place(&state)))
	{
		const ui_scroll_state* const pane = &state.block.media_scroll;
		const float width = (float)pane->scroll.content.width - 2.0f * ITEMS_MEDIA_PAD;
		ratio = audio_monitor_ratio(width);
	}
	state.block.media_monitor.height_per_width = ratio;
}

static void fullscreen_timer(uint32_t id, uint32_t ms)
{
	const dd_status status = ui_view_timer(&state.block.view, id, ms);
	if (status != DD_OK)
	{
		iw3_log(iw3_cs("fullscreen controls timer"), dd_status_name(status));
	}
}

static bool fullscreen_has_capture(void)
{
	const uint32_t id = state.block.view.capture;
	return id == ID_FULLSCREEN_SCRUBBER || id == ID_FULLSCREEN_STRIP || id == ID_FULLSCREEN_SPLIT;
}

static void cancel_fullscreen_capture(void)
{
	ui_view* const view = &state.block.view;
	state.block.fullscreen_scrubber.dragging = 0;
	if (view->window != NULL && fullscreen_has_capture())
	{
		const ui_input lost = {.kind = UI_IN_CAPTURE_LOST};
		(void)ui_window_input(view->window, &lost);
	}
}

static void unbind_fullscreen_strip(void)
{
	if (state.fullscreen_strip_bound)
	{
		state.fullscreen_strip_bound = false;
		cancel_fullscreen_capture();
		ui_unbind(&state.block.view, ID_FULLSCREEN_STRIP);
	}
	thumb_cache_set_ranges(state.thumb_gallery_range, (ui_range){0});
}

static void fullscreen_visibility(void)
{
	ui_view* const view = &state.block.view;
	const bool show = state.fullscreen_overlay && state.fullscreen_overlay_visible;
	const bool desc = show && state.block.desc_body_buf[0] != '\0';
	const bool props = show && state.fullscreen_properties_bound;
	const bool photo = show && state.displayed_kind == IW3_ITEM_IMAGE;
	const bool transport = show && state.fullscreen_transport;
	const bool strip = show && state.fullscreen_strip_bound && !state.fullscreen_strip_hidden;
	ui_show(view, ID_FULLSCREEN_LEFT_GROUND, desc);
	ui_show(view, ID_FULLSCREEN_DESC, desc);
	ui_show(view, ID_FULLSCREEN_CENTRE_GROUND, show);
	ui_show(view, ID_FULLSCREEN_TITLE, show && state.block.selection_form_title_buf[0] != '\0');
	ui_show(view, ID_FULLSCREEN_ZOOM, photo);
	ui_show(view, ID_FULLSCREEN_INFO, transport && state.fullscreen_audio_key != 0);
	ui_show(view, ID_FULLSCREEN_SLIDESHOW, show);
	ui_show(view, ID_FULLSCREEN_EXIT, show);
	ui_show(view, ID_FULLSCREEN_ROTATE_LEFT, photo);
	ui_show(view, ID_FULLSCREEN_ROTATE_RIGHT, photo);
	ui_show(view, ID_FULLSCREEN_PROPS, props);
	ui_show(view, ID_FULLSCREEN_PLAY, transport);
	ui_show(view, ID_FULLSCREEN_TIME, transport && view->bounds.width >= 720.0f);
	ui_show(view, ID_FULLSCREEN_TOTAL, transport && view->bounds.width >= 720.0f);
	ui_show(view, ID_FULLSCREEN_SCRUBBER, transport);
	ui_show(view, ID_FULLSCREEN_OPTIONS, transport);
	if (strip || !state.fullscreen_overlay || state.fullscreen_strip_hidden || !state.fullscreen_strip_bound)
	{
		ui_show(view, ID_FULLSCREEN_SPLIT, strip);
	}
	ui_show(view, ID_FULLSCREEN_STRIP, strip);
	thumb_cache_set_ranges(state.thumb_gallery_range, state.thumb_strip_range);
}

void iw3_items_fullscreen_properties_changed(bool bound)
{
	state.fullscreen_properties_bound = bound;
	ui_update(&state.block.view, ID_FULLSCREEN_TITLE);
	ui_update(&state.block.view, ID_FULLSCREEN_DESC);
	fullscreen_visibility();
}

static void reveal_fullscreen_controls(void)
{
	state.fullscreen_overlay_visible = true;
	fullscreen_timer(IW3_TIMER_FULLSCREEN_RAIL, 0);
	fullscreen_visibility();
	fullscreen_timer(IW3_TIMER_FULLSCREEN_REST, state.fullscreen_audio_key != 0 ? 0 : IW3_FULLSCREEN_REST_MS);
}

static void sync_fullscreen_strip(iw3_view_state* s, uint64_t key, bool changed)
{
	static const ui_field fields[] = {
		{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_item, key)},
		{.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_item, title)},
		{.use = UI_USE_ASPECT, .type = UI_TYPE_WH32, .at = offsetof(iw3_item, layout_width)},
	};
	static const ui_def strip_rows[] = {
		{.kind = UI_COLUMN, .children = 1, .pad = 1, .align = UI_ALIGN_STRETCH},
		{.kind = UI_PICTURE, .grow = 1, .field = IW3_GALLERY_ASPECT_FIELD, .style = UI_PICTURE_ICON_FALLBACK},
	};
	static const ui_template tile = {strip_rows, 2, 70, 64};
	ui_view* const view = &state.block.view;
	if (!state.fullscreen_overlay || s == NULL || s->listing.order.count == 0)
	{
		unbind_fullscreen_strip();
		return;
	}
	if (!state.fullscreen_strip_bound || state.fullscreen_listing_generation != s->listing.generation)
	{
		unbind_fullscreen_strip();
		uint32_t count;
		uint32_t order_count;
		if (!dd_size_to_u32(s->listing.items.count, &count) || !dd_size_to_u32(s->listing.order.count, &order_count))
		{
			iw3_log(iw3_cs("fullscreen filmstrip binding"), dd_status_name(DD_LIMIT));
			return;
		}
		const ui_binding binding = {
			.fields = fields,
			.field_count = sizeof fields / sizeof fields[0],
			.records = s->listing.items.p,
			.count = count,
			.stride = sizeof(iw3_item),
			.order = (const uint32_t*)s->listing.order.p,
			.order_count = order_count,
			.templates = &tile,
			.template_count = 1,
			.generation = (uint32_t)s->listing.generation,
		};
		const dd_status status = ui_bind(view, ID_FULLSCREEN_STRIP, binding);
		if (status != DD_OK)
		{
			iw3_log(iw3_cs("fullscreen filmstrip binding"), dd_status_name(status));
			return;
		}
		state.fullscreen_listing_generation = s->listing.generation;
		state.fullscreen_strip_bound = true;
		changed = true;
	}
	if (changed)
	{
		state.block.fullscreen_strip.items.focus = key;
		state.block.fullscreen_strip.items.anchor = key;
		ui_changed(view, ID_FULLSCREEN_STRIP, 0);
	}
}

void iw3_items_rebuild_layout(iw3_view_state* s)
{
	if (!ui_view_shown(&state.block.view))
	{
		return;
	}

	const bool zoom_imm = iw3_items_immersive_zoom(&state);
	const bool photo_compare = !zoom_imm && photo_compare_available(s);
	if (state.holding_photo_compare && !photo_compare)
	{
		state.holding_photo_compare = false;
		release_photo_compare_capture(&state.block.view);
	}
	const bool holding = state.holding_photo_compare;
	const bool fullscreen = s != NULL && s->is_full_screen;
	const iw3_item* one = s != NULL && s->selected.items.count == 1 ? iw3_item_set_at(&s->selected, 0) : NULL;
	const bool single = one != NULL && one->kind != IW3_ITEM_FOLDER && iw3_text_ieq(one->path, state.displayed_path);
	const bool video = single && one->kind == IW3_ITEM_VIDEO && iw3_items_media_preview(&state);
	const bool photo = single && one->kind == IW3_ITEM_IMAGE && !iw3_items_retro_in_place(&state);
	const bool audio = fullscreen && single && one->kind == IW3_ITEM_AUDIO && iw3_items_media_preview(&state);
	const bool comparison = iw3_items_comparison_active(s) && !comparing_kind(s, IW3_ITEM_AUDIO);
	const bool photo_comparison = comparison && !iw3_items_comparing_videos(s);
	const uint64_t audio_key = audio ? one->key : 0;
	const bool audio_changed = state.fullscreen_audio_key != audio_key;
	if (audio_changed)
	{
		state.fullscreen_audio_key = audio_key;
		state.audio_details = false;
	}
	const bool overlay = fullscreen && !zoom_imm && !holding && !comparison &&
	                     (photo || video || (audio && !state.audio_details));
	const bool transport = overlay && (video || (audio && state.block.view.bounds.width >= 720.0f));
	const bool entering_overlay = overlay && !state.fullscreen_overlay;
	const uint64_t overlay_key = overlay ? one->key : 0;
	const bool replacing = overlay_key != state.fullscreen_key ||
	                       state.fullscreen_image_generation != state.image_generation;
	if (overlay != state.fullscreen_overlay || (overlay && replacing) || transport != state.fullscreen_transport)
	{
		state.fullscreen_key = 0;
		cancel_fullscreen_capture();
		state.fullscreen_overlay = overlay;
		state.fullscreen_transport = transport;
		state.fullscreen_key = overlay_key;
		state.fullscreen_image_generation = state.image_generation;
		if (!overlay)
		{
			state.fullscreen_overlay_visible = false;
			fullscreen_timer(IW3_TIMER_FULLSCREEN_REST, 0);
			fullscreen_timer(IW3_TIMER_FULLSCREEN_RAIL, 0);
		}
	}
	const bool across_client = zoom_imm || holding || (fullscreen && photo_comparison) || (overlay && !audio);
	const bool entering_zoom = zoom_imm && state.block.root_switch.shown == 0;
	state.block.root_switch.shown = across_client ? 1u : 0u;
	state.block.fullscreen_media.shown = overlay && video ? 1u : 0u;
	ui_update(&state.block.view, ID_FULLSCREEN_MEDIA);
	ui_update(&state.block.view, ID_ROOT_SWITCH);
	if (!holding)
	{
		(void)sync_view_bounds(across_client);
	}

	sync_fullscreen_strip(s, overlay_key, replacing);
	if (entering_overlay || (overlay && audio_changed))
	{
		reveal_fullscreen_controls();
	}
	else
	{
		fullscreen_visibility();
	}
	if (state.fullscreen_strip_bound && (entering_overlay || replacing))
	{
		ui_reveal(&state.block.view, ID_FULLSCREEN_STRIP, overlay_key);
	}
	ui_show(&state.block.view, ID_ITEMS_PANE,
	        state.mode == IW3_ITEM_MODE_ITEMS && !across_client &&
	            (!fullscreen || (!overlay && state.fullscreen_thumbnails_expanded)));
	thumb_cache_set_ranges(state.thumb_gallery_range, state.thumb_strip_range);

	/* Update media switch child */
	const bool video_pair = comparison && iw3_items_comparing_videos(s);
	ui_show(&state.block.view, ID_VIDEO_PAIR_SPACE, video_pair);
	const iw3_item* a;
	const iw3_item* b;
	const bool has_frames = video_pair && pair_video_frames[0] != NULL && iw3_items_active_pair(s, &a, &b) &&
	                        dd_string_eq(a->path, pair_preview.wanted.paths[0]) &&
	                        dd_string_eq(b->path, pair_preview.wanted.paths[1]);
	uint32_t media_child = 0; /* ID_MEDIA_NONE */
	if (single && iw3_items_media_preview(&state))
	{
		media_child = one->kind == IW3_ITEM_VIDEO ? 2u : 4u; /* video or monitor/visualizer */
	}
	else if (iw3_items_collage_active(s))
	{
		media_child = 3u;
		state.block.media_collage.wants = UI_CANVAS_POINTER;
	}
	else if (single && iw3_items_retro_in_place(&state))
	{
		media_child = 4u;
	}
	else if (single && (state.displayed_kind == IW3_ITEM_DOCUMENT || state.displayed_kind == IW3_ITEM_OTHER))
	{
		media_child = 0u; /* Document preview renders directly in ID_BELOW_SECTION */
	}
	else if (video_pair || ((single || comparison) && iw3_items_displayed_image(&state) != NULL))
	{
		media_child = 1u; /* ID_MEDIA_VIEWER */
	}
	state.block.media_switch.shown = media_child;
	if (media_child == 3u)
	{
		arrange_collage();
	}
	const bool reader = single && media_child == 0 &&
	                    (state.displayed_kind == IW3_ITEM_DOCUMENT || state.displayed_kind == IW3_ITEM_OTHER);
	ui_show(&state.block.view, ID_BELOW_SECTION, reader);
	if (audio || audio_changed)
	{
		iw3_items_update_transport(s);
	}
	sync_monitor_fit(s);
	if (state.block.below_hex.bytes.bytes.len != 0)
	{
		state.block.below_hex.bytes.row = iw3_preview_hex_row(state.block.below_section.control.bounds.width);
		ui_update(&state.block.view, ID_BELOW_HEX);
	}
	ui_show(&state.block.view, ID_MEDIA_SWITCH, media_child != 0 && !(audio && state.audio_details));
	ui_update(&state.block.view, ID_MEDIA_SWITCH);

	const iw3_image* disp = has_frames ? pair_video_frames[0] : iw3_items_displayed_image(&state);
	if (disp != NULL)
	{
		if (state.primary_tex.generation == 0 || state.primary_tex_image != disp)
		{
			if (state.primary_tex.generation != 0)
			{
				free_texture_helper(state.primary_tex);
			}
			state.primary_tex = upload_texture_helper(iw3_image_view(disp));
			iw3_image_release(state.primary_tex_image);
			state.primary_tex_image = state.primary_tex.generation != 0 ? iw3_image_retain(disp) : NULL;
		}
		state.block.media_viewer.texture = state.primary_tex;
		state.block.media_viewer.size = !has_frames && state.primary_view.source_width > 0 &&
		                                        state.primary_view.source_height > 0
		                                    ? (ld_size){state.primary_view.source_width,
		                                                state.primary_view.source_height}
		                                    : (ld_size){disp->pixels.width, disp->pixels.height};
		state.block.media_viewer.orientation = disp->orientation;
		state.block.media_viewer.pending = state.decode_pending ? 1u : 0u;
		state.block.zoom_viewer.texture = state.primary_tex;
		state.block.zoom_viewer.size = state.block.media_viewer.size;
		state.block.zoom_viewer.orientation = disp->orientation;
		state.block.zoom_viewer.pending = state.block.media_viewer.pending;
	}
	else if (video_pair)
	{
		state.block.media_viewer.texture = (draw_texture_ref){0};
		state.block.media_viewer.size = (ld_size){0};
		state.block.media_viewer.pending = 1u;
	}
	const iw3_image* other = has_frames ? pair_video_frames[1] : comparison ? state.comparison_image : NULL;
	if (other != state.comparison_tex_image)
	{
		free_texture_helper(state.comparison_tex);
		state.comparison_tex = other != NULL ? upload_texture_helper(iw3_image_view(other)) : (draw_texture_ref){0};
		iw3_image_release(state.comparison_tex_image);
		state.comparison_tex_image = state.comparison_tex.generation != 0 ? iw3_image_retain(other) : NULL;
	}
	ui_viewer_state* const viewer = across_client ? &state.block.zoom_viewer : &state.block.media_viewer;
	const iw3_zoom_view_state* const zoom = &state.primary_view.zoom;
	const double fit = zoom_fit_scale_rect(zoom, state.primary_view.bounds);
	if (iw3_zoom_view_state_is_fit(zoom) || iw3_zoom_view_state_is_carried_fit(zoom))
	{
		viewer->fit = UI_VIEWER_FIT;
		viewer->zoom = (float)zoom->scale;
	}
	else
	{
		/* Fit width and fill are scales the model works out for the viewer's pixels: each shows as that zoom. */
		viewer->fit = UI_VIEWER_ZOOM;
		viewer->zoom = (float)iw3_zoom_view_state_effective_scale(zoom, fit);
	}
	const ld_pointf centre = iw3_zoom_view_state_center(zoom);
	const bool sideways = dd_orientation_swaps_axes((dd_orientation)viewer->orientation);
	viewer->centre = (ld_pointf){centre.x * (float)(sideways ? viewer->size.height : viewer->size.width),
	                             centre.y * (float)(sideways ? viewer->size.width : viewer->size.height)};
	viewer->smooth = 1u;
	viewer->other = state.comparison_tex;
	viewer->compare = comparison ? (state.split_compare || holding ? UI_COMPARE_SPLIT : UI_COMPARE_SIDE)
	                             : UI_COMPARE_NONE;
	viewer->split = holding ? photo_compare_split_at() : (float)state.split_compare_pos;
	if (holding)
	{
		viewer->fit = UI_VIEWER_FIT;
	}
	if (other != NULL)
	{
		viewer->other_size = (ld_size){other->pixels.width, other->pixels.height};
		viewer->other_orientation = other->orientation;
	}
	if (zoom_imm)
	{
		iw3_zoom_nav_sync(&state.zoom_nav, &state.block.view, ID_ZOOM_VIEWER, &state.block.zoom_viewer,
		                  iw3_view_items_can_zoom() && !comparison, iw3_zoom_view_state_is_magnified(zoom, fit),
		                  state.temporary_zoom, false, 0.0f);
	}
	else
	{
		iw3_zoom_nav_clear(&state.zoom_nav, &state.block.zoom_viewer);
	}
	ui_update(&state.block.view, across_client ? ID_ZOOM_VIEWER : ID_MEDIA_VIEWER);
	if (!across_client)
	{
		viewer->overlay = photo_compare && viewer->texture.generation != 0 && viewer->other.generation != 0;
		viewer->hold_cursor = UI_CURSOR_SIZE_H;
	}
	if (entering_zoom)
	{
		if (comparison && iw3_items_active_pair(s, &a, &b))
		{
			iw3_items_request_comparison_image(s, b->key);
		}
		iw3_frame_focus_view();
	}
}

static void items_end_photo_compare(iw3_view_state* s)
{
	state.holding_photo_compare = false;
	iw3_items_rebuild_layout(s);
	(void)ui_focus(&state.block.view, ID_MEDIA_VIEWER);
}

static bool items_cancel_photo_compare(iw3_view_state* s)
{
	if (!state.holding_photo_compare)
	{
		return false;
	}
	items_end_photo_compare(s);
	release_photo_compare_capture(&state.block.view);
	return true;
}

static void items_photo_compare_pointer(iw3_view_state* s, ui_view* view, const ui_input* in)
{
	const ld_rectf b = state.block.media_viewer.control.bounds;
	if (in->kind == UI_IN_POINTER_MOVE || in->kind == UI_IN_POINTER_DOWN || in->kind == UI_IN_POINTER_UP)
	{
		state.photo_compare_pointer = (ld_pointf){in->at.x + b.x + view->bounds.x, in->at.y + b.y + view->bounds.y};
	}
	if (state.holding_photo_compare)
	{
		if (in->kind == UI_IN_CAPTURE_LOST || (in->kind == UI_IN_POINTER_UP && in->button == UI_POINTER_LEFT))
		{
			items_end_photo_compare(s);
		}
		else if (in->kind == UI_IN_POINTER_MOVE)
		{
			state.block.zoom_viewer.split = photo_compare_split_at();
			ui_update(view, ID_ZOOM_VIEWER);
		}
	}
	else if (in->kind == UI_IN_POINTER_DOWN && in->button == UI_POINTER_LEFT && state.block.media_viewer.overlay &&
	         !iw3_items_immersive_zoom(&state) && photo_compare_available(s))
	{
		/* The fitted viewer keeps the pointer while the full-client viewer has focus and draws the split. */
		iw3_view_items_set_slideshow(s, false);
		state.holding_photo_compare = true;
		iw3_items_rebuild_layout(s);
		(void)ui_focus(view, ID_ZOOM_VIEWER);
	}
	else
	{
		ui_update(view, ID_MEDIA_VIEWER);
	}
}

void iw3_items_show_selection(iw3_view_state* s)
{
	if (s == NULL)
	{
		return;
	}
	switch (current_display_form(s))
	{
	case IW3_DISPLAY_FORM_COMPARISON:
	{
		const iw3_item* a;
		const iw3_item* b;
		if (iw3_items_active_pair(s, &a, &b) && a->kind != IW3_ITEM_AUDIO)
		{
			if (!iw3_text_ieq(state.displayed_path, a->path))
			{
				(void)iw3_items_load(s, a->path);
			}
			if (!iw3_text_ieq(state.comparison_path, b->path))
			{
				iw3_image_release(state.comparison_image);
				state.comparison_image = NULL;
				state.comparison_full = false;
				iw3_zoom_view_state_fit(&state.comparison_view.zoom);
				state.comparison_view.source_width = (int32_t)b->width;
				state.comparison_view.source_height = (int32_t)b->height;
				zoom_set_source_rect(&state.comparison_view.zoom,
				                     (ld_size){state.comparison_view.source_width, state.comparison_view.source_height},
				                     state.comparison_view.bounds);
				state.active_comparison = false;
			}
			iw3_items_rebuild_layout(s);
			iw3_items_request_comparison_image(s, b->key);
		}
		break;
	}
	case IW3_DISPLAY_FORM_SUMMARY:
	case IW3_DISPLAY_FORM_NONE: break;
	case IW3_DISPLAY_FORM_PHOTO:
	case IW3_DISPLAY_FORM_MEDIA:
	case IW3_DISPLAY_FORM_FOLDER:
	case IW3_DISPLAY_FORM_FILE:
		if (s->selected.items.count == 0)
		{
			iw3_items_open_player(s, iw3_items_plays_on_open(&state));
		}
		else
		{
			const iw3_item* first = iw3_item_set_at(&s->selected, 0);
			if (!iw3_text_ieq(state.displayed_path, first->path))
			{
				(void)iw3_items_load(s, first->path);
			}
			else
			{
				iw3_items_open_player(s, iw3_items_plays_on_open(&state));
			}
		}
		break;
	}
	iw3_items_restart_compared_videos(s);
}

void iw3_items_sync_rename_capability(void)
{
	const iw3_view_state* const s = state.view_state;
	const iw3_item* const item = s != NULL && s->selected.items.count == 1 ? iw3_item_set_at(&s->selected, 0) : NULL;
	/* With multiple selected, F2 must reach the pattern-rename command, not the focused tile. */
	if (item != NULL && item->key == s->focus_key && !iw3_app_state_get()->file_operation_active)
	{
		state.block.tiles.control.flags &= ~(uint32_t)UI_READ_ONLY;
	}
	else
	{
		state.block.tiles.control.flags |= UI_READ_ONLY;
	}
}

void iw3_items_notify_selection(iw3_view_state* s)
{
	iw3_items_sync_rename_capability();
	validate_selection_pin(s);
	if (!comparing_kind(s, IW3_ITEM_IMAGE))
	{
		state.split_compare = false;
	}
	if (!photo_selection(s) && s->selected.items.count != 0)
	{
		state.temporary_zoom = false;
		iw3_zoom_view_state_fit(&state.primary_view.zoom);
	}
	if (ui_view_shown(&state.block.view) && state.panel_selection_generation != s->selection_generation)
	{
		state.panel_selection_generation = s->selection_generation;
		state.block.media_scroll.scroll.offset = (ui_scroll_point){0};
		ui_update(&state.block.view, ID_MEDIA_SCROLL);
	}
	state.gallery_reveal_key = 0;
	if (state.slideshow && !state.stepping_slideshow)
	{
		iw3_view_items_set_slideshow(s, false);
	}
	iw3_items_show_selection(s);
	if (!iw3_items_media_preview(&state))
	{
		(void)iw3_view_items_stop_media(s);
	}
	iw3_items_rebuild_properties(s);
	rebuild_collage(s);
	iw3_items_rebuild_layout(s);
	iw3_items_update_transport(s);
	iw3_frame_sync_presentation(s);
}

/* ---- Zoom ---------------------------------------------------------------------------------------------------- */

void iw3_items_step_zoom(iw3_view_state* s, int32_t direction, ld_pointf focus)
{
	iw3_canvas_image_view* v = iw3_items_active_view(&state);
	const ld_rect viewport = v->bounds;
	double fit = zoom_fit_scale_rect(&v->zoom, viewport);
	if (direction < 0 && !s->is_full_screen && v->normal_bounds.right > v->normal_bounds.left &&
	    v->normal_bounds.bottom > v->normal_bounds.top)
	{
		/* Do not step below the fitted size in the pane the picture is returning to. */
		fit = fmax(fit, zoom_fit_scale_rect(&v->zoom, v->normal_bounds));
	}
	iw3_zoom_view_state_step(&v->zoom, direction, fit, v->zoom.source, rect_sizef(viewport), focus);
	if (!iw3_zoom_view_state_is_fit(&v->zoom))
	{
		const iw3_item* a;
		const iw3_item* b;
		if (state.active_comparison && iw3_items_active_pair(s, &a, &b))
		{
			iw3_items_request_comparison_image(s, b->key);
		}
		else
		{
			iw3_items_request_full_image(s);
		}
	}
	iw3_items_rebuild_layout(s);
	iw3_items_update_shown(s);
	iw3_frame_display_changed();
}

/* ---- Zoom navigator ------------------------------------------------------------------------------------------ */

static ld_rectf zoom_nav_union(ld_rectf a, ld_rectf b)
{
	if (a.width <= 0.0f || a.height <= 0.0f)
	{
		return b;
	}
	if (b.width <= 0.0f || b.height <= 0.0f)
	{
		return a;
	}
	const float x0 = fminf(a.x, b.x);
	const float y0 = fminf(a.y, b.y);
	const float x1 = fmaxf(a.x + a.width, b.x + b.width);
	const float y1 = fmaxf(a.y + a.height, b.y + b.height);
	return (ld_rectf){x0, y0, x1 - x0, y1 - y0};
}

/* Pinned, the navigator stays; else it shows while the pointer moved in the last five seconds. */
static float zoom_nav_target(void)
{
	if (iw3_setting()->zoom_navigator == IW3_ZOOM_NAVIGATOR_MODE_PINNED)
	{
		return 1.0f;
	}
	return pf_idle_seconds() < 5.0 ? 1.0f : 0.0f;
}

/* The navigator is the viewer's hold while it can be seen, so the picture under it takes none of the pointer there.
   Faded out, the picture has all of it again. */
static void zoom_nav_hold(const iw3_zoom_nav* nav, ui_viewer_state* v)
{
	v->hold = nav->shown && nav->alpha.val > 0.01f ? zoom_nav_union(nav->layout.label, nav->layout.panel)
	                                               : (ld_rectf){0.0f, 0.0f, 0.0f, 0.0f};
}

void iw3_zoom_nav_clear(iw3_zoom_nav* nav, ui_viewer_state* v)
{
	if (nav != NULL)
	{
		*nav = (iw3_zoom_nav){0};
	}
	if (v != NULL)
	{
		v->hold = (ld_rectf){0.0f, 0.0f, 0.0f, 0.0f};
		v->hold_cursor = UI_CURSOR_ARROW;
		v->overlay = false;
	}
}

void iw3_zoom_nav_sync(iw3_zoom_nav* nav, ui_view* view, uint32_t viewer_id, ui_viewer_state* v, bool can_zoom,
                       bool magnified, bool inspect, bool other_screen, float top)
{
	if (nav == NULL || v == NULL)
	{
		return;
	}
	bool shown = false;
	bool inspecting = false;
	if (can_zoom && iw3_setting()->zoom_navigator != IW3_ZOOM_NAVIGATOR_MODE_OFF)
	{
		inspecting = ui_viewer_inspecting(view, viewer_id) || (!other_screen && inspect);
		shown = inspecting || magnified;
	}
	if (!shown)
	{
		iw3_zoom_nav_clear(nav, v);
		return;
	}
	const bool was_shown = nav->shown;
	nav->shown = true;
	nav->inspect = inspecting;
	nav->other_screen = other_screen;
	nav->top = fmaxf(0.0f, top);
	nav->readout_only = inspecting || other_screen;
	v->overlay = true;
	const float target = zoom_nav_target();
	if (was_shown)
	{
		iw3_animate_alpha_set_target(&nav->alpha, target);
	}
	else
	{
		/* Shown at once as the zoom starts, it fades as the pointer rests. */
		iw3_animate_alpha_reset(&nav->alpha, 1.0f, target);
	}
	zoom_nav_hold(nav, v);
}

void iw3_zoom_nav_tick(iw3_zoom_nav* nav, ui_view* view, uint32_t viewer_id, ui_viewer_state* v)
{
	if (nav == NULL || v == NULL || !nav->shown)
	{
		return;
	}
	iw3_animate_alpha_set_target(&nav->alpha, zoom_nav_target());
	if (iw3_animate_alpha_step(&nav->alpha))
	{
		zoom_nav_hold(nav, v);
		ui_update(view, viewer_id);
	}
}

/* The painter lays out in the canvas's dips; the hold and the pointer are in the viewer's, from its top-left. */
static void zoom_nav_shift(iw3_zoom_overlay_layout* l, float dx, float dy)
{
	ld_rectf* parts[] = {&l->label, &l->panel, &l->navigator, &l->fit, &l->out, &l->actual, &l->in, &l->options};
	for (size_t i = 0; i < sizeof parts / sizeof parts[0]; ++i)
	{
		if (parts[i]->width > 0.0f && parts[i]->height > 0.0f)
		{
			parts[i]->x += dx;
			parts[i]->y += dy;
		}
	}
}

void iw3_zoom_nav_paint(iw3_zoom_nav* nav, const ui_paint_event* p, ui_viewer_state* v, int32_t percent)
{
	if (nav == NULL || p == NULL || v == NULL || !nav->shown || p->rec == NULL || p->text == NULL)
	{
		return;
	}
	const float scale = p->scale > 0.0f ? p->scale : 1.0f;
	const ld_rectf bounds = {(float)p->pixels.left / scale, (float)p->pixels.top / scale,
	                         (float)(p->pixels.right - p->pixels.left) / scale,
	                         (float)(p->pixels.bottom - p->pixels.top) / scale};
	/* The small picture is stored as the viewer's is, and shown turned as the viewer turns it. */
	const iw3_zoom_overlay_params params = {
		.scale_percent = nav->inspect ? (int32_t)lroundf(v->part_scale * 100.0f) : percent,
		.readout_only = nav->readout_only,
		.alpha = nav->alpha.val,
		.shown_fraction = v->part,
		.zoom_texture = v->texture,
		.zoom_tex_dims = v->size,
		.zoom_tex_orientation = (dd_orientation)v->orientation,
		.navigator_dip = 0,
		.hover = nav->hover,
		.pressed = nav->pressed,
	};
	const ld_rectf room = {bounds.x, bounds.y + nav->top, bounds.width, fmaxf(0.0f, bounds.height - nav->top)};
	iw3_draw_zoom_overlay(p, iw3_theme_current(), iw3_monitor_font_dialog(p->text, scale),
	                      iw3_monitor_font_icon(p->text, scale), room, &params, &nav->layout);
	zoom_nav_shift(&nav->layout, -bounds.x, -bounds.y);
	zoom_nav_hold(nav, v);
}

/* The navigator's picture pressed or dragged over: the zoom centres on that point of the picture, as near it as the
   picture's edges let it. Not while a press inspects the picture. */
static void zoom_nav_centre(const iw3_zoom_nav* nav, const ui_view* view, const ui_viewer_state* v, iw3_view_state* s,
                            ld_pointf at)
{
	const ld_rectf n = nav->layout.navigator;
	if (n.width <= 0.0f || n.height <= 0.0f || nav->inspect || (nav->other_screen && s == NULL))
	{
		return;
	}
	iw3_zoom_view_state* z = nav->other_screen ? &s->common_display_state.other_zoom
	                                           : &iw3_items_active_view(&state)->zoom;
	const ld_sizef port = iw3_view_viewer_port(view, &v->control);
	/* A viewer never enlarges a picture to fit it. */
	const double fit = iw3_zoom_fit_scale(z->source, port, false);
	iw3_zoom_view_state_set_center(z, iw3_zoom_navigator_center((ld_pointf){at.x - n.x, at.y - n.y},
	                                                            (ld_sizef){n.width, n.height}));
	iw3_zoom_view_state_pan_source(z, (ld_pointf){0.0f, 0.0f}, z->source, port, fit);
	if (!nav->other_screen)
	{
		iw3_items_rebuild_layout(s);
		iw3_items_update_shown(s);
	}
}

/* A button released over itself. */
static void zoom_nav_act(const iw3_zoom_nav* nav, ui_view* view, uint32_t viewer_id, const ui_viewer_state* v,
                         iw3_view_state* s, iw3_zoom_part part)
{
	if (nav->readout_only || !iw3_view_items_can_zoom())
	{
		return;
	}
	switch (part)
	{
	case IW3_ZOOM_PART_FIT:
		iw3_view_items_set_fit(s, true);
		iw3_items_update_shown(s);
		iw3_frame_display_changed();
		break;
	case IW3_ZOOM_PART_OUT: iw3_view_items_zoom(s, 0.8); break;
	case IW3_ZOOM_PART_IN: iw3_view_items_zoom(s, 1.25); break;
	case IW3_ZOOM_PART_ACTUAL: iw3_view_items_zoom_scale(s, 1.0); break;
	case IW3_ZOOM_PART_MORE:
	{
		const ld_rectf o = nav->layout.options;
		(void)ui_menu_show(view, IW3_MENU_ZOOM, viewer_id, 0,
		                   (ld_pointf){v->control.bounds.x + o.x, v->control.bounds.y + o.y + o.height});
		break;
	}
	case IW3_ZOOM_PART_NONE:
	case IW3_ZOOM_PART_THUMB: break;
	}
}

static uint32_t zoom_nav_cursor(iw3_zoom_part part)
{
	switch (part)
	{
	case IW3_ZOOM_PART_THUMB: return UI_CURSOR_MOVE;
	case IW3_ZOOM_PART_FIT:
	case IW3_ZOOM_PART_OUT:
	case IW3_ZOOM_PART_ACTUAL:
	case IW3_ZOOM_PART_IN:
	case IW3_ZOOM_PART_MORE: return UI_CURSOR_LINK;
	case IW3_ZOOM_PART_NONE: return UI_CURSOR_ARROW;
	}
	return UI_CURSOR_ARROW;
}

bool iw3_zoom_nav_pointer(iw3_zoom_nav* nav, ui_view* view, uint32_t viewer_id, ui_viewer_state* v,
                          iw3_view_state* state_in, const ui_input* in)
{
	if (nav == NULL || v == NULL || in == NULL || !nav->shown)
	{
		return false;
	}
	const uint8_t was_hover = nav->hover;
	const uint8_t was_pressed = nav->pressed;
	const iw3_zoom_part at = iw3_zoom_overlay_hit(&nav->layout, in->at);
	switch (in->kind)
	{
	case UI_IN_POINTER_DOWN:
		nav->hover = (uint8_t)at;
		nav->pressed = (uint8_t)at;
		if (at == IW3_ZOOM_PART_THUMB)
		{
			zoom_nav_centre(nav, view, v, state_in, in->at);
		}
		break;
	case UI_IN_POINTER_MOVE:
		nav->hover = (uint8_t)at;
		if (nav->pressed == IW3_ZOOM_PART_THUMB)
		{
			zoom_nav_centre(nav, view, v, state_in, in->at);
		}
		break;
	case UI_IN_POINTER_UP:
	{
		const iw3_zoom_part pressed = (iw3_zoom_part)nav->pressed;
		nav->pressed = IW3_ZOOM_PART_NONE;
		nav->hover = (uint8_t)at;
		if (pressed != IW3_ZOOM_PART_NONE && pressed != IW3_ZOOM_PART_THUMB && pressed == at)
		{
			zoom_nav_act(nav, view, viewer_id, v, state_in, pressed);
		}
		break;
	}
	case UI_IN_POINTER_LEAVE:
	case UI_IN_CAPTURE_LOST:
		nav->hover = IW3_ZOOM_PART_NONE;
		nav->pressed = IW3_ZOOM_PART_NONE;
		break;
	default: return false;
	}
	/* A button may have hidden the navigator: what it showed is gone with it. */
	if (!nav->shown)
	{
		return true;
	}
	v->hold_cursor = zoom_nav_cursor((iw3_zoom_part)(nav->pressed != IW3_ZOOM_PART_NONE ? nav->pressed : nav->hover));
	if (nav->hover != was_hover || nav->pressed != was_pressed)
	{
		ui_update(view, viewer_id);
	}
	return true;
}

/* The window's navigator fades on the playback tick; a viewport that moved since the last layout is laid out again. */
void iw3_items_tick_zoom_nav(void)
{
	if (!ui_view_shown(&state.block.view))
	{
		return;
	}
	if (state.block.root_switch.shown == 1u)
	{
		iw3_zoom_nav_tick(&state.zoom_nav, &state.block.view, ID_ZOOM_VIEWER, &state.block.zoom_viewer);
	}
	if (sync_view_bounds(iw3_items_immersive_zoom(&state) || (state.fullscreen_overlay && !state.fullscreen_audio_key)))
	{
		iw3_items_rebuild_layout(state.view_state);
		iw3_items_update_shown(state.view_state);
	}
}

const iw3_zoom_nav* iw3_view_items_zoom_nav_for_tests(void)
{
	return &state.zoom_nav;
}

const ui_viewer_state* iw3_view_items_zoom_viewer_for_tests(void)
{
	return &state.block.zoom_viewer;
}

ld_rectf iw3_view_items_viewer_bounds_for_tests(void)
{
	if (state.fullscreen_overlay && state.block.fullscreen_media.shown == 1u)
	{
		return state.block.fullscreen_video.control.bounds;
	}
	return state.block.root_switch.shown == 1u ? state.block.zoom_viewer.control.bounds
	                                           : state.block.media_viewer.control.bounds;
}

ld_pointf iw3_view_items_zoom_center_for_tests(void)
{
	return iw3_zoom_view_state_center(&iw3_items_active_view(&state)->zoom);
}

void iw3_view_items_set_textures_for_test(draw_textures* textures)
{
	s_test_textures = textures;
}

/* ---- Public API ---------------------------------------------------------------------------------------------- */

void iw3_view_items_set_mode(iw3_view_state* s, iw3_item_mode mode)
{
	if (state.mode == mode)
	{
		return;
	}
	state.mode = mode;
	iw3_items_rebuild_layout(s);
}

iw3_item_mode iw3_view_items_mode(void)
{
	return state.mode;
}

void iw3_view_items_set_detail_kinds(iw3_view_state* s, uint32_t kinds)
{
	if (state.detail_kinds == kinds)
	{
		return;
	}
	state.detail_kinds = kinds;
	if (s != NULL)
	{
		for (size_t i = 0; i < s->listing.groups.count; ++i)
		{
			iw3_item_group* g = (iw3_item_group*)iw3_array_at(&s->listing.groups, i);
			const uint32_t bit = UINT32_C(1) << (uint32_t)g->key.type;
			g->display = (kinds & bit) != 0 ? IW3_ITEM_GROUP_DISPLAY_DETAIL : IW3_ITEM_GROUP_DISPLAY_ICONS;
		}
		rebuild_sections_and_bind(s);
	}
}

uint32_t iw3_view_items_detail_kinds(void)
{
	return state.detail_kinds;
}

void iw3_view_items_toggle_group_details(iw3_view_state* s, iw3_item_kind kind)
{
	const uint32_t bit = UINT32_C(1) << (uint32_t)kind;
	iw3_view_items_set_detail_kinds(s, state.detail_kinds ^ bit);
}

void iw3_view_items_set_thumbnail_size(iw3_view_state* s, int32_t size)
{
	const int32_t clamped = iw3_clamp_i32(size, 64, 256);
	if (state.thumbnail_size == clamped)
	{
		return;
	}
	state.thumbnail_size = clamped;
	state.block.tiles.zoom = (float)clamped;
	if (ui_view_shown(&state.block.view))
	{
		ui_update(&state.block.view, ID_ITEMS_TILES);
	}
	(void)s;
}

int32_t iw3_view_items_thumbnail_size(void)
{
	return state.thumbnail_size > 0 ? state.thumbnail_size : 128;
}

static float splitter_room(void)
{
	return state.block.view.bounds.width - (float)iw3_theme_current()->metrics.scroll_bar;
}

/* The saved width is in dips. Once restored, keep the same share of the window on resize. */
void iw3_view_items_set_splitter_position(iw3_view_state* s, int32_t position)
{
	const float room = splitter_room();
	state.pending_splitter_width = room <= 0.0f && position > 0 ? position : 0;
	state.block.items_split.position = position > 0 && room > 0.0f ? fminf(1.0f, (float)position / room) : 0.0f;
	if (ui_view_shown(&state.block.view))
	{
		ui_update(&state.block.view, ID_ITEMS_SPLIT);
	}
	iw3_items_rebuild_layout(s);
}

int32_t iw3_view_items_splitter_position(void)
{
	if (state.pending_splitter_width > 0)
	{
		return state.pending_splitter_width;
	}
	if (state.block.items_split.position > 0.0f && splitter_room() > 0.0f)
	{
		return (int32_t)lroundf(state.block.items_split.position * splitter_room());
	}
	return -1;
}

void iw3_view_items_set_properties_visible(iw3_view_state* s, bool visible)
{
	if (state.fullscreen_audio_key != 0)
	{
		state.audio_details = visible;
		state.block.media_scroll.scroll.offset.y = 0.0f;
		iw3_items_rebuild_properties(s);
		iw3_items_update_transport(s);
		iw3_items_rebuild_layout(s);
		return;
	}
	if (state.properties_expanded == visible && state.comparison_properties_expanded == visible)
	{
		return;
	}
	state.properties_expanded = visible;
	state.comparison_properties_expanded = visible;
	iw3_items_rebuild_layout(s);
}

bool iw3_view_items_properties_visible(void)
{
	return state.fullscreen_audio_key != 0 ? state.audio_details : state.properties_expanded;
}

void iw3_view_items_set_verbose_metadata(iw3_view_state* s, bool visible)
{
	if (state.verbose_metadata == visible)
	{
		return;
	}
	state.verbose_metadata = visible;
	iw3_items_rebuild_selection_stack(s);
	iw3_items_rebuild_layout(s);
}

bool iw3_view_items_verbose_metadata(void)
{
	return state.verbose_metadata;
}

void iw3_view_items_toggle_pin(iw3_view_state* s, dd_string path)
{
	if (path.len == 0)
	{
		return;
	}
	if (state.pinned_path.len > 0 && iw3_text_ieq(state.pinned_path, path))
	{
		state.pinned_path = (dd_string){NULL, 0};
		s->pin_item_key = 0;
	}
	else
	{
		iw3_item* item = iw3_listing_find_path(&s->listing, path);
		if (item == NULL)
		{
			return;
		}
		state.pinned_path = iw3_intern(path);
		s->pin_item_key = item->key;
		item->ui_state |= (uint8_t)UI_ITEM_SELECTED;
		iw3_view_state_update_selection(s);
		ui_changed(&state.block.view, ID_ITEMS_TILES, 0);
	}
	state.split_compare = false;
	iw3_items_notify_selection(s);
}

void iw3_view_items_clear_pin(iw3_view_state* s)
{
	if (state.pinned_path.len == 0)
	{
		return;
	}
	state.pinned_path = (dd_string){NULL, 0};
	s->pin_item_key = 0;
	state.split_compare = false;
	iw3_items_notify_selection(s);
}

dd_string iw3_view_items_pinned_path(void)
{
	return state.pinned_path;
}

bool iw3_view_items_is_pinned(dd_string path)
{
	return state.pinned_path.len > 0 && path.len > 0 && iw3_text_ieq(state.pinned_path, path);
}

void iw3_view_items_set_split_compare(iw3_view_state* s, bool on)
{
	const bool allowed = on && comparing_kind(s, IW3_ITEM_IMAGE);
	if (state.split_compare == allowed)
	{
		return;
	}
	state.split_compare = allowed;
	if (state.split_compare)
	{
		state.split_compare_pos = 0.5;
	}
	iw3_items_rebuild_selection_stack(s);
	iw3_items_rebuild_layout(s);
}

void iw3_view_items_toggle_split_compare(iw3_view_state* s)
{
	iw3_view_items_set_split_compare(s, !state.split_compare);
}

bool iw3_view_items_split_compare(void)
{
	return state.split_compare;
}

void iw3_view_items_set_fit(iw3_view_state* s, bool fit)
{
	if (!state.active_comparison && iw3_items_collage_active(s))
	{
		return;
	}
	iw3_canvas_image_view* v = iw3_items_active_view(&state);
	if (fit)
	{
		iw3_zoom_view_state_fit(&v->zoom);
	}
	else
	{
		iw3_zoom_view_state_set_explicit(&v->zoom, 1.0, (ld_pointf){0.5f, 0.5f});
		const iw3_item* a;
		const iw3_item* b;
		if (state.active_comparison && iw3_items_active_pair(s, &a, &b))
		{
			iw3_items_request_comparison_image(s, b->key);
		}
		else
		{
			iw3_items_request_full_image(s);
		}
	}
	iw3_items_rebuild_layout(s);
}

bool iw3_view_items_fit(void)
{
	return iw3_zoom_view_state_is_fit(&state.primary_view.zoom);
}

void iw3_view_items_zoom(iw3_view_state* s, double factor)
{
	const ld_rect b = iw3_items_active_view(&state)->bounds;
	const ld_pointf centre = {(float)(b.left + b.right) * 0.5f, (float)(b.top + b.bottom) * 0.5f};
	iw3_items_step_zoom(s, factor >= 1.0 ? 1 : -1, centre);
}

int32_t iw3_view_items_zoom_percent(void)
{
	const iw3_canvas_image_view* v = iw3_items_active_view(&state);
	return (int32_t)llround(zoom_effective_scale_rect(&v->zoom, v->bounds) * 100.0);
}

void iw3_view_items_zoom_scale(iw3_view_state* s, double scale)
{
	if (!(scale > 0.0) || (!state.active_comparison && iw3_items_collage_active(s)))
	{
		return;
	}
	iw3_zoom_view_state* z = &iw3_items_active_view(&state)->zoom;
	iw3_zoom_view_state_set_explicit(z, scale, iw3_zoom_view_state_center(z));
	const iw3_item* a;
	const iw3_item* b;
	if (state.active_comparison && iw3_items_active_pair(s, &a, &b))
	{
		iw3_items_request_comparison_image(s, b->key);
	}
	else
	{
		iw3_items_request_full_image(s);
	}
	iw3_items_rebuild_layout(s);
	iw3_items_update_shown(s);
	iw3_frame_display_changed();
}

bool iw3_view_items_temporary_zoom(void)
{
	return state.temporary_zoom;
}

void iw3_view_items_zoom_to_actual_size(iw3_view_state* s)
{
	iw3_view_items_set_fit(s, false);
	iw3_zoom_view_state_set_center(&iw3_items_active_view(&state)->zoom, (ld_pointf){0.5f, 0.5f});
}

bool iw3_view_items_zoomed_in(void)
{
	return iw3_items_immersive_zoom(&state);
}

bool iw3_view_items_can_zoom(void)
{
	return photo_selection(state.view_state) && !iw3_items_media_preview(&state) &&
	       iw3_items_displayed_image(&state) != NULL && !iw3_items_retro_in_place(&state);
}

bool iw3_view_items_loading(void)
{
	return state.image_in_flight || state.has_pending_image || state.has_pending_comparison;
}

bool iw3_view_items_thumbnails_loading(void)
{
	return state.collage_in_flight;
}

void iw3_view_items_invalidate_file(iw3_view_state* s, dd_string path)
{
	if (path.len == 0)
	{
		return;
	}
	for (size_t i = 0; i < state.retained_count; ++i)
	{
		if (iw3_text_ieq(state.retained[i].path, path))
		{
			release_retained_entry(&state.retained[i]);
			if (i + 1 < state.retained_count)
			{
				memmove(&state.retained[i], &state.retained[i + 1],
				        (state.retained_count - i - 1) * sizeof state.retained[0]);
			}
			--state.retained_count;
			break;
		}
	}
	if (iw3_text_ieq(state.displayed_path, path))
	{
		clear_displayed_image(s);
		(void)iw3_items_load(s, path);
	}
}

void iw3_view_items_invalidate_all_files(iw3_view_state* s)
{
	clear_retained_images();
	++state.metadata_generation;
	iw3_view_items_free_graphics_resources();
	if (state.displayed_path.len > 0)
	{
		const dd_string cur = state.displayed_path;
		clear_displayed_image(s);
		(void)iw3_items_load(s, cur);
	}
	else if (s != NULL)
	{
		iw3_items_rebuild_properties(s);
	}
}

bool iw3_view_items_set_item_dimensions(iw3_view_state* s, dd_string path, int32_t width, int32_t height)
{
	if (s == NULL || width <= 0 || height <= 0)
	{
		return false;
	}
	iw3_item* item = iw3_listing_find_path(&s->listing, path);
	return item != NULL && iw3_item_set_dimensions(item, width, height);
}

const iw3_image* iw3_view_items_cached_thumbnail(dd_string path)
{
	if (path.len == 0)
	{
		return NULL;
	}
	return iw3_load_thumbnail(path, 256, 256);
}

void iw3_view_items_select_next(iw3_view_state* s)
{
	iw3_view_items_navigate_selection(s, true, false, false, false);
}

void iw3_view_items_navigate_selection(iw3_view_state* s, bool forward, bool end, bool toggle, bool extend)
{
	if (s == NULL || s->listing.order.count == 0)
	{
		return;
	}
	const int32_t count = (int32_t)s->listing.order.count;
	if (end)
	{
		iw3_view_items_select_index(forward ? count - 1 : 0, extend, toggle);
		return;
	}
	int32_t pos = iw3_view_items_focused_index();
	for (int32_t i = 0; i < count; ++i)
	{
		pos = forward ? (pos + 1) % count : (pos <= 0 ? count - 1 : pos - 1);
		const iw3_item* target = iw3_listing_at_order(&s->listing, (size_t)pos);
		if (target != NULL && ((!toggle && !extend) || (target->ui_state & UI_ITEM_SELECTED) == 0))
		{
			iw3_view_items_select_index(pos, extend, toggle);
			return;
		}
	}
}

static bool picture_wheel(iw3_view_state* s, const ui_input* in)
{
	if (s == NULL || in->kind != UI_IN_WHEEL || in->delta.y == 0.0f ||
	    (in->mods & (UI_MOD_CTRL | UI_MOD_ALT | UI_MOD_META)) != 0 || state.holding_photo_compare ||
	    (state.block.media_switch.shown == 0 || state.block.media_switch.shown == 4))
	{
		return false;
	}
	if (state.block.root_switch.shown == 0)
	{
		const ui_scroll_state* pane = &state.block.media_scroll;
		const ui_table_state* table = &state.block.comparison_table;
		if (!ld_rectf_contains(pane->control.bounds, in->at) ||
		    pane->scroll.content.height > (double)pane->scroll.viewport.height + 0.5 ||
		    (ld_rectf_contains(table->control.bounds, in->at) &&
		     table->items.scroll.content.height > (double)table->items.scroll.viewport.height + 0.5))
		{
			return false;
		}
	}
	state.picture_wheel = iw3_clamp_f32(state.picture_wheel + in->delta.y / 48.0f, -8.0f, 8.0f);
	while (fabsf(state.picture_wheel) >= 1.0f)
	{
		const bool forward = state.picture_wheel > 0.0f;
		state.picture_wheel -= forward ? 1.0f : -1.0f;
		iw3_view_items_navigate_selection(s, forward, false, false, (in->mods & UI_MOD_SHIFT) != 0);
	}
	return true;
}

static void selection_changed(iw3_view_state* s)
{
	iw3_items_notify_selection(s);
	state.block.tiles.items.focus = s->focus_key;
	state.block.tiles.items.anchor = s->selection_anchor_key;
	if (ui_view_shown(&state.block.view))
	{
		ui_changed(&state.block.view, ID_ITEMS_TILES, 0);
	}
	iw3_frame_update_selection_status();
}

static void select_visible(iw3_view_state* s, bool invert)
{
	if (s == NULL)
	{
		return;
	}
	for (size_t i = 0; i < s->listing.order.count; ++i)
	{
		iw3_item* item = iw3_listing_at_order(&s->listing, i);
		if (item != NULL)
		{
			item->ui_state = invert ? (uint8_t)(item->ui_state ^ UI_ITEM_SELECTED)
			                        : (uint8_t)(item->ui_state | UI_ITEM_SELECTED);
		}
	}
	iw3_view_state_update_selection(s);
	selection_changed(s);
}

void iw3_view_items_select_all(iw3_view_state* s)
{
	select_visible(s, false);
}

void iw3_view_items_invert_selection(iw3_view_state* s)
{
	select_visible(s, true);
}

void iw3_view_items_clear_selection(iw3_view_state* s)
{
	if (s == NULL)
	{
		return;
	}
	for (size_t i = 0; i < s->listing.items.count; ++i)
	{
		iw3_item* item = iw3_array_at(&s->listing.items, i);
		item->ui_state &= (uint8_t)~UI_ITEM_SELECTED;
	}
	s->focus_key = 0;
	s->selection_anchor_key = 0;
	iw3_view_state_update_selection(s);
	selection_changed(s);
}

size_t iw3_view_items_selection_count(void)
{
	const iw3_view_state* const s = items_vs();
	return iw3_item_set_count(&s->selected);
}

const iw3_item_set* iw3_view_items_selected_items(void)
{
	const iw3_view_state* const s = items_vs();
	return &s->selected;
}

dd_string iw3_view_items_path(void)
{
	return state.displayed_path;
}

bool iw3_view_items_thumbnail_selector_visible(void)
{
	return state.fullscreen_overlay ? !state.fullscreen_strip_hidden : state.fullscreen_thumbnails_expanded;
}

void iw3_view_items_set_thumbnail_selector_visible(bool visible)
{
	if (state.fullscreen_overlay)
	{
		state.fullscreen_strip_hidden = !visible;
		if (visible)
		{
			reveal_fullscreen_controls();
			ui_reveal(&state.block.view, ID_FULLSCREEN_STRIP, state.fullscreen_key);
		}
		else
		{
			cancel_fullscreen_capture();
			fullscreen_visibility();
		}
		return;
	}
	if (state.fullscreen_thumbnails_expanded == visible)
	{
		return;
	}
	state.fullscreen_thumbnails_expanded = visible;
	iw3_items_rebuild_layout(items_vs());
}

bool iw3_view_items_can_split_compare(void)
{
	return comparing_kind(items_vs(), IW3_ITEM_IMAGE);
}

int32_t iw3_view_items_focused_index(void)
{
	const iw3_view_state* const s = items_vs();
	if (s == NULL || s->focus_key == 0)
	{
		return -1;
	}
	for (size_t i = 0; i < s->listing.order.count; ++i)
	{
		const iw3_item* it = iw3_listing_at_order(&s->listing, i);
		if (it != NULL && it->key == s->focus_key)
		{
			return (int32_t)i;
		}
	}
	return -1;
}

void iw3_view_items_select_index(int32_t index, bool extend, bool toggle)
{
	iw3_view_state* const s = items_vs();
	if (s == NULL || index < 0 || (size_t)index >= s->listing.order.count)
	{
		return;
	}
	const iw3_item* item = iw3_listing_at_order(&s->listing, (size_t)index);
	if (item == NULL)
	{
		return;
	}
	iw3_view_state_select_item(s, item->key, toggle, extend, false);
	selection_changed(s);
	if (ui_view_shown(&state.block.view))
	{
		if (s->focus_key != 0)
		{
			ui_reveal(&state.block.view, ID_ITEMS_TILES, s->focus_key);
			/* Keep this reveal through asynchronous aspect updates, until the gallery is scrolled. */
			state.gallery_reveal_key = s->focus_key;
			state.gallery_reveal_offset = state.block.tiles.items.scroll.offset.y;
		}
	}
}

void iw3_view_items_make_visible(uint64_t item_key)
{
	iw3_view_state* const s = items_vs();
	if (s == NULL || item_key == 0)
	{
		return;
	}
	for (size_t i = 0; i < s->listing.order.count; ++i)
	{
		const iw3_item* it = iw3_listing_at_order(&s->listing, i);
		if (it != NULL && it->key == item_key)
		{
			iw3_view_items_select_index((int32_t)i, false, false);
			return;
		}
	}
}

void iw3_view_items_load(dd_string path)
{
	(void)iw3_items_load(items_vs(), path);
}

void iw3_view_items_clear_preview(void)
{
	iw3_view_state* const s = items_vs();
	clear_displayed_image(s);
	iw3_zoom_view_state_fit(&state.primary_view.zoom);
	state.block.media_scroll.scroll.offset = (ui_scroll_point){0.0, 0.0};
	iw3_items_rebuild_layout(s);
}

void iw3_view_items_set_fullscreen(bool fullscreen)
{
	iw3_view_state* const s = items_vs();
	if (s == NULL || s->is_full_screen == fullscreen)
	{
		return;
	}
	s->is_full_screen = fullscreen;
	iw3_items_update_screen_saver(&state);

	if (fullscreen)
	{
		state.fullscreen_strip_hidden = false;
		state.block.media_scroll.scroll.offset.y = 0.0f;
		state.block.media_scroll.control.flags |= UI_FOCUSABLE;
		state.block.doc_expand.control.flags |= UI_CANCEL;
		if (iw3_item_set_is_empty(&s->selected) && s->listing.order.count > 0)
		{
			iw3_view_items_select_next(s);
			state.fullscreen_auto_selected = s->focus_key;
		}
	}
	else
	{
		state.block.media_scroll.control.flags &= ~(uint32_t)UI_FOCUSABLE;
		state.block.doc_expand.control.flags &= ~(uint64_t)UI_CANCEL;
		const uint64_t auto_selected = state.fullscreen_auto_selected;
		state.fullscreen_auto_selected = 0;
		if (auto_selected != 0 && iw3_item_set_count(&s->selected) == 1 &&
		    iw3_item_set_at(&s->selected, 0)->key == auto_selected)
		{
			iw3_view_items_clear_selection(s);
		}
	}

	iw3_items_rebuild_properties(s);
	iw3_items_update_transport(s);
	iw3_items_rebuild_layout(s);
	/* When the gallery hides, don't hand Enter to the first preview button. */
	uint32_t focus = fullscreen ? ID_MEDIA_SCROLL : ID_ITEMS_TILES;
	if (state.fullscreen_overlay && state.fullscreen_audio_key == 0)
	{
		focus = state.block.fullscreen_media.shown == 1 ? ID_FULLSCREEN_VIDEO : ID_ZOOM_VIEWER;
	}
	else if (fullscreen && (state.block.below_section.control.flags & UI_HIDDEN) == 0)
	{
		switch (state.block.below_switch.shown)
		{
		case 1: focus = ID_BELOW_CODE; break;
		case 2: focus = ID_BELOW_HEX; break;
		case 3: focus = ID_BELOW_LIST; break;
		case 4: focus = ID_DOC_MARKDOWN; break;
		default: focus = ID_DOC_EXPAND; break;
		}
	}
	(void)ui_focus(&state.block.view, focus);
}

/* The listing of visible_items (iw3_folder_item), its order and its groups by kind, into out (initialised, empty). */
static dd_status build_listing(iw3_listing* out, const iw3_array* visible_items)
{
	const size_t count = visible_items != NULL ? visible_items->count : 0;
	if (count == 0)
	{
		return DD_OK;
	}
	if (count > UINT32_MAX)
	{
		return DD_TOO_LARGE;
	}
	dd_status st = iw3_array_reserve(&out->items, count);
	if (st == DD_OK)
	{
		st = iw3_array_reserve(&out->order, count);
	}
	if (st != DD_OK)
	{
		return st;
	}
	const iw3_folder_item* vis = (const iw3_folder_item*)visible_items->p;
	for (size_t i = 0; i < count; ++i)
	{
		iw3_item it;
		iw3_item_init_from_scan(&it, &vis[i]);
		const size_t before = out->items.count;
		if (iw3_listing_add(out, &it) == NULL)
		{
			return DD_NO_MEMORY;
		}
		if (out->items.count > before)
		{
			*(uint32_t*)iw3_array_push(&out->order) = (uint32_t)before;
		}
	}

	const size_t shown = out->order.count;
	size_t first = 0;
	while (first < shown)
	{
		const iw3_item_kind kind = iw3_listing_at_order(out, first)->kind;
		size_t last = first + 1;
		while (last < shown && iw3_listing_at_order(out, last)->kind == kind)
		{
			++last;
		}
		iw3_item_group* g = (iw3_item_group*)iw3_array_push(&out->groups);
		if (g == NULL)
		{
			return DD_NO_MEMORY;
		}
		memset(g, 0, sizeof *g);
		g->key.type = (uint32_t)kind;
		g->first = (uint32_t)first;
		g->count = (uint32_t)(last - first);
		g->icon = (uint32_t)iw3_display_kind_icon(kind);
		g->title = item_kind_name(kind);
		const uint32_t bit = UINT32_C(1) << (uint32_t)kind;
		g->display = (state.detail_kinds & bit) != 0 ? IW3_ITEM_GROUP_DISPLAY_DETAIL : IW3_ITEM_GROUP_DISPLAY_ICONS;
		first = last;
	}
	return DD_OK;
}

dd_status iw3_view_items_set_items(const iw3_array* visible_items, size_t total_count)
{
	(void)total_count;
	iw3_view_state* const s = items_vs();
	if (s == NULL)
	{
		return DD_OK;
	}

	iw3_array prev_selected_paths;
	iw3_array_init(&prev_selected_paths, sizeof(dd_string));
	for (size_t i = 0; i < s->selected.items.count; ++i)
	{
		const iw3_item* it = iw3_item_set_at(&s->selected, i);
		if (it != NULL && it->path.len > 0)
		{
			dd_string* slot = (dd_string*)iw3_array_push(&prev_selected_paths);
			if (slot != NULL)
			{
				*slot = it->path;
			}
		}
	}
	dd_string prev_focused_path = iw3_string_empty();
	if (s->focus_key != 0)
	{
		const iw3_item* f = iw3_listing_find(&s->listing, s->focus_key);
		if (f != NULL)
		{
			prev_focused_path = f->path;
		}
	}

	unbind_fullscreen_strip();
	ui_unbind(&state.block.view, ID_ITEMS_TILES);
	thumb_cache_set_ranges((ui_range){0}, (ui_range){0});

	/* Built aside and swapped in whole, so the order never names a record that was refused. When memory is refused
	   the listing is left empty rather than showing another folder's items, and the caller fails the load. */
	iw3_listing next;
	iw3_listing_init(&next);
	const dd_status built = build_listing(&next, visible_items);
	next.generation = s->listing.generation + 1;
	if (built == DD_OK)
	{
		iw3_listing_free(&s->listing);
		s->listing = next;
	}
	else
	{
		iw3_listing_free(&next);
		iw3_listing_clear(&s->listing);
		iw3_log(iw3_cs("items"), dd_status_name(built));
	}

	for (size_t i = 0; i < prev_selected_paths.count; ++i)
	{
		const dd_string p = *(const dd_string*)iw3_array_at(&prev_selected_paths, i);
		iw3_item* item = iw3_listing_find_path(&s->listing, p);
		if (item != NULL)
		{
			item->ui_state |= (uint8_t)UI_ITEM_SELECTED;
		}
	}
	iw3_array_free(&prev_selected_paths);
	iw3_view_state_update_selection(s);
	validate_selection_pin(s);
	const iw3_item* focus = prev_focused_path.len > 0 ? iw3_listing_find_path(&s->listing, prev_focused_path) : NULL;
	if (focus == NULL && s->selected.items.count > 0)
	{
		focus = iw3_item_set_at(&s->selected, 0);
	}
	s->focus_key = focus != NULL ? focus->key : 0;
	if (iw3_listing_find(&s->listing, s->selection_anchor_key) == NULL)
	{
		s->selection_anchor_key = s->focus_key;
	}

	if (state.displayed_path.len > 0 && iw3_listing_find_path(&s->listing, state.displayed_path) == NULL)
	{
		(void)iw3_view_items_stop_media(s);
		sys_path_state ps = {0};
		dd_error err = {0};
		if (sys_path_state_get(state.displayed_path, &ps, &err) != DD_OK || ps.presence == SYS_PRESENCE_NOT_FOUND)
		{
			clear_displayed_image(s);
		}
	}

	rebuild_sections_and_bind(s);
	iw3_items_rebuild_properties(s);
	rebuild_collage(s);
	iw3_items_rebuild_layout(s);
	return built;
}

void iw3_view_items_set_sort(iw3_sort_field field, bool ascending)
{
	state.sort_field = field;
	state.sort_ascending = ascending;
	if (ui_view_shown(&state.block.view))
	{
		ui_update(&state.block.view, ID_ITEMS_TILES);
	}
}

/* ---- View callback ------------------------------------------------------------------------------------------- */

static uint32_t items_minimap_tooltip(iw3_view_state* s, uint64_t section_key, ui_reply* reply)
{
	enum
	{
		PREVIEW_LIMIT = 80
	};
	if (section_key == 0 || section_key > state.sections.count)
	{
		return UI_DEFAULT;
	}
	const ui_section* const section = iw3_array_at(&state.sections, (size_t)section_key - 1);
	if (section->key != section_key || section->count == 0)
	{
		return UI_DEFAULT;
	}

	iw3_item* const first = iw3_listing_at_order(&s->listing, section->first);
	char date_buf[64];
	const dd_string date = first != NULL ? iw3_format_date(first->modified, dd_slice_of(date_buf, sizeof date_buf))
	                                     : (dd_string){0};
	(void)ui_reply_text(reply, date.len > 0 ? date : section->title);
	if (first != NULL && item_has_thumbnail(first->kind))
	{
		const iw3_thumb_cache_entry* const cached = iw3_items_thumb_lookup(first->key, first->thumbnail_timestamp);
		if (cached == NULL)
		{
			iw3_items_request_thumbnail_stage(s, first, (ld_size){PREVIEW_LIMIT, PREVIEW_LIMIT});
		}
		else
		{
			ld_size size = cached->size;
			if (size.width > PREVIEW_LIMIT || size.height > PREVIEW_LIMIT)
			{
				const ld_rect fit = iw3_fit_centered(size, (ld_rect){0, 0, PREVIEW_LIMIT, PREVIEW_LIMIT});
				size = (ld_size){fit.right - fit.left, fit.bottom - fit.top};
			}
			ui_reply_picture(reply, cached->tex, size);
		}
	}
	return UI_ANSWERED;
}

static uint32_t items_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	iw3_view_state* s = state.view_state;

	switch (e->type)
	{
	case UI_Q_PICTURE:
		if (e->id == ID_VERBOSE_TREE) return iw3_items_handle_view_event(s, e, reply);
		if ((e->id == ID_ITEMS_TILES || (e->id == ID_FULLSCREEN_STRIP && state.fullscreen_strip_bound)) && s != NULL)
		{
			iw3_item* item = iw3_listing_find(&s->listing, e->item);
			if (item == NULL)
			{
				return UI_DEFAULT;
			}
			ui_reply_picture_fallback_icon(reply, (uint32_t)iw3_display_kind_icon(item->kind));
			if (e->id == ID_ITEMS_TILES && item->key == hover_preview.wanted.key &&
			    item->thumbnail_timestamp == hover_preview.wanted.timestamp && hover_video_tex.generation != 0)
			{
				ui_reply_picture(reply, hover_video_tex, hover_video_size);
				return UI_ANSWERED;
			}
			const iw3_thumb_cache_entry* cached = iw3_items_thumb_lookup(item->key, item->thumbnail_timestamp);
			if (cached != NULL)
			{
				ui_reply_picture(reply, cached->tex, cached->size);
				return UI_ANSWERED;
			}
			iw3_items_request_thumbnail_stage(s, item, e->in.pixels);
			ui_reply_pending(reply);
			return UI_ANSWERED;
		}
		return UI_DEFAULT;

	case UI_Q_CELL:
		if (e->id == ID_ITEMS_TILES && s != NULL)
		{
			const iw3_item* item = iw3_listing_find(&s->listing, e->item);
			if (item == NULL)
			{
				return UI_DEFAULT;
			}
			char buf[256];
			if (e->in.value == IW3_GALLERY_MODIFIED_FIELD - 1)
			{
				if (item->modified != 0)
				{
					(void)ui_reply_text(reply, iw3_format_date(item->modified, dd_slice_of(buf, sizeof buf)));
					return UI_ANSWERED;
				}
			}
			else if (e->in.value == IW3_GALLERY_TYPE_FIELD - 1)
			{
				(void)ui_reply_text(reply, item_kind_name(item->kind));
				return UI_ANSWERED;
			}
			return UI_DEFAULT;
		}
		return UI_DEFAULT;

	case UI_Q_TOOLTIP:
		if (e->id == ID_VIDEO_OPTIONS || e->id == ID_FULLSCREEN_OPTIONS)
		{
			(void)ui_reply_text(reply, iw3_cs("Playback options"));
			return UI_ANSWERED;
		}
		if ((e->id == ID_VIDEO_SCRUBBER || e->id == ID_FULLSCREEN_SCRUBBER) && state.timeline_duration > 0)
		{
			const ui_slider_state* slider = e->id == ID_FULLSCREEN_SCRUBBER ? &state.block.fullscreen_scrubber
			                                                                : &state.block.video_scrubber;
			const ld_rectf b = slider->control.bounds;
			const double fraction = b.width > 0.0f ? iw3_clamp_f64((slider->pointer_at - b.x) / b.width, 0, 1) : 0.0;
			char time[32];
			const int32_t seconds = (int32_t)(fraction * (double)state.timeline_duration / IW3_TICKS_PER_SECOND);
			(void)ui_reply_text(reply, iw3_format_duration(seconds, dd_slice_of(time, sizeof time)));
			ui_reply_tooltip_anchor(reply, (ld_rectf){slider->pointer_at, b.y, 1.0f, b.height});
			if (timeline_preview.wanted.key != 0 &&
			    dd_string_eq(timeline_preview.wanted.paths[0], state.displayed_path))
			{
				if (timeline_video_tex.generation != 0)
				{
					ui_reply_picture(reply, timeline_video_tex, timeline_video_size);
				}
				else if (timeline_preview.busy)
				{
					ui_reply_pending(reply);
				}
			}
			return UI_ANSWERED;
		}
		if (e->id == ID_ITEMS_TILES && s != NULL)
		{
			if (e->in.value == UI_TOOLTIP_MINIMAP_SECTION)
			{
				return items_minimap_tooltip(s, e->item, reply);
			}
			const iw3_item* item = e->item != 0 ? iw3_listing_find(&s->listing, e->item) : NULL;
			if (item != NULL)
			{
				(void)ui_reply_text(reply, item->title.len > 0 ? item->title : item->name);
				char sbuf[128];
				const dd_string sz = iw3_format_size(item->size, dd_slice_of(sbuf, sizeof sbuf));
				(void)ui_reply_detail(reply, sz);
				return UI_ANSWERED;
			}
		}
		return UI_DEFAULT;

	case UI_Q_DRAG:
		if (e->id == ID_ITEMS_TILES && s != NULL)
		{
			for (size_t i = 0; i < s->selected.items.count; ++i)
			{
				const iw3_item* it = iw3_item_set_at(&s->selected, i);
				if (it == NULL || it->path.len == 0 || ui_reply_path(reply, it->path) != DD_OK)
				{
					iw3_frame_set_status(iw3_cs("Drag items"), iw3_cs("The complete selection could not be dragged."));
					return UI_DEFAULT;
				}
			}
			ui_reply_effect(reply, UI_EFFECT_COPY | UI_EFFECT_MOVE | UI_EFFECT_LINK);
			return UI_ANSWERED;
		}
		return UI_DEFAULT;

	case UI_Q_DROP:
	case UI_EV_DROP:
		if (e->id == ID_ITEMS_TILES && s != NULL)
		{
			const iw3_item* item = iw3_listing_find(&s->listing, e->item);
			const dd_string folder = item != NULL && iw3_item_is_folder(item) ? item->path : iw3_string_empty();
			uint32_t effect = iw3_frame_drop_effect(&e->in.drop, folder);
			if (e->type == UI_EV_DROP && effect != UI_EFFECT_NONE &&
			    !iw3_frame_transfer_dropped_files(e->in.drop.paths, folder, effect == UI_EFFECT_MOVE))
			{
				effect = UI_EFFECT_NONE;
			}
			ui_reply_effect(reply, effect);
			return UI_ANSWERED;
		}
		return UI_DEFAULT;

	case UI_EV_PAINT:
		if (e->id == ID_FULLSCREEN_LEFT_GROUND || e->id == ID_FULLSCREEN_CENTRE_GROUND)
		{
			const ui_paint_event* p = &e->in.paint;
			draw_list_fill_rounded_rect(p->rec, p->pixels, (int32_t)lroundf(6.0f * p->scale),
			                            draw_color_with_alpha(ui_color_draw(iw3_theme_current()->panel), 0.80f));
			return UI_DONE;
		}
		if (e->id == ID_ZOOM_VIEWER)
		{
			iw3_zoom_nav_paint(&state.zoom_nav, &e->in.paint, &state.block.zoom_viewer, iw3_view_items_zoom_percent());
			return UI_DONE;
		}
		if (e->id == ID_MEDIA_VIDEO || e->id == ID_FULLSCREEN_VIDEO)
		{
			iw3_view_items_paint_subtitle(&e->in.paint);
			return UI_DONE;
		}
		if (e->id == ID_MEDIA_COLLAGE)
		{
			iw3_items_paint_collage(&e->in.paint, &state);
			return UI_DONE;
		}
		if (e->id == ID_MEDIA_MONITOR)
		{
			if (s != NULL && !s->is_full_screen &&
			    (state.displayed_kind == IW3_ITEM_AUDIO || iw3_items_retro_in_place(&state)))
			{
				ui_canvas_state* const monitor = &state.block.media_monitor;
				const float width = monitor->control.bounds.width;
				const float ratio = audio_monitor_ratio(width);
				/* A splitter, gallery, or scrollbar can move this pane without resizing the view. */
				if (fabsf(monitor->height_per_width - ratio) * width >= 0.5f)
				{
					monitor->height_per_width = ratio;
					ui_update(view, ID_MEDIA_SWITCH);
				}
			}
			if (iw3_items_media_preview(&state))
			{
				iw3_items_paint_media_preview(&e->in.paint, s);
			}
			else if (iw3_items_retro_in_place(&state))
			{
				iw3_items_paint_retro(&e->in.paint, &state, state.block.media_monitor.control.bounds);
			}
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_POINTER:
		if (e->id == 0 && picture_wheel(s, &e->in.input))
		{
			return UI_DONE;
		}
		if (state.fullscreen_overlay && state.fullscreen_audio_key == 0 && e->in.input.kind == UI_IN_POINTER_MOVE &&
		    (e->id == 0 || view->capture == e->id))
		{
			if (state.fullscreen_overlay_visible)
			{
				fullscreen_timer(IW3_TIMER_FULLSCREEN_REST, IW3_FULLSCREEN_REST_MS);
			}
			else
			{
				reveal_fullscreen_controls();
			}
		}
		if (e->id == ID_MEDIA_VIEWER)
		{
			items_photo_compare_pointer(s, view, &e->in.input);
			return UI_DONE;
		}
		if (e->id == ID_ZOOM_VIEWER &&
		    iw3_zoom_nav_pointer(&state.zoom_nav, view, ID_ZOOM_VIEWER, &state.block.zoom_viewer, s, &e->in.input))
		{
			return UI_DONE;
		}
		if (e->id == ID_ITEMS_TILES)
		{
			hover_video(s, e->item, round(100.0 * (double)e->in.input.item_fraction) / 100.0, false);
			return UI_DEFAULT;
		}
		if (e->id == ID_VIDEO_SCRUBBER || e->id == ID_FULLSCREEN_SCRUBBER)
		{
			const iw3_item* item = e->in.input.kind == UI_IN_POINTER_MOVE && s != NULL && !iw3_items_comparing_videos(s)
			                           ? iw3_listing_find_path(&s->listing, state.displayed_path)
			                           : NULL;
			hover_video(s, item != NULL ? item->key : 0, round(100.0 * (double)e->in.input.item_fraction) / 100.0,
			            true);
			ui_tooltip_refresh(view, e->id);
			return UI_DEFAULT;
		}
		return iw3_items_handle_canvas_pointer(s, e->id, &e->in.input);

	case UI_EV_KEY:
	{
		if (e->in.input.kind == UI_IN_KEY_DOWN && e->in.input.key == UI_KEY_ESCAPE && items_cancel_photo_compare(s))
		{
			return UI_DONE;
		}
		const uint32_t handled = iw3_items_handle_canvas_key(s, e->id, &e->in.input);
		return handled == UI_DEFAULT ? iw3_frame_common_event(view, e, reply) : handled;
	}

	case UI_EV_SELECT:
		if (e->id == ID_FULLSCREEN_STRIP)
		{
			if (s != NULL && state.fullscreen_overlay && state.fullscreen_overlay_visible &&
			    state.fullscreen_strip_bound && !state.fullscreen_strip_hidden &&
			    state.fullscreen_listing_generation == s->listing.generation &&
			    state.fullscreen_image_generation == state.image_generation && state.fullscreen_key == s->focus_key &&
			    e->item != 0 && e->item != state.fullscreen_key && iw3_listing_find(&s->listing, e->item) != NULL)
			{
				const uint64_t previous = s->focus_key;
				iw3_view_state_select_item(s, e->item, false, false, false);
				selection_changed(s);
				iw3_frame_item_focus_changed(s->focus_key, previous);
			}
			return UI_DONE;
		}
		if (e->id == ID_ITEMS_TILES && s != NULL)
		{
			const uint64_t previous = s->focus_key;
			s->focus_key = e->in.selection.focus;
			s->selection_anchor_key = e->in.selection.anchor;
			iw3_view_state_update_selection(s);
			iw3_items_notify_selection(s);
			iw3_frame_item_focus_changed(s->focus_key, previous);
			return UI_DONE;
		}
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_RENAME:
		if (e->id == ID_ITEMS_TILES)
		{
			const iw3_item* const item = s != NULL && s->selected.items.count == 1 ? iw3_item_set_at(&s->selected, 0)
			                                                                       : NULL;
			if (item != NULL && item->key == e->item)
			{
				iw3_frame_rename_path(item->path, e->in.text);
			}
			return UI_DONE;
		}
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_SORT:
		if (e->id == ID_ITEMS_TILES)
		{
			if (e->item > 0 && e->item <= state.sections.count)
			{
				const ui_section* const sec = iw3_array_at(&state.sections, (size_t)e->item - 1);
				const uint32_t field = e->in.sort.field + 1u;
				const ui_tiles_details* const header = sec->details;
				for (uint32_t i = 0; header != NULL && i < header->count; ++i)
				{
					if (header->columns[i].field == field)
					{
						for (size_t col = 0; col < IW3_DETAIL_COL_COUNT; ++col)
						{
							if (detail_fields[col].field == field)
							{
								iw3_frame_set_sort(detail_fields[col].sort, e->in.sort.descending == 0);
								return UI_DONE;
							}
						}
					}
				}
			}
			return UI_DONE;
		}
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_PRESS:
		if (e->id == ID_ITEMS_TILES && s != NULL)
		{
			if (e->item != 0 && e->item == s->pin_item_key)
			{
				iw3_view_items_clear_pin(s);
				return UI_DONE;
			}
			const uint64_t group = e->item & ~(UINT64_C(1) << 63);
			if (group > 0 && group <= s->listing.groups.count)
			{
				const iw3_item_group* g = iw3_array_at(&s->listing.groups, (size_t)group - 1);
				iw3_frame_set_detail_kinds(state.detail_kinds ^ (UINT32_C(1) << g->key.type));
				return UI_DONE;
			}
		}
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_TIMER:
		if (e->id == IW3_TIMER_FULLSCREEN_REST)
		{
			fullscreen_timer(IW3_TIMER_FULLSCREEN_REST, 0);
			if (state.fullscreen_audio_key != 0)
			{
				return UI_DONE;
			}
			if (state.fullscreen_overlay && fullscreen_has_capture())
			{
				fullscreen_timer(IW3_TIMER_FULLSCREEN_REST, IW3_FULLSCREEN_REST_MS);
			}
			else if (state.fullscreen_overlay)
			{
				state.fullscreen_overlay_visible = false;
				fullscreen_visibility();
				fullscreen_timer(IW3_TIMER_FULLSCREEN_RAIL, IW3_FULLSCREEN_FADE_MS);
			}
			return UI_DONE;
		}
		if (e->id == IW3_TIMER_FULLSCREEN_RAIL)
		{
			fullscreen_timer(IW3_TIMER_FULLSCREEN_RAIL, 0);
			if (!state.fullscreen_overlay_visible)
			{
				ui_show(view, ID_FULLSCREEN_SPLIT, false);
			}
			return UI_DONE;
		}
		if (e->id == IW3_TIMER_THUMBNAIL_RETRY)
		{
			iw3_view_items_tick(s, (double)iw3_now_ms() / 1000.0);
			return UI_DONE;
		}
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_OPENED:
		(void)ui_view_timer(&state.block.view, IW3_TIMER_THUMBNAIL_RETRY, 250u);
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_CLOSED:
		(void)ui_view_timer(&state.block.view, IW3_TIMER_THUMBNAIL_RETRY, 0u);
		fullscreen_timer(IW3_TIMER_FULLSCREEN_REST, 0);
		fullscreen_timer(IW3_TIMER_FULLSCREEN_RAIL, 0);
		iw3_view_items_free_graphics_resources();
		state.temporary_zoom = false;
		state.holding_photo_compare = false;
		iw3_zoom_nav_clear(&state.zoom_nav, &state.block.zoom_viewer);
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_RESIZED:
		if (state.pending_splitter_width > 0 && splitter_room() > 0.0f)
		{
			iw3_view_items_set_splitter_position(s, state.pending_splitter_width);
		}
		else
		{
			iw3_items_rebuild_layout(s);
		}
		return UI_DONE;

	case UI_EV_THEME: ui_update_view(&state.block.view); return UI_DONE;

	case UI_EV_VIEW:
		if (s != NULL && (e->id == ID_MEDIA_VIEWER || e->id == ID_ZOOM_VIEWER))
		{
			if (state.holding_photo_compare)
			{
				iw3_items_rebuild_layout(s);
				return UI_DONE;
			}
			if (ui_viewer_inspecting(view, e->id))
			{
				/* A press over the fitted photo inspects it: the zoom viewer takes the press and shows the photo
				   across the whole view until it ends. The model's zoom stays as it was until then. */
				if (e->id == ID_MEDIA_VIEWER && !iw3_items_immersive_zoom(&state))
				{
					state.temporary_zoom = true;
					iw3_items_rebuild_layout(s);
					if (ui_viewer_hand_over(view, ID_MEDIA_VIEWER, ID_ZOOM_VIEWER) == DD_OK)
					{
						iw3_commands_update_state();
					}
					else
					{
						state.temporary_zoom = false;
						iw3_items_rebuild_layout(s);
					}
				}
				else if (e->id == ID_ZOOM_VIEWER && state.fullscreen_overlay)
				{
					state.temporary_zoom = true;
					iw3_items_rebuild_layout(s);
				}
				else
				{
					iw3_items_rebuild_layout(s);
				}
				return UI_DONE;
			}
			const ui_viewer_state* viewer = e->id == ID_MEDIA_VIEWER ? &state.block.media_viewer
			                                                         : &state.block.zoom_viewer;
			state.temporary_zoom = false;
			if (state.split_compare)
			{
				state.split_compare_pos = viewer->split;
			}
			iw3_zoom_view_state* zoom = &state.primary_view.zoom;
			if (iw3_view_zoom_from_viewer(zoom, viewer))
			{
				if (!iw3_zoom_view_state_is_fit(zoom))
				{
					iw3_items_request_full_image(s);
				}
				if (iw3_items_comparison_active(s))
				{
					state.comparison_view.zoom.mode = zoom->mode;
					state.comparison_view.zoom.scale = zoom->scale;
					iw3_zoom_view_state_set_center(&state.comparison_view.zoom, iw3_zoom_view_state_center(zoom));
				}
			}
			iw3_items_rebuild_layout(s);
			iw3_items_update_shown(s);
			iw3_frame_display_changed();
			return UI_DONE;
		}
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_OPEN:
		if (e->id == ID_FULLSCREEN_STRIP || e->id == ID_FULLSCREEN_VIDEO)
		{
			if (e->id == ID_FULLSCREEN_VIDEO && state.fullscreen_overlay)
			{
				iw3_frame_set_fullscreen(false);
			}
			return UI_DONE;
		}
		return iw3_items_handle_view_event(s, e, reply);
	case UI_EV_COMMAND:
	case UI_EV_TOGGLE:
	case UI_EV_CHANGE:
	case UI_EV_COMMIT:
	case UI_EV_CANCEL:
	case UI_EV_EXPAND:
	case UI_EV_COLLAPSE:
	case UI_EV_CONTEXT:
	case UI_EV_CLOSE:
	case UI_EV_MOVE:
	case UI_EV_LINK:
	case UI_Q_MENU:
	case UI_Q_COMPLETIONS:
	case UI_Q_WHY:
	case UI_Q_CLOSE:
	case UI_Q_LINE:
	case UI_Q_SNAPSHOT:
	case UI_Q_VALIDATE:
	case UI_EV_TEXT:
	case UI_EV_STEP:
	case UI_EV_FOCUS:
	case UI_EV_POSTED: return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_RANGE:
		if (e->id == ID_ITEMS_TILES)
		{
			thumb_cache_set_ranges(e->in.range, state.thumb_strip_range);
			return UI_DONE;
		}
		if (e->id == ID_FULLSCREEN_STRIP)
		{
			thumb_cache_set_ranges(state.thumb_gallery_range, e->in.range);
			return UI_DONE;
		}
		return iw3_items_handle_view_event(s, e, reply);

	case UI_EV_SCALE:
		/* The pictures' viewports are in pixels: a new scale moves them. */
		iw3_items_rebuild_layout(s);
		return iw3_items_handle_view_event(s, e, reply);
	}
	return UI_DEFAULT;
}

/* ---- View operations ----------------------------------------------------------------------------------------- */

static ui_view* items_view_ptr(void)
{
	return &state.block.view;
}

static void items_activate(iw3_view_state* s, ld_size extent)
{
	(void)extent;
	state.picture_wheel = 0;
	state.view_state = s;
	ensure_type_icons();
	if (s != NULL)
	{
		rebuild_sections_and_bind(s);
		iw3_items_notify_selection(s);
		/* A preview control can disappear as soon as the next selection starts loading. */
		if (!s->is_full_screen && ui_view_shown(&state.block.view))
		{
			(void)ui_focus(&state.block.view, ID_ITEMS_TILES);
		}
	}
}

static void items_deactivate(iw3_view_state* s)
{
	(void)iw3_view_items_stop_media(s);
	state.temporary_zoom = false;
	state.holding_photo_compare = false;
	iw3_zoom_nav_clear(&state.zoom_nav, &state.block.zoom_viewer);
	iw3_view_items_free_graphics_resources();
	release_type_icons();
	state.view_state = NULL;
}

static void items_refresh(iw3_view_state* s)
{
	if (s != NULL)
	{
		state.view_state = s;
		rebuild_sections_and_bind(s);
		iw3_items_rebuild_properties(s);
		iw3_items_rebuild_layout(s);
	}
}

static void items_items_changed(iw3_view_state* s, bool path_changed)
{
	(void)path_changed;
	if (s == NULL)
	{
		return;
	}
	state.view_state = s;
	rebuild_sections_and_bind(s);
	iw3_items_notify_selection(s);
}

static void items_display_changed(iw3_view_state* s)
{
	if (s == NULL)
	{
		return;
	}
	iw3_items_notify_selection(s);
}

static void items_update_media_elements(iw3_view_state* s)
{
	iw3_items_update_transport(s);
	iw3_items_rebuild_layout(s);
}

static bool items_escape(iw3_view_state* s)
{
	if (items_cancel_photo_compare(s))
	{
		return true;
	}
	if (iw3_items_clear_text_selection())
	{
		return true;
	}
	if (state.slideshow)
	{
		iw3_view_items_set_slideshow(s, false);
		return true;
	}
	if (state.split_compare)
	{
		iw3_view_items_set_split_compare(s, false);
		return true;
	}
	if (!iw3_zoom_view_state_is_fit(&iw3_items_active_view(&state)->zoom))
	{
		iw3_view_items_set_fit(s, true);
		return true;
	}
	if (iw3_frame_is_full_screen())
	{
		iw3_frame_set_fullscreen(false);
		return true;
	}
	if (state.pinned_path.len > 0)
	{
		iw3_view_items_clear_pin(s);
		return true;
	}
	if (iw3_view_items_machine_running())
	{
		iw3_view_items_stop_c64();
		return true;
	}
	if (iw3_view_items_media_playing())
	{
		iw3_view_items_play_pause(s);
		return true;
	}
	return false;
}

bool iw3_view_items_back_out(void)
{
	return items_escape(items_vs());
}

void iw3_view_items_tick(iw3_view_state* s, double time_now)
{
	if (s == NULL)
	{
		return;
	}
	iw3_items_tick_retro(s);
	/* Sends what a full queue or a failed allocation held back. */
	pump_image();
	retry_video_previews();
	if (iw3_items_collage_active(s))
	{
		arrange_collage();
	}
	if (state.slideshow && time_now >= state.slide_shown_at + 3.0)
	{
		iw3_items_step_slideshow(s);
	}
	if (time_now >= state.next_thumbnail_retry)
	{
		state.next_thumbnail_retry = time_now + 1.5;
		for (size_t i = 0; i < s->listing.items.count; ++i)
		{
			iw3_item* item = (iw3_item*)iw3_array_at(&s->listing.items, i);
			if ((item->flags & IW3_ITEM_VISIBLE) != 0 &&
			    (item->thumbnail_state & IW3_THUMBNAIL_SHELL_RETRY_PENDING) != 0)
			{
				item->thumbnail_state &= ~(uint32_t)IW3_THUMBNAIL_SHELL_RETRY_PENDING;
				iw3_items_request_thumbnail_stage(s, item, (ld_size){256, 256});
			}
		}
	}
}

const iw3_view_ops iw3_view_items_ops = {
	.type = IW3_VIEW_TYPE_ITEMS,
	.view = items_view_ptr,
	.fn = items_view_fn,
	.activate = items_activate,
	.deactivate = items_deactivate,
	.refresh = items_refresh,
	.update_media_elements = items_update_media_elements,
	.items_changed = items_items_changed,
	.display_changed = items_display_changed,
	.escape = items_escape,
};
