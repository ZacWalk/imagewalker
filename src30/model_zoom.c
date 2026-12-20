// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Pure image zoom math (ZoomModel.h).

#include "model_zoom.h"

#include <limits.h>
#include <math.h>
#include <string.h>

// clang-format off
const double iw3_zoom_scale_ladder[IW3_ZOOM_SCALE_LADDER_COUNT] = {
	0.05, 0.07, 0.10, 0.15, 0.20, 0.25, 0.33, 0.50, 0.67, 0.75,
	1.00, 1.50, 2.00, 3.00, 4.00, 6.00, 8.00, 12.00, 16.00
};
// clang-format on

static double clamp_axis(double value, double source_extent, double viewport_extent, double scale)
{
	if (source_extent <= 0.0 || source_extent * scale <= viewport_extent)
	{
		return 0.5;
	}
	const double half_visible = viewport_extent / (2.0 * source_extent * scale);
	return iw3_clamp_f64(value, half_visible, 1.0 - half_visible);
}

static ld_pointf clamp_center(ld_pointf center, ld_sizef source, ld_sizef viewport, double scale)
{
	ld_pointf r;
	r.x = (float)clamp_axis((double)center.x, (double)source.width, (double)viewport.width, scale);
	r.y = (float)clamp_axis((double)center.y, (double)source.height, (double)viewport.height, scale);
	return r;
}

static bool double_equiv(double a, double b)
{
	return fabs(a - b) < 0.00001;
}

void iw3_zoom_view_state_init(iw3_zoom_view_state* self)
{
	if (self == NULL)
	{
		return;
	}
	memset(self, 0, sizeof *self);
	self->mode = IW3_ZOOM_SCALE_FIT;
	self->scale = 1.0;
	self->center.x = 0.5f;
	self->center.y = 0.5f;
	self->last_explicit_center.x = 0.5f;
	self->last_explicit_center.y = 0.5f;
	self->restore_mode = IW3_ZOOM_SCALE_EXPLICIT;
}

double iw3_zoom_fit_scale(ld_sizef source, ld_sizef viewport, bool enlarge)
{
	const double sw = (double)source.width;
	const double sh = (double)source.height;
	const double vw = (double)viewport.width;
	const double vh = (double)viewport.height;
	if (sw <= 0.0 || sh <= 0.0 || vw <= 0.0 || vh <= 0.0)
	{
		return 1.0;
	}
	const double sx = vw / sw;
	const double sy = vh / sh;
	const double scale = sx < sy ? sx : sy;
	return enlarge ? scale : (scale < 1.0 ? scale : 1.0);
}

double iw3_zoom_fit_variant_scale(iw3_zoom_scale_mode mode, ld_sizef source, ld_sizef viewport, bool enlarge)
{
	const double sw = (double)source.width;
	const double sh = (double)source.height;
	const double vw = (double)viewport.width;
	const double vh = (double)viewport.height;
	if (sw <= 0.0 || sh <= 0.0 || vw <= 0.0 || vh <= 0.0)
	{
		return 1.0;
	}
	double scale = iw3_zoom_fit_scale(source, viewport, enlarge);
	if (mode == IW3_ZOOM_SCALE_FIT_WIDTH)
	{
		scale = vw / sw;
	}
	else if (mode == IW3_ZOOM_SCALE_FILL)
	{
		const double sx = vw / sw;
		const double sy = vh / sh;
		scale = sx > sy ? sx : sy;
	}
	if (enlarge || mode != IW3_ZOOM_SCALE_FIT)
	{
		return scale;
	}
	return scale < 1.0 ? scale : 1.0;
}

double iw3_zoom_minimum_scale(double fit_scale)
{
	return fit_scale < 0.05 ? fit_scale : 0.05;
}

double iw3_zoom_maximum_scale(double fit_scale)
{
	return fit_scale > 16.0 ? fit_scale : 16.0;
}

int32_t iw3_zoom_accelerated_pan_offset(int32_t pointer_offset, int32_t ramp)
{
	if (ramp <= 0)
	{
		return pointer_offset;
	}
	const double magnitude = fabs((double)pointer_offset);
	const double accelerated = magnitude + magnitude * magnitude / (double)ramp;
	const double signed_offset = copysign(accelerated, (double)pointer_offset);
	const long rounded = lround(signed_offset);
	if (rounded < (long)INT32_MIN)
	{
		return INT32_MIN;
	}
	if (rounded > (long)INT32_MAX)
	{
		return INT32_MAX;
	}
	return (int32_t)rounded;
}

ld_pointf iw3_zoom_accelerate_pan(ld_pointf delta, double ramp)
{
	const double dx = (double)delta.x;
	const double dy = (double)delta.y;
	const double distance = hypot(dx, dy);
	if (distance <= 0.0 || ramp <= 0.0)
	{
		return delta;
	}
	const double factor = 1.0 + distance / ramp;
	return (ld_pointf){(float)(dx * factor), (float)(dy * factor)};
}

ld_pointf iw3_zoom_auto_pan_velocity(ld_pointf offset, double dead_zone, double max_speed)
{
	const double ox = (double)offset.x;
	const double oy = (double)offset.y;
	const double distance = hypot(ox, oy);
	if (distance <= dead_zone || max_speed <= 0.0)
	{
		return (ld_pointf){0.0f, 0.0f};
	}
	const double raw = (distance - dead_zone) * 8.0;
	const double speed = raw < max_speed ? raw : max_speed;
	const double k = speed / distance;
	return (ld_pointf){(float)(ox * k), (float)(oy * k)};
}

ld_pointf iw3_zoom_navigator_center(ld_pointf location, ld_sizef extent)
{
	const double w = (double)extent.width > 1.0 ? (double)extent.width : 1.0;
	const double h = (double)extent.height > 1.0 ? (double)extent.height : 1.0;
	return (ld_pointf){
		(float)iw3_clamp_f64((double)location.x / w, 0.0, 1.0),
		(float)iw3_clamp_f64((double)location.y / h, 0.0, 1.0),
	};
}

ld_pointf iw3_zoom_look_around_center(ld_pointf local, ld_sizef source, ld_sizef viewport, double scale)
{
	const double vw = (double)viewport.width;
	const double vh = (double)viewport.height;
	if (vw <= 0.0 || vh <= 0.0)
	{
		return (ld_pointf){0.5f, 0.5f};
	}
	const bool h_travel = (double)source.width * scale > vw + 1.0;
	const bool v_travel = (double)source.height * scale > vh + 1.0;
	return (ld_pointf){
		(float)(h_travel ? iw3_clamp_f64((double)local.x / vw, 0.0, 1.0) : 0.5),
		(float)(v_travel ? iw3_clamp_f64((double)local.y / vh, 0.0, 1.0) : 0.5),
	};
}

double iw3_zoom_view_state_effective_scale(const iw3_zoom_view_state* self, double fit)
{
	return iw3_zoom_view_state_is_fit(self) || (self->carried_fit && self->scale < fit) ? fit : self->scale;
}

bool iw3_zoom_view_state_is_effectively_fit(const iw3_zoom_view_state* self, double fit)
{
	return iw3_zoom_view_state_is_fit(self) || double_equiv(iw3_zoom_view_state_effective_scale(self, fit), fit);
}

bool iw3_zoom_view_state_is_magnified(const iw3_zoom_view_state* self, double fit)
{
	return iw3_zoom_view_state_effective_scale(self, fit) > fit + 0.000001;
}

void iw3_zoom_view_state_update_source(iw3_zoom_view_state* self, ld_sizef source, double fit)
{
	const bool source_changed = self->source.width > 0.0f && self->source.height > 0.0f &&
	                            (!double_equiv((double)self->source.width, (double)source.width) ||
	                             !double_equiv((double)self->source.height, (double)source.height));
	self->source = source;

	if (self->mode == IW3_ZOOM_SCALE_EXPLICIT && (source_changed || self->carried_fit))
	{
		self->carried_fit = self->scale < fit;
	}
}

void iw3_zoom_view_state_carry_to_source(iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport)
{
	self->source = source;
	const double fit = iw3_zoom_fit_scale(source, viewport, self->enlarge);
	self->carried_fit = !iw3_zoom_view_state_is_fit(self) && self->scale < fit;
}

void iw3_zoom_view_state_update_fit_variant(iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport, bool enlarge)
{
	if (self->mode == IW3_ZOOM_SCALE_FIT_WIDTH || self->mode == IW3_ZOOM_SCALE_FILL)
	{
		self->scale = iw3_zoom_fit_variant_scale(self->mode, source, viewport, enlarge);
		self->carried_fit = false;
	}
}

void iw3_zoom_view_state_fit(iw3_zoom_view_state* self)
{
	if (!iw3_zoom_view_state_is_fit(self))
	{
		self->restore_mode = self->mode;
		self->last_explicit_center = self->center;
		self->mode = IW3_ZOOM_SCALE_FIT;
	}
	self->carried_fit = false;
	self->center.x = 0.5f;
	self->center.y = 0.5f;
}

void iw3_zoom_view_state_fit_width(iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport)
{
	self->mode = IW3_ZOOM_SCALE_FIT_WIDTH;
	self->restore_mode = IW3_ZOOM_SCALE_FIT_WIDTH;
	self->scale = iw3_zoom_fit_variant_scale(IW3_ZOOM_SCALE_FIT_WIDTH, source, viewport, true);
	self->carried_fit = false;
	self->has_explicit = true;
	self->center = clamp_center(self->center, source, viewport, self->scale);
	self->last_explicit_center = self->center;
}

void iw3_zoom_view_state_fill(iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport)
{
	self->mode = IW3_ZOOM_SCALE_FILL;
	self->restore_mode = IW3_ZOOM_SCALE_FILL;
	self->scale = iw3_zoom_fit_variant_scale(IW3_ZOOM_SCALE_FILL, source, viewport, true);
	self->carried_fit = false;
	self->has_explicit = true;
	self->center = clamp_center(self->center, source, viewport, self->scale);
	self->last_explicit_center = self->center;
}

void iw3_zoom_view_state_set_explicit(iw3_zoom_view_state* self, double scale, ld_pointf center)
{
	self->mode = IW3_ZOOM_SCALE_EXPLICIT;
	self->restore_mode = IW3_ZOOM_SCALE_EXPLICIT;
	self->scale = scale;
	self->carried_fit = false;
	self->has_explicit = true;
	self->center.x = (float)iw3_clamp_f64((double)center.x, 0.0, 1.0);
	self->center.y = (float)iw3_clamp_f64((double)center.y, 0.0, 1.0);
	self->last_explicit_center = self->center;
}

void iw3_zoom_view_state_set_center(iw3_zoom_view_state* self, ld_pointf center)
{
	self->center.x = (float)iw3_clamp_f64((double)center.x, 0.0, 1.0);
	self->center.y = (float)iw3_clamp_f64((double)center.y, 0.0, 1.0);
	if (self->mode != IW3_ZOOM_SCALE_FIT)
	{
		self->last_explicit_center = self->center;
	}
}

void iw3_zoom_view_state_set_anchored(iw3_zoom_view_state* self, double scale, double old_scale, ld_sizef source,
                                      ld_sizef viewport, ld_pointf anchor)
{
	const ld_pointf src = iw3_zoom_view_state_source_point_at(self, source, viewport, old_scale, anchor);
	self->mode = IW3_ZOOM_SCALE_EXPLICIT;
	self->restore_mode = IW3_ZOOM_SCALE_EXPLICIT;
	self->scale = scale;
	self->carried_fit = false;
	self->has_explicit = true;
	iw3_zoom_view_state_center_source_point_at(self, src, source, viewport, scale, anchor);
}

ld_pointf iw3_zoom_view_state_source_point_at(const iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport,
                                              double fit, ld_pointf anchor)
{
	const iw3_zoom_geometry geo = iw3_zoom_view_state_geometry(self, source, viewport, fit);
	const double sw = (double)geo.destination.width;
	const double sh = (double)geo.destination.height;
	if (sw <= 0.0 || sh <= 0.0)
	{
		return (ld_pointf){0.5f, 0.5f};
	}
	return (ld_pointf){
		(float)iw3_clamp_f64(((double)anchor.x - (double)geo.destination.x) / sw, 0.0, 1.0),
		(float)iw3_clamp_f64(((double)anchor.y - (double)geo.destination.y) / sh, 0.0, 1.0),
	};
}

void iw3_zoom_view_state_center_source_point_at(iw3_zoom_view_state* self, ld_pointf source_point, ld_sizef source,
                                                ld_sizef viewport, double fit, ld_pointf anchor)
{
	const double scale = iw3_zoom_view_state_effective_scale(self, fit);
	const double sw = (double)source.width * scale;
	const double sh = (double)source.height * scale;
	const double vw = (double)viewport.width;
	const double vh = (double)viewport.height;
	if (sw <= 0.0 || sh <= 0.0)
	{
		return;
	}
	const ld_pointf raw = {
		(float)((vw * 0.5 - (double)anchor.x + (double)source_point.x * sw) / sw),
		(float)((vh * 0.5 - (double)anchor.y + (double)source_point.y * sh) / sh),
	};
	self->center = clamp_center(raw, source, viewport, scale);
	if (self->mode != IW3_ZOOM_SCALE_FIT)
	{
		self->last_explicit_center = self->center;
	}
}

void iw3_zoom_view_state_toggle_fit(iw3_zoom_view_state* self)
{
	if (iw3_zoom_view_state_is_fit(self))
	{
		if (self->has_explicit)
		{
			self->mode = self->restore_mode == IW3_ZOOM_SCALE_FIT ? IW3_ZOOM_SCALE_EXPLICIT : self->restore_mode;
			self->center = self->last_explicit_center;
		}
		else
		{
			self->mode = IW3_ZOOM_SCALE_EXPLICIT;
			self->scale = 1.0;
			self->center.x = 0.5f;
			self->center.y = 0.5f;
			self->has_explicit = true;
		}
		self->carried_fit = false;
	}
	else
	{
		iw3_zoom_view_state_fit(self);
	}
}

void iw3_zoom_view_state_pan_source(iw3_zoom_view_state* self, ld_pointf delta, ld_sizef source, ld_sizef viewport,
                                    double fit)
{
	if (iw3_zoom_view_state_is_fit(self))
	{
		return;
	}
	const double scale = iw3_zoom_view_state_effective_scale(self, fit);
	const ld_pointf raw = {self->center.x + delta.x, self->center.y + delta.y};
	self->center = clamp_center(raw, source, viewport, scale);
	self->last_explicit_center = self->center;
}

void iw3_zoom_view_state_pan_pixels(iw3_zoom_view_state* self, ld_rectf viewport, int32_t dx, int32_t dy)
{
	if (iw3_zoom_view_state_is_fit(self))
	{
		return;
	}
	const ld_sizef vp_size = {viewport.width, viewport.height};
	const ld_rectf current = iw3_zoom_view_state_destination(self, viewport, self->scale);
	const double w = (double)self->source.width * self->scale;
	const double h = (double)self->source.height * self->scale;
	const double vw = (double)vp_size.width;
	const double vh = (double)vp_size.height;
	const double vc_x = (double)viewport.x + vw * 0.5;
	const double vc_y = (double)viewport.y + vh * 0.5;

	if (w > vw && w > 0.0)
	{
		self->center.x = (float)iw3_clamp_f64((vc_x - ((double)current.x + (double)dx)) / w, 0.0, 1.0);
	}
	else
	{
		self->center.x = 0.5f;
	}

	if (h > vh && h > 0.0)
	{
		self->center.y = (float)iw3_clamp_f64((vc_y - ((double)current.y + (double)dy)) / h, 0.0, 1.0);
	}
	else
	{
		self->center.y = 0.5f;
	}
	self->last_explicit_center = self->center;
}

void iw3_zoom_view_state_zoom_region(iw3_zoom_view_state* self, ld_rectf region, ld_sizef source, ld_sizef viewport,
                                     double fit)
{
	const double rw = (double)region.width;
	const double rh = (double)region.height;
	if (rw <= 0.0 || rh <= 0.0 || source.width <= 0.0f || source.height <= 0.0f || viewport.width <= 0.0f ||
	    viewport.height <= 0.0f)
	{
		return;
	}
	const double sx = (double)viewport.width / rw;
	const double sy = (double)viewport.height / rh;
	const double factor = sx < sy ? sx : sy;
	const double old_scale = iw3_zoom_view_state_effective_scale(self, fit);
	const double new_scale = iw3_clamp_f64(old_scale * factor, iw3_zoom_minimum_scale(fit),
	                                       iw3_zoom_maximum_scale(fit));
	const ld_pointf region_center = {region.x + region.width * 0.5f, region.y + region.height * 0.5f};
	const ld_pointf src = iw3_zoom_view_state_source_point_at(self, source, viewport, fit, region_center);
	self->mode = IW3_ZOOM_SCALE_EXPLICIT;
	self->restore_mode = IW3_ZOOM_SCALE_EXPLICIT;
	self->scale = new_scale;
	self->carried_fit = false;
	self->has_explicit = true;
	const ld_pointf vp_center = {viewport.width * 0.5f, viewport.height * 0.5f};
	iw3_zoom_view_state_center_source_point_at(self, src, source, viewport, new_scale, vp_center);
}

static size_t build_ladder(double fit, double out[IW3_ZOOM_SCALE_LADDER_COUNT + 1])
{
	size_t n = 0;
	for (size_t i = 0; i < IW3_ZOOM_SCALE_LADDER_COUNT; ++i)
	{
		const double stop = iw3_zoom_scale_ladder[i];
		if (stop * 1.1 <= fit || stop >= fit * 1.1)
		{
			out[n++] = stop;
		}
	}
	out[n++] = fit;
	/* Insertion sort small array */
	for (size_t i = 1; i < n; ++i)
	{
		const double key = out[i];
		size_t j = i;
		while (j > 0 && out[j - 1] > key)
		{
			out[j] = out[j - 1];
			--j;
		}
		out[j] = key;
	}
	/* Deduplicate */
	size_t unique = 0;
	for (size_t i = 0; i < n; ++i)
	{
		if (unique == 0 || fabs(out[i] - out[unique - 1]) >= 1e-9)
		{
			out[unique++] = out[i];
		}
	}
	return unique;
}

void iw3_zoom_view_state_step(iw3_zoom_view_state* self, int32_t direction, double fit, ld_sizef source,
                              ld_sizef viewport, ld_pointf anchor)
{
	if (direction == 0)
	{
		return;
	}
	const double current = iw3_zoom_view_state_effective_scale(self, fit);
	if (direction < 0 && current <= fit + 1e-9)
	{
		iw3_zoom_view_state_fit(self);
		return;
	}
	double stops[IW3_ZOOM_SCALE_LADDER_COUNT + 1];
	const size_t n = build_ladder(fit, stops);
	double target = current;

	if (direction > 0)
	{
		for (size_t i = 0; i < n; ++i)
		{
			if (stops[i] > current + 1e-9)
			{
				target = stops[i];
				break;
			}
		}
	}
	else
	{
		for (size_t i = n; i > 0; --i)
		{
			if (stops[i - 1] < current - 1e-9)
			{
				target = stops[i - 1];
				break;
			}
		}
	}

	if (direction < 0 && current > fit && target <= fit + 1e-9)
	{
		iw3_zoom_view_state_fit(self);
		return;
	}
	target = iw3_clamp_f64(target, iw3_zoom_minimum_scale(fit), iw3_zoom_maximum_scale(fit));
	iw3_zoom_view_state_set_anchored(self, target, current, source, viewport, anchor);
}

iw3_zoom_geometry iw3_zoom_view_state_geometry(const iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport,
                                               double fit)
{
	iw3_zoom_geometry geo;
	memset(&geo, 0, sizeof geo);
	const double scale = iw3_zoom_view_state_effective_scale(self, fit);
	const ld_pointf clamped = clamp_center(self->center, source, viewport, scale);
	geo.center = clamped;

	const double dw = (double)source.width * scale;
	const double dh = (double)source.height * scale;
	const double vw = (double)viewport.width;
	const double vh = (double)viewport.height;

	double left = vw * 0.5 - (double)clamped.x * dw;
	double top = vh * 0.5 - (double)clamped.y * dh;
	if (dw <= vw)
	{
		left = (vw - dw) * 0.5;
	}
	else
	{
		left = iw3_clamp_f64(left, vw - dw, 0.0);
	}
	if (dh <= vh)
	{
		top = (vh - dh) * 0.5;
	}
	else
	{
		top = iw3_clamp_f64(top, vh - dh, 0.0);
	}

	geo.destination = (ld_rectf){(float)left, (float)top, (float)dw, (float)dh};
	return geo;
}

ld_rectf iw3_zoom_view_state_destination(const iw3_zoom_view_state* self, ld_rectf viewport, double scale)
{
	const ld_sizef vp = {viewport.width, viewport.height};
	const double dw = (double)self->source.width * scale;
	const double dh = (double)self->source.height * scale;
	const double vw = (double)vp.width;
	const double vh = (double)vp.height;
	double x = (double)viewport.x + vw * 0.5 - (double)self->center.x * dw;
	double y = (double)viewport.y + vh * 0.5 - (double)self->center.y * dh;
	if (dw <= vw)
	{
		x = (double)viewport.x + (vw - dw) * 0.5;
	}
	else
	{
		x = iw3_clamp_f64(x, (double)(viewport.x + viewport.width) - dw, (double)viewport.x);
	}
	if (dh <= vh)
	{
		y = (double)viewport.y + (vh - dh) * 0.5;
	}
	else
	{
		y = iw3_clamp_f64(y, (double)(viewport.y + viewport.height) - dh, (double)viewport.y);
	}
	return (ld_rectf){(float)x, (float)y, (float)dw, (float)dh};
}

ld_rectf iw3_client_rect_to_source(ld_rectf client, ld_rectf image_bounds, ld_sizef source)
{
	const double iw = (double)image_bounds.width;
	const double ih = (double)image_bounds.height;
	if (iw <= 0.0 || ih <= 0.0 || source.width <= 0.0f || source.height <= 0.0f)
	{
		return (ld_rectf){0.0f, 0.0f, 0.0f, 0.0f};
	}
	const double sx = (double)source.width / iw;
	const double sy = (double)source.height / ih;
	return (ld_rectf){
		(float)(((double)client.x - (double)image_bounds.x) * sx),
		(float)(((double)client.y - (double)image_bounds.y) * sy),
		(float)((double)client.width * sx),
		(float)((double)client.height * sy),
	};
}

ld_rectf iw3_source_rect_to_client(ld_rectf source_rect, ld_rectf image_bounds, ld_sizef source)
{
	const double iw = (double)image_bounds.width;
	const double ih = (double)image_bounds.height;
	if (iw <= 0.0 || ih <= 0.0 || source.width <= 0.0f || source.height <= 0.0f)
	{
		return (ld_rectf){0.0f, 0.0f, 0.0f, 0.0f};
	}
	const double sx = iw / (double)source.width;
	const double sy = ih / (double)source.height;
	return (ld_rectf){
		(float)((double)image_bounds.x + (double)source_rect.x * sx),
		(float)((double)image_bounds.y + (double)source_rect.y * sy),
		(float)((double)source_rect.width * sx),
		(float)((double)source_rect.height * sy),
	};
}

ld_rectf iw3_offset_source_rect(ld_rectf source_rect, ld_pointf delta, ld_sizef source)
{
	const double w = (double)source_rect.width;
	const double h = (double)source_rect.height;
	const double max_x = (double)source.width > w ? (double)source.width - w : 0.0;
	const double max_y = (double)source.height > h ? (double)source.height - h : 0.0;
	const double left = iw3_clamp_f64((double)source_rect.x + (double)delta.x, 0.0, max_x);
	const double top = iw3_clamp_f64((double)source_rect.y + (double)delta.y, 0.0, max_y);
	return (ld_rectf){(float)left, (float)top, (float)w, (float)h};
}

ld_rectf iw3_fit_preserving_aspect(ld_rectf destination, ld_sizef source)
{
	const double dw = (double)destination.width;
	const double dh = (double)destination.height;
	if (dw <= 0.0 || dh <= 0.0 || source.width <= 0.0f || source.height <= 0.0f)
	{
		return destination;
	}
	const double sx = dw / (double)source.width;
	const double sy = dh / (double)source.height;
	const double scale = sx < sy ? sx : sy;
	const double fw = (double)source.width * scale;
	const double fh = (double)source.height * scale;
	const double left = (double)destination.x + (dw - fw) * 0.5;
	const double top = (double)destination.y + (dh - fh) * 0.5;
	return (ld_rectf){(float)left, (float)top, (float)fw, (float)fh};
}

void iw3_comparison_zoom_state_init(iw3_comparison_zoom_state* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_zoom_view_state_init(&self->primary);
	iw3_zoom_view_state_init(&self->secondary);
	self->active = IW3_ZOOM_PANE_PRIMARY;
}

void iw3_comparison_zoom_set_active(iw3_comparison_zoom_state* self, iw3_zoom_pane pane)
{
	if (self == NULL)
	{
		return;
	}
	self->active = pane;
}
