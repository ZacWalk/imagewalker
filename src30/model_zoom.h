// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Pure image zoom scale, source-space center, anchoring, bounds geometry, and navigator visibility timing,
// mirroring Diffractor's model_zoom.h with ImageWalker's ZoomModel semantics (including enlarge for OtherScreen).

#ifndef IW3_MODEL_ZOOM_H
#define IW3_MODEL_ZOOM_H

#include "iw3_base.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum iw3_zoom_scale_mode
{
	IW3_ZOOM_SCALE_FIT = 0,
	IW3_ZOOM_SCALE_FIT_WIDTH,
	IW3_ZOOM_SCALE_FILL,
	IW3_ZOOM_SCALE_EXPLICIT
} iw3_zoom_scale_mode;

typedef enum iw3_zoom_pane
{
	IW3_ZOOM_PANE_PRIMARY = 0,
	IW3_ZOOM_PANE_SECONDARY
} iw3_zoom_pane;

typedef struct iw3_zoom_geometry
{
	ld_rectf destination;
	ld_pointf center;
} iw3_zoom_geometry;

enum
{
	IW3_ZOOM_SCALE_LADDER_COUNT = 19,
	IW3_ZOOM_NAVIGATOR_DIP = 160,
	IW3_ZOOM_NAVIGATOR_SURFACE_EXTENT = 512
};

extern const double iw3_zoom_scale_ladder[IW3_ZOOM_SCALE_LADDER_COUNT];

typedef struct iw3_zoom_view_state
{
	iw3_zoom_scale_mode mode;
	double scale;
	ld_pointf center;
	ld_pointf last_explicit_center;
	iw3_zoom_scale_mode restore_mode;
	ld_sizef source;
	bool carried_fit;
	bool has_explicit;
	bool enlarge; /* whether fitting enlarges a picture smaller than the viewport (e.g. OtherScreen) */
} iw3_zoom_view_state;

/* Initializes zoom view state to Fit, center (0.5, 0.5), enlarge false. Pure. */
void iw3_zoom_view_state_init(iw3_zoom_view_state* self);

static inline iw3_zoom_scale_mode iw3_zoom_view_state_mode(const iw3_zoom_view_state* self)
{
	return self->mode;
}

static inline bool iw3_zoom_view_state_is_fit(const iw3_zoom_view_state* self)
{
	return self->mode == IW3_ZOOM_SCALE_FIT;
}

static inline bool iw3_zoom_view_state_is_carried_fit(const iw3_zoom_view_state* self)
{
	return self->carried_fit;
}

static inline double iw3_zoom_view_state_explicit_scale(const iw3_zoom_view_state* self)
{
	return self->scale;
}

static inline ld_pointf iw3_zoom_view_state_center(const iw3_zoom_view_state* self)
{
	return self->center;
}

static inline void iw3_zoom_view_state_set_enlarge(iw3_zoom_view_state* self, bool enlarge)
{
	self->enlarge = enlarge;
}

/* Pure scale and pan helpers. */
double iw3_zoom_fit_scale(ld_sizef source, ld_sizef viewport, bool enlarge);
double iw3_zoom_fit_variant_scale(iw3_zoom_scale_mode mode, ld_sizef source, ld_sizef viewport, bool enlarge);
double iw3_zoom_minimum_scale(double fit_scale);
double iw3_zoom_maximum_scale(double fit_scale);
int32_t iw3_zoom_accelerated_pan_offset(int32_t pointer_offset, int32_t ramp);
ld_pointf iw3_zoom_accelerate_pan(ld_pointf delta, double ramp);
ld_pointf iw3_zoom_auto_pan_velocity(ld_pointf offset, double dead_zone, double max_speed);
ld_pointf iw3_zoom_navigator_center(ld_pointf location, ld_sizef extent);
ld_pointf iw3_zoom_look_around_center(ld_pointf local, ld_sizef source, ld_sizef viewport, double scale);

/* State operations. */
double iw3_zoom_view_state_effective_scale(const iw3_zoom_view_state* self, double fit);
bool iw3_zoom_view_state_is_effectively_fit(const iw3_zoom_view_state* self, double fit);
bool iw3_zoom_view_state_is_magnified(const iw3_zoom_view_state* self, double fit);
void iw3_zoom_view_state_update_source(iw3_zoom_view_state* self, ld_sizef source, double fit);
void iw3_zoom_view_state_carry_to_source(iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport);
void iw3_zoom_view_state_update_fit_variant(iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport,
                                            bool enlarge);
void iw3_zoom_view_state_fit(iw3_zoom_view_state* self);
void iw3_zoom_view_state_fit_width(iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport);
void iw3_zoom_view_state_fill(iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport);
void iw3_zoom_view_state_set_explicit(iw3_zoom_view_state* self, double scale, ld_pointf center);
void iw3_zoom_view_state_set_center(iw3_zoom_view_state* self, ld_pointf center);
void iw3_zoom_view_state_set_anchored(iw3_zoom_view_state* self, double scale, double old_scale, ld_sizef source,
                                      ld_sizef viewport, ld_pointf anchor);
ld_pointf iw3_zoom_view_state_source_point_at(const iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport,
                                              double fit, ld_pointf anchor);
void iw3_zoom_view_state_center_source_point_at(iw3_zoom_view_state* self, ld_pointf source_point, ld_sizef source,
                                                ld_sizef viewport, double fit, ld_pointf anchor);
void iw3_zoom_view_state_toggle_fit(iw3_zoom_view_state* self);
void iw3_zoom_view_state_pan_source(iw3_zoom_view_state* self, ld_pointf delta, ld_sizef source, ld_sizef viewport,
                                    double fit);
void iw3_zoom_view_state_pan_pixels(iw3_zoom_view_state* self, ld_rectf viewport, int32_t dx, int32_t dy);
void iw3_zoom_view_state_zoom_region(iw3_zoom_view_state* self, ld_rectf region, ld_sizef source, ld_sizef viewport,
                                     double fit);
void iw3_zoom_view_state_step(iw3_zoom_view_state* self, int32_t direction, double fit, ld_sizef source,
                              ld_sizef viewport, ld_pointf anchor);
iw3_zoom_geometry iw3_zoom_view_state_geometry(const iw3_zoom_view_state* self, ld_sizef source, ld_sizef viewport,
                                               double fit);
ld_rectf iw3_zoom_view_state_destination(const iw3_zoom_view_state* self, ld_rectf viewport, double scale);

/* Coordinate conversions. */
ld_rectf iw3_client_rect_to_source(ld_rectf client, ld_rectf image_bounds, ld_sizef source);
ld_rectf iw3_source_rect_to_client(ld_rectf source_rect, ld_rectf image_bounds, ld_sizef source);
ld_rectf iw3_offset_source_rect(ld_rectf source_rect, ld_pointf delta, ld_sizef source);
ld_rectf iw3_fit_preserving_aspect(ld_rectf destination, ld_sizef source);

typedef struct iw3_comparison_zoom_state
{
	iw3_zoom_view_state primary;
	iw3_zoom_view_state secondary;
	iw3_zoom_pane active;
} iw3_comparison_zoom_state;

void iw3_comparison_zoom_state_init(iw3_comparison_zoom_state* self);

static inline iw3_zoom_pane iw3_comparison_zoom_other(iw3_zoom_pane pane)
{
	return pane == IW3_ZOOM_PANE_PRIMARY ? IW3_ZOOM_PANE_SECONDARY : IW3_ZOOM_PANE_PRIMARY;
}

void iw3_comparison_zoom_set_active(iw3_comparison_zoom_state* self, iw3_zoom_pane pane);

static inline iw3_zoom_view_state* iw3_comparison_zoom_state_of(iw3_comparison_zoom_state* self, iw3_zoom_pane pane)
{
	return pane == IW3_ZOOM_PANE_PRIMARY ? &self->primary : &self->secondary;
}

static inline iw3_zoom_view_state* iw3_comparison_zoom_active_state(iw3_comparison_zoom_state* self)
{
	return iw3_comparison_zoom_state_of(self, self->active);
}

static inline void iw3_comparison_zoom_sync_inactive(iw3_comparison_zoom_state* self)
{
	*iw3_comparison_zoom_state_of(self,
	                              iw3_comparison_zoom_other(self->active)) = *iw3_comparison_zoom_active_state(self);
}

#ifdef __cplusplus
}
#endif

#endif
