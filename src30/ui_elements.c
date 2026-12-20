// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared UI drawing functions over ui_paint_event*, CanvasRenderer primitives, collage layout,
// zoom overlay, and the selection panel stack builder.
// The drawing primitives and panel stack carry forward CanvasRenderer.cpp and SelectionStack.cpp.

#include "ui_elements.h"

#include "app_command_ids.h"
#include "app_icons.h"
#include "app_text.h"
#include "libdesktop/text/utf.h"
#include "model.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- Rate / label definitions -------------------------------------------------------------------------------- */

const iw3_rate_label_def iw3_rate_label_defs[IW3_RATE_LABEL_COUNT] = {
	{IW3_ICON_CLOSE, IW3_CMD_NONE, UINT32_C(0xFF4444EE), DD_STR("")},
	{IW3_ICON_CHECK, IW3_CMD_NONE, UINT32_C(0xFF4444EE), DD_STR("Select")},
	{IW3_ICON_STAR, IW3_CMD_NONE, UINT32_C(0xFF33BBEE), DD_STR("Second")},
	{IW3_ICON_CHECK, IW3_CMD_NONE, UINT32_C(0xFF44BB44), DD_STR("Approved")},
	{IW3_ICON_INFO, IW3_CMD_NONE, UINT32_C(0xFFFF9933), DD_STR("Review")},
	{IW3_ICON_TIME, IW3_CMD_NONE, UINT32_C(0xFFEE44BB), DD_STR("To Do")},
};

const iw3_rate_label_def iw3_rate_label_reject = {IW3_ICON_CLOSE, IW3_CMD_NONE, UINT32_C(0xFF4444EE), DD_STR("")};

const iw3_rate_label_def* iw3_find_rate_label_def(dd_string label)
{
	if (label.len == 0)
	{
		return NULL;
	}
	for (size_t i = 0; i < IW3_RATE_LABEL_COUNT; ++i)
	{
		if (iw3_rate_label_defs[i].key.len > 0 && iw3_text_ieq(label, iw3_rate_label_defs[i].key))
		{
			return &iw3_rate_label_defs[i];
		}
	}
	return NULL;
}

/* ---- Geometry helpers ---------------------------------------------------------------------------------------- */

static ld_rect dip_to_px(const ui_paint_event* p, ld_rectf r)
{
	const float s = p->scale > 0.0f ? p->scale : 1.0f;
	const ld_point org = {p->pixels.left, p->pixels.top};
	return (ld_rect){
		org.x + (int32_t)lroundf(r.x * s),
		org.y + (int32_t)lroundf(r.y * s),
		org.x + (int32_t)lroundf((r.x + r.width) * s),
		org.y + (int32_t)lroundf((r.y + r.height) * s),
	};
}

static int32_t dip_px(const ui_paint_event* p, float dip)
{
	const float s = p->scale > 0.0f ? p->scale : 1.0f;
	const int32_t v = (int32_t)lroundf(dip * s);
	return v < 1 ? 1 : v;
}

static ui_theme resolve_theme(const ui_theme* theme)
{
	ui_theme out;
	if (theme != NULL)
	{
		ui_theme_resolve(theme, &out);
	}
	else
	{
		ui_theme_defaults(true, &out);
	}
	return out;
}

static bool rectf_empty(ld_rectf r)
{
	return r.width <= 0.0f || r.height <= 0.0f;
}

static bool rectf_contains(ld_rectf r, ld_pointf pt)
{
	return pt.x >= r.x && pt.x < r.x + r.width && pt.y >= r.y && pt.y < r.y + r.height;
}

/* ---- Path ellipsis & CanvasRenderer primitives --------------------------------------------------------------- */

static size_t fitting_prefix_len(dd_string text, int32_t available, iw3_measure_text_fn* measure, void* ctx)
{
	size_t low = 0;
	size_t high = text.len;
	while (low < high)
	{
		const size_t mid = low + (high - low + 1) / 2;
		if (measure(ctx, dd_string_make(text.p, mid)) <= available)
		{
			low = mid;
		}
		else
		{
			high = mid - 1;
		}
	}
	while (low > 0 && low < text.len && (text.p[low] & 0xC0) == 0x80)
	{
		--low;
	}
	return low;
}

dd_string iw3_path_ellipsis(dd_string path, int32_t width_px, iw3_measure_text_fn* measure, void* ctx, dd_slice_u8 out)
{
	if (measure == NULL || measure(ctx, path) <= width_px)
	{
		return iw3_text_copy(out, path);
	}
	const dd_string dots = iw3_cs("...");
	dd_string name = path;

	size_t end = path.len;
	while (end > 0 && (path.p[end - 1] == '\\' || path.p[end - 1] == '/'))
	{
		--end;
	}
	size_t slash = end;
	while (slash > 0 && path.p[slash - 1] != '\\' && path.p[slash - 1] != '/')
	{
		--slash;
	}
	if (slash > 1)
	{
		const size_t sep_idx = slash - 1;
		char kept_buf[IW3_NAME_CAP];
		iw3_text_copy(dd_slice_of(kept_buf, sizeof kept_buf), dots);
		const dd_string kept = iw3_text_append(dd_slice_of(kept_buf, sizeof kept_buf),
		                                       dd_string_make(path.p + sep_idx, path.len - sep_idx));
		const int32_t kw = measure(ctx, kept);
		if (kw <= width_px)
		{
			const size_t pfx = fitting_prefix_len(dd_string_make(path.p, sep_idx), width_px - kw, measure, ctx);
			iw3_text_copy(out, dd_string_make(path.p, pfx));
			return iw3_text_append(out, kept);
		}
		name = dd_string_make(path.p + slash, path.len - slash);
		if (measure(ctx, name) <= width_px)
		{
			return iw3_text_copy(out, name);
		}
	}

	const int32_t dw = measure(ctx, dots);
	const size_t pfx = fitting_prefix_len(name, width_px > dw ? width_px - dw : 0, measure, ctx);
	iw3_text_copy(out, dd_string_make(name.p, pfx));
	return iw3_text_append(out, dots);
}

typedef struct paint_measure_ctx
{
	const ui_paint_event* p;
	draw_font font;
} paint_measure_ctx;

static int32_t paint_measure_cb(void* ctx, dd_string text)
{
	const paint_measure_ctx* mc = (const paint_measure_ctx*)ctx;
	return iw3_measure_text(mc->p, mc->font, text).width;
}

ld_size iw3_measure_text(const ui_paint_event* p, draw_font font, dd_string text)
{
	if (p == NULL || p->text == NULL || p->scratch == NULL || font == 0 || text.len == 0)
	{
		return (ld_size){0, 0};
	}
	const draw_text_layout* layout = NULL;
	if (draw_text_layout_build(p->text, p->scratch, font, DRAW_TEXT_SINGLE_LINE, text, 100000, 100000, &layout) ==
	        DD_OK &&
	    layout != NULL)
	{
		return layout->extent;
	}
	return (ld_size){0, 0};
}

void iw3_draw_fill(const ui_paint_event* p, ld_rectf bounds, draw_color colour)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	draw_list_fill_rect(p->rec, dip_to_px(p, bounds), colour);
}

void iw3_draw_outline(const ui_paint_event* p, ld_rectf bounds, draw_color colour, float width)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const float s = p->scale > 0.0f ? p->scale : 1.0f;
	const float w = width * s;
	const ld_rect px = dip_to_px(p, bounds);
	draw_list_line(p->rec, (ld_pointf){(float)px.left, (float)px.top}, (ld_pointf){(float)px.right, (float)px.top}, w,
	               colour);
	draw_list_line(p->rec, (ld_pointf){(float)px.right, (float)px.top}, (ld_pointf){(float)px.right, (float)px.bottom},
	               w, colour);
	draw_list_line(p->rec, (ld_pointf){(float)px.right, (float)px.bottom},
	               (ld_pointf){(float)px.left, (float)px.bottom}, w, colour);
	draw_list_line(p->rec, (ld_pointf){(float)px.left, (float)px.bottom}, (ld_pointf){(float)px.left, (float)px.top}, w,
	               colour);
}

void iw3_draw_focus(const ui_paint_event* p, const ui_theme* theme, ld_rectf bounds)
{
	const ui_theme t = resolve_theme(theme);
	iw3_draw_outline(p, bounds, ui_color_draw(t.text), 1.0f);
}

void iw3_draw_rounded(const ui_paint_event* p, ld_rectf bounds, draw_color colour, float radius)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	draw_list_fill_rounded_rect(p->rec, dip_to_px(p, bounds), dip_px(p, radius), colour);
}

void iw3_draw_text_boxed(const ui_paint_event* p, draw_font font, dd_string text, ld_rectf bounds, draw_color colour,
                         uint32_t format)
{
	if (p == NULL || p->rec == NULL || p->text == NULL || p->scratch == NULL || font == 0 || text.len == 0 ||
	    rectf_empty(bounds))
	{
		return;
	}
	const ld_rect px = dip_to_px(p, bounds);
	const int32_t bw = px.right - px.left;
	const int32_t bh = px.bottom - px.top;
	if (bw <= 0 || bh <= 0)
	{
		return;
	}

	char shortened[IW3_PATH_CAP];
	dd_string shown = text;
	ld_size extent = iw3_measure_text(p, font, shown);
	paint_measure_ctx mctx = {p, font};

	if ((format & IW3_TEXT_PATH_ELLIPSIS) != 0 && extent.width > bw)
	{
		shown = iw3_path_ellipsis(text, bw, paint_measure_cb, &mctx, dd_slice_of(shortened, sizeof shortened));
		extent = iw3_measure_text(p, font, shown);
	}
	else if ((format & IW3_TEXT_END_ELLIPSIS) != 0 && extent.width > bw)
	{
		const dd_string dots = iw3_cs("...");
		const int32_t dw = iw3_measure_text(p, font, dots).width;
		const size_t pfx = fitting_prefix_len(text, bw > dw ? bw - dw : 0, paint_measure_cb, &mctx);
		iw3_text_copy(dd_slice_of(shortened, sizeof shortened), dd_string_make(text.p, pfx));
		shown = iw3_text_append(dd_slice_of(shortened, sizeof shortened), dots);
		extent = iw3_measure_text(p, font, shown);
	}

	int32_t x = px.left;
	if ((format & IW3_TEXT_CENTER) != 0)
	{
		x += (bw - extent.width) / 2;
	}
	else if ((format & IW3_TEXT_RIGHT) != 0)
	{
		x += bw - extent.width;
	}
	int32_t y = px.top;
	if ((format & IW3_TEXT_VCENTER) != 0)
	{
		y += (bh - extent.height) / 2;
	}

	const draw_text_layout* layout = NULL;
	if (draw_text_layout_build(p->text, p->scratch, font, DRAW_TEXT_SINGLE_LINE, shown, bw, bh, &layout) == DD_OK &&
	    layout != NULL)
	{
		draw_list_text(p->rec, layout, (ld_point){x, y}, colour, (draw_highlight_view){NULL, 0});
	}
}

void iw3_draw_scrollbar(const ui_paint_event* p, const ui_theme* theme, ld_rectf track, ld_rectf thumb, bool vertical)
{
	if (p == NULL || p->rec == NULL || rectf_empty(track))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	iw3_draw_fill(p, track, ui_color_draw(t.track));

	const float tw = thumb.width;
	const float th = thumb.height;
	const float min_dim = tw < th ? tw : th;
	const float max_inset = min_dim > 1.0f ? (min_dim - 1.0f) * 0.5f : 0.0f;
	const float thickness = vertical ? track.width : track.height;
	float inset = thickness / 6.0f;
	if (inset > max_inset)
	{
		inset = max_inset;
	}
	if (inset < 0.0f)
	{
		inset = 0.0f;
	}
	const ld_rectf inset_thumb = {thumb.x + inset, thumb.y + inset, thumb.width - 2.0f * inset,
	                              thumb.height - 2.0f * inset};
	iw3_draw_fill(p, inset_thumb, ui_color_draw(t.thumb));
}

void iw3_draw_scrollbar_mark(const ui_paint_event* p, const ui_theme* theme, ld_rectf track, int32_t thumb_len,
                             int32_t viewport_extent, int32_t content_extent, int32_t content_pos, bool vertical)
{
	if (p == NULL || p->rec == NULL || rectf_empty(track) || content_extent <= 0)
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const float track_len = vertical ? track.height : track.width;
	const float usable = track_len - (float)thumb_len;
	const float denom = (float)(content_extent > viewport_extent ? content_extent - viewport_extent : content_extent);
	const float frac = denom > 0.0f ? iw3_clamp_f32((float)content_pos / denom, 0.0f, 1.0f) : 0.0f;
	const float pos = (float)thumb_len * 0.5f + usable * frac;
	const float mark_t = 2.0f;

	ld_rectf mark;
	if (vertical)
	{
		mark = (ld_rectf){track.x, track.y + pos - mark_t * 0.5f, track.width, mark_t};
	}
	else
	{
		mark = (ld_rectf){track.x + pos - mark_t * 0.5f, track.y, mark_t, track.height};
	}
	iw3_draw_fill(p, mark, ui_color_draw(t.accent));
}

/* ---- Panel, icon, text and badge drawing --------------------------------------------------------------------- */

void iw3_draw_stack_panel(const ui_paint_event* p, const ui_theme* theme, ld_rectf bounds)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const ld_rect px = dip_to_px(p, bounds);
	const int32_t radius = dip_px(p, (float)t.metrics.radius);
	draw_list_fill_rounded_rect(p->rec, px, radius, ui_color_draw(t.panel));
}

void iw3_draw_icon(const ui_paint_event* p, const ui_theme* theme, draw_font icon_font, uint32_t icon, ld_rectf bounds,
                   draw_color fg, draw_color bg)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const ld_rect px = dip_to_px(p, bounds);

	if (bg.a > 0.0f)
	{
		draw_list_fill_rounded_rect(p->rec, px, dip_px(p, (float)t.metrics.radius), bg);
	}
	if (icon == 0 || icon_font == 0 || p->text == NULL || p->scratch == NULL)
	{
		return;
	}

	uint8_t utf8[8];
	const size_t n = txt_utf8_encode(icon, dd_slice_of(utf8, sizeof utf8));
	if (n == 0)
	{
		return;
	}

	const draw_text_layout* layout = NULL;
	const int32_t w = px.right - px.left;
	const int32_t h = px.bottom - px.top;
	if (draw_text_layout_build(p->text, p->scratch, icon_font, DRAW_TEXT_SINGLE_LINE_CENTRE, dd_string_make(utf8, n), w,
	                           h, &layout) == DD_OK &&
	    layout != NULL)
	{
		const int32_t y = px.top + (h - layout->extent.height) / 2;
		draw_list_text(p->rec, layout, (ld_point){px.left, y}, fg, (draw_highlight_view){NULL, 0});
	}
}

void iw3_draw_rating(const ui_paint_event* p, const ui_theme* theme, draw_font icon_font, ld_rectf bounds,
                     int32_t rating, int32_t hover_rating, bool can_edit)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const float cell_w = bounds.width / 5.0f;
	const float alpha = can_edit ? 1.0f : 0.35f;

	for (int32_t i = 1; i <= 5; ++i)
	{
		const ld_rectf cell = {
			bounds.x + (float)(i - 1) * cell_w,
			bounds.y,
			cell_w,
			bounds.height,
		};
		const bool filled = (hover_rating > 0 ? i <= hover_rating : i <= rating);
		const uint32_t glyph = filled ? IW3_ICON_STAR_FILLED : IW3_ICON_STAR;
		const draw_color base = ui_color_draw(filled ? t.rating : t.text_muted);
		const draw_color fg = draw_color_with_alpha(base, base.a * alpha);
		iw3_draw_icon(p, &t, icon_font, glyph, cell, fg, (draw_color){0.0f, 0.0f, 0.0f, 0.0f});
	}
}

int32_t iw3_rating_hit(ld_rectf bounds, ld_pointf at)
{
	if (rectf_empty(bounds) || !rectf_contains(bounds, at))
	{
		return 0;
	}
	const float cell_w = bounds.width / 5.0f;
	if (cell_w <= 0.0f)
	{
		return 0;
	}
	int32_t star = (int32_t)((at.x - bounds.x) / cell_w) + 1;
	return iw3_clamp_i32(star, 1, 5);
}

void iw3_draw_rate_label_badge(const ui_paint_event* p, const ui_theme* theme, draw_font icon_font, ld_rectf bounds,
                               dd_string label, int32_t rating, float alpha)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const iw3_rate_label_def* def = iw3_find_rate_label_def(label);
	uint32_t icon = IW3_ICON_STAR;
	draw_color fg = ui_color_draw(t.text_muted);

	if (rating < 0)
	{
		icon = iw3_rate_label_reject.icon;
		fg = ui_color_draw(iw3_rate_label_reject.color);
	}
	else if (def != NULL)
	{
		icon = def->icon;
		fg = ui_color_draw(def->color);
	}

	fg = draw_color_with_alpha(fg, fg.a * alpha);
	iw3_draw_icon(p, &t, icon_font, icon, bounds, fg, (draw_color){0.0f, 0.0f, 0.0f, 0.0f});
}

void iw3_draw_pin_badge(const ui_paint_event* p, const ui_theme* theme, draw_font icon_font, ld_rectf bounds,
                        float alpha)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const draw_color fg = draw_color_with_alpha(ui_color_draw(UINT32_C(0xFF3399FF)), alpha);
	iw3_draw_icon(p, &t, icon_font, IW3_ICON_PIN, bounds, fg, (draw_color){0.0f, 0.0f, 0.0f, 0.0f});
}

void iw3_draw_badge(const ui_paint_event* p, const ui_theme* theme, draw_font text_font, draw_font icon_font,
                    ld_rectf bounds, dd_string text, uint32_t icon, ui_color bg_color, ui_color fg_color)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const draw_color bg = ui_color_draw(bg_color != 0 ? bg_color : t.badge);
	const draw_color fg = ui_color_draw(fg_color != 0 ? fg_color : t.badge_text);
	const ld_rect px = dip_to_px(p, bounds);
	const int32_t radius = dip_px(p, (float)t.metrics.radius);
	const int32_t pad = dip_px(p, (float)t.metrics.pad_x * 0.5f);

	draw_list_fill_rounded_rect(p->rec, px, radius, bg);

	float left = bounds.x + (float)t.metrics.pad_x * 0.5f;
	if (icon != 0 && icon_font != 0)
	{
		const float side = bounds.height;
		const ld_rectf icon_rect = {left, bounds.y, side, side};
		iw3_draw_icon(p, &t, icon_font, icon, icon_rect, fg, (draw_color){0.0f, 0.0f, 0.0f, 0.0f});
		left += side + (float)t.metrics.gap * 0.5f;
	}

	if (text.len > 0 && text_font != 0 && p->text != NULL && p->scratch != NULL)
	{
		const float text_w = (bounds.x + bounds.width) - left;
		const ld_rect text_px = dip_to_px(p, (ld_rectf){left, bounds.y, text_w, bounds.height});
		const int32_t w = text_px.right - text_px.left - pad;
		const int32_t h = text_px.bottom - text_px.top;
		if (w > 0 && h > 0)
		{
			const draw_text_layout* layout = NULL;
			if (draw_text_layout_build(p->text, p->scratch, text_font, DRAW_TEXT_SINGLE_LINE, text, w, h, &layout) ==
			        DD_OK &&
			    layout != NULL)
			{
				const int32_t y = text_px.top + (h - layout->extent.height) / 2;
				draw_list_text(p->rec, layout, (ld_point){text_px.left, y}, fg, (draw_highlight_view){NULL, 0});
			}
		}
	}
}

void iw3_draw_progress_bar(const ui_paint_event* p, const ui_theme* theme, ld_rectf bounds, double fraction,
                           bool paused, bool failed)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const ld_rect px = dip_to_px(p, bounds);
	const int32_t radius = dip_px(p, (float)t.metrics.progress * 0.5f);

	draw_list_fill_rounded_rect(p->rec, px, radius, ui_color_draw(t.track));

	const double clamped = iw3_clamp_f64(fraction, 0.0, 1.0);
	const int32_t fill_w = (int32_t)lround((double)(px.right - px.left) * clamped);
	if (fill_w > 0)
	{
		const ld_rect fill_px = {px.left, px.top, px.left + fill_w, px.bottom};
		const ui_color c = failed ? t.error : (paused ? t.warning : t.fill);
		draw_list_fill_rounded_rect(p->rec, fill_px, radius, ui_color_draw(c));
	}
}

void iw3_draw_scrubber(const ui_paint_event* p, const ui_theme* theme, ld_rectf bounds, double position,
                       double duration, double hover_fraction, bool tracking)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const float mid_y = bounds.y + bounds.height * 0.5f;
	const float track_h = (float)t.metrics.slider_track;
	const ld_rectf track = {bounds.x, mid_y - track_h * 0.5f, bounds.width, track_h};
	const double frac = (duration > 0.0) ? (position / duration) : 0.0;

	iw3_draw_progress_bar(p, &t, track, frac, false, false);

	if (hover_fraction >= 0.0 && hover_fraction <= 1.0)
	{
		const float hx = bounds.x + bounds.width * (float)hover_fraction;
		const ld_rectf hover_line = {hx - 1.0f, bounds.y, 2.0f, bounds.height};
		draw_list_fill_rect(p->rec, dip_to_px(p, hover_line), draw_color_with_alpha(ui_color_draw(t.text), 0.45f));
	}

	const float clamped = (float)iw3_clamp_f64(frac, 0.0, 1.0);
	const float thumb_d = tracking ? (float)t.metrics.slider_thumb : (float)t.metrics.slider_thumb * 0.75f;
	const float tx = bounds.x + bounds.width * clamped;
	const ld_rectf thumb = {tx - thumb_d * 0.5f, mid_y - thumb_d * 0.5f, thumb_d, thumb_d};
	draw_list_fill_ellipse(p->rec, dip_to_px(p, thumb), ui_color_draw(tracking ? t.accent : t.thumb));
}

double iw3_scrubber_fraction_at(ld_rectf bounds, ld_pointf at)
{
	const float w = bounds.width;
	if (w <= 0.0f)
	{
		return 0.0;
	}
	return iw3_clamp_f64((double)(at.x - bounds.x) / (double)w, 0.0, 1.0);
}

void iw3_draw_text_runs(const ui_paint_event* p, draw_font font, draw_text_style style, dd_string text, ld_rectf bounds,
                        draw_color base_colour, draw_highlight_view highlights)
{
	if (p == NULL || p->rec == NULL || p->text == NULL || p->scratch == NULL || font == 0 || text.len == 0 ||
	    rectf_empty(bounds))
	{
		return;
	}
	const ld_rect px = dip_to_px(p, bounds);
	const draw_text_layout* layout = NULL;
	if (draw_text_layout_build(p->text, p->scratch, font, style, text, px.right - px.left, px.bottom - px.top,
	                           &layout) == DD_OK &&
	    layout != NULL)
	{
		draw_list_text(p->rec, layout, (ld_point){px.left, px.top}, base_colour, highlights);
	}
}

void iw3_draw_link_run(const ui_paint_event* p, const ui_theme* theme, draw_font font, dd_string text, ld_rectf bounds,
                       bool hovered)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	const draw_color c = ui_color_draw(t.link);
	iw3_draw_text_runs(p, font, DRAW_TEXT_SINGLE_LINE, text, bounds, c, (draw_highlight_view){NULL, 0});

	if (hovered)
	{
		const float s = p->scale > 0.0f ? p->scale : 1.0f;
		const ld_rect px = dip_to_px(p, bounds);
		const float y = (float)(px.bottom - 1);
		draw_list_line(p->rec, (ld_pointf){(float)px.left, y}, (ld_pointf){(float)px.right, y}, s, c);
	}
}

void iw3_draw_view_info(const ui_paint_event* p, const ui_theme* theme, draw_font heading_font, draw_font body_font,
                        draw_font icon_font, ld_rectf bounds, uint32_t icon, dd_string heading, dd_string detail)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds))
	{
		return;
	}
	const ui_theme t = resolve_theme(theme);
	iw3_draw_stack_panel(p, &t, bounds);

	const float pad = (float)t.metrics.pad_x;
	const float icon_side = 32.0f;
	float x = bounds.x + pad;
	const float y = bounds.y + (float)t.metrics.pad_y;

	if (icon != 0 && icon_font != 0)
	{
		const ld_rectf icon_box = {x, y, icon_side, icon_side};
		const draw_color badge_bg = draw_color_with_alpha(ui_color_draw(t.accent), 0.15f);
		iw3_draw_icon(p, &t, icon_font, icon, icon_box, ui_color_draw(t.accent), badge_bg);
		x += icon_side + (float)t.metrics.gap;
	}

	const float text_w = (bounds.x + bounds.width - pad) - x;
	const ld_rectf head_box = {x, y, text_w, 22.0f};
	iw3_draw_text_runs(p, heading_font, DRAW_TEXT_SINGLE_LINE, heading, head_box, ui_color_draw(t.text),
	                   (draw_highlight_view){NULL, 0});

	if (detail.len > 0)
	{
		const float body_h = (bounds.y + bounds.height - (float)t.metrics.pad_y) - (y + 24.0f);
		const ld_rectf body_box = {x, y + 24.0f, text_w, body_h};
		iw3_draw_text_runs(p, body_font, DRAW_TEXT_MULTILINE, detail, body_box, ui_color_draw(t.text_muted),
		                   (draw_highlight_view){NULL, 0});
	}
}

void iw3_draw_shown_elsewhere(const ui_paint_event* p, ld_rectf bounds, float alpha)
{
	if (p == NULL || p->rec == NULL || rectf_empty(bounds) || alpha <= 0.0f)
	{
		return;
	}
	const draw_color outer = {0.0f, 0.0f, 0.0f, 0.45f * alpha};
	const draw_color inner = {1.0f, 1.0f, 1.0f, 0.85f * alpha};
	iw3_draw_outline(p, bounds, outer, 2.0f);
	const ld_rectf inset = {bounds.x + 2.0f, bounds.y + 2.0f, bounds.width - 4.0f, bounds.height - 4.0f};
	if (!rectf_empty(inset))
	{
		iw3_draw_outline(p, inset, inner, 1.0f);
	}
}

/* ---- Zoom navigator ------------------------------------------------------------------------------------------ */

static ld_sizef scale_dims_fit(ld_size dims, float limit)
{
	if (dims.width <= 0 || dims.height <= 0 || limit <= 0.0f)
	{
		return (ld_sizef){limit, limit};
	}
	const float w = (float)dims.width;
	const float h = (float)dims.height;
	const float scale = (w > h) ? (limit / w) : (limit / h);
	return (ld_sizef){w * scale, h * scale};
}

static float min_f(float a, float b)
{
	return a < b ? a : b;
}

static float max_f(float a, float b)
{
	return a > b ? a : b;
}

static ld_rectf rectf_from_edges(float left, float top, float right, float bottom)
{
	return (ld_rectf){left, top, right - left, bottom - top};
}

/* The corners a stored picture's top left, top right, bottom right and bottom left land on when it is shown by o in
   px, as libdesktop's viewer draws it. */
static draw_quad oriented_quad(ld_rect px, dd_orientation o)
{
	const ld_pointf tl = {(float)px.left, (float)px.top};
	const ld_pointf tr = {(float)px.right, (float)px.top};
	const ld_pointf br = {(float)px.right, (float)px.bottom};
	const ld_pointf bl = {(float)px.left, (float)px.bottom};
	switch (o)
	{
	case DD_ORIENTATION_TOP_RIGHT: return (draw_quad){tr, tl, bl, br};
	case DD_ORIENTATION_BOTTOM_RIGHT: return (draw_quad){br, bl, tl, tr};
	case DD_ORIENTATION_BOTTOM_LEFT: return (draw_quad){bl, br, tr, tl};
	case DD_ORIENTATION_LEFT_TOP: return (draw_quad){tl, bl, br, tr};
	case DD_ORIENTATION_RIGHT_TOP: return (draw_quad){tr, br, bl, tl};
	case DD_ORIENTATION_RIGHT_BOTTOM: return (draw_quad){br, tr, tl, bl};
	case DD_ORIENTATION_LEFT_BOTTOM: return (draw_quad){bl, tl, tr, br};
	case DD_ORIENTATION_NONE:
	case DD_ORIENTATION_TOP_LEFT: return (draw_quad){tl, tr, br, bl};
	}
	return (draw_quad){tl, tr, br, bl};
}

static void zoom_part_back(const ui_paint_event* p, const iw3_zoom_overlay_params* params, iw3_zoom_part part,
                           ld_rectf bounds)
{
	if (rectf_empty(bounds) || params->hover != (uint8_t)part)
	{
		return;
	}
	const float strength = params->pressed == (uint8_t)part ? 0.25f : 0.15f;
	draw_list_fill_rect(p->rec, dip_to_px(p, bounds), (draw_color){1.0f, 1.0f, 1.0f, params->alpha * strength});
}

void iw3_draw_zoom_overlay(const ui_paint_event* p, const ui_theme* theme, draw_font text_font, draw_font icon_font,
                           ld_rectf bounds, const iw3_zoom_overlay_params* params, iw3_zoom_overlay_layout* out_layout)
{
	iw3_zoom_overlay_layout l;
	memset(&l, 0, sizeof l);
	if (out_layout != NULL)
	{
		*out_layout = l;
	}
	if (p == NULL || p->rec == NULL || params == NULL || rectf_empty(bounds) || params->zoom_texture.generation == 0)
	{
		return;
	}

	const ui_theme t = resolve_theme(theme);
	const bool readout_only = params->readout_only;

	char text_buf[32];
	(void)snprintf(text_buf, sizeof text_buf, "%d%%", params->scale_percent);
	const dd_string text = dd_string_cstr(text_buf);

	const float s = p->scale > 0.0f ? p->scale : 1.0f;
	ld_size text_px = {(int32_t)lroundf(48.0f * s), (int32_t)lroundf(16.0f * s)};
	if (p->text != NULL && text_font != 0)
	{
		ld_size measured = {0, 0};
		if (draw_text_measure(p->text, text_font, DRAW_TEXT_SINGLE_LINE, text, (int32_t)lroundf(400.0f * s), 0,
		                      &measured) == DD_OK &&
		    measured.height > 0)
		{
			text_px = measured;
		}
	}

	const float unit = (float)t.metrics.unit > 0.0f ? (float)t.metrics.unit : 4.0f;
	const float margin = unit * 2.0f;
	const float label_h = (float)text_px.height / s + unit * 2.0f;
	const float room_w = bounds.width - margin * 2.0f;
	const float room_h = bounds.height - margin * 2.0f - label_h;
	const float zoom_dim = min_f((float)(params->navigator_dip > 0 ? params->navigator_dip : IW3_ZOOM_NAVIGATOR_DIP),
	                             min_f(room_w, room_h));
	if (zoom_dim < 32.0f)
	{
		/* No room for a thumbnail worth reading: no navigator, and so nothing held from the picture. */
		return;
	}

	ld_size shown_dims = params->zoom_tex_dims;
	if (dd_orientation_swaps_axes(params->zoom_tex_orientation))
	{
		shown_dims = (ld_size){shown_dims.height, shown_dims.width};
	}
	const ld_sizef zoom_dims = scale_dims_fit(shown_dims, zoom_dim);
	const float text_w = (float)text_px.width / s + unit * 2.0f;
	const float panel_w = readout_only ? max_f(zoom_dims.width, min_f(text_w, room_w)) : zoom_dim;
	const float right = bounds.x + bounds.width - margin;
	const float top = bounds.y + margin;

	l.panel = (ld_rectf){right - panel_w, top + label_h, panel_w, zoom_dims.height};
	l.navigator = (ld_rectf){l.panel.x + (panel_w - zoom_dims.width) * 0.5f, l.panel.y, zoom_dims.width,
	                         zoom_dims.height};
	const float label_w = readout_only ? min_f(text_w, panel_w) : panel_w;
	l.label = (ld_rectf){right - label_w, top, label_w, label_h};

	if (!readout_only)
	{
		const float btn_w = min_f(label_h, label_w / 5.0f);
		const float lx = l.label.x;
		const float lr = l.label.x + l.label.width;
		const float ly = l.label.y;
		const float lb = l.label.y + l.label.height;
		l.fit = rectf_from_edges(lx, ly, lx + btn_w, lb);
		l.out = rectf_from_edges(lx + btn_w, ly, lx + btn_w * 2.0f, lb);
		l.options = rectf_from_edges(lr - btn_w, ly, lr, lb);
		l.in = rectf_from_edges(l.options.x - btn_w, ly, l.options.x, lb);
		l.actual = rectf_from_edges(l.out.x + l.out.width, ly, l.in.x, lb);
	}
	if (out_layout != NULL)
	{
		*out_layout = l;
	}

	const float alpha = params->alpha;
	if (alpha <= 0.0f)
	{
		return;
	}

	ld_rectf shown = l.navigator;
	const ld_rectf f = params->shown_fraction;
	if (!rectf_empty(f))
	{
		shown = ld_rectf_intersect((ld_rectf){l.navigator.x + f.x * l.navigator.width,
		                                      l.navigator.y + f.y * l.navigator.height, f.width * l.navigator.width,
		                                      f.height * l.navigator.height},
		                           l.navigator);
	}

	draw_list_fill_rect(p->rec, dip_to_px(p, l.label), (draw_color){0.0f, 0.0f, 0.0f, alpha * 0.5f});
	const draw_color fg = {1.0f, 1.0f, 1.0f, alpha};
	const draw_color no_bg = {0.0f, 0.0f, 0.0f, 0.0f};
	if (readout_only)
	{
		iw3_draw_text_runs(p, text_font, DRAW_TEXT_SINGLE_LINE_CENTRE, text, l.label, fg,
		                   (draw_highlight_view){NULL, 0});
	}
	else
	{
		zoom_part_back(p, params, IW3_ZOOM_PART_FIT, l.fit);
		zoom_part_back(p, params, IW3_ZOOM_PART_OUT, l.out);
		zoom_part_back(p, params, IW3_ZOOM_PART_ACTUAL, l.actual);
		zoom_part_back(p, params, IW3_ZOOM_PART_IN, l.in);
		zoom_part_back(p, params, IW3_ZOOM_PART_MORE, l.options);
		iw3_draw_icon(p, &t, icon_font, IW3_ICON_FIT, l.fit, fg, no_bg);
		iw3_draw_icon(p, &t, icon_font, IW3_ICON_ZOOM_OUT, l.out, fg, no_bg);
		iw3_draw_text_runs(p, text_font, DRAW_TEXT_SINGLE_LINE_CENTRE, text, l.actual, fg,
		                   (draw_highlight_view){NULL, 0});
		iw3_draw_icon(p, &t, icon_font, IW3_ICON_ZOOM_IN, l.in, fg, no_bg);
		iw3_draw_icon(p, &t, icon_font, IW3_ICON_MORE, l.options, fg, no_bg);
	}

	draw_list_fill_rect(p->rec, dip_to_px(p, l.panel), draw_color_with_alpha(ui_color_draw(t.panel), alpha));
	const draw_quad quad = oriented_quad(dip_to_px(p, l.navigator), params->zoom_tex_orientation);
	draw_list_image_quad(p->rec, params->zoom_texture, &quad, (ld_rect){0, 0, 0, 0}, alpha, DRAW_SAMPLER_BILINEAR);
	const draw_color excluded = {0.0f, 0.0f, 0.0f, alpha * 0.5f};
	draw_list_fill_border(p->rec, dip_to_px(p, shown), dip_to_px(p, l.navigator), excluded, excluded);
	if (params->hover == (uint8_t)IW3_ZOOM_PART_THUMB)
	{
		const float strength = params->pressed == (uint8_t)IW3_ZOOM_PART_THUMB ? 0.9f : 0.6f;
		draw_list_stroke_rect(p->rec, dip_to_px(p, shown), dip_px(p, 1.0f),
		                      (draw_color){1.0f, 1.0f, 1.0f, alpha * strength});
	}
}

static bool rectf_holds(ld_rectf r, ld_pointf at)
{
	return !rectf_empty(r) && rectf_contains(r, at);
}

iw3_zoom_part iw3_zoom_overlay_hit(const iw3_zoom_overlay_layout* layout, ld_pointf at)
{
	if (layout == NULL)
	{
		return IW3_ZOOM_PART_NONE;
	}
	if (rectf_holds(layout->navigator, at))
	{
		return IW3_ZOOM_PART_THUMB;
	}
	const struct
	{
		ld_rectf r;
		iw3_zoom_part part;
	} parts[] = {
		{layout->fit, IW3_ZOOM_PART_FIT}, {layout->out, IW3_ZOOM_PART_OUT},      {layout->actual, IW3_ZOOM_PART_ACTUAL},
		{layout->in, IW3_ZOOM_PART_IN},   {layout->options, IW3_ZOOM_PART_MORE},
	};
	for (size_t i = 0; i < sizeof parts / sizeof parts[0]; ++i)
	{
		if (rectf_holds(parts[i].r, at))
		{
			return parts[i].part;
		}
	}
	return IW3_ZOOM_PART_NONE;
}

void iw3_animate_alpha_reset(iw3_animate_alpha* self, float val, float target)
{
	if (self != NULL)
	{
		self->val = val;
		self->target = target;
	}
}

void iw3_animate_alpha_set_target(iw3_animate_alpha* self, float target)
{
	if (self != NULL)
	{
		self->target = target;
	}
}

bool iw3_animate_alpha_step(iw3_animate_alpha* self)
{
	if (self == NULL)
	{
		return false;
	}
	const float dd = self->target - self->val;
	if (dd == 0.0f)
	{
		return false;
	}
	if (fabsf(dd) <= 0.001f)
	{
		self->val = self->target;
		return true;
	}
	self->val += dd * 0.33302274f; /* 1 - exp(-24.3 / 60): the step a 60 Hz frame takes */
	return true;
}

/* ---- SelectionStack ------------------------------------------------------------------------------------------ */

void iw3_selection_stack_init(iw3_selection_stack* stack)
{
	if (stack == NULL)
	{
		return;
	}
	iw3_array_init(&stack->sections, sizeof(iw3_stack_section));
}

void iw3_selection_stack_free(iw3_selection_stack* stack)
{
	if (stack == NULL)
	{
		return;
	}
	for (size_t i = 0; i < stack->sections.count; ++i)
	{
		iw3_stack_section* sec = (iw3_stack_section*)iw3_array_at(&stack->sections, i);
		iw3_array_free(&sec->rows);
	}
	iw3_array_free(&stack->sections);
}

static iw3_stack_section* stack_push_section(iw3_selection_stack* stack, dd_string title)
{
	iw3_stack_section* sec = (iw3_stack_section*)iw3_array_push(&stack->sections);
	if (sec == NULL)
	{
		return NULL;
	}
	iw3_array_init(&sec->rows, sizeof(iw3_stack_row));
	iw3_text_copy(dd_slice_of(sec->title, sizeof sec->title), title);
	return sec;
}

static void section_add_bullet(iw3_stack_section* sec, iw3_icon icon, dd_string text)
{
	if (sec == NULL || text.len == 0)
	{
		return;
	}
	iw3_stack_row* row = (iw3_stack_row*)iw3_array_push(&sec->rows);
	if (row == NULL)
	{
		return;
	}
	row->kind = IW3_STACK_ROW_BULLET;
	row->icon = icon;
	iw3_text_copy(dd_slice_of(row->value1, sizeof row->value1), text);
}

static void section_add_compare(iw3_stack_section* sec, dd_string label, dd_string a, dd_string b, bool always_both,
                                bool rank1, bool rank2)
{
	if (sec == NULL || (a.len == 0 && b.len == 0))
	{
		return;
	}
	iw3_stack_row* row = (iw3_stack_row*)iw3_array_push(&sec->rows);
	if (row == NULL)
	{
		return;
	}
	row->kind = IW3_STACK_ROW_COMPARE;
	iw3_text_copy(dd_slice_of(row->label, sizeof row->label), label);
	iw3_text_copy(dd_slice_of(row->value1, sizeof row->value1), a);
	if (!always_both && a.len > 0 && dd_string_eq(a, b))
	{
		row->value2_same_as_first = true;
		iw3_text_copy(dd_slice_of(row->value2, sizeof row->value2), iw3_cs("="));
	}
	else
	{
		iw3_text_copy(dd_slice_of(row->value2, sizeof row->value2), b);
	}
	row->rank1 = rank1;
	row->rank2 = rank2;
}

static void section_add_link(iw3_stack_section* sec, dd_string text, uint32_t command)
{
	if (sec == NULL || text.len == 0)
	{
		return;
	}
	iw3_stack_row* row = (iw3_stack_row*)iw3_array_push(&sec->rows);
	if (row == NULL)
	{
		return;
	}
	row->kind = IW3_STACK_ROW_LINK;
	iw3_text_copy(dd_slice_of(row->value1, sizeof row->value1), text);
	row->command = command;
}

dd_status iw3_selection_stack_build(iw3_selection_stack* stack, const iw3_selection_stack_input* input)
{
	if (stack == NULL || input == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	for (size_t i = 0; i < stack->sections.count; ++i)
	{
		iw3_stack_section* sec = (iw3_stack_section*)iw3_array_at(&stack->sections, i);
		iw3_array_free(&sec->rows);
	}
	iw3_array_clear(&stack->sections);

	if (input->item_count == 0)
	{
		return DD_OK;
	}

	/* 2-up comparison */
	if (input->item_count == 2 && input->comparing)
	{
		const iw3_folder_item* a = &input->items[0];
		const iw3_folder_item* b = &input->items[1];
		const iw3_item_metadata* md_a = input->metadata_count > 0 ? input->metadata[0] : NULL;
		const iw3_item_metadata* md_b = input->metadata_count > 1 ? input->metadata[1] : NULL;

		iw3_stack_section* sec = stack_push_section(stack, iw3_cs("Comparing files"));
		if (sec == NULL)
		{
			return DD_NO_MEMORY;
		}

		switch (input->equality)
		{
		case IW3_COMPARE_EQUALITY_IDENTICAL:
			iw3_text_copy(dd_slice_of(sec->equality_banner, sizeof sec->equality_banner),
			              iw3_cs("Items are identical"));
			break;
		case IW3_COMPARE_EQUALITY_PIXELS_IDENTICAL:
			iw3_text_copy(dd_slice_of(sec->equality_banner, sizeof sec->equality_banner),
			              iw3_cs("Pixels are identical, files are not identical"));
			break;
		case IW3_COMPARE_EQUALITY_DIFFERENT:
			iw3_text_copy(dd_slice_of(sec->equality_banner, sizeof sec->equality_banner),
			              iw3_cs("Items are not identical"));
			break;
		case IW3_COMPARE_EQUALITY_UNKNOWN: break;
		}

		iw3_display_comparison* cmp = (iw3_display_comparison*)dd_alloc(iw3_alloc_process(),
		                                                                sizeof(iw3_display_comparison));
		if (cmp == NULL)
		{
			return DD_NO_MEMORY;
		}
		iw3_display_compare(a, md_a, b, md_b, cmp);
		section_add_compare(sec, iw3_cs("Name"), iw3_cs(cmp->names[0]), iw3_cs(cmp->names[1]), true, false, false);

		const uint64_t size_a = (md_a != NULL && md_a->has_size) ? md_a->size : (a->has_size ? a->size : 0);
		const uint64_t size_b = (md_b != NULL && md_b->has_size) ? md_b->size : (b->has_size ? b->size : 0);
		const int64_t taken_a = md_a != NULL ? md_a->taken : 0;
		const int64_t taken_b = md_b != NULL ? md_b->taken : 0;
		const int64_t mod_a = (md_a != NULL && md_a->has_modified) ? md_a->modified : a->modified;
		const int64_t mod_b = (md_b != NULL && md_b->has_modified) ? md_b->modified : b->modified;
		const uint64_t px_a = (uint64_t)(a->width > 0 ? a->width : 0) * (uint64_t)(a->height > 0 ? a->height : 0);
		const uint64_t px_b = (uint64_t)(b->width > 0 ? b->width : 0) * (uint64_t)(b->height > 0 ? b->height : 0);

		for (size_t i = 0; i < cmp->line_count; ++i)
		{
			const iw3_display_compare_line* ln = &cmp->lines[i];
			const dd_string lbl = iw3_cs(ln->label);
			bool r1 = false;
			bool r2 = false;
			bool always_both = false;
			if (dd_string_eq(lbl, iw3_cs("Size")))
			{
				always_both = true;
				r1 = size_a > size_b;
				r2 = size_b > size_a;
			}
			else if (dd_string_eq(lbl, iw3_cs("Taken")))
			{
				always_both = true;
				r1 = taken_a > taken_b;
				r2 = taken_b > taken_a;
			}
			else if (dd_string_eq(lbl, iw3_cs("Modified")))
			{
				always_both = true;
				r1 = mod_a > mod_b;
				r2 = mod_b > mod_a;
			}
			else if (dd_string_eq(lbl, iw3_cs("Dimensions")))
			{
				always_both = true;
				r1 = px_a > px_b;
				r2 = px_b > px_a;
			}
			else if (dd_string_eq(lbl, iw3_cs("Duration")))
			{
				always_both = true;
			}
			section_add_compare(sec, lbl, iw3_cs(ln->first), iw3_cs(ln->second), always_both, r1, r2);
		}
		dd_free(iw3_alloc_process(), cmp, sizeof(iw3_display_comparison));
		return DD_OK;
	}

	/* Multi-item summary */
	if (input->item_count > 1)
	{
		iw3_stack_section* sec = stack_push_section(stack, iw3_cs("Selection summary"));
		if (sec == NULL)
		{
			return DD_NO_MEMORY;
		}
		iw3_display_panel* sum = (iw3_display_panel*)dd_alloc(iw3_alloc_process(), sizeof(iw3_display_panel));
		if (sum == NULL)
		{
			return DD_NO_MEMORY;
		}
		iw3_display_summary((iw3_folder_item_view){input->items, input->item_count},
		                    (iw3_metadata_ptr_view){input->metadata, input->metadata_count}, input->total_selected,
		                    sum);
		section_add_bullet(sec, IW3_ICON_SELECTION, iw3_cs(sum->title));
		for (size_t i = 0; i < sum->row_count; ++i)
		{
			section_add_bullet(sec, sum->rows[i].icon, iw3_cs(sum->rows[i].text));
		}
		dd_free(iw3_alloc_process(), sum, sizeof(iw3_display_panel));
		if (input->pinned_path.len > 0)
		{
			char pin_buf[IW3_LINE_CAP];
			iw3_text_copy(dd_slice_of(pin_buf, sizeof pin_buf), iw3_cs("Pinned: "));
			iw3_text_append(dd_slice_of(pin_buf, sizeof pin_buf), input->pinned_path);
			section_add_bullet(sec, IW3_ICON_PIN, iw3_cs(pin_buf));
		}
		return DD_OK;
	}

	/* Single item */
	const iw3_folder_item* item = &input->items[0];
	const iw3_item_metadata* md = input->metadata_count > 0 ? input->metadata[0] : NULL;
	iw3_display_panel* panel = (iw3_display_panel*)dd_alloc(iw3_alloc_process(), sizeof(iw3_display_panel));
	if (panel == NULL)
	{
		return DD_NO_MEMORY;
	}
	iw3_display_single(item, md, input->compact, panel);

	iw3_stack_section* main_sec = stack_push_section(stack, iw3_cs(panel->title));
	if (main_sec == NULL)
	{
		dd_free(iw3_alloc_process(), panel, sizeof(iw3_display_panel));
		return DD_NO_MEMORY;
	}
	main_sec->has_rating = panel->has_rating;
	main_sec->rating = panel->rating;
	if (md != NULL && md->label.len > 0)
	{
		iw3_text_copy(dd_slice_of(main_sec->label, sizeof main_sec->label), md->label);
	}
	for (size_t i = 0; i < panel->row_count; ++i)
	{
		section_add_bullet(main_sec, panel->rows[i].icon, iw3_cs(panel->rows[i].text));
	}
	dd_free(iw3_alloc_process(), panel, sizeof(iw3_display_panel));

	if (!input->compact)
	{
		if (md != NULL && (md->description.len > 0 || md->synopsis.len > 0 || md->comment.len > 0))
		{
			iw3_stack_section* desc_sec = stack_push_section(stack, iw3_cs("Description"));
			if (desc_sec != NULL)
			{
				if (md->description.len > 0)
				{
					section_add_bullet(desc_sec, IW3_ICON_INFO, md->description);
				}
				if (md->synopsis.len > 0 && !dd_string_eq(md->synopsis, md->description))
				{
					section_add_bullet(desc_sec, IW3_ICON_INFO, md->synopsis);
				}
				if (md->comment.len > 0 && !dd_string_eq(md->comment, md->description))
				{
					section_add_bullet(desc_sec, IW3_ICON_INFO, md->comment);
				}
			}
		}

		if (input->verbose != NULL && iw3_verbose_info_has_content(input->verbose))
		{
			if (input->verbose_metadata && input->verbose->streams.count > 0)
			{
				iw3_stack_section* st_sec = stack_push_section(stack, iw3_cs("Streams"));
				if (st_sec != NULL)
				{
					for (size_t i = 0; i < input->verbose->streams.count; ++i)
					{
						const iw3_verbose_stream* st = (const iw3_verbose_stream*)iw3_array_at(&input->verbose->streams,
						                                                                       i);
						iw3_stack_row* row = (iw3_stack_row*)iw3_array_push(&st_sec->rows);
						if (row != NULL)
						{
							row->kind = IW3_STACK_ROW_STREAM;
							row->icon = IW3_ICON_STREAMS;
							snprintf(row->label, sizeof row->label, "#%d", st->index);
							iw3_text_copy(dd_slice_of(row->value1, sizeof row->value1), dd_string_cstr(st->title));
							iw3_text_copy(dd_slice_of(row->value2, sizeof row->value2), dd_string_cstr(st->codec));
						}
					}
				}
			}
			iw3_stack_section* toggle_sec = stack_push_section(stack, iw3_string_empty());
			if (toggle_sec != NULL)
			{
				section_add_link(toggle_sec,
				                 input->verbose_metadata ? iw3_cs("Hide verbose metadata")
				                                         : iw3_cs("Show verbose metadata"),
				                 IW3_CMD_VERBOSE_METADATA);
			}
		}
	}

	return DD_OK;
}
