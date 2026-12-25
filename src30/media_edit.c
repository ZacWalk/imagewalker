// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Photo edit geometry (crop handles, perspective homography, document quad detection),
// non-destructive photo edit stack and pixel pipeline (rotate, straighten, crop, colour grading,
// auto-colour, auto-straighten, edit history, preview source), bounded BGRA resampler and cache,
// and lossless FFmpeg packet-copy media edits (trim, audio removal, turn, repair, ISO BMFF index-first).
// The crop and perspective geometry comes from EditGeometry.cpp, the preview and edit history from ImageEditor.cpp,
// the resampling cache from ImageResampler.cpp, and packet-copy edits from MediaEdit.cpp.

#include "media_edit.h"

#include "files.h"
#include "iw3_async.h"
#include "libdesktop/draw/grade.h"
#include "libdesktop/draw/surface.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/strings.h"
#include "libfiles/hdr.h"
#include "libfiles/icc.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/mathematics.h>
#include <libavutil/timecode.h>

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static const double IW3_EDIT_PI = 3.14159265358979323846;

static inline double edit_min_f64(double a, double b)
{
	return a < b ? a : b;
}

static inline double edit_max_f64(double a, double b)
{
	return a > b ? a : b;
}

static inline int32_t edit_clamp_i32_i64(int64_t v, int32_t lo, int32_t hi)
{
	if (v < (int64_t)lo)
	{
		return lo;
	}
	if (v > (int64_t)hi)
	{
		return hi;
	}
	return (int32_t)v;
}

static inline uint32_t pack_bgra(int32_t b, int32_t g, int32_t r, uint32_t alpha)
{
	return alpha | ((uint32_t)iw3_clamp_i32(r, 0, 255) << 16) | ((uint32_t)iw3_clamp_i32(g, 0, 255) << 8) |
	       (uint32_t)iw3_clamp_i32(b, 0, 255);
}

static inline bool valid_image(const iw3_image* image, bool wide_ok)
{
	if (image == NULL || image->pixels.pixels == NULL || image->pixels.width <= 0 || image->pixels.height <= 0 ||
	    (!draw_pixel_is_packed(image->pixels.format) && !(wide_ok && draw_pixel_is_wide(image->pixels.format))))
	{
		return false;
	}
	const ptrdiff_t min_stride = (ptrdiff_t)image->pixels.width * (draw_pixel_is_wide(image->pixels.format) ? 8 : 4);
	if (image->pixels.stride < min_stride)
	{
		return false;
	}
	if (image->shared.kind == IW3_SHARED_IMAGE)
	{
		size_t header = 0;
		if (!dd_align_size(sizeof(iw3_image), 16, &header) || image->shared.size < header)
		{
			return false;
		}
		const size_t avail = image->shared.size - header;
		const size_t needed = (size_t)(image->pixels.height - 1) * (size_t)image->pixels.stride + (size_t)min_stride;
		if (needed > avail)
		{
			return false;
		}
	}
	return true;
}

static inline bool valid_packed_image(const iw3_image* image)
{
	return valid_image(image, false);
}

static inline bool valid_edit_image(const iw3_image* image)
{
	return valid_image(image, true);
}

static inline uint32_t image_pixel_at(const dd_image_view* view, int32_t x, int32_t y)
{
	const uint32_t* row = (const uint32_t*)(view->pixels + (ptrdiff_t)y * view->stride);
	return row[x];
}

/* ---- Crop handles and bounded drag --------------------------------------------------------------------------- */

iw3_crop_handle iw3_crop_handle_at(ld_rect crop, ld_point point, int32_t radius)
{
	const int32_t width = crop.right - crop.left;
	const int32_t height = crop.bottom - crop.top;
	if (width <= 0 || height <= 0 || radius < 0)
	{
		return IW3_CROP_HANDLE_NONE;
	}

	const int64_t r64 = (int64_t)radius;
	const bool l = llabs((int64_t)point.x - crop.left) <= r64;
	const bool r = llabs((int64_t)point.x - crop.right) <= r64;
	const bool t = llabs((int64_t)point.y - crop.top) <= r64;
	const bool b = llabs((int64_t)point.y - crop.bottom) <= r64;

	if (l && t)
	{
		return IW3_CROP_HANDLE_TOP_LEFT;
	}
	if (r && t)
	{
		return IW3_CROP_HANDLE_TOP_RIGHT;
	}
	if (r && b)
	{
		return IW3_CROP_HANDLE_BOTTOM_RIGHT;
	}
	if (l && b)
	{
		return IW3_CROP_HANDLE_BOTTOM_LEFT;
	}

	if (point.y >= crop.top && point.y <= crop.bottom)
	{
		if (l)
		{
			return IW3_CROP_HANDLE_LEFT;
		}
		if (r)
		{
			return IW3_CROP_HANDLE_RIGHT;
		}
	}
	if (point.x >= crop.left && point.x <= crop.right)
	{
		if (t)
		{
			return IW3_CROP_HANDLE_TOP;
		}
		if (b)
		{
			return IW3_CROP_HANDLE_BOTTOM;
		}
	}

	const bool inside = point.x >= crop.left && point.x < crop.right && point.y >= crop.top && point.y < crop.bottom;
	return inside ? IW3_CROP_HANDLE_MOVE : IW3_CROP_HANDLE_NONE;
}

ld_rect iw3_drag_crop(ld_rect initial, ld_rect bounds, iw3_crop_handle handle, ld_point delta)
{
	const int32_t bounds_w = bounds.right - bounds.left;
	const int32_t bounds_h = bounds.bottom - bounds.top;
	const int32_t init_w = initial.right - initial.left;
	const int32_t init_h = initial.bottom - initial.top;
	if (bounds_w <= 0 || bounds_h <= 0 || init_w <= 0 || init_h <= 0)
	{
		return (ld_rect){0, 0, 0, 0};
	}

	const int32_t width = iw3_min_i32(init_w, bounds_w);
	const int32_t height = iw3_min_i32(init_h, bounds_h);
	int32_t l = iw3_clamp_i32(initial.left, bounds.left, bounds.right - width);
	int32_t r = l + width;
	int32_t t = iw3_clamp_i32(initial.top, bounds.top, bounds.bottom - height);
	int32_t b = t + height;

	if (handle == IW3_CROP_HANDLE_MOVE)
	{
		const int32_t nl = edit_clamp_i32_i64((int64_t)l + delta.x, bounds.left, bounds.right - width);
		const int32_t nt = edit_clamp_i32_i64((int64_t)t + delta.y, bounds.top, bounds.bottom - height);
		return (ld_rect){nl, nt, nl + width, nt + height};
	}

	if (handle == IW3_CROP_HANDLE_LEFT || handle == IW3_CROP_HANDLE_TOP_LEFT || handle == IW3_CROP_HANDLE_BOTTOM_LEFT)
	{
		l = edit_clamp_i32_i64((int64_t)l + delta.x, bounds.left, r - 1);
	}
	if (handle == IW3_CROP_HANDLE_RIGHT || handle == IW3_CROP_HANDLE_TOP_RIGHT ||
	    handle == IW3_CROP_HANDLE_BOTTOM_RIGHT)
	{
		r = edit_clamp_i32_i64((int64_t)r + delta.x, l + 1, bounds.right);
	}
	if (handle == IW3_CROP_HANDLE_TOP || handle == IW3_CROP_HANDLE_TOP_LEFT || handle == IW3_CROP_HANDLE_TOP_RIGHT)
	{
		t = edit_clamp_i32_i64((int64_t)t + delta.y, bounds.top, b - 1);
	}
	if (handle == IW3_CROP_HANDLE_BOTTOM || handle == IW3_CROP_HANDLE_BOTTOM_LEFT ||
	    handle == IW3_CROP_HANDLE_BOTTOM_RIGHT)
	{
		b = edit_clamp_i32_i64((int64_t)b + delta.y, t + 1, bounds.bottom);
	}

	return (ld_rect){l, t, r, b};
}

/* ---- Perspective geometry and document detection ------------------------------------------------------------- */

static inline double corner_cross(iw3_corner a, iw3_corner b, iw3_corner c)
{
	return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

static inline double corner_distance(iw3_corner a, iw3_corner b)
{
	return hypot(a.x - b.x, a.y - b.y);
}

bool iw3_quad_eq(iw3_quad a, iw3_quad b)
{
	for (size_t i = 0; i < 4; ++i)
	{
		if (a.corners[i].x != b.corners[i].x || a.corners[i].y != b.corners[i].y)
		{
			return false;
		}
	}
	return true;
}

bool iw3_quad_valid(iw3_quad corners)
{
	for (size_t i = 0; i < 4; ++i)
	{
		const iw3_corner p = corners.corners[i];
		if (!isfinite(p.x) || !isfinite(p.y) || p.x < 0.0 || p.y < 0.0 || p.x > 1.0 || p.y > 1.0)
		{
			return false;
		}
	}
	for (size_t i = 0; i < 4; ++i)
	{
		if (corner_cross(corners.corners[i], corners.corners[(i + 1) % 4], corners.corners[(i + 2) % 4]) <= 1e-8)
		{
			return false;
		}
	}
	return true;
}

/* Maps the destination unit square directly into the source quadrilateral. */
static bool quad_inverse_map(iw3_quad q, double out_m[9])
{
	if (!iw3_quad_valid(q))
	{
		return false;
	}
	const iw3_corner* c = q.corners;
	const double dx1 = c[1].x - c[2].x;
	const double dx2 = c[3].x - c[2].x;
	const double dy1 = c[1].y - c[2].y;
	const double dy2 = c[3].y - c[2].y;
	const double dx3 = c[0].x - c[1].x + c[2].x - c[3].x;
	const double dy3 = c[0].y - c[1].y + c[2].y - c[3].y;
	const double divisor = dx1 * dy2 - dx2 * dy1;
	if (fabs(divisor) < 1e-12)
	{
		return false;
	}
	const double g = (dx3 * dy2 - dx2 * dy3) / divisor;
	const double h = (dx1 * dy3 - dx3 * dy1) / divisor;
	/* A linear denominator attains its extrema at a corner. No pole may cross the image. */
	const double m0 = edit_min_f64(1.0, 1.0 + g);
	const double m1 = edit_min_f64(1.0 + h, 1.0 + g + h);
	if (edit_min_f64(m0, m1) <= 1e-9)
	{
		return false;
	}
	out_m[0] = c[1].x - c[0].x + g * c[1].x;
	out_m[1] = c[3].x - c[0].x + h * c[3].x;
	out_m[2] = c[0].x;
	out_m[3] = c[1].y - c[0].y + g * c[1].y;
	out_m[4] = c[3].y - c[0].y + h * c[3].y;
	out_m[5] = c[0].y;
	out_m[6] = g;
	out_m[7] = h;
	out_m[8] = 1.0;
	return true;
}

ld_size iw3_perspective_size(ld_size source, iw3_quad corners)
{
	double m[9];
	if (source.width < 2 || source.height < 2 || !quad_inverse_map(corners, m))
	{
		return (ld_size){0, 0};
	}

	iw3_quad q = corners;
	for (size_t i = 0; i < 4; ++i)
	{
		q.corners[i].x *= (double)(source.width - 1);
		q.corners[i].y *= (double)(source.height - 1);
	}

	const double width = edit_max_f64(corner_distance(q.corners[0], q.corners[1]),
	                                  corner_distance(q.corners[3], q.corners[2]));
	const double height = edit_max_f64(corner_distance(q.corners[0], q.corners[3]),
	                                   corner_distance(q.corners[1], q.corners[2]));
	if (width < 1.0 || height < 1.0 || width >= (double)(INT32_MAX - 1) || height >= (double)(INT32_MAX - 1))
	{
		return (ld_size){0, 0};
	}

	const ld_size size = {(int32_t)llround(width) + 1, (int32_t)llround(height) + 1};
	const uint64_t pixels = (uint64_t)size.width * (uint64_t)size.height;
	const uint64_t source_pixels = (uint64_t)source.width * (uint64_t)source.height;
	if (pixels > UINT64_C(128) * 1024 * 1024 || pixels > source_pixels * 4)
	{
		return (ld_size){0, 0};
	}
	return size;
}

static double edit_catmull_weight(double distance)
{
	const double a = fabs(distance);
	if (a < 1.0)
	{
		return ((1.5 * a - 2.5) * a) * a + 1.0;
	}
	if (a < 2.0)
	{
		return ((-0.5 * a + 2.5) * a - 4.0) * a + 2.0;
	}
	return 0.0;
}

static uint32_t sample_packed_cubic(const dd_image_view* image, bool has_alpha, double x, double y)
{
	if (!isfinite(x) || !isfinite(y))
	{
		return 0;
	}

	const double left_f = floor(x);
	const double top_f = floor(y);
	const int32_t left = (int32_t)left_f;
	const int32_t top = (int32_t)top_f;
	double weights_x[4];
	double weights_y[4];
	for (int32_t i = 0; i < 4; ++i)
	{
		weights_x[i] = edit_catmull_weight(x - left_f - (double)(i - 1));
		weights_y[i] = edit_catmull_weight(y - top_f - (double)(i - 1));
	}

	double colour[3] = {0.0, 0.0, 0.0};
	double alpha = 0.0;
	double alpha_low = 1.0;
	double alpha_high = 0.0;
	for (int32_t row = 0; row < 4; ++row)
	{
		const int32_t sy = iw3_clamp_i32(top + row - 1, 0, image->height - 1);
		for (int32_t column = 0; column < 4; ++column)
		{
			const int32_t sx = iw3_clamp_i32(left + column - 1, 0, image->width - 1);
			const uint32_t pixel = image_pixel_at(image, sx, sy);
			const double weight = weights_x[column] * weights_y[row];
			const double pixel_alpha = (double)(pixel >> 24) / 255.0;
			if (has_alpha)
			{
				alpha_low = edit_min_f64(alpha_low, pixel_alpha);
				alpha_high = edit_max_f64(alpha_high, pixel_alpha);
			}
			const double coverage = has_alpha ? weight * pixel_alpha : weight;
			alpha += coverage;
			for (int32_t channel = 0; channel < 3; ++channel)
			{
				colour[channel] += (double)((pixel >> (channel * 8)) & 0xffu) * coverage;
			}
		}
	}

	if (alpha > 1e-6)
	{
		for (int32_t channel = 0; channel < 3; ++channel)
		{
			colour[channel] /= alpha;
		}
	}
	else
	{
		memset(colour, 0, sizeof colour);
	}
	if (has_alpha)
	{
		alpha = iw3_clamp_f64(alpha, alpha_low, alpha_high);
	}
	const int32_t out_alpha = has_alpha ? edit_clamp_i32_i64(llround(alpha * 255.0), 0, 255) : 255;
	return pack_bgra((int32_t)llround(colour[0]), (int32_t)llround(colour[1]), (int32_t)llround(colour[2]),
	                 (uint32_t)out_alpha << 24);
}

static void sample_wide_cubic(const dd_image_view* image, bool has_alpha, double x, double y, uint16_t out[4])
{
	if (!isfinite(x) || !isfinite(y))
	{
		memset(out, 0, 4u * sizeof(uint16_t));
		return;
	}
	const double left_f = floor(x);
	const double top_f = floor(y);
	const int32_t left = (int32_t)left_f;
	const int32_t top = (int32_t)top_f;
	double weights_x[4];
	double weights_y[4];
	for (int32_t i = 0; i < 4; ++i)
	{
		weights_x[i] = edit_catmull_weight(x - left_f - (double)(i - 1));
		weights_y[i] = edit_catmull_weight(y - top_f - (double)(i - 1));
	}

	double colour[3] = {0.0, 0.0, 0.0};
	double alpha = 0.0;
	double alpha_low = 1.0;
	double alpha_high = 0.0;
	for (int32_t row = 0; row < 4; ++row)
	{
		const int32_t sy = iw3_clamp_i32(top + row - 1, 0, image->height - 1);
		const uint16_t* source = (const uint16_t*)(image->pixels + (ptrdiff_t)sy * image->stride);
		for (int32_t column = 0; column < 4; ++column)
		{
			const int32_t sx = iw3_clamp_i32(left + column - 1, 0, image->width - 1);
			const uint16_t* pixel = source + (size_t)sx * 4u;
			const double weight = weights_x[column] * weights_y[row];
			const double pixel_alpha = (double)pixel[3] / 65535.0;
			if (has_alpha)
			{
				alpha_low = edit_min_f64(alpha_low, pixel_alpha);
				alpha_high = edit_max_f64(alpha_high, pixel_alpha);
			}
			const double coverage = has_alpha ? weight * pixel_alpha : weight;
			alpha += coverage;
			for (int32_t channel = 0; channel < 3; ++channel)
			{
				colour[channel] += (double)pixel[channel] * coverage;
			}
		}
	}
	if (alpha > 1e-6)
	{
		for (int32_t channel = 0; channel < 3; ++channel)
		{
			colour[channel] /= alpha;
		}
	}
	else
	{
		memset(colour, 0, sizeof colour);
	}
	for (int32_t channel = 0; channel < 3; ++channel)
	{
		out[channel] = (uint16_t)edit_clamp_i32_i64(llround(colour[channel]), 0, 65535);
	}
	if (has_alpha)
	{
		alpha = iw3_clamp_f64(alpha, alpha_low, alpha_high);
	}
	out[3] = (uint16_t)(has_alpha ? edit_clamp_i32_i64(llround(alpha * 65535.0), 0, 65535) : 65535);
}

static uint32_t sample_perspective_pixel(const dd_image_view* image, bool has_alpha, double x, double y)
{
	if (x < -1e-7 || y < -1e-7 || x > (double)(image->width - 1) + 1e-7 || y > (double)(image->height - 1) + 1e-7)
	{
		return 0;
	}
	return sample_packed_cubic(image, has_alpha, iw3_clamp_f64(x, 0.0, (double)(image->width - 1)),
	                           iw3_clamp_f64(y, 0.0, (double)(image->height - 1)));
}

iw3_image* iw3_correct_perspective(const iw3_image* source, iw3_quad corners)
{
	if (!valid_edit_image(source) || source->pixels.width < 2 || source->pixels.height < 2)
	{
		return NULL;
	}
	double m[9];
	if (!quad_inverse_map(corners, m))
	{
		return NULL;
	}
	const ld_size src_size = {source->pixels.width, source->pixels.height};
	const ld_size size = iw3_perspective_size(src_size, corners);
	if (size.width < 2 || size.height < 2)
	{
		return NULL;
	}
	if (iw3_quad_eq(corners, iw3_quad_whole_picture))
	{
		return (iw3_image*)(uintptr_t)iw3_image_retain(source);
	}

	iw3_image* result = iw3_image_create(source->pixels.format, size.width, size.height);
	if (result == NULL)
	{
		return NULL;
	}
	result->orientation = source->orientation;
	result->limited_range = source->limited_range;
	result->timestamp = source->timestamp;

	const dd_image_view src_view = iw3_image_view(source);
	const bool has_alpha = draw_pixel_has_alpha(src_view.format);
	const bool wide = draw_pixel_is_wide(src_view.format);

	for (int32_t y = 0; y < size.height; ++y)
	{
		const double v = (double)y / (double)(size.height - 1);
		uint8_t* dst_row = result->pixels.pixels + (ptrdiff_t)y * result->pixels.stride;
		for (int32_t x = 0; x < size.width; ++x)
		{
			const double u = (double)x / (double)(size.width - 1);
			const double denominator = m[6] * u + m[7] * v + 1.0;
			const double sx = (m[0] * u + m[1] * v + m[2]) / denominator * (double)(src_view.width - 1);
			const double sy = (m[3] * u + m[4] * v + m[5]) / denominator * (double)(src_view.height - 1);
			if (wide)
			{
				uint16_t* dst = (uint16_t*)dst_row + (size_t)x * 4u;
				if (sx < -1e-7 || sy < -1e-7 || sx > (double)(src_view.width - 1) + 1e-7 ||
				    sy > (double)(src_view.height - 1) + 1e-7)
				{
					memset(dst, 0, 4u * sizeof(uint16_t));
				}
				else
				{
					sample_wide_cubic(&src_view, has_alpha, iw3_clamp_f64(sx, 0.0, (double)(src_view.width - 1)),
					                  iw3_clamp_f64(sy, 0.0, (double)(src_view.height - 1)), dst);
				}
			}
			else
			{
				((uint32_t*)dst_row)[x] = sample_perspective_pixel(&src_view, has_alpha, sx, sy);
			}
		}
	}

	return result;
}

static double polygon_area(const iw3_array* points)
{
	double area = 0.0;
	for (size_t i = 0; i < points->count; ++i)
	{
		const iw3_corner* a = (const iw3_corner*)iw3_array_at(points, i);
		const iw3_corner* b = (const iw3_corner*)iw3_array_at(points, (i + 1) % points->count);
		area += a->x * b->y - a->y * b->x;
	}
	return fabs(area) * 0.5;
}

static int32_t corner_cmp(void* ctx, const void* pa, const void* pb)
{
	(void)ctx;
	const iw3_corner* a = (const iw3_corner*)pa;
	const iw3_corner* b = (const iw3_corner*)pb;
	if (a->x < b->x)
	{
		return -1;
	}
	if (a->x > b->x)
	{
		return 1;
	}
	if (a->y < b->y)
	{
		return -1;
	}
	if (a->y > b->y)
	{
		return 1;
	}
	return 0;
}

static dd_status convex_hull(iw3_array* points, iw3_array* hull)
{
	iw3_array_clear(hull);
	if (iw3_array_sort(points, corner_cmp, NULL) != DD_OK)
	{
		return DD_NO_MEMORY;
	}

	for (size_t i = 0; i < points->count; ++i)
	{
		const iw3_corner p = *(const iw3_corner*)iw3_array_at(points, i);
		while (hull->count >= 2)
		{
			const iw3_corner* h0 = (const iw3_corner*)iw3_array_at(hull, hull->count - 2);
			const iw3_corner* h1 = (const iw3_corner*)iw3_array_at(hull, hull->count - 1);
			if (corner_cross(*h0, *h1, p) <= 0.0)
			{
				hull->count -= 1;
			}
			else
			{
				break;
			}
		}
		iw3_corner* slot = (iw3_corner*)iw3_array_push(hull);
		if (slot == NULL)
		{
			return DD_NO_MEMORY;
		}
		*slot = p;
	}

	const size_t lower = hull->count;
	if (points->count >= 2)
	{
		for (size_t idx = points->count - 1; idx > 0; --idx)
		{
			const iw3_corner p = *(const iw3_corner*)iw3_array_at(points, idx - 1);
			while (hull->count > lower)
			{
				const iw3_corner* h0 = (const iw3_corner*)iw3_array_at(hull, hull->count - 2);
				const iw3_corner* h1 = (const iw3_corner*)iw3_array_at(hull, hull->count - 1);
				if (corner_cross(*h0, *h1, p) <= 0.0)
				{
					hull->count -= 1;
				}
				else
				{
					break;
				}
			}
			iw3_corner* slot = (iw3_corner*)iw3_array_push(hull);
			if (slot == NULL)
			{
				return DD_NO_MEMORY;
			}
			*slot = p;
		}
	}

	if (hull->count > 0)
	{
		hull->count -= 1;
	}
	return DD_OK;
}

static int32_t doc_gray_at(const iw3_array* gray, int32_t width, int32_t height, double px, double py, double nx,
                           double ny, double sign)
{
	const int32_t x = (int32_t)llround(px + sign * nx * 3.0);
	const int32_t y = (int32_t)llround(py + sign * ny * 3.0);
	if (x < 0 || y < 0 || x >= width || y >= height)
	{
		return -1;
	}
	return *(const int32_t*)iw3_array_at(gray, (size_t)y * (size_t)width + (size_t)x);
}

bool iw3_detect_document(const iw3_image* source, iw3_quad* out)
{
	if (out == NULL || !valid_packed_image(source) || source->pixels.width < 32 || source->pixels.height < 32)
	{
		return false;
	}

	const dd_image_view src_view = iw3_image_view(source);
	const bool has_alpha = draw_pixel_has_alpha(src_view.format);
	const double scale = edit_min_f64(1.0, 512.0 / (double)iw3_max_i32(src_view.width, src_view.height));
	const int32_t width = iw3_max_i32(2, (int32_t)((double)src_view.width * scale));
	const int32_t height = iw3_max_i32(2, (int32_t)((double)src_view.height * scale));
	const int32_t count = width * height;

	iw3_array gray;
	iw3_array visited;
	iw3_array component;
	iw3_array boundary;
	iw3_array hull;
	iw3_array_init(&gray, sizeof(int32_t));
	iw3_array_init(&visited, sizeof(uint8_t));
	iw3_array_init(&component, sizeof(int32_t));
	iw3_array_init(&boundary, sizeof(iw3_corner));
	iw3_array_init(&hull, sizeof(iw3_corner));

	if (iw3_array_reserve(&gray, (size_t)count) != DD_OK || iw3_array_reserve(&visited, (size_t)count) != DD_OK)
	{
		iw3_array_free(&gray);
		iw3_array_free(&visited);
		iw3_array_free(&component);
		iw3_array_free(&boundary);
		iw3_array_free(&hull);
		return false;
	}
	gray.count = (size_t)count;
	visited.count = (size_t)count;

	int32_t histogram[256];
	memset(histogram, 0, sizeof histogram);
	int32_t opaque = 0;

	for (int32_t y = 0; y < height; ++y)
	{
		for (int32_t x = 0; x < width; ++x)
		{
			/* Area averaging retains document edges without aliasing text into connected noise. */
			const int32_t x0 = x * src_view.width / width;
			const int32_t x1 = (x + 1) * src_view.width / width;
			const int32_t y0 = y * src_view.height / height;
			const int32_t y1 = (y + 1) * src_view.height / height;
			uint64_t sum = 0;
			uint64_t samples = 0;

			for (int32_t sy = y0; sy < y1; ++sy)
			{
				const uint32_t* row = (const uint32_t*)(src_view.pixels + (ptrdiff_t)sy * src_view.stride);
				for (int32_t sx = x0; sx < x1; ++sx)
				{
					const uint32_t pixel = row[sx];
					const uint32_t a = has_alpha ? (pixel >> 24) : 255u;
					if (a < 240u)
					{
						continue;
					}
					sum += ((pixel & 255u) * 29u + ((pixel >> 8) & 255u) * 150u + ((pixel >> 16) & 255u) * 77u) >> 8;
					samples += 1;
				}
			}

			int32_t* g_slot = (int32_t*)iw3_array_at(&gray, (size_t)y * (size_t)width + (size_t)x);
			if (samples == 0 || samples * 4 < (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0) * 3)
			{
				*g_slot = -1;
				continue;
			}
			const int32_t value = (int32_t)(sum / samples);
			*g_slot = value;
			histogram[value] += 1;
			opaque += 1;
		}
	}

	if (opaque < count * 3 / 4)
	{
		iw3_array_free(&gray);
		iw3_array_free(&visited);
		iw3_array_free(&component);
		iw3_array_free(&boundary);
		iw3_array_free(&hull);
		return false;
	}

	double total = 0.0;
	for (size_t i = 0; i < 256; ++i)
	{
		total += (double)i * (double)histogram[i];
	}

	int32_t background = 0;
	int32_t threshold = -1;
	double sum = 0.0;
	double best_variance = 0.0;
	for (int32_t t = 0; t < 255; ++t)
	{
		background += histogram[t];
		sum += (double)t * (double)histogram[t];
		if (background == 0 || background == opaque)
		{
			continue;
		}
		const double separation = sum / (double)background - (total - sum) / (double)(opaque - background);
		const double variance = (double)background * (double)(opaque - background) * separation * separation;
		if (fabs(separation) >= 24.0 && variance > best_variance)
		{
			best_variance = variance;
			threshold = t;
		}
	}

	if (threshold < 0)
	{
		iw3_array_free(&gray);
		iw3_array_free(&visited);
		iw3_array_free(&component);
		iw3_array_free(&boundary);
		iw3_array_free(&hull);
		return false;
	}

	static const ld_point deltas[4] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
	bool found = false;
	iw3_quad best_quad;
	memset(&best_quad, 0, sizeof best_quad);
	double best_score = 0.0;

	for (int32_t pass = 0; pass < 2; ++pass)
	{
		const bool light = pass == 0;
		memset(visited.p, 0, (size_t)count);

		for (int32_t seed = 0; seed < count; ++seed)
		{
			const uint8_t vis = *(const uint8_t*)iw3_array_at(&visited, (size_t)seed);
			const int32_t sg = *(const int32_t*)iw3_array_at(&gray, (size_t)seed);
			if (vis != 0 || sg < 0 || (sg > threshold) != light)
			{
				continue;
			}

			iw3_array_clear(&component);
			iw3_array_clear(&boundary);
			int32_t* seed_slot = (int32_t*)iw3_array_push(&component);
			if (seed_slot == NULL)
			{
				break;
			}
			*seed_slot = seed;
			*(uint8_t*)iw3_array_at(&visited, (size_t)seed) = 1;
			bool touches_border = false;

			for (size_t cursor = 0; cursor < component.count; ++cursor)
			{
				const int32_t i = *(const int32_t*)iw3_array_at(&component, cursor);
				const int32_t x = i % width;
				const int32_t y = i / width;
				if (x == 0 || y == 0 || x == width - 1 || y == height - 1)
				{
					touches_border = true;
				}
				bool edge = false;
				for (size_t di = 0; di < 4; ++di)
				{
					const int32_t nx = x + deltas[di].x;
					const int32_t ny = y + deltas[di].y;
					if (nx < 0 || ny < 0 || nx >= width || ny >= height)
					{
						edge = true;
						continue;
					}
					const int32_t neighbor = ny * width + nx;
					const int32_t ng = *(const int32_t*)iw3_array_at(&gray, (size_t)neighbor);
					if (ng < 0 || (ng > threshold) != light)
					{
						edge = true;
						continue;
					}
					uint8_t* n_vis = (uint8_t*)iw3_array_at(&visited, (size_t)neighbor);
					if (*n_vis == 0)
					{
						*n_vis = 1;
						int32_t* next_slot = (int32_t*)iw3_array_push(&component);
						if (next_slot == NULL)
						{
							break;
						}
						*next_slot = neighbor;
					}
				}
				if (edge)
				{
					iw3_corner* b_slot = (iw3_corner*)iw3_array_push(&boundary);
					if (b_slot == NULL)
					{
						break;
					}
					b_slot->x = (double)x;
					b_slot->y = (double)y;
				}
			}

			if (touches_border || component.count < (size_t)(count / 10) || boundary.count < 4)
			{
				continue;
			}
			if (convex_hull(&boundary, &hull) != DD_OK)
			{
				continue;
			}

			const double hull_area = polygon_area(&hull);
			if (hull.count < 4 || hull_area < (double)count * 0.12 || hull_area > (double)count * 0.9 ||
			    (double)component.count < hull_area * 0.7)
			{
				continue;
			}

			/* Maximize the inscribed quadrilateral: for each diagonal, the farthest vertex on either arc
			   determines the two maximal triangles. */
			iw3_corner quad_pts[4];
			bool has_quad = false;
			double largest_area = 0.0;

			for (size_t a = 0; a + 3 < hull.count; ++a)
			{
				size_t b = a + 1;
				size_t d = a + 3;
				const iw3_corner ha = *(const iw3_corner*)iw3_array_at(&hull, a);

				for (size_t c = a + 2; c + 1 < hull.count; ++c)
				{
					const iw3_corner hc = *(const iw3_corner*)iw3_array_at(&hull, c);
					while (b + 1 < c)
					{
						const iw3_corner hb0 = *(const iw3_corner*)iw3_array_at(&hull, b);
						const iw3_corner hb1 = *(const iw3_corner*)iw3_array_at(&hull, b + 1);
						if (corner_cross(ha, hb1, hc) >= corner_cross(ha, hb0, hc))
						{
							b += 1;
						}
						else
						{
							break;
						}
					}
					if (d < c + 1)
					{
						d = c + 1;
					}
					while (d + 1 < hull.count)
					{
						const iw3_corner hd0 = *(const iw3_corner*)iw3_array_at(&hull, d);
						const iw3_corner hd1 = *(const iw3_corner*)iw3_array_at(&hull, d + 1);
						if (corner_cross(ha, hc, hd1) >= corner_cross(ha, hc, hd0))
						{
							d += 1;
						}
						else
						{
							break;
						}
					}

					const iw3_corner hb = *(const iw3_corner*)iw3_array_at(&hull, b);
					const iw3_corner hd = *(const iw3_corner*)iw3_array_at(&hull, d);
					const double area = corner_cross(ha, hb, hc) + corner_cross(ha, hc, hd);
					if (area > largest_area)
					{
						largest_area = area;
						quad_pts[0] = ha;
						quad_pts[1] = hb;
						quad_pts[2] = hc;
						quad_pts[3] = hd;
						has_quad = true;
					}
				}
			}

			if (!has_quad)
			{
				continue;
			}

			iw3_array_clear(&hull);
			for (size_t qi = 0; qi < 4; ++qi)
			{
				iw3_corner* slot = (iw3_corner*)iw3_array_push(&hull);
				if (slot != NULL)
				{
					*slot = quad_pts[qi];
				}
			}
			if (hull.count != 4)
			{
				continue;
			}

			const double area = polygon_area(&hull);
			if (area / hull_area < 0.90)
			{
				continue;
			}

			double min_side = DBL_MAX;
			double max_side = 0.0;
			double support = 0.0;
			bool supported = true;

			for (size_t edge = 0; edge < 4 && supported; ++edge)
			{
				const iw3_corner a = quad_pts[edge];
				const iw3_corner b = quad_pts[(edge + 1) % 4];
				const double length = corner_distance(a, b);
				min_side = edit_min_f64(min_side, length);
				max_side = edit_max_f64(max_side, length);
				if (length < 12.0)
				{
					supported = false;
					break;
				}

				const double nx = -(b.y - a.y) / length;
				const double ny = (b.x - a.x) / length;
				int32_t votes = 0;
				for (int32_t step = 2; step <= 18; ++step)
				{
					const double t = (double)step / 20.0;
					const double px = a.x + (b.x - a.x) * t;
					const double py = a.y + (b.y - a.y) * t;
					const int32_t inside = doc_gray_at(&gray, width, height, px, py, nx, ny, 1.0);
					const int32_t outside = doc_gray_at(&gray, width, height, px, py, nx, ny, -1.0);
					if (inside >= 0 && outside >= 0 && (light ? inside - outside : outside - inside) >= 18)
					{
						votes += 1;
					}
				}
				if (votes < 12)
				{
					supported = false;
				}
				support += (double)votes / 17.0;
			}

			if (!supported || max_side > min_side * 5.0)
			{
				continue;
			}

			size_t first = 0;
			double min_sum = quad_pts[0].x + quad_pts[0].y;
			for (size_t qi = 1; qi < 4; ++qi)
			{
				const double s = quad_pts[qi].x + quad_pts[qi].y;
				if (s < min_sum)
				{
					min_sum = s;
					first = qi;
				}
			}

			iw3_quad q;
			for (size_t i = 0; i < 4; ++i)
			{
				const iw3_corner p = quad_pts[(first + i) % 4];
				/* Downsampling refers to pixel cells; map their centres back to source centres. */
				q.corners[i].x = ((p.x + 0.5) * (double)src_view.width / (double)width - 0.5) /
				                 (double)(src_view.width - 1);
				q.corners[i].y = ((p.y + 0.5) * (double)src_view.height / (double)height - 0.5) /
				                 (double)(src_view.height - 1);
			}

			const double score = area * support;
			if (iw3_quad_valid(q) && score > best_score)
			{
				best_score = score;
				best_quad = q;
				found = true;
			}
		}
	}

	iw3_array_free(&gray);
	iw3_array_free(&visited);
	iw3_array_free(&component);
	iw3_array_free(&boundary);
	iw3_array_free(&hull);

	if (found)
	{
		*out = best_quad;
	}
	return found;
}

/* ---- Pixel helpers ------------------------------------------------------------------------------------------- */

bool iw3_valid_pixels(int32_t width, int32_t height, size_t count)
{
	return width > 0 && height > 0 && (uint64_t)width * (uint64_t)height <= count;
}

ld_point iw3_rotated_point(int32_t x, int32_t y, int32_t width, int32_t height, int32_t quarters)
{
	switch ((quarters % 4 + 4) % 4)
	{
	case 1: return (ld_point){height - 1 - y, x};
	case 2: return (ld_point){width - 1 - x, height - 1 - y};
	case 3: return (ld_point){y, width - 1 - x};
	default: return (ld_point){x, y};
	}
}

iw3_image* iw3_rotate_quarters(const iw3_image* source, int32_t quarters)
{
	if (!valid_edit_image(source))
	{
		return NULL;
	}
	const int32_t q = (quarters % 4 + 4) % 4;
	if (q == 0)
	{
		return (iw3_image*)(uintptr_t)iw3_image_retain(source);
	}
	const bool sideways = (q & 1) != 0;
	const int32_t dst_w = sideways ? source->pixels.height : source->pixels.width;
	const int32_t dst_h = sideways ? source->pixels.width : source->pixels.height;

	iw3_image* result = iw3_image_create(source->pixels.format, dst_w, dst_h);
	if (result == NULL)
	{
		return NULL;
	}
	result->orientation = source->orientation;
	result->limited_range = source->limited_range;
	result->timestamp = source->timestamp;

	const dd_image_view src_view = iw3_image_view(source);
	const size_t pixel_bytes = dd_pixel_bytes(src_view.format);
	for (int32_t y = 0; y < src_view.height; ++y)
	{
		const uint8_t* src_row = src_view.pixels + (ptrdiff_t)y * src_view.stride;
		for (int32_t x = 0; x < src_view.width; ++x)
		{
			const ld_point target = iw3_rotated_point(x, y, src_view.width, src_view.height, q);
			uint8_t* dst = result->pixels.pixels + (ptrdiff_t)target.y * result->pixels.stride +
			               (size_t)target.x * pixel_bytes;
			memcpy(dst, src_row + (size_t)x * pixel_bytes, pixel_bytes);
		}
	}
	return result;
}

/* ---- Non-destructive photo edit stack ------------------------------------------------------------------------ */

void iw3_image_edits_init(iw3_image_edits* e)
{
	if (e != NULL)
	{
		memset(e, 0, sizeof *e);
	}
}

bool iw3_image_edits_eq(const iw3_image_edits* a, const iw3_image_edits* b)
{
	if (a == b)
	{
		return true;
	}
	if (a == NULL || b == NULL)
	{
		return false;
	}
	if (a->has_perspective != b->has_perspective)
	{
		return false;
	}
	if (a->has_perspective && !iw3_quad_eq(a->perspective, b->perspective))
	{
		return false;
	}
	return a->rotation == b->rotation && a->straighten == b->straighten &&
	       a->perspective_horizontal == b->perspective_horizontal &&
	       a->perspective_vertical == b->perspective_vertical && a->crop.left == b->crop.left &&
	       a->crop.top == b->crop.top && a->crop.right == b->crop.right && a->crop.bottom == b->crop.bottom &&
	       a->brightness == b->brightness && a->contrast == b->contrast && a->darks == b->darks &&
	       a->midtones == b->midtones && a->lights == b->lights && a->saturation == b->saturation &&
	       a->vibrance == b->vibrance && a->temperature == b->temperature && a->tint == b->tint;
}

void iw3_image_edits_reset_geometry(iw3_image_edits* e)
{
	if (e == NULL)
	{
		return;
	}
	e->has_perspective = false;
	memset(&e->perspective, 0, sizeof e->perspective);
	e->perspective_horizontal = 0;
	e->perspective_vertical = 0;
	e->rotation = 0;
	e->straighten = 0;
	e->crop = (ld_rect){0, 0, 0, 0};
}

void iw3_image_edits_reset_color(iw3_image_edits* e)
{
	if (e == NULL)
	{
		return;
	}
	e->brightness = 0;
	e->contrast = 0;
	e->darks = 0;
	e->midtones = 0;
	e->lights = 0;
	e->saturation = 0;
	e->vibrance = 0;
	e->temperature = 0;
	e->tint = 0;
}

/* ---- Colour grading and histogram ---------------------------------------------------------------------------- */

static void edit_grade_set(draw_grade* grade, const iw3_image_edits* value)
{
	if (grade == NULL || value == NULL)
	{
		return;
	}
	draw_grade_set(grade, (double)value->vibrance / 100.0, (double)value->saturation / 100.0,
	               (double)value->darks / 100.0, (double)value->midtones / 100.0, (double)value->lights / 100.0,
	               (double)value->contrast / 100.0, (double)value->brightness / 100.0,
	               (double)value->temperature / 100.0, (double)value->tint / 100.0);
}

static uint32_t edit_grade_pixel(uint32_t pixel, const draw_grade* grade)
{
	const uint32_t alpha = pixel & UINT32_C(0xff000000);
	double red = (double)((pixel >> 16) & 0xffu) / 255.0;
	double green = (double)((pixel >> 8) & 0xffu) / 255.0;
	double blue = (double)(pixel & 0xffu) / 255.0;
	draw_grade_pixel_d(&red, &green, &blue, grade);
	return pack_bgra((int32_t)llround(blue * 255.0), (int32_t)llround(green * 255.0), (int32_t)llround(red * 255.0),
	                 alpha);
}

static void edit_grade_wide_pixel(uint16_t* pixel, const draw_grade* grade)
{
	double red = (double)pixel[0] / 65535.0;
	double green = (double)pixel[1] / 65535.0;
	double blue = (double)pixel[2] / 65535.0;
	draw_grade_pixel_d(&red, &green, &blue, grade);
	pixel[0] = (uint16_t)edit_clamp_i32_i64(llround(red * 65535.0), 0, 65535);
	pixel[1] = (uint16_t)edit_clamp_i32_i64(llround(green * 65535.0), 0, 65535);
	pixel[2] = (uint16_t)edit_clamp_i32_i64(llround(blue * 65535.0), 0, 65535);
}

static draw_grade* edit_grade_make(const iw3_image_edits* value)
{
	const dd_allocator* alloc = iw3_alloc();
	draw_grade* grade = dd_alloc(alloc, sizeof *grade);
	if (grade != NULL)
	{
		edit_grade_set(grade, value);
	}
	return grade;
}

static void edit_grade_pixels(dd_slice_u32 pixels, const draw_grade* grade)
{
	for (size_t i = 0; i < pixels.len; ++i)
	{
		pixels.p[i] = edit_grade_pixel(pixels.p[i], grade);
	}
}

static void edit_grade_image_pixels(dd_image_slice dst, const draw_grade* grade)
{
	for (int32_t y = 0; y < dst.height; ++y)
	{
		uint8_t* row = dst.pixels + (ptrdiff_t)y * dst.stride;
		const bool wide = draw_pixel_is_wide(dst.format);
		for (int32_t x = 0; x < dst.width; ++x)
		{
			if (wide)
			{
				edit_grade_wide_pixel((uint16_t*)row + (size_t)x * 4u, grade);
			}
			else
			{
				((uint32_t*)row)[x] = edit_grade_pixel(((uint32_t*)row)[x], grade);
			}
		}
	}
}

static bool edit_apply_grade_image(dd_image_slice dst, const iw3_image_edits* value)
{
	draw_grade* grade = edit_grade_make(value);
	if (grade == NULL)
	{
		return false;
	}
	edit_grade_image_pixels(dst, grade);
	dd_free(iw3_alloc(), grade, sizeof *grade);
	return true;
}

void iw3_color_histogram_init(iw3_color_histogram* h)
{
	if (h != NULL)
	{
		memset(h, 0, sizeof *h);
	}
}

static void iw3_color_histogram_add_pixel(iw3_color_histogram* h, uint32_t pixel, uint32_t alpha)
{
	if (h == NULL || alpha == 0)
	{
		return;
	}
	const uint32_t blue_byte = pixel & 0xffu;
	const uint32_t green_byte = (pixel >> 8) & 0xffu;
	const uint32_t red_byte = (pixel >> 16) & 0xffu;
	const double blue = (double)blue_byte / 255.0;
	const double green = (double)green_byte / 255.0;
	const double red = (double)red_byte / 255.0;
	const uint32_t tone = (red_byte * 77u + green_byte * 150u + blue_byte * 29u) >> 8;
	const double luminance = 0.2126 * red + 0.7152 * green + 0.0722 * blue;
	const double chroma = edit_max_f64(red, edit_max_f64(green, blue)) - edit_min_f64(red, edit_min_f64(green, blue));

	h->blues[blue_byte] += alpha;
	h->luminance[tone] += alpha;
	h->reds[red_byte] += alpha;
	h->total += alpha;
	h->chroma_sum += chroma * (double)alpha;
	if (luminance > 0.15 && luminance < 0.85 && chroma < 0.12)
	{
		h->neutral_total += alpha;
		h->neutral_blue += blue * (double)alpha;
		h->neutral_green += green * (double)alpha;
		h->neutral_red += red * (double)alpha;
	}
}

void iw3_color_histogram_add(iw3_color_histogram* h, dd_view_u32 pixels)
{
	if (h == NULL || pixels.p == NULL)
	{
		return;
	}
	for (size_t i = 0; i < pixels.len; ++i)
	{
		const uint32_t pixel = pixels.p[i];
		iw3_color_histogram_add_pixel(h, pixel, pixel >> 24);
	}
}

void iw3_color_histogram_add_image(iw3_color_histogram* h, dd_image_view view)
{
	if (h == NULL || view.pixels == NULL || !draw_pixel_is_packed(view.format))
	{
		return;
	}
	const bool has_alpha = draw_pixel_has_alpha(view.format);
	for (int32_t y = 0; y < view.height; ++y)
	{
		const uint32_t* row = (const uint32_t*)(view.pixels + (ptrdiff_t)y * view.stride);
		for (int32_t x = 0; x < view.width; ++x)
		{
			const uint32_t pixel = row[x];
			iw3_color_histogram_add_pixel(h, pixel, has_alpha ? (pixel >> 24) : 255u);
		}
	}
}

/* ---- Edit geometry and pixel pipeline ------------------------------------------------------------------------ */

static inline double straighten_radians(const iw3_image_edits* value)
{
	return (double)iw3_clamp_i32(value->straighten, -449, 449) * 0.1 * IW3_EDIT_PI / 180.0;
}

ld_size iw3_transformed_size(ld_size source, const iw3_image_edits* value)
{
	if (source.width <= 0 || source.height <= 0 || value == NULL)
	{
		return (ld_size){0, 0};
	}
	const ld_size frame = value->has_perspective ? iw3_perspective_size(source, value->perspective) : source;
	const int32_t quarters = ((value->rotation % 4) + 4) % 4;
	return (quarters == 1 || quarters == 3) ? (ld_size){frame.height, frame.width} : frame;
}

static bool perspective_valid_quad(ld_size frame, const iw3_image_edits* value, iw3_corner out[4])
{
	if (value == NULL || frame.width <= 0 || frame.height <= 0)
	{
		return false;
	}
	const double horizontal = (double)value->perspective_horizontal / 100.0;
	const double vertical = (double)value->perspective_vertical / 100.0;
	if (!isfinite(horizontal) || !isfinite(vertical) || (fabs(horizontal) + fabs(vertical)) * 0.5 >= 1.0 - 1e-9)
	{
		return false;
	}
	const iw3_corner source[4] = {{-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}};
	const double radians = straighten_radians(value);
	const double cosine = cos(radians);
	const double sine = sin(radians);
	const double centre_x = (double)frame.width * 0.5;
	const double centre_y = (double)frame.height * 0.5;

	for (size_t i = 0; i < 4; ++i)
	{
		const double denominator = 1.0 - horizontal * source[i].x - vertical * source[i].y;
		if (fabs(denominator) < 1e-9)
		{
			return false;
		}
		const double x = (0.5 + source[i].x / denominator) * (double)frame.width;
		const double y = (0.5 + source[i].y / denominator) * (double)frame.height;
		const double dx = x - centre_x;
		const double dy = y - centre_y;
		out[i].x = centre_x + dx * cosine - dy * sine;
		out[i].y = centre_y + dx * sine + dy * cosine;
	}
	return true;
}

static ld_rect largest_quad_crop(ld_size frame, const iw3_corner corners[4])
{
	enum
	{
		IW3_PERSPECTIVE_SCAN_STEPS = 96
	};
	double left[IW3_PERSPECTIVE_SCAN_STEPS + 1];
	double right[IW3_PERSPECTIVE_SCAN_STEPS + 1];
	double scan_top = (double)frame.height;
	double scan_bottom = 0.0;
	for (size_t i = 0; i < 4; ++i)
	{
		scan_top = edit_min_f64(scan_top, corners[i].y);
		scan_bottom = edit_max_f64(scan_bottom, corners[i].y);
	}
	scan_top = iw3_clamp_f64(scan_top, 0.0, (double)frame.height);
	scan_bottom = iw3_clamp_f64(scan_bottom, 0.0, (double)frame.height);

	for (int32_t step = 0; step <= IW3_PERSPECTIVE_SCAN_STEPS; ++step)
	{
		const double y = scan_top + (scan_bottom - scan_top) * (double)step / (double)IW3_PERSPECTIVE_SCAN_STEPS;
		left[step] = DBL_MAX;
		right[step] = -DBL_MAX;
		for (size_t edge = 0; edge < 4; ++edge)
		{
			const iw3_corner start = corners[edge];
			const iw3_corner end = corners[(edge + 1) % 4];
			const double min_y = edit_min_f64(start.y, end.y);
			const double max_y = edit_max_f64(start.y, end.y);
			if (y < min_y || y > max_y || fabs(start.y - end.y) < 1e-9)
			{
				continue;
			}
			const double x = start.x + (y - start.y) * (end.x - start.x) / (end.y - start.y);
			left[step] = edit_min_f64(left[step], x);
			right[step] = edit_max_f64(right[step], x);
		}
		left[step] = iw3_clamp_f64(left[step], 0.0, (double)frame.width);
		right[step] = iw3_clamp_f64(right[step], 0.0, (double)frame.width);
		if (left[step] >= right[step])
		{
			left[step] = (double)frame.width;
			right[step] = 0.0;
		}
	}

	ld_rect result = {0, 0, 0, 0};
	int64_t best_area = 0;
	for (int32_t top = 0; top < IW3_PERSPECTIVE_SCAN_STEPS; ++top)
	{
		double max_left = left[top];
		double min_right = right[top];
		for (int32_t bottom = top + 1; bottom <= IW3_PERSPECTIVE_SCAN_STEPS; ++bottom)
		{
			max_left = edit_max_f64(max_left, left[bottom]);
			min_right = edit_min_f64(min_right, right[bottom]);
			if (min_right <= max_left)
			{
				break;
			}
			const double y0 = scan_top + (scan_bottom - scan_top) * (double)top / (double)IW3_PERSPECTIVE_SCAN_STEPS;
			const double y1 = scan_top + (scan_bottom - scan_top) * (double)bottom / (double)IW3_PERSPECTIVE_SCAN_STEPS;
			const int32_t l = (int32_t)ceil(max_left);
			const int32_t r = (int32_t)floor(min_right);
			const int32_t t = (int32_t)ceil(y0);
			const int32_t b = (int32_t)floor(y1);
			const int64_t area = (int64_t)iw3_max_i32(0, r - l) * (int64_t)iw3_max_i32(0, b - t);
			if (area > best_area)
			{
				best_area = area;
				result = (ld_rect){l, t, r, b};
			}
		}
	}
	return result;
}

ld_rect iw3_crop_bounds(ld_size source, const iw3_image_edits* value)
{
	const ld_size frame = iw3_transformed_size(source, value);
	if (frame.width <= 0 || frame.height <= 0)
	{
		return (ld_rect){0, 0, 0, 0};
	}
	if (value != NULL && (value->perspective_horizontal != 0 || value->perspective_vertical != 0))
	{
		iw3_corner valid[4];
		return perspective_valid_quad(frame, value, valid) ? largest_quad_crop(frame, valid) : (ld_rect){0, 0, 0, 0};
	}
	const double radians = fabs(straighten_radians(value));
	const double sine = fabs(sin(radians));
	const double cosine = fabs(cos(radians));
	if (sine < 1e-9)
	{
		return (ld_rect){0, 0, frame.width, frame.height};
	}

	const double width = (double)(frame.width - 1);
	const double height = (double)(frame.height - 1);
	const double long_side = edit_max_f64(width, height);
	const double short_side = edit_min_f64(width, height);
	double fitted_width = 0.0;
	double fitted_height = 0.0;

	if (short_side <= 2.0 * sine * cosine * long_side || fabs(sine - cosine) < 1e-9)
	{
		const double half = 0.5 * short_side;
		if (width >= height)
		{
			fitted_width = half / sine;
			fitted_height = half / cosine;
		}
		else
		{
			fitted_width = half / cosine;
			fitted_height = half / sine;
		}
	}
	else
	{
		const double cos_double = cosine * cosine - sine * sine;
		fitted_width = (width * cosine - height * sine) / cos_double;
		fitted_height = (height * cosine - width * sine) / cos_double;
	}

	const int32_t left = (int32_t)ceil((width - fitted_width) * 0.5 - 1e-9);
	const int32_t top = (int32_t)ceil((height - fitted_height) * 0.5 - 1e-9);
	const int32_t right = (int32_t)floor((width + fitted_width) * 0.5 + 1e-9);
	const int32_t bottom = (int32_t)floor((height + fitted_height) * 0.5 + 1e-9);
	return (ld_rect){left, top, left + iw3_max_i32(0, right - left + 1), top + iw3_max_i32(0, bottom - top + 1)};
}

ld_rect iw3_effective_crop(ld_size source, const iw3_image_edits* value)
{
	const ld_rect bounds = iw3_crop_bounds(source, value);
	const int32_t bounds_w = bounds.right - bounds.left;
	const int32_t bounds_h = bounds.bottom - bounds.top;
	if (value == NULL || !iw3_image_edits_has_crop(value) || bounds_w <= 0 || bounds_h <= 0)
	{
		return bounds;
	}
	const int32_t width = iw3_min_i32(value->crop.right - value->crop.left, bounds_w);
	const int32_t height = iw3_min_i32(value->crop.bottom - value->crop.top, bounds_h);
	const int32_t l = iw3_clamp_i32(value->crop.left, bounds.left, bounds.right - width);
	const int32_t t = iw3_clamp_i32(value->crop.top, bounds.top, bounds.bottom - height);
	return (ld_rect){l, t, l + width, t + height};
}

iw3_image_edits iw3_scaled_edits(const iw3_image_edits* value, ld_size source, ld_size preview)
{
	iw3_image_edits result;
	iw3_image_edits_init(&result);
	if (value == NULL)
	{
		return result;
	}
	result = *value;
	if (!iw3_image_edits_has_crop(value))
	{
		return result;
	}
	const ld_size original = iw3_transformed_size(source, value);
	const ld_size scaled = iw3_transformed_size(preview, value);
	if (original.width <= 0 || original.height <= 0 || scaled.width <= 0 || scaled.height <= 0)
	{
		result.crop = (ld_rect){0, 0, 0, 0};
		return result;
	}
	const ld_rect crop = iw3_effective_crop(source, value);
	const double scale_x = (double)scaled.width / (double)original.width;
	const double scale_y = (double)scaled.height / (double)original.height;
	const int32_t left = (int32_t)((double)crop.left * scale_x);
	const int32_t top = (int32_t)((double)crop.top * scale_y);
	const int32_t w = iw3_max_i32(1, (int32_t)((double)crop.right * scale_x) - left);
	const int32_t h = iw3_max_i32(1, (int32_t)((double)crop.bottom * scale_y) - top);
	result.crop = (ld_rect){left, top, left + w, top + h};
	return result;
}

static iw3_image* straighten_image(const iw3_image* source, double radians)
{
	const dd_image_view src_view = iw3_image_view(source);
	const bool has_alpha = draw_pixel_has_alpha(src_view.format);
	const bool wide = draw_pixel_is_wide(src_view.format);
	iw3_image* result = iw3_image_create(src_view.format, src_view.width, src_view.height);
	if (result == NULL)
	{
		return NULL;
	}
	result->orientation = source->orientation;
	result->limited_range = source->limited_range;
	result->timestamp = source->timestamp;

	const double centre_x = (double)(src_view.width - 1) * 0.5;
	const double centre_y = (double)(src_view.height - 1) * 0.5;
	const double cosine = cos(radians);
	const double sine = sin(radians);

	for (int32_t y = 0; y < src_view.height; ++y)
	{
		const double offset_y = (double)y - centre_y;
		uint8_t* target = result->pixels.pixels + (ptrdiff_t)y * result->pixels.stride;
		for (int32_t x = 0; x < src_view.width; ++x)
		{
			const double offset_x = (double)x - centre_x;
			const double source_x = centre_x + offset_x * cosine + offset_y * sine;
			const double source_y = centre_y - offset_x * sine + offset_y * cosine;
			if (wide)
			{
				sample_wide_cubic(&src_view, has_alpha, source_x, source_y, (uint16_t*)target + (size_t)x * 4u);
			}
			else
			{
				((uint32_t*)target)[x] = sample_packed_cubic(&src_view, has_alpha, source_x, source_y);
			}
		}
	}

	return result;
}

static iw3_image* perspective_image(const iw3_image* source, double horizontal, double vertical)
{
	if (!valid_edit_image(source) || !isfinite(horizontal) || !isfinite(vertical))
	{
		return NULL;
	}
	if ((fabs(horizontal) + fabs(vertical)) * 0.5 >= 1.0 - 1e-9)
	{
		return NULL;
	}
	const dd_image_view src_view = iw3_image_view(source);
	const bool has_alpha = draw_pixel_has_alpha(src_view.format);
	const bool wide = draw_pixel_is_wide(src_view.format);
	iw3_image* result = iw3_image_create(src_view.format, src_view.width, src_view.height);
	if (result == NULL)
	{
		return NULL;
	}
	result->orientation = source->orientation;
	result->limited_range = source->limited_range;
	result->timestamp = source->timestamp;

	for (int32_t y = 0; y < src_view.height; ++y)
	{
		const double normalized_y = ((double)y + 0.5) / (double)src_view.height - 0.5;
		uint8_t* target = result->pixels.pixels + (ptrdiff_t)y * result->pixels.stride;
		for (int32_t x = 0; x < src_view.width; ++x)
		{
			const double normalized_x = ((double)x + 0.5) / (double)src_view.width - 0.5;
			const double denominator = 1.0 + horizontal * normalized_x + vertical * normalized_y;
			if (fabs(denominator) < 1e-9)
			{
				memset(target + (size_t)x * (wide ? 8u : 4u), 0, wide ? 8u : 4u);
				continue;
			}
			const double source_x = (0.5 + normalized_x / denominator) * (double)src_view.width - 0.5;
			const double source_y = (0.5 + normalized_y / denominator) * (double)src_view.height - 0.5;
			if (wide)
			{
				sample_wide_cubic(&src_view, has_alpha, source_x, source_y, (uint16_t*)target + (size_t)x * 4u);
			}
			else
			{
				((uint32_t*)target)[x] = sample_packed_cubic(&src_view, has_alpha, source_x, source_y);
			}
		}
	}
	return result;
}

static iw3_image* crop_image(const iw3_image* source, ld_rect bounds)
{
	const int32_t w = bounds.right - bounds.left;
	const int32_t h = bounds.bottom - bounds.top;
	if (bounds.left == 0 && bounds.top == 0 && w == source->pixels.width && h == source->pixels.height)
	{
		return (iw3_image*)(uintptr_t)iw3_image_retain(source);
	}
	iw3_image* result = iw3_image_create(source->pixels.format, w, h);
	if (result == NULL)
	{
		return NULL;
	}
	result->orientation = source->orientation;
	result->limited_range = source->limited_range;
	result->timestamp = source->timestamp;

	const dd_image_view src_view = iw3_image_view(source);
	const size_t pixel_bytes = dd_pixel_bytes(src_view.format);
	for (int32_t y = 0; y < h; ++y)
	{
		const uint8_t* src_row = src_view.pixels + (ptrdiff_t)(bounds.top + y) * src_view.stride +
		                         (size_t)bounds.left * pixel_bytes;
		uint8_t* dst_row = result->pixels.pixels + (ptrdiff_t)y * result->pixels.stride;
		memcpy(dst_row, src_row, (size_t)w * pixel_bytes);
	}
	return result;
}

void iw3_apply_color(dd_slice_u32 pixels, const iw3_image_edits* value)
{
	if (pixels.p == NULL || value == NULL || !iw3_image_edits_has_color(value))
	{
		return;
	}
	draw_grade* grade = edit_grade_make(value);
	if (grade != NULL)
	{
		edit_grade_pixels(pixels, grade);
		dd_free(iw3_alloc(), grade, sizeof *grade);
	}
}

void iw3_apply_color_image(dd_image_slice dst, const iw3_image_edits* value)
{
	if (dst.pixels == NULL || value == NULL || !iw3_image_edits_has_color(value) ||
	    (!draw_pixel_is_packed(dst.format) && !draw_pixel_is_wide(dst.format)))
	{
		return;
	}
	draw_grade* grade = edit_grade_make(value);
	if (grade == NULL)
	{
		return;
	}
	edit_grade_image_pixels(dst, grade);
	dd_free(iw3_alloc(), grade, sizeof *grade);
}

static iw3_image* grade_image(const iw3_image* source, const iw3_image_edits* value, const lf_hdr_description* hdr,
                              dd_view_u8 profile)
{
	const dd_image_view source_view = iw3_image_view(source);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	const bool hdr_signal = hdr != NULL && draw_pixel_is_wide(source_view.format);
	const bool profiled = !hdr_signal && profile.len != 0 && lf_icc_maps_to_srgb(profile, &scratch);
	if (!hdr_signal && !profiled)
	{
		dd_arena_free(&scratch);
		iw3_image* graded = iw3_image_copy(source_view);
		if (graded != NULL && !edit_apply_grade_image(graded->pixels, value))
		{
			iw3_image_release(graded);
			return NULL;
		}
		return graded;
	}

	const dd_pixel_format rendition_format = hdr_signal ? (draw_pixel_has_alpha(source_view.format) ? DD_PIXEL_BGRA8
	                                                                                                : DD_PIXEL_BGRX8)
	                                                    : source_view.format;
	iw3_image* before = iw3_image_create(rendition_format, source_view.width, source_view.height);
	iw3_image* after = NULL;
	iw3_image* carried = NULL;
	dd_error error;
	memset(&error, 0, sizeof error);
	dd_status mapped = DD_UNSUPPORTED;
	if (before != NULL)
	{
		mapped = hdr_signal ? lf_map_hdr_to_sdr(&source_view, hdr, &scratch, before->pixels, &error)
		                    : lf_map_icc_to_srgb(&source_view, profile, &scratch, before->pixels, &error);
	}
	if (mapped == DD_OK)
	{
		after = iw3_image_copy(iw3_image_view(before));
		if (after != NULL && edit_apply_grade_image(after->pixels, value))
		{
			carried = iw3_image_copy(source_view);
		}
	}
	bool ok = false;
	if (after != NULL && carried != NULL)
	{
		const dd_image_view before_view = iw3_image_view(before);
		const dd_image_view after_view = iw3_image_view(after);
		ok = (hdr_signal
		          ? lf_carry_sdr_edit(&source_view, hdr, &before_view, &after_view, &scratch, carried->pixels, &error)
		          : lf_carry_srgb_edit(&source_view, profile, &before_view, &after_view, &scratch, carried->pixels,
		                               &error)) == DD_OK;
	}
	dd_arena_free(&scratch);
	iw3_image_release(before);
	iw3_image_release(after);
	if (!ok)
	{
		iw3_image_release(carried);
		return NULL;
	}
	return carried;
}

iw3_image* iw3_apply_image_edits(const iw3_image* source, const iw3_image_edits* value, bool apply_crop,
                                 const lf_hdr_description* hdr, dd_view_u8 profile)
{
	if (!valid_edit_image(source) || value == NULL)
	{
		return NULL;
	}
	if (iw3_image_edits_is_empty(value))
	{
		return (iw3_image*)(uintptr_t)iw3_image_retain(source);
	}

	const iw3_image* current = value->has_perspective ? iw3_correct_perspective(source, value->perspective)
	                                                  : iw3_image_retain(source);
	if (!valid_edit_image(current))
	{
		iw3_image_release(current);
		return NULL;
	}

	const int32_t quarters = ((value->rotation % 4) + 4) % 4;
	if (quarters != 0)
	{
		iw3_image* rotated = iw3_rotate_quarters(current, quarters);
		iw3_image_release(current);
		current = rotated;
		if (!valid_edit_image(current))
		{
			iw3_image_release(current);
			return NULL;
		}
	}

	if (iw3_image_edits_has_warp(value))
	{
		iw3_image* straightened = straighten_image(current, straighten_radians(value));
		iw3_image_release(current);
		current = straightened;
		if (!valid_edit_image(current))
		{
			iw3_image_release(current);
			return NULL;
		}
	}

	if (value->perspective_horizontal != 0 || value->perspective_vertical != 0)
	{
		iw3_image* projected = perspective_image(current, (double)value->perspective_horizontal / 100.0,
		                                         (double)value->perspective_vertical / 100.0);
		iw3_image_release(current);
		current = projected;
		if (!valid_edit_image(current))
		{
			iw3_image_release(current);
			return NULL;
		}
	}

	if (apply_crop)
	{
		const ld_size src_dims = {source->pixels.width, source->pixels.height};
		const ld_rect bounds = iw3_effective_crop(src_dims, value);
		if (bounds.right - bounds.left <= 0 || bounds.bottom - bounds.top <= 0)
		{
			iw3_image_release(current);
			return NULL;
		}
		iw3_image* cropped = crop_image(current, bounds);
		iw3_image_release(current);
		current = cropped;
		if (!valid_edit_image(current))
		{
			iw3_image_release(current);
			return NULL;
		}
	}

	if (iw3_image_edits_has_color(value))
	{
		iw3_image* graded = grade_image(current, value, hdr, profile);
		iw3_image_release(current);
		return graded;
	}

	return (iw3_image*)(uintptr_t)current;
}

static int32_t histogram_percentile(const uint64_t counts[256], uint64_t total, double fraction)
{
	const uint64_t raw = (uint64_t)ceil((double)total * fraction);
	const uint64_t target = raw > 1 ? raw : 1;
	uint64_t running = 0;
	for (int32_t level = 0; level < 256; ++level)
	{
		running += counts[level];
		if (running >= target)
		{
			return level;
		}
	}
	return 255;
}

bool iw3_auto_color(const iw3_image* source, iw3_image_edits* value)
{
	if (!valid_packed_image(source) || value == NULL)
	{
		return false;
	}
	const dd_image_view view = iw3_image_view(source);
	const bool has_alpha = draw_pixel_has_alpha(view.format);
	const int32_t step = iw3_max_i32(1, (iw3_max_i32(view.width, view.height) + 511) / 512);
	iw3_color_histogram histogram;
	iw3_color_histogram_init(&histogram);
	for (int32_t y = step / 2; y < view.height; y += step)
	{
		const uint32_t* row = (const uint32_t*)(view.pixels + (ptrdiff_t)y * view.stride);
		for (int32_t x = step / 2; x < view.width; x += step)
		{
			const uint32_t pixel = row[x];
			iw3_color_histogram_add_pixel(&histogram, pixel, has_alpha ? (pixel >> 24) : 255u);
		}
	}
	return iw3_auto_color_from_histogram(&histogram, value);
}

bool iw3_auto_color_from_histogram(const iw3_color_histogram* histogram, iw3_image_edits* value)
{
	if (histogram == NULL || value == NULL || histogram->total == 0)
	{
		return false;
	}

	const double low = (double)histogram_percentile(histogram->luminance, histogram->total, 0.02) / 255.0;
	const double p20 = (double)histogram_percentile(histogram->luminance, histogram->total, 0.20) / 255.0;
	const double median = (double)histogram_percentile(histogram->luminance, histogram->total, 0.50) / 255.0;
	const double p80 = (double)histogram_percentile(histogram->luminance, histogram->total, 0.80) / 255.0;
	const double high = (double)histogram_percentile(histogram->luminance, histogram->total, 0.98) / 255.0;
	iw3_image_edits result = *value;
	result.brightness = 0;
	result.contrast = 0;
	result.darks = 0;
	result.midtones = 0;
	result.lights = 0;
	result.saturation = 0;
	result.vibrance = 0;
	result.temperature = 0;
	result.tint = 0;

	if (high - low >= 0.02)
	{
		const double range = edit_max_f64(0.05, high - low);
		result.brightness = iw3_clamp_i32((int32_t)llround((0.48 - median) * 400.0), -65, 65);
		result.contrast = iw3_clamp_i32((int32_t)llround((0.82 / range - 1.0) * 75.0), -35, 35);
		result.darks = iw3_clamp_i32((int32_t)llround((0.08 - p20) * 250.0), -30, 30);
		result.lights = iw3_clamp_i32((int32_t)llround((0.82 - p80) * 250.0), -30, 30);
		result.midtones = iw3_clamp_i32((int32_t)llround((0.5 - median) * 120.0), -25, 25);
		result.vibrance = histogram->chroma_sum / (double)histogram->total < 0.18 ? 8 : 0;
	}

	if (histogram->neutral_total > histogram->total / 50)
	{
		const double red = histogram->neutral_red / (double)histogram->neutral_total;
		const double green = histogram->neutral_green / (double)histogram->neutral_total;
		const double blue = histogram->neutral_blue / (double)histogram->neutral_total;
		const double mean = edit_max_f64(0.05, (red + green + blue) / 3.0);
		result.temperature = iw3_clamp_i32((int32_t)llround((blue - red) / (0.4 * mean) * 100.0), -40, 40);
		result.tint = iw3_clamp_i32((int32_t)llround((green - (red + blue) * 0.5) / (0.3 * mean) * 100.0), -35, 35);
	}
	*value = result;
	return true;
}

typedef struct edge_point
{
	float x;
	float y;
	float weight;
} edge_point;

static double band_sharpness(const iw3_array* points, double cosine, double sine, bool horizontal, double* bins,
                             size_t bin_count, int32_t offset)
{
	if (points->count == 0)
	{
		return 0.0;
	}
	memset(bins, 0, bin_count * sizeof(double));
	const int32_t count = (int32_t)bin_count;
	for (size_t i = 0; i < points->count; ++i)
	{
		const edge_point* pt = (const edge_point*)iw3_array_at(points, i);
		const double distance = horizontal ? (double)pt->y * cosine - (double)pt->x * sine
		                                   : (double)pt->x * cosine + (double)pt->y * sine;
		const int32_t bin = (int32_t)(distance + 0.5) + offset;
		if (bin >= 0 && bin < count)
		{
			bins[bin] += (double)pt->weight;
		}
	}
	double score = 0.0;
	for (size_t i = 0; i < bin_count; ++i)
	{
		score += bins[i] * bins[i];
	}
	return score;
}

bool iw3_auto_straighten(const iw3_image* source, iw3_image_edits* value)
{
	if (!valid_packed_image(source) || value == NULL || source->pixels.width < 8 || source->pixels.height < 8)
	{
		return false;
	}
	const dd_image_view src_view = iw3_image_view(source);
	const bool has_alpha = draw_pixel_has_alpha(src_view.format);
	const int32_t step = iw3_max_i32(1, iw3_max_i32(src_view.width, src_view.height) / 384);
	const int32_t width = src_view.width / step;
	const int32_t height = src_view.height / step;
	if (width < 3 || height < 3)
	{
		return false;
	}

	iw3_array luma;
	iw3_array_init(&luma, sizeof(int32_t));
	if (iw3_array_reserve(&luma, (size_t)width * (size_t)height) != DD_OK)
	{
		iw3_array_free(&luma);
		return false;
	}
	luma.count = (size_t)width * (size_t)height;

	for (int32_t y = 0; y < height; ++y)
	{
		const uint32_t* row = (const uint32_t*)(src_view.pixels + (ptrdiff_t)(y * step) * src_view.stride);
		for (int32_t x = 0; x < width; ++x)
		{
			const uint32_t pixel = row[(size_t)x * (size_t)step];
			const uint32_t a = has_alpha ? (pixel >> 24) : 255u;
			int32_t* slot = (int32_t*)iw3_array_at(&luma, (size_t)y * (size_t)width + (size_t)x);
			*slot = a == 0u ? 0
			                : (int32_t)((((pixel >> 16) & 0xffu) * 77u + ((pixel >> 8) & 0xffu) * 151u +
			                             (pixel & 0xffu) * 28u) >>
			                            8);
		}
	}

	const bool ok = iw3_auto_straighten_luma((dd_view_i32){(const int32_t*)luma.p, luma.count},
	                                         (ld_size){width, height}, value);
	iw3_array_free(&luma);
	return ok;
}

bool iw3_auto_straighten_luma(dd_view_i32 luminance, ld_size size, iw3_image_edits* value)
{
	if (luminance.p == NULL || value == NULL)
	{
		return false;
	}
	const int32_t width = size.width;
	const int32_t height = size.height;
	if (width < 3 || height < 3 || width > INT32_MAX - height || (uint64_t)width * (uint64_t)height > luminance.len)
	{
		return false;
	}

	iw3_array across;
	iw3_array upright;
	iw3_array bins;
	iw3_array_init(&across, sizeof(edge_point));
	iw3_array_init(&upright, sizeof(edge_point));
	iw3_array_init(&bins, sizeof(double));

	for (int32_t y = 1; y < height - 1; ++y)
	{
		for (int32_t x = 1; x < width - 1; ++x)
		{
			const int32_t* point = luminance.p + (size_t)y * (size_t)width + (size_t)x;
			const int32_t gx = point[-width + 1] + 2 * point[1] + point[width + 1] - point[-width - 1] - 2 * point[-1] -
			                   point[width - 1];
			const int32_t gy = point[width - 1] + 2 * point[width] + point[width + 1] - point[-width - 1] -
			                   2 * point[-width] - point[-width + 1];
			const int32_t mag = (gx < 0 ? -gx : gx) + (gy < 0 ? -gy : gy);
			if (mag < 120)
			{
				continue;
			}
			const edge_point edge = {(float)x, (float)y, (float)mag};
			const int32_t abs_gy = gy < 0 ? -gy : gy;
			const int32_t abs_gx = gx < 0 ? -gx : gx;
			edge_point* slot = (edge_point*)iw3_array_push(abs_gy > abs_gx ? &across : &upright);
			if (slot != NULL)
			{
				*slot = edge;
			}
		}
	}

	if (across.count + upright.count < 64)
	{
		iw3_array_free(&across);
		iw3_array_free(&upright);
		iw3_array_free(&bins);
		return false;
	}

	const int32_t offset = width + height;
	const size_t bin_count = (size_t)offset * 2 + 2;
	if (iw3_array_reserve(&bins, bin_count) != DD_OK)
	{
		iw3_array_free(&across);
		iw3_array_free(&upright);
		iw3_array_free(&bins);
		return false;
	}
	bins.count = bin_count;

	int32_t best = 0;
	double best_score = 0.0;
	double score_sum = 0.0;
	for (int32_t tenth = -50; tenth <= 50; ++tenth)
	{
		const double angle = (double)tenth / 10.0 * IW3_EDIT_PI / 180.0;
		const double cosine = cos(angle);
		const double sine = sin(angle);
		const double score = band_sharpness(&across, cosine, sine, true, (double*)bins.p, bin_count, offset) +
		                     band_sharpness(&upright, cosine, sine, false, (double*)bins.p, bin_count, offset);
		score_sum += score;
		if (score <= best_score)
		{
			continue;
		}
		best_score = score;
		best = tenth;
	}

	iw3_array_free(&across);
	iw3_array_free(&upright);
	iw3_array_free(&bins);

	if (best_score <= 0.0 || best_score * 101.0 < score_sum * 1.35)
	{
		return false;
	}
	value->straighten = -best;
	return true;
}

iw3_image* iw3_resize_image(const iw3_image* source, ld_size destination)
{
	if (!valid_packed_image(source) || destination.width <= 0 || destination.height <= 0)
	{
		return NULL;
	}
	if (destination.width == source->pixels.width && destination.height == source->pixels.height)
	{
		return (iw3_image*)(uintptr_t)iw3_image_retain(source);
	}

	const dd_image_view src_view = iw3_image_view(source);
	const bool has_alpha_fmt = draw_pixel_has_alpha(src_view.format);
	bool has_alpha = false;
	if (has_alpha_fmt)
	{
		for (int32_t y = 0; y < src_view.height && !has_alpha; ++y)
		{
			const uint32_t* row = (const uint32_t*)(src_view.pixels + (ptrdiff_t)y * src_view.stride);
			for (int32_t x = 0; x < src_view.width; ++x)
			{
				if ((row[x] >> 24) != 255u)
				{
					has_alpha = true;
					break;
				}
			}
		}
	}

	iw3_array packed_src;
	iw3_array_init(&packed_src, sizeof(uint32_t));
	const uint32_t* src_ptr = NULL;
	const size_t src_count = (size_t)src_view.width * (size_t)src_view.height;

	if (has_alpha || src_view.stride != (ptrdiff_t)src_view.width * 4)
	{
		if (iw3_array_reserve(&packed_src, src_count) != DD_OK)
		{
			iw3_array_free(&packed_src);
			return NULL;
		}
		packed_src.count = src_count;
		uint32_t* dst = (uint32_t*)packed_src.p;
		for (int32_t y = 0; y < src_view.height; ++y)
		{
			const uint32_t* row = (const uint32_t*)(src_view.pixels + (ptrdiff_t)y * src_view.stride);
			uint32_t* out_row = dst + (size_t)y * (size_t)src_view.width;
			if (!has_alpha)
			{
				memcpy(out_row, row, (size_t)src_view.width * sizeof(uint32_t));
			}
			else
			{
				for (int32_t x = 0; x < src_view.width; ++x)
				{
					const uint32_t pixel = row[x];
					const uint32_t a = pixel >> 24;
					out_row[x] = pack_bgra((int32_t)(((pixel & 0xffu) * a + 127u) / 255u),
					                       (int32_t)((((pixel >> 8) & 0xffu) * a + 127u) / 255u),
					                       (int32_t)((((pixel >> 16) & 0xffu) * a + 127u) / 255u), a << 24);
				}
			}
		}
		src_ptr = (const uint32_t*)packed_src.p;
	}
	else
	{
		src_ptr = (const uint32_t*)src_view.pixels;
	}

	iw3_resample_workspace ws;
	iw3_resample_workspace_init(&ws);
	const iw3_sample_rect rect = {0.0, 0.0, (double)src_view.width, (double)src_view.height};
	const dd_view_u32 resampled = iw3_resample_bgra((dd_view_u32){src_ptr, src_count},
	                                                (ld_size){src_view.width, src_view.height}, rect, destination, &ws);
	iw3_array_free(&packed_src);

	if (resampled.p == NULL || resampled.len == 0)
	{
		iw3_resample_workspace_free(&ws);
		return NULL;
	}

	iw3_image* image = iw3_image_create(src_view.format, destination.width, destination.height);
	if (image == NULL)
	{
		iw3_resample_workspace_free(&ws);
		return NULL;
	}
	image->orientation = source->orientation;
	image->limited_range = source->limited_range;
	image->timestamp = source->timestamp;

	for (int32_t y = 0; y < destination.height; ++y)
	{
		const uint32_t* srow = resampled.p + (size_t)y * (size_t)destination.width;
		uint32_t* drow = (uint32_t*)(image->pixels.pixels + (ptrdiff_t)y * image->pixels.stride);
		if (!has_alpha)
		{
			memcpy(drow, srow, (size_t)destination.width * sizeof(uint32_t));
		}
		else
		{
			for (int32_t x = 0; x < destination.width; ++x)
			{
				const uint32_t pixel = srow[x];
				const uint32_t a = pixel >> 24;
				drow[x] = a == 0u ? 0u
				                  : pack_bgra((int32_t)(((pixel & 0xffu) * 255u + a / 2u) / a),
				                              (int32_t)((((pixel >> 8) & 0xffu) * 255u + a / 2u) / a),
				                              (int32_t)((((pixel >> 16) & 0xffu) * 255u + a / 2u) / a), a << 24);
			}
		}
	}

	iw3_resample_workspace_free(&ws);
	return image;
}

iw3_image* iw3_make_preview(const iw3_image* source, ld_size pane)
{
	if (!valid_packed_image(source) || pane.width <= 0 || pane.height <= 0)
	{
		return NULL;
	}
	const double scale = edit_min_f64(1.0, edit_min_f64((double)pane.width / (double)source->pixels.width,
	                                                    (double)pane.height / (double)source->pixels.height));
	const ld_size dst = {iw3_max_i32(1, (int32_t)((double)source->pixels.width * scale)),
	                     iw3_max_i32(1, (int32_t)((double)source->pixels.height * scale))};
	return iw3_resize_image(source, dst);
}

/* ---- Edit history and preview source ------------------------------------------------------------------------- */

void iw3_edit_history_init(iw3_edit_history* h)
{
	if (h == NULL)
	{
		return;
	}
	iw3_array_init(&h->undo_stack, sizeof(iw3_image_edits));
	iw3_array_init(&h->redo_stack, sizeof(iw3_image_edits));
	h->group = 0;
}

void iw3_edit_history_free(iw3_edit_history* h)
{
	if (h == NULL)
	{
		return;
	}
	iw3_array_free(&h->undo_stack);
	iw3_array_free(&h->redo_stack);
	h->group = 0;
}

void iw3_edit_history_clear(iw3_edit_history* h)
{
	if (h == NULL)
	{
		return;
	}
	iw3_array_clear(&h->undo_stack);
	iw3_array_clear(&h->redo_stack);
	h->group = 0;
}

void iw3_edit_history_record(iw3_edit_history* h, const iw3_image_edits* before, const iw3_image_edits* after,
                             int32_t group)
{
	if (h == NULL || before == NULL || after == NULL || iw3_image_edits_eq(before, after))
	{
		return;
	}
	if (group == 0 || group != h->group || h->undo_stack.count == 0)
	{
		if (h->undo_stack.count == IW3_EDIT_HISTORY_CAP)
		{
			iw3_array_remove(&h->undo_stack, 0);
		}
		iw3_image_edits* slot = (iw3_image_edits*)iw3_array_push(&h->undo_stack);
		if (slot != NULL)
		{
			*slot = *before;
		}
	}
	iw3_array_clear(&h->redo_stack);
	h->group = group;
}

bool iw3_edit_history_undo(iw3_edit_history* h, iw3_image_edits* current)
{
	if (h == NULL || current == NULL || h->undo_stack.count == 0)
	{
		return false;
	}
	iw3_image_edits* redo_slot = (iw3_image_edits*)iw3_array_push(&h->redo_stack);
	if (redo_slot == NULL)
	{
		return false;
	}
	*redo_slot = *current;
	const iw3_image_edits* last = (const iw3_image_edits*)iw3_array_last(&h->undo_stack);
	*current = *last;
	h->undo_stack.count -= 1;
	h->group = 0;
	return true;
}

bool iw3_edit_history_redo(iw3_edit_history* h, iw3_image_edits* current)
{
	if (h == NULL || current == NULL || h->redo_stack.count == 0)
	{
		return false;
	}
	iw3_image_edits* undo_slot = (iw3_image_edits*)iw3_array_push(&h->undo_stack);
	if (undo_slot == NULL)
	{
		return false;
	}
	*undo_slot = *current;
	const iw3_image_edits* last = (const iw3_image_edits*)iw3_array_last(&h->redo_stack);
	*current = *last;
	h->redo_stack.count -= 1;
	h->group = 0;
	return true;
}

bool iw3_edit_history_can_undo(const iw3_edit_history* h)
{
	return h != NULL && h->undo_stack.count > 0;
}

bool iw3_edit_history_can_redo(const iw3_edit_history* h)
{
	return h != NULL && h->redo_stack.count > 0;
}

void iw3_preview_source_init(iw3_preview_source* p)
{
	if (p != NULL)
	{
		p->image = NULL;
		p->pane = (ld_size){0, 0};
	}
}

void iw3_preview_source_free(iw3_preview_source* p)
{
	iw3_preview_source_reset(p);
}

void iw3_preview_source_reset(iw3_preview_source* p)
{
	if (p == NULL)
	{
		return;
	}
	iw3_image_release(p->image);
	p->image = NULL;
	p->pane = (ld_size){0, 0};
}

bool iw3_preview_source_update(iw3_preview_source* p, const iw3_image* source, ld_size pane)
{
	if (p == NULL || !valid_packed_image(source) || pane.width <= 0 || pane.height <= 0)
	{
		iw3_preview_source_reset(p);
		return false;
	}
	if (p->image != NULL && p->pane.width == pane.width && p->pane.height == pane.height)
	{
		return false;
	}
	iw3_image* preview = iw3_make_preview(source, pane);
	if (preview == NULL)
	{
		return false;
	}
	iw3_image_release(p->image);
	p->image = preview;
	p->pane = pane;
	return true;
}

/* ---- Bounded BGRA resampler and cache ------------------------------------------------------------------------ */

static inline uint32_t resampler_pixel_at(dd_view_u32 pixels, ld_size size, int32_t x, int32_t y)
{
	const int32_t cx = iw3_clamp_i32(x, 0, size.width - 1);
	const int32_t cy = iw3_clamp_i32(y, 0, size.height - 1);
	return pixels.p[(size_t)cy * (size_t)size.width + (size_t)cx];
}

static uint32_t resampler_area_sample(dd_view_u32 pixels, ld_size size, double left, double top, double right,
                                      double bottom)
{
	double total[4] = {0.0, 0.0, 0.0, 0.0};
	double total_weight = 0.0;
	const int32_t first_x = (int32_t)floor(left);
	const int32_t last_x = (int32_t)ceil(right);
	const int32_t first_y = (int32_t)floor(top);
	const int32_t last_y = (int32_t)ceil(bottom);

	for (int32_t y = first_y; y < last_y; ++y)
	{
		const double y_weight = edit_max_f64(0.0, edit_min_f64(bottom, (double)(y + 1)) - edit_max_f64(top, (double)y));
		for (int32_t x = first_x; x < last_x; ++x)
		{
			const double x_weight = edit_max_f64(0.0,
			                                     edit_min_f64(right, (double)(x + 1)) - edit_max_f64(left, (double)x));
			const double weight = x_weight * y_weight;
			const uint32_t pixel = resampler_pixel_at(pixels, size, x, y);
			for (int32_t channel = 0; channel < 4; ++channel)
			{
				total[channel] += (double)((pixel >> (channel * 8)) & 0xffu) * weight;
			}
			total_weight += weight;
		}
	}

	if (total_weight <= 0.0)
	{
		return resampler_pixel_at(pixels, size, first_x, first_y);
	}

	uint32_t result = 0;
	for (int32_t channel = 0; channel < 4; ++channel)
	{
		result |= (uint32_t)edit_clamp_i32_i64(llround(total[channel] / total_weight), 0, 255) << (channel * 8);
	}
	return result;
}

static inline uint32_t interpolate_pixel(uint32_t first, uint32_t second, uint16_t fraction)
{
	const uint32_t inverse = 256u - (uint32_t)fraction;
	uint32_t result = 0;
	for (int32_t shift = 0; shift < 32; shift += 8)
	{
		const uint32_t c0 = (first >> shift) & 0xffu;
		const uint32_t c1 = (second >> shift) & 0xffu;
		result |= (((c0 * inverse + c1 * (uint32_t)fraction + 128u) >> 8) << shift);
	}
	return result;
}

static const uint32_t* resampler_horizontal_row(dd_view_u32 source_pixels, ld_size source_size,
                                                iw3_resample_workspace* ws, int32_t dst_w, int32_t source_y)
{
	const size_t slot = (size_t)(source_y & 1);
	uint32_t* row = (uint32_t*)ws->horizontal_rows[slot].p;
	if (ws->horizontal_source_y[slot] != source_y)
	{
		const uint32_t* source_row = source_pixels.p + (size_t)source_y * (size_t)source_size.width;
		const int32_t* sx = (const int32_t*)ws->source_x.p;
		const int32_t* sx_right = (const int32_t*)ws->source_x_right.p;
		const uint16_t* fx = (const uint16_t*)ws->fraction_x.p;
		for (int32_t x = 0; x < dst_w; ++x)
		{
			row[x] = interpolate_pixel(source_row[sx[x]], source_row[sx_right[x]], fx[x]);
		}
		ws->horizontal_source_y[slot] = source_y;
	}
	return row;
}

void iw3_resample_workspace_init(iw3_resample_workspace* ws)
{
	if (ws == NULL)
	{
		return;
	}
	iw3_array_init(&ws->pixels, sizeof(uint32_t));
	iw3_array_init(&ws->source_x, sizeof(int32_t));
	iw3_array_init(&ws->source_x_right, sizeof(int32_t));
	iw3_array_init(&ws->fraction_x, sizeof(uint16_t));
	iw3_array_init(&ws->horizontal_rows[0], sizeof(uint32_t));
	iw3_array_init(&ws->horizontal_rows[1], sizeof(uint32_t));
	ws->horizontal_source_y[0] = -1;
	ws->horizontal_source_y[1] = -1;
}

void iw3_resample_workspace_free(iw3_resample_workspace* ws)
{
	if (ws == NULL)
	{
		return;
	}
	iw3_array_free(&ws->pixels);
	iw3_array_free(&ws->source_x);
	iw3_array_free(&ws->source_x_right);
	iw3_array_free(&ws->fraction_x);
	iw3_array_free(&ws->horizontal_rows[0]);
	iw3_array_free(&ws->horizontal_rows[1]);
	ws->horizontal_source_y[0] = -1;
	ws->horizontal_source_y[1] = -1;
}

dd_view_u32 iw3_resample_bgra(dd_view_u32 source_pixels, ld_size source_size, iw3_sample_rect source_rect,
                              ld_size destination_size, iw3_resample_workspace* workspace)
{
	if (workspace == NULL)
	{
		return (dd_view_u32){NULL, 0};
	}
	iw3_array_clear(&workspace->pixels);

	if (source_pixels.p == NULL || source_size.width <= 0 || source_size.height <= 0 || destination_size.width <= 0 ||
	    destination_size.height <= 0)
	{
		return (dd_view_u32){NULL, 0};
	}

	const uint64_t source_count = (uint64_t)source_size.width * (uint64_t)source_size.height;
	const uint64_t destination_count = (uint64_t)destination_size.width * (uint64_t)destination_size.height;
	if (source_pixels.len < source_count || destination_count > SIZE_MAX / 4)
	{
		return (dd_view_u32){NULL, 0};
	}

	source_rect.x = iw3_clamp_f64(source_rect.x, 0.0, (double)source_size.width);
	source_rect.y = iw3_clamp_f64(source_rect.y, 0.0, (double)source_size.height);
	source_rect.width = iw3_clamp_f64(source_rect.width, 0.0, (double)source_size.width - source_rect.x);
	source_rect.height = iw3_clamp_f64(source_rect.height, 0.0, (double)source_size.height - source_rect.y);
	if (source_rect.width <= 0.0 || source_rect.height <= 0.0)
	{
		return (dd_view_u32){NULL, 0};
	}

	if (iw3_array_reserve(&workspace->pixels, (size_t)destination_count) != DD_OK)
	{
		return (dd_view_u32){NULL, 0};
	}
	workspace->pixels.count = (size_t)destination_count;
	uint32_t* result = (uint32_t*)workspace->pixels.p;

	const double step_x = source_rect.width / (double)destination_size.width;
	const double step_y = source_rect.height / (double)destination_size.height;
	const bool exact = fabs(step_x - 1.0) < 1e-9 && fabs(step_y - 1.0) < 1e-9 &&
	                   fabs(source_rect.x - round(source_rect.x)) < 1e-9 &&
	                   fabs(source_rect.y - round(source_rect.y)) < 1e-9;
	const bool nearest = (1.0 / step_x) >= 3.0 && (1.0 / step_y) >= 3.0;
	const bool downscale = step_x > 1.0 || step_y > 1.0;

	if (exact)
	{
		const int32_t sx = (int32_t)source_rect.x;
		const int32_t sy = (int32_t)source_rect.y;
		for (int32_t y = 0; y < destination_size.height; ++y)
		{
			memcpy(result + (size_t)y * (size_t)destination_size.width,
			       source_pixels.p + (size_t)(sy + y) * (size_t)source_size.width + (size_t)sx,
			       (size_t)destination_size.width * sizeof(uint32_t));
		}
		return (dd_view_u32){result, (size_t)destination_count};
	}

	if (iw3_array_reserve(&workspace->source_x, (size_t)destination_size.width) != DD_OK)
	{
		iw3_array_clear(&workspace->pixels);
		return (dd_view_u32){NULL, 0};
	}
	workspace->source_x.count = (size_t)destination_size.width;
	int32_t* sx_buf = (int32_t*)workspace->source_x.p;

	if (nearest)
	{
		for (int32_t x = 0; x < destination_size.width; ++x)
		{
			sx_buf[x] = iw3_clamp_i32((int32_t)(source_rect.x + ((double)x + 0.5) * step_x), 0, source_size.width - 1);
		}
		for (int32_t y = 0; y < destination_size.height; ++y)
		{
			const int32_t source_y = iw3_clamp_i32((int32_t)(source_rect.y + ((double)y + 0.5) * step_y), 0,
			                                       source_size.height - 1);
			const uint32_t* source_row = source_pixels.p + (size_t)source_y * (size_t)source_size.width;
			uint32_t* destination_row = result + (size_t)y * (size_t)destination_size.width;
			for (int32_t x = 0; x < destination_size.width; ++x)
			{
				destination_row[x] = source_row[sx_buf[x]];
			}
		}
		return (dd_view_u32){result, (size_t)destination_count};
	}

	if (!downscale)
	{
		if (iw3_array_reserve(&workspace->source_x_right, (size_t)destination_size.width) != DD_OK ||
		    iw3_array_reserve(&workspace->fraction_x, (size_t)destination_size.width) != DD_OK ||
		    iw3_array_reserve(&workspace->horizontal_rows[0], (size_t)destination_size.width) != DD_OK ||
		    iw3_array_reserve(&workspace->horizontal_rows[1], (size_t)destination_size.width) != DD_OK)
		{
			iw3_array_clear(&workspace->pixels);
			return (dd_view_u32){NULL, 0};
		}
		workspace->source_x_right.count = (size_t)destination_size.width;
		workspace->fraction_x.count = (size_t)destination_size.width;
		workspace->horizontal_rows[0].count = (size_t)destination_size.width;
		workspace->horizontal_rows[1].count = (size_t)destination_size.width;

		int32_t* sx_right = (int32_t*)workspace->source_x_right.p;
		uint16_t* fx = (uint16_t*)workspace->fraction_x.p;

		for (int32_t x = 0; x < destination_size.width; ++x)
		{
			const double position = source_rect.x + ((double)x + 0.5) * step_x - 0.5;
			const int32_t left = (int32_t)floor(position);
			sx_buf[x] = iw3_clamp_i32(left, 0, source_size.width - 1);
			sx_right[x] = iw3_clamp_i32(left + 1, 0, source_size.width - 1);
			fx[x] = (uint16_t)edit_clamp_i32_i64(llround((position - (double)left) * 256.0), 0, 256);
		}
		workspace->horizontal_source_y[0] = -1;
		workspace->horizontal_source_y[1] = -1;

		for (int32_t y = 0; y < destination_size.height; ++y)
		{
			const double position_y = source_rect.y + ((double)y + 0.5) * step_y - 0.5;
			const int32_t raw_top = (int32_t)floor(position_y);
			const int32_t top = iw3_clamp_i32(raw_top, 0, source_size.height - 1);
			const int32_t bottom = iw3_clamp_i32(raw_top + 1, 0, source_size.height - 1);
			const uint16_t fraction_y = (uint16_t)edit_clamp_i32_i64(llround((position_y - (double)raw_top) * 256.0), 0,
			                                                         256);

			const uint32_t* row0 = resampler_horizontal_row(source_pixels, source_size, workspace,
			                                                destination_size.width, top);
			const uint32_t* row1 = resampler_horizontal_row(source_pixels, source_size, workspace,
			                                                destination_size.width, bottom);
			uint32_t* dst_row = result + (size_t)y * (size_t)destination_size.width;
			for (int32_t x = 0; x < destination_size.width; ++x)
			{
				dst_row[x] = interpolate_pixel(row0[x], row1[x], fraction_y);
			}
		}
		return (dd_view_u32){result, (size_t)destination_count};
	}

	for (int32_t y = 0; y < destination_size.height; ++y)
	{
		for (int32_t x = 0; x < destination_size.width; ++x)
		{
			result[(size_t)y * (size_t)destination_size.width + (size_t)x] = resampler_area_sample(
				source_pixels, source_size, source_rect.x + (double)x * step_x, source_rect.y + (double)y * step_y,
				source_rect.x + (double)(x + 1) * step_x, source_rect.y + (double)(y + 1) * step_y);
		}
	}
	return (dd_view_u32){result, (size_t)destination_count};
}

void iw3_resample_cache_init(iw3_resample_cache* c)
{
	if (c == NULL)
	{
		return;
	}
	memset(c, 0, sizeof *c);
	iw3_resample_workspace_init(&c->entries[0].workspace);
	iw3_resample_workspace_init(&c->entries[1].workspace);
	iw3_resample_workspace_init(&c->transient);
}

void iw3_resample_cache_free(iw3_resample_cache* c)
{
	if (c == NULL)
	{
		return;
	}
	iw3_resample_workspace_free(&c->entries[0].workspace);
	iw3_resample_workspace_free(&c->entries[1].workspace);
	iw3_resample_workspace_free(&c->transient);
	memset(c, 0, sizeof *c);
}

static bool same_sample_rect(iw3_sample_rect left, iw3_sample_rect right)
{
	return left.x == right.x && left.y == right.y && left.width == right.width && left.height == right.height;
}

dd_view_u32 iw3_resample_cache_resample(iw3_resample_cache* c, dd_view_u32 source_pixels, ld_size source_size,
                                        iw3_sample_rect source_rect, ld_size destination_size, uint64_t cache_token)
{
	if (c == NULL)
	{
		return (dd_view_u32){NULL, 0};
	}
	c->clock += 1;

	for (size_t i = 0; i < 2; ++i)
	{
		iw3_resample_cache_entry* entry = &c->entries[i];
		if (cache_token != 0 && entry->valid && entry->cache_token == cache_token && entry->source == source_pixels.p &&
		    entry->source_count == source_pixels.len && entry->source_size.width == source_size.width &&
		    entry->source_size.height == source_size.height && same_sample_rect(entry->source_rect, source_rect) &&
		    entry->destination_size.width == destination_size.width &&
		    entry->destination_size.height == destination_size.height)
		{
			entry->last_use = c->clock;
			c->hit_count += 1;
			return (dd_view_u32){(const uint32_t*)entry->workspace.pixels.p, entry->workspace.pixels.count};
		}
	}

	enum
	{
		IW3_MINIMUM_CACHED_PIXELS = 128 * 128
	};
	const size_t destination_count = (destination_size.width > 0 && destination_size.height > 0)
	                                     ? (size_t)destination_size.width * (size_t)destination_size.height
	                                     : 0;
	if (cache_token == 0 || destination_count < IW3_MINIMUM_CACHED_PIXELS)
	{
		return iw3_resample_bgra(source_pixels, source_size, source_rect, destination_size, &c->transient);
	}

	iw3_resample_cache_entry* target = &c->entries[0];
	if (!c->entries[1].valid || (target->valid && c->entries[1].last_use < target->last_use))
	{
		target = &c->entries[1];
	}

	target->source = source_pixels.p;
	target->source_count = source_pixels.len;
	target->source_size = source_size;
	target->source_rect = source_rect;
	target->destination_size = destination_size;
	target->cache_token = cache_token;
	target->last_use = c->clock;
	target->valid = true;
	return iw3_resample_bgra(source_pixels, source_size, source_rect, destination_size, &target->workspace);
}

size_t iw3_resample_cache_hit_count(const iw3_resample_cache* c)
{
	return c != NULL ? c->hit_count : 0;
}

/* ---- Lossless edits & remuxing ------------------------------------------------------------------------------- */

static bool (*g_test_remux_read_fails)(void* ctx, uint64_t pos) = NULL;
static void* g_test_remux_read_fails_ctx = NULL;

void iw3_av_set_test_remux_read_fails_hook(bool (*fn)(void* ctx, uint64_t pos), void* ctx)
{
	g_test_remux_read_fails = fn;
	g_test_remux_read_fails_ctx = ctx;
}

typedef struct edit_muxer_entry
{
	dd_string extension;
	dd_string muxer;
} edit_muxer_entry;

/* Every extension Edit writes, and the muxer that writes it. A file is written back in its own format: a .mov
   by the QuickTime muxer and an .m4a by the iPod one, as such files are made; any other is copied as an MP4. */
// clang-format off
static const edit_muxer_entry g_edit_muxers[] = {
	{DD_STR("mov"), DD_STR("mov")},   {DD_STR("qt"), DD_STR("mov")},
	{DD_STR("mp4"), DD_STR("mp4")},   {DD_STR("m4v"), DD_STR("mp4")},   {DD_STR("mp4v"), DD_STR("mp4")},
	{DD_STR("3gp"), DD_STR("3gp")},   {DD_STR("3gpp"), DD_STR("3gp")},  {DD_STR("3g2"), DD_STR("3g2")}, {DD_STR("3gp2"), DD_STR("3g2")},
	{DD_STR("m4a"), DD_STR("ipod")},  {DD_STR("m4b"), DD_STR("ipod")},  {DD_STR("m4r"), DD_STR("ipod")}, {DD_STR("mp4a"), DD_STR("ipod")},
	{DD_STR("mkv"), DD_STR("matroska")}, {DD_STR("mk3d"), DD_STR("matroska")}, {DD_STR("mka"), DD_STR("matroska")}, {DD_STR("webm"), DD_STR("webm")},
	{DD_STR("ts"), DD_STR("mpegts")}, {DD_STR("m2t"), DD_STR("mpegts")}, {DD_STR("m2ts"), DD_STR("mpegts")}, {DD_STR("mts"), DD_STR("mpegts")},
	{DD_STR("avi"), DD_STR("avi")},
	{DD_STR("wmv"), DD_STR("asf")},   {DD_STR("wma"), DD_STR("asf")},   {DD_STR("asf"), DD_STR("asf")},
	{DD_STR("flv"), DD_STR("flv")},
	{DD_STR("mp3"), DD_STR("mp3")},
	{DD_STR("aac"), DD_STR("adts")},
	{DD_STR("flac"), DD_STR("flac")},
	{DD_STR("ogg"), DD_STR("ogg")},   {DD_STR("ogv"), DD_STR("ogg")},   {DD_STR("oga"), DD_STR("oga")}, {DD_STR("opus"), DD_STR("opus")},
	{DD_STR("wav"), DD_STR("wav")},
	{DD_STR("aif"), DD_STR("aiff")},  {DD_STR("aiff"), DD_STR("aiff")}, {DD_STR("aifc"), DD_STR("aiff")},
};
// clang-format on

static dd_string strip_leading_dot(dd_string ext)
{
	if (ext.len > 0 && ext.p[0] == '.')
	{
		ext.p += 1;
		ext.len -= 1;
	}
	return ext;
}

static bool is_extension_eq(dd_string extension, dd_string wanted)
{
	return txt_icmp(strip_leading_dot(extension), wanted) == 0;
}

static dd_string edit_format_name(dd_string muxer)
{
	// clang-format off
	static const edit_muxer_entry names[] = {
		{DD_STR("mov"), DD_STR("QuickTime")},
		{DD_STR("mp4"), DD_STR("MP4")},
		{DD_STR("3gp"), DD_STR("3GP")},
		{DD_STR("3g2"), DD_STR("3G2")},
		{DD_STR("ipod"), DD_STR("MPEG-4 Audio")},
		{DD_STR("matroska"), DD_STR("Matroska")},
		{DD_STR("webm"), DD_STR("WebM")},
		{DD_STR("mpegts"), DD_STR("MPEG-TS")},
		{DD_STR("avi"), DD_STR("AVI")},
		{DD_STR("asf"), DD_STR("Windows Media")},
		{DD_STR("flv"), DD_STR("Flash Video")},
		{DD_STR("mp3"), DD_STR("MP3")},
		{DD_STR("adts"), DD_STR("AAC")},
		{DD_STR("flac"), DD_STR("FLAC")},
		{DD_STR("ogg"), DD_STR("Ogg")},
		{DD_STR("oga"), DD_STR("Ogg")},
		{DD_STR("opus"), DD_STR("Opus")},
		{DD_STR("wav"), DD_STR("WAV")},
		{DD_STR("aiff"), DD_STR("AIFF")},
	};
	// clang-format on

	for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i)
	{
		if (dd_string_eq(names[i].extension, muxer))
		{
			return names[i].muxer;
		}
	}
	return muxer;
}

static bool is_iso_media_muxer(dd_string muxer)
{
	return dd_string_eq(muxer, iw3_cs("mov")) || dd_string_eq(muxer, iw3_cs("mp4")) ||
	       dd_string_eq(muxer, iw3_cs("3gp")) || dd_string_eq(muxer, iw3_cs("3g2")) ||
	       dd_string_eq(muxer, iw3_cs("ipod"));
}

static bool turns_in_muxer(dd_string muxer)
{
	return is_iso_media_muxer(muxer) && !dd_string_eq(muxer, iw3_cs("ipod"));
}

static bool writes_quicktime_keys(dd_string muxer, const AVDictionary* metadata)
{
	return is_iso_media_muxer(muxer) &&
	       av_dict_get(metadata, "com.apple.quicktime.", NULL, AV_DICT_IGNORE_SUFFIX) != NULL;
}

static bool holds_cover_art(dd_string muxer, const AVDictionary* metadata)
{
	if (dd_string_eq(muxer, iw3_cs("mp4")) || dd_string_eq(muxer, iw3_cs("ipod")) || dd_string_eq(muxer, iw3_cs("3g2")))
	{
		return !writes_quicktime_keys(muxer, metadata);
	}
	return dd_string_eq(muxer, iw3_cs("mp3")) || dd_string_eq(muxer, iw3_cs("flac")) ||
	       dd_string_eq(muxer, iw3_cs("matroska"));
}

static bool is_attached_picture(const AVStream* stream)
{
	return (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
}

static bool muxer_keeps(const AVOutputFormat* format, dd_string muxer, const AVStream* stream,
                        const AVDictionary* metadata)
{
	const AVCodecParameters* par = stream->codecpar;

	if (par->codec_type == AVMEDIA_TYPE_ATTACHMENT)
	{
		return dd_string_eq(muxer, iw3_cs("matroska")) &&
		       (par->codec_id != AV_CODEC_ID_NONE || av_dict_get(stream->metadata, "mimetype", NULL, 0) != NULL);
	}

	if (par->codec_id == AV_CODEC_ID_NONE)
	{
		return false;
	}
	if (is_attached_picture(stream))
	{
		return stream->attached_pic.size > 0 && holds_cover_art(muxer, metadata);
	}

	return avformat_query_codec(format, par->codec_id, FF_COMPLIANCE_NORMAL) != 0;
}

static bool as_matroska_attachment(AVStream* os, const AVStream* st)
{
	const AVPacket* picture = &st->attached_pic;
	AVCodecParameters* par = os->codecpar;
	av_freep(&par->extradata);
	par->extradata_size = 0;

	par->extradata = (uint8_t*)av_mallocz((size_t)picture->size + AV_INPUT_BUFFER_PADDING_SIZE);
	if (par->extradata == NULL)
	{
		return false;
	}

	memcpy(par->extradata, picture->data, (size_t)picture->size);
	par->extradata_size = picture->size;
	par->codec_type = AVMEDIA_TYPE_ATTACHMENT;
	par->codec_tag = 0;
	os->disposition = 0;

	if (av_dict_get(os->metadata, "filename", NULL, 0) == NULL)
	{
		const char* name = par->codec_id == AV_CODEC_ID_PNG    ? "cover.png"
		                   : par->codec_id == AV_CODEC_ID_GIF  ? "cover.gif"
		                   : par->codec_id == AV_CODEC_ID_TIFF ? "cover.tif"
		                                                       : "cover.jpg";
		av_dict_set(&os->metadata, "filename", name, 0);
	}

	return true;
}

static bool keeps_codec_tag(const AVOutputFormat* format, const AVCodecParameters* par)
{
	uint32_t tag = 0;
	return format->codec_tag == NULL || av_codec_get_id(format->codec_tag, par->codec_tag) == par->codec_id ||
	       av_codec_get_tag2(format->codec_tag, par->codec_id, &tag) == 0;
}

static dd_string describe_dropped_stream(const AVStream* stream)
{
	const AVCodecParameters* par = stream->codecpar;
	dd_string codec = iw3_string_empty();
	char fourcc[AV_FOURCC_MAX_STRING_SIZE];
	memset(fourcc, 0, sizeof fourcc);

	if (par->codec_id != AV_CODEC_ID_NONE)
	{
		const char* name = avcodec_get_name(par->codec_id);
		if (name != NULL)
		{
			codec = iw3_cs(name);
		}
	}
	else if (par->codec_tag != 0)
	{
		av_fourcc_make_string(fourcc, par->codec_tag);
		codec = txt_str_trim(iw3_cs(fourcc));
	}

	const char* kind = is_attached_picture(stream) ? "cover art" : av_get_media_type_string(par->codec_type);
	const char* kind_name = kind != NULL ? kind : "stream";

	if (codec.len == 0)
	{
		return iw3_intern(iw3_cs(kind_name));
	}

	char buf[128];
	snprintf(buf, sizeof buf, "%s (%.*s)", kind_name, (int)codec.len, (const char*)codec.p);
	return iw3_intern(iw3_cs(buf));
}

typedef struct display_matrix
{
	int32_t v[9];
} display_matrix;

static display_matrix turned_display_matrix(const AVStream* stream, int32_t quarter_turns)
{
	display_matrix m = {{0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000}};
	const AVPacketSideData* side = av_packet_side_data_get(stream->codecpar->coded_side_data,
	                                                       stream->codecpar->nb_coded_side_data,
	                                                       AV_PKT_DATA_DISPLAYMATRIX);
	if (side != NULL && side->size >= sizeof(m.v))
	{
		memcpy(m.v, side->data, sizeof(m.v));
	}

	int64_t a = m.v[0];
	int64_t b = m.v[1];
	int64_t c = m.v[3];
	int64_t d = m.v[4];

	const int32_t turns = (quarter_turns % 4 + 4) % 4;
	for (int32_t i = 0; i < turns; ++i)
	{
		const int64_t na = -b;
		const int64_t nb = a;
		const int64_t nc = -d;
		const int64_t nd = c;
		a = na;
		b = nb;
		c = nc;
		d = nd;
	}

	const double w = (double)stream->codecpar->width;
	const double h = (double)stream->codecpar->height;
	const double fa = (double)a / 65536.0;
	const double fb = (double)b / 65536.0;
	const double fc = (double)c / 65536.0;
	const double fd = (double)d / 65536.0;

	const double xs[3] = {w, 0.0, w};
	const double ys[3] = {0.0, h, h};
	double min_x = 0.0;
	double min_y = 0.0;

	for (size_t i = 0; i < 3; ++i)
	{
		const double tx = xs[i] * fa + ys[i] * fc;
		const double ty = xs[i] * fb + ys[i] * fd;
		if (tx < min_x)
		{
			min_x = tx;
		}
		if (ty < min_y)
		{
			min_y = ty;
		}
	}

	m.v[0] = (int32_t)a;
	m.v[1] = (int32_t)b;
	m.v[3] = (int32_t)c;
	m.v[4] = (int32_t)d;
	m.v[6] = (int32_t)llround(-min_x * 65536.0);
	m.v[7] = (int32_t)llround(-min_y * 65536.0);
	return m;
}

static bool set_display_matrix(AVStream* stream, display_matrix m)
{
	AVCodecParameters* par = stream->codecpar;
	av_packet_side_data_remove(par->coded_side_data, &par->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);

	static const display_matrix identity = {{0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000}};
	if (memcmp(&m, &identity, sizeof m) == 0)
	{
		return true;
	}

	AVPacketSideData* side = av_packet_side_data_new(&par->coded_side_data, &par->nb_coded_side_data,
	                                                 AV_PKT_DATA_DISPLAYMATRIX, sizeof(m.v), 0);
	if (side == NULL)
	{
		return false;
	}
	memcpy(side->data, m.v, sizeof(m.v));
	return true;
}

static void advance_timecode(AVDictionary** metadata, AVRational rate, double seconds)
{
	const AVDictionaryEntry* entry = av_dict_get(*metadata, "timecode", NULL, 0);
	if (entry == NULL || rate.num <= 0 || rate.den <= 0 || seconds <= 0.0)
	{
		return;
	}

	AVTimecode tc;
	memset(&tc, 0, sizeof tc);
	if (av_timecode_init_from_string(&tc, rate, entry->value, NULL) < 0)
	{
		return;
	}

	char text[AV_TIMECODE_STR_SIZE];
	memset(text, 0, sizeof text);
	const int frames = (int)llround(seconds * av_q2d(rate));
	av_dict_set(metadata, "timecode", av_timecode_make_string(&tc, text, frames), 0);
}

enum
{
	IW3_FLAC_STREAMINFO_SIZE = 34
};

static bool make_flac_streaminfo(const AVCodecParameters* par, int64_t total_samples,
                                 uint8_t out[IW3_FLAC_STREAMINFO_SIZE])
{
	if (par->extradata_size < IW3_FLAC_STREAMINFO_SIZE)
	{
		return false;
	}

	memcpy(out, par->extradata, IW3_FLAC_STREAMINFO_SIZE);
	uint64_t packed = 0;
	for (size_t i = 10; i < 18; ++i)
	{
		packed = (packed << 8) | out[i];
	}
	const uint64_t clamped = total_samples > 0 ? (uint64_t)total_samples : 0;
	packed = (packed & ~UINT64_C(0xFFFFFFFFF)) | (clamped & UINT64_C(0xFFFFFFFFF));
	for (size_t i = 18; i > 10; --i)
	{
		out[i - 1] = (uint8_t)(packed & 0xFFu);
		packed >>= 8;
	}
	memset(out + 18, 0, IW3_FLAC_STREAMINFO_SIZE - 18);
	return true;
}

static void ffmpeg_error_text(int32_t code, char* buf, size_t cap)
{
	if (cap > 0)
	{
		buf[0] = '\0';
		av_strerror(code, buf, cap);
	}
}

typedef struct remux_source
{
	const iw3_cancel* cancel;
	uint32_t cancel_gen;
	sys_file file;
	uint64_t pos;
	AVIOContext* pb;
	AVFormatContext* fc;
	bool failed;
} remux_source;

static bool remux_source_should_stop(const remux_source* self)
{
	return iw3_async_exiting() || (self->cancel != NULL && iw3_cancelled(self->cancel, self->cancel_gen));
}

static int remux_source_read(void* opaque, uint8_t* buf, int buf_size)
{
	remux_source* self = (remux_source*)opaque;
	if (remux_source_should_stop(self))
	{
		return AVERROR_EXIT;
	}

	const bool fails = g_test_remux_read_fails != NULL &&
	                   g_test_remux_read_fails(g_test_remux_read_fails_ctx, self->pos);
	size_t got = 0;
	if (!fails && buf_size > 0 &&
	    sys_file_read_at(&self->file, self->pos, dd_slice_u8_make(buf, (size_t)buf_size), &got, NULL) == DD_OK &&
	    got > 0)
	{
		self->pos += got;
		return (int)got;
	}

	uint64_t fsize = 0;
	if (sys_file_size(&self->file, &fsize, NULL) == DD_OK && self->pos >= fsize)
	{
		return AVERROR_EOF;
	}

	self->failed = true;
	return AVERROR(EIO);
}

static int64_t remux_source_seek(void* opaque, int64_t offset, int whence)
{
	remux_source* self = (remux_source*)opaque;
	const int w = whence & ~AVSEEK_FORCE;
	uint64_t fsize = 0;

	switch (w)
	{
	case AVSEEK_SIZE:
		if (sys_file_size(&self->file, &fsize, NULL) != DD_OK)
		{
			return -1;
		}
		return (int64_t)fsize;
	case SEEK_SET:
		if (offset < 0)
		{
			return -1;
		}
		self->pos = (uint64_t)offset;
		return offset;
	case SEEK_CUR:
	{
		const int64_t target = (int64_t)self->pos + offset;
		if (target < 0)
		{
			return -1;
		}
		self->pos = (uint64_t)target;
		return target;
	}
	case SEEK_END:
	{
		if (sys_file_size(&self->file, &fsize, NULL) != DD_OK)
		{
			return -1;
		}
		const int64_t target = (int64_t)fsize + offset;
		if (target < 0)
		{
			return -1;
		}
		self->pos = (uint64_t)target;
		return target;
	}
	default: return -1;
	}
}

static int remux_source_interrupt(void* opaque)
{
	return remux_source_should_stop((const remux_source*)opaque) ? 1 : 0;
}

static void remux_source_close(remux_source* self)
{
	if (self->fc != NULL)
	{
		avformat_close_input(&self->fc);
	}
	if (self->pb != NULL)
	{
		av_freep(&self->pb->buffer);
		avio_context_free(&self->pb);
	}
	sys_file_close(&self->file);
}

static bool remux_source_open(remux_source* self, dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen)
{
	memset(self, 0, sizeof *self);
	self->cancel = cancel;
	self->cancel_gen = cancel_gen;

	const sys_open_mode mode = {
		.access = SYS_ACCESS_READ,
		.disposition = SYS_OPEN_EXISTING,
		.share = SYS_SHARE_ALL,
		.sequential = false,
	};
	if (sys_file_open(path, mode, &self->file, NULL) != DD_OK)
	{
		return false;
	}

	enum
	{
		REMUX_IN_BUFFER_SIZE = 256 * 1024
	};
	uint8_t* buffer = (uint8_t*)av_malloc(REMUX_IN_BUFFER_SIZE);
	if (buffer == NULL)
	{
		remux_source_close(self);
		return false;
	}

	self->pb = avio_alloc_context(buffer, REMUX_IN_BUFFER_SIZE, 0, self, remux_source_read, NULL, remux_source_seek);
	if (self->pb == NULL)
	{
		av_free(buffer);
		remux_source_close(self);
		return false;
	}

	AVFormatContext* fc = avformat_alloc_context();
	if (fc == NULL)
	{
		remux_source_close(self);
		return false;
	}

	fc->pb = self->pb;
	fc->interrupt_callback.callback = remux_source_interrupt;
	fc->interrupt_callback.opaque = self;
	fc->protocol_whitelist = av_strdup("none");
	if (fc->protocol_whitelist == NULL)
	{
		avformat_free_context(fc);
		remux_source_close(self);
		return false;
	}

	char path_cstr[IW3_PATH_CAP];
	(void)iw3_text_copy(dd_slice_u8_make((uint8_t*)path_cstr, sizeof path_cstr), path);

	if (avformat_open_input(&fc, path_cstr, NULL, NULL) != 0)
	{
		remux_source_close(self);
		return false;
	}
	self->fc = fc;

	if (avformat_find_stream_info(self->fc, NULL) < 0)
	{
		remux_source_close(self);
		return false;
	}
	return true;
}

static void remux_source_clear_error(remux_source* self)
{
	if (self->pb == NULL)
	{
		return;
	}
	self->pb->error = 0;
	self->pb->eof_reached = 0;
}

typedef struct remux_destination
{
	sys_file file;
	bool created;
	uint64_t pos;
	uint64_t read_pos;
	AVIOContext* pb;
	AVFormatContext* oc;
	bool failed;
} remux_destination;

static int remux_dest_write(void* opaque, const uint8_t* buf, int buf_size)
{
	remux_destination* self = (remux_destination*)opaque;
	if (buf_size <= 0)
	{
		return 0;
	}

	size_t done = 0;
	if (sys_file_write_at(&self->file, self->pos, dd_view_u8_make(buf, (size_t)buf_size), &done, NULL) != DD_OK ||
	    done != (size_t)buf_size)
	{
		self->failed = true;
		return AVERROR(EIO);
	}

	self->pos += done;
	return buf_size;
}

static int64_t remux_dest_seek(void* opaque, int64_t offset, int whence)
{
	remux_destination* self = (remux_destination*)opaque;
	const int w = whence & ~AVSEEK_FORCE;
	uint64_t fsize = 0;

	switch (w)
	{
	case AVSEEK_SIZE:
		if (sys_file_size(&self->file, &fsize, NULL) != DD_OK)
		{
			return -1;
		}
		return (int64_t)fsize;
	case SEEK_SET:
		if (offset < 0)
		{
			return -1;
		}
		self->pos = (uint64_t)offset;
		return offset;
	case SEEK_CUR:
	{
		const int64_t target = (int64_t)self->pos + offset;
		if (target < 0)
		{
			return -1;
		}
		self->pos = (uint64_t)target;
		return target;
	}
	case SEEK_END:
	{
		if (sys_file_size(&self->file, &fsize, NULL) != DD_OK)
		{
			return -1;
		}
		const int64_t target = (int64_t)fsize + offset;
		if (target < 0)
		{
			return -1;
		}
		self->pos = (uint64_t)target;
		return target;
	}
	default: return -1;
	}
}

static int remux_dest_read(void* opaque, uint8_t* buf, int buf_size)
{
	remux_destination* self = (remux_destination*)opaque;
	if (buf_size <= 0)
	{
		return 0;
	}

	size_t got = 0;
	if (sys_file_read_at(&self->file, self->read_pos, dd_slice_u8_make(buf, (size_t)buf_size), &got, NULL) == DD_OK &&
	    got > 0)
	{
		self->read_pos += got;
		return (int)got;
	}

	uint64_t fsize = 0;
	if (sys_file_size(&self->file, &fsize, NULL) == DD_OK && self->read_pos >= fsize)
	{
		return AVERROR_EOF;
	}

	self->failed = true;
	return AVERROR(EIO);
}

static int64_t remux_dest_read_seek(void* opaque, int64_t offset, int whence)
{
	remux_destination* self = (remux_destination*)opaque;
	const int w = whence & ~AVSEEK_FORCE;
	uint64_t fsize = 0;

	switch (w)
	{
	case AVSEEK_SIZE:
		if (sys_file_size(&self->file, &fsize, NULL) != DD_OK)
		{
			return -1;
		}
		return (int64_t)fsize;
	case SEEK_SET:
		if (offset < 0)
		{
			return -1;
		}
		self->read_pos = (uint64_t)offset;
		return offset;
	case SEEK_CUR:
	{
		const int64_t target = (int64_t)self->read_pos + offset;
		if (target < 0)
		{
			return -1;
		}
		self->read_pos = (uint64_t)target;
		return target;
	}
	case SEEK_END:
	{
		if (sys_file_size(&self->file, &fsize, NULL) != DD_OK)
		{
			return -1;
		}
		const int64_t target = (int64_t)fsize + offset;
		if (target < 0)
		{
			return -1;
		}
		self->read_pos = (uint64_t)target;
		return target;
	}
	default: return -1;
	}
}

static int remux_dest_io_open(AVFormatContext* context, AVIOContext** opened, const char* url, int flags,
                              AVDictionary** options)
{
	(void)options;
	if (flags != AVIO_FLAG_READ || url == NULL || context->url == NULL || strcmp(url, context->url) != 0)
	{
		return AVERROR(EACCES);
	}
	remux_destination* self = (remux_destination*)context->opaque;
	self->read_pos = 0;
	enum
	{
		REMUX_READBACK_BUFFER_SIZE = 256 * 1024
	};
	uint8_t* buffer = (uint8_t*)av_malloc(REMUX_READBACK_BUFFER_SIZE);
	if (buffer == NULL)
	{
		return AVERROR(ENOMEM);
	}
	AVIOContext* pb = avio_alloc_context(buffer, REMUX_READBACK_BUFFER_SIZE, 0, self, remux_dest_read, NULL,
	                                     remux_dest_read_seek);
	if (pb == NULL)
	{
		av_free(buffer);
		return AVERROR(ENOMEM);
	}
	*opened = pb;
	return 0;
}

static int remux_dest_io_close2(AVFormatContext* context, AVIOContext* pb)
{
	(void)context;
	if (pb != NULL)
	{
		av_freep(&pb->buffer);
		avio_context_free(&pb);
	}
	return 0;
}

static void remux_destination_close(remux_destination* self)
{
	if (self->oc != NULL)
	{
		avformat_free_context(self->oc);
		self->oc = NULL;
	}
	if (self->pb != NULL)
	{
		av_freep(&self->pb->buffer);
		avio_context_free(&self->pb);
	}
	sys_file_close(&self->file);
}

static bool remux_destination_create(remux_destination* self, dd_string path, dd_string muxer)
{
	memset(self, 0, sizeof *self);

	char muxer_cstr[64];
	char url_cstr[IW3_PATH_CAP];
	(void)iw3_text_copy(dd_slice_u8_make((uint8_t*)muxer_cstr, sizeof muxer_cstr), muxer);
	(void)iw3_text_copy(dd_slice_u8_make((uint8_t*)url_cstr, sizeof url_cstr), path);

	if (avformat_alloc_output_context2(&self->oc, NULL, muxer_cstr, url_cstr) < 0 || self->oc == NULL)
	{
		return false;
	}

	const sys_open_mode mode = {
		.access = SYS_ACCESS_READ | SYS_ACCESS_WRITE,
		.disposition = SYS_CREATE_NEW,
		.share = SYS_SHARE_READ,
		.sequential = false,
	};
	if (sys_file_open(path, mode, &self->file, NULL) != DD_OK)
	{
		remux_destination_close(self);
		return false;
	}
	self->created = true;

	enum
	{
		REMUX_OUT_BUFFER_SIZE = 256 * 1024 * 4
	};
	uint8_t* buffer = (uint8_t*)av_malloc(REMUX_OUT_BUFFER_SIZE);
	if (buffer == NULL)
	{
		remux_destination_close(self);
		return false;
	}

	self->pb = avio_alloc_context(buffer, REMUX_OUT_BUFFER_SIZE, 1, self, NULL, remux_dest_write, remux_dest_seek);
	if (self->pb == NULL)
	{
		av_free(buffer);
		remux_destination_close(self);
		return false;
	}

	self->oc->pb = self->pb;
	self->oc->flags |= AVFMT_FLAG_CUSTOM_IO;
	self->oc->opaque = self;
	self->oc->io_open = remux_dest_io_open;
	self->oc->io_close2 = remux_dest_io_close2;
	return true;
}

static bool remux_destination_finish(remux_destination* self)
{
	avio_flush(self->pb);
	return self->pb->error == 0 && !self->failed && sys_file_flush(&self->file, NULL) == DD_OK;
}

static int64_t to_av_time(int64_t ts, AVRational base)
{
	return ts == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : av_rescale_q(ts, base, AV_TIME_BASE_Q);
}

static int64_t packet_time(const AVPacket* pkt, AVRational base)
{
	return to_av_time(pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts, base);
}

static int64_t presentation_origin(const AVFormatContext* fc)
{
	int64_t origin = INT64_MAX;

	for (uint32_t i = 0; i < fc->nb_streams; ++i)
	{
		const AVStream* st = fc->streams[i];
		const enum AVMediaType type = st->codecpar->codec_type;

		if ((type == AVMEDIA_TYPE_VIDEO && !is_attached_picture(st)) || type == AVMEDIA_TYPE_AUDIO)
		{
			if (st->start_time != AV_NOPTS_VALUE)
			{
				const int64_t t = to_av_time(st->start_time, st->time_base);
				if (t < origin)
				{
					origin = t;
				}
			}
		}
	}

	if (origin == INT64_MAX)
	{
		origin = fc->start_time != AV_NOPTS_VALUE ? fc->start_time : 0;
	}

	return origin > 0 ? origin : 0;
}

static bool is_other_picture(const AVFormatContext* ic, const iw3_array* mapping, int32_t index, int32_t key_stream)
{
	if (index < 0 || (size_t)index >= mapping->count)
	{
		return false;
	}
	const int32_t mapped = *(const int32_t*)iw3_array_at(mapping, (size_t)index);
	const AVStream* st = ic->streams[index];
	return index != key_stream && mapped >= 0 && st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
	       !is_attached_picture(st);
}

static void free_packet_array(iw3_array* packets)
{
	for (size_t i = 0; i < packets->count; ++i)
	{
		AVPacket** slot = (AVPacket**)iw3_array_at(packets, i);
		av_packet_free(slot);
	}
	iw3_array_clear(packets);
}

typedef enum picture_hold
{
	PICTURE_HOLD_UNREAD = 0,
	PICTURE_HOLD_KEYED,
	PICTURE_HOLD_LATE,
	PICTURE_HOLD_UNKEYED
} picture_hold;

static bool read_from_key_frame(AVFormatContext* ic, int32_t key_stream, int64_t start, const iw3_array* mapping,
                                const remux_source* source, iw3_array* packets, int64_t* key_time)
{
	static const int64_t back_table[5] = {0, 2, 10, 60, INT64_MIN};
	const int64_t read_past = AV_TIME_BASE;
	const AVStream* key = ic->streams[key_stream];

	iw3_array held;
	iw3_array_init(&held, sizeof(uint8_t));
	if (iw3_array_reserve(&held, ic->nb_streams) != DD_OK)
	{
		iw3_array_free(&held);
		return false;
	}
	held.count = ic->nb_streams;

	bool result = false;

	for (size_t bi = 0; bi < 5; ++bi)
	{
		const int64_t back_seconds = back_table[bi];
		free_packet_array(packets);
		memset(held.p, PICTURE_HOLD_UNREAD, held.count);

		const int64_t first = ic->start_time != AV_NOPTS_VALUE ? ic->start_time : 0;
		const int64_t target = back_seconds == INT64_MIN ? first : start - back_seconds * AV_TIME_BASE;
		const int sought = avformat_seek_file(ic, -1, INT64_MIN, target, target, 0);

		if (sought < 0)
		{
			if (back_seconds == INT64_MIN)
			{
				break;
			}
			continue;
		}

		bool found = false;
		bool overshot = false;

		for (;;)
		{
			if (remux_source_should_stop(source))
			{
				iw3_array_free(&held);
				return false;
			}

			AVPacket* pkt = av_packet_alloc();
			if (pkt == NULL || av_read_frame(ic, pkt) < 0)
			{
				av_packet_free(&pkt);
				break;
			}

			const int32_t index = pkt->stream_index;
			if (index < 0 || (size_t)index >= mapping->count ||
			    *(const int32_t*)iw3_array_at(mapping, (size_t)index) < 0 || is_attached_picture(ic->streams[index]))
			{
				av_packet_free(&pkt);
				continue;
			}

			if (index == key_stream)
			{
				const int64_t t = packet_time(pkt, key->time_base);

				if (!found && t != AV_NOPTS_VALUE && t > start)
				{
					overshot = true;
					av_packet_free(&pkt);
					break;
				}

				if ((pkt->flags & AV_PKT_FLAG_KEY) != 0 && t != AV_NOPTS_VALUE && t <= start)
				{
					found = true;
					*key_time = t;

					size_t write_idx = 0;
					for (size_t pi = 0; pi < packets->count; ++pi)
					{
						AVPacket* p = *(AVPacket**)iw3_array_at(packets, pi);
						bool drop = false;
						if (p->stream_index == key_stream)
						{
							drop = true;
						}
						else if (!is_other_picture(ic, mapping, p->stream_index, key_stream))
						{
							const AVStream* ps = ic->streams[p->stream_index];
							const int64_t pt = packet_time(p, ps->time_base);
							const int64_t duration = to_av_time(p->duration, ps->time_base);
							drop = pt != AV_NOPTS_VALUE && duration > 0 && pt + duration <= t;
						}

						if (drop)
						{
							av_packet_free(&p);
						}
						else
						{
							*(AVPacket**)iw3_array_at(packets, write_idx++) = p;
						}
					}
					packets->count = write_idx;
				}
				else if (!found)
				{
					av_packet_free(&pkt);
					continue;
				}

				const int64_t decoded_at = to_av_time(pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts, key->time_base);
				AVPacket** slot = (AVPacket**)iw3_array_push(packets);
				if (slot == NULL)
				{
					av_packet_free(&pkt);
					iw3_array_free(&held);
					return false;
				}
				*slot = pkt;
				if (decoded_at != AV_NOPTS_VALUE && decoded_at > start + read_past)
				{
					break;
				}
				continue;
			}

			if (is_other_picture(ic, mapping, index, key_stream))
			{
				uint8_t* hold = (uint8_t*)iw3_array_at(&held, (size_t)index);
				const int64_t t = packet_time(pkt, ic->streams[index]->time_base);

				if ((pkt->flags & AV_PKT_FLAG_KEY) != 0)
				{
					if (t == AV_NOPTS_VALUE || t <= start)
					{
						size_t write_idx = 0;
						for (size_t pi = 0; pi < packets->count; ++pi)
						{
							AVPacket* p = *(AVPacket**)iw3_array_at(packets, pi);
							if (p->stream_index == index)
							{
								av_packet_free(&p);
							}
							else
							{
								*(AVPacket**)iw3_array_at(packets, write_idx++) = p;
							}
						}
						packets->count = write_idx;
						*hold = PICTURE_HOLD_KEYED;
					}
					else if (*hold == PICTURE_HOLD_UNREAD)
					{
						*hold = PICTURE_HOLD_KEYED;
					}
					else if (*hold == PICTURE_HOLD_UNKEYED)
					{
						*hold = PICTURE_HOLD_LATE;
					}
				}
				else if (*hold == PICTURE_HOLD_UNREAD || *hold == PICTURE_HOLD_UNKEYED)
				{
					*hold = PICTURE_HOLD_UNKEYED;
					av_packet_free(&pkt);
					continue;
				}
			}

			AVPacket** slot = (AVPacket**)iw3_array_push(packets);
			if (slot == NULL)
			{
				av_packet_free(&pkt);
				iw3_array_free(&held);
				return false;
			}
			*slot = pkt;
		}

		bool pictures_held = true;
		for (size_t hi = 0; hi < held.count; ++hi)
		{
			const uint8_t h = *(const uint8_t*)iw3_array_at(&held, hi);
			if (h == PICTURE_HOLD_LATE || h == PICTURE_HOLD_UNKEYED)
			{
				pictures_held = false;
				break;
			}
		}

		if (found && !overshot && (pictures_held || back_seconds == INT64_MIN))
		{
			result = true;
			break;
		}
		if (back_seconds == INT64_MIN)
		{
			break;
		}
	}

	iw3_array_free(&held);
	return result;
}

static int64_t nearest_frame_time(const AVFormatContext* ic, int32_t key_stream, const iw3_array* packets,
                                  int64_t start)
{
	const AVStream* key = ic->streams[key_stream];
	if (key->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
	{
		return start;
	}

	int64_t nearest = start;
	int64_t best = INT64_MAX;

	for (size_t i = 0; i < packets->count; ++i)
	{
		const AVPacket* p = *(const AVPacket* const*)iw3_array_at(packets, i);
		if (p->stream_index != key_stream)
		{
			continue;
		}
		const int64_t t = to_av_time(p->pts, key->time_base);
		if (t == AV_NOPTS_VALUE)
		{
			continue;
		}

		const int64_t distance = t > start ? t - start : start - t;
		if (distance < best)
		{
			best = distance;
			nearest = t;
		}
	}

	return nearest;
}

void iw3_av_edit_plan_init(iw3_av_edit_plan* plan)
{
	if (plan == NULL)
	{
		return;
	}
	memset(plan, 0, sizeof *plan);
	iw3_array_init(&plan->dropped, sizeof(dd_string));
}

void iw3_av_edit_plan_free(iw3_av_edit_plan* plan)
{
	if (plan == NULL)
	{
		return;
	}
	iw3_array_free(&plan->dropped);
	memset(plan, 0, sizeof *plan);
}

dd_string iw3_av_edit_muxer(dd_string extension)
{
	const dd_string ext = strip_leading_dot(extension);
	for (size_t i = 0; i < sizeof g_edit_muxers / sizeof g_edit_muxers[0]; ++i)
	{
		if (txt_icmp(ext, g_edit_muxers[i].extension) == 0)
		{
			return g_edit_muxers[i].muxer;
		}
	}
	return iw3_string_empty();
}

void iw3_av_edit_format_init(iw3_av_edit_format* fmt)
{
	if (fmt == NULL)
	{
		return;
	}
	memset(fmt, 0, sizeof *fmt);
	iw3_array_init(&fmt->extensions, sizeof(dd_string));
}

void iw3_av_edit_format_free(iw3_av_edit_format* fmt)
{
	if (fmt == NULL)
	{
		return;
	}
	iw3_array_free(&fmt->extensions);
	memset(fmt, 0, sizeof *fmt);
}

void iw3_av_edit_format_of(dd_string extension, iw3_av_edit_format* out)
{
	if (out == NULL)
	{
		return;
	}
	iw3_array_clear(&out->extensions);
	out->name = iw3_string_empty();

	const dd_string ext = strip_leading_dot(extension);
	const dd_string muxer = iw3_av_edit_muxer(ext);
	if (muxer.len == 0)
	{
		return;
	}

	out->name = edit_format_name(muxer);

	for (size_t i = 0; i < sizeof g_edit_muxers / sizeof g_edit_muxers[0]; ++i)
	{
		if (!dd_string_eq(g_edit_muxers[i].muxer, muxer))
		{
			continue;
		}

		dd_string* slot = NULL;
		if (txt_icmp(ext, g_edit_muxers[i].extension) == 0)
		{
			slot = (dd_string*)iw3_array_insert(&out->extensions, 0);
		}
		else
		{
			slot = (dd_string*)iw3_array_push(&out->extensions);
		}
		if (slot != NULL)
		{
			*slot = g_edit_muxers[i].extension;
		}
	}
}

void iw3_av_plan_edits(dd_string path, dd_string extension, iw3_av_edit_plan* out)
{
	if (out == NULL)
	{
		return;
	}
	iw3_av_edit_plan_free(out);
	iw3_av_edit_plan_init(out);

	if (extension.len == 0)
	{
		const dd_string path_ext = sys_path_extension(path);
		extension = iw3_av_edit_muxer(path_ext).len == 0 ? iw3_cs("mp4") : path_ext;
	}

	const dd_string muxer = iw3_av_edit_muxer(extension);
	if (muxer.len == 0)
	{
		return;
	}

	char muxer_cstr[64];
	(void)iw3_text_copy(dd_slice_u8_make((uint8_t*)muxer_cstr, sizeof muxer_cstr), muxer);
	const AVOutputFormat* format = av_guess_format(muxer_cstr, NULL, NULL);
	if (format == NULL)
	{
		return;
	}

	remux_source source;
	if (!remux_source_open(&source, path, NULL, 0))
	{
		return;
	}

	out->readable = true;
	const AVFormatContext* fc = source.fc;

	for (uint32_t i = 0; i < fc->nb_streams; ++i)
	{
		const AVStream* st = fc->streams[i];

		if (!muxer_keeps(format, muxer, st, fc->metadata))
		{
			dd_string* slot = (dd_string*)iw3_array_push(&out->dropped);
			if (slot != NULL)
			{
				*slot = describe_dropped_stream(st);
			}
			continue;
		}

		if (is_attached_picture(st))
		{
			continue;
		}
		if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
		{
			out->has_video = true;
		}
		if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
		{
			out->has_audio = true;
		}
	}

	out->duration = fc->duration != AV_NOPTS_VALUE ? (double)fc->duration / (double)AV_TIME_BASE : 0.0;
	out->can_edit = out->has_video || out->has_audio;
	out->can_rotate = out->has_video && turns_in_muxer(muxer);
	out->exact_start = is_iso_media_muxer(muxer);
	out->can_index_first = is_iso_media_muxer(muxer);

	remux_source_close(&source);
}

typedef struct remux_ctx
{
	remux_source in;
	remux_destination out;
	AVDictionary* options;
	iw3_array mapping;      /* int32_t */
	iw3_array pending;      /* AVPacket* */
	iw3_array flac_samples; /* int64_t */
	iw3_array last_dts;     /* int64_t */
	iw3_array finished;     /* uint8_t */
	iw3_array awaits_key;   /* uint8_t */
	iw3_array goes_on;      /* uint8_t */
	dd_string muxer;
	const iw3_av_edits* edits;
	int64_t origin;
	int64_t start;
	int64_t end;
	int64_t cut;
	bool has_end;
	bool strict_dts;
	int32_t streams_left;
	int32_t key_stream;
	bool has_timing_restart;
	double timing_restarts_at;
	int64_t copied_to;
	int32_t packets_written;
	int32_t refused_in_a_row;
	iw3_av_remux_result result;
} remux_ctx;

static void remux_fail(remux_ctx* ctx, const char* msg)
{
	ctx->result.status = IW3_AV_REMUX_FAILED;
	(void)iw3_text_copy(dd_slice_u8_make((uint8_t*)ctx->result.error, sizeof ctx->result.error), iw3_cs(msg));
	iw3_log(iw3_cs("av_remux"), iw3_cs(ctx->result.error));
}

static bool remux_is_timeline_stream(const AVFormatContext* ic, uint32_t i)
{
	const enum AVMediaType type = ic->streams[i]->codecpar->codec_type;
	return !is_attached_picture(ic->streams[i]) && (type == AVMEDIA_TYPE_VIDEO || type == AVMEDIA_TYPE_AUDIO);
}

static const char* remux_media_kind(const AVStream* st)
{
	const char* name = av_get_media_type_string(st->codecpar->codec_type);
	return name != NULL ? name : "data";
}

static void remux_format_refusal(const remux_ctx* ctx, const char* kind, int64_t pts, int64_t dts, int32_t r, char* buf,
                                 size_t cap)
{
	if (ctx->has_timing_restart)
	{
		snprintf(buf, cap, "the file's timing starts again at %.1f seconds, which a copy cannot keep",
		         ctx->timing_restarts_at);
		return;
	}

	char err[AV_ERROR_MAX_STRING_SIZE];
	ffmpeg_error_text(r, err, sizeof err);
	snprintf(buf, cap, "a %s packet (pts %" PRId64 ", dts %" PRId64 ") could not be written: %s", kind, pts, dts, err);
}

static int32_t remux_write_packet(remux_ctx* ctx, AVPacket* pkt)
{
	const AVFormatContext* ic = ctx->in.fc;
	AVFormatContext* oc = ctx->out.oc;
	const int32_t index = pkt->stream_index;
	const AVStream* st = ic->streams[index];
	const int32_t out_idx = *(const int32_t*)iw3_array_at(&ctx->mapping, (size_t)index);
	AVStream* os = oc->streams[out_idx];

	const int64_t at = is_attached_picture(st) ? AV_NOPTS_VALUE : packet_time(pkt, st->time_base);
	const int64_t dur_av = to_av_time(pkt->duration, st->time_base);
	const int64_t until = at == AV_NOPTS_VALUE ? at : at + (dur_av > 0 ? dur_av : 0);

	if (ctx->cut != 0 && !is_attached_picture(st))
	{
		const int64_t offset = av_rescale_q(ctx->cut, AV_TIME_BASE_Q, st->time_base);
		if (pkt->pts != AV_NOPTS_VALUE)
		{
			pkt->pts -= offset;
		}
		if (pkt->dts != AV_NOPTS_VALUE)
		{
			pkt->dts -= offset;
		}
	}

	if (st->codecpar->codec_id == AV_CODEC_ID_FLAC && dd_string_eq(ctx->muxer, iw3_cs("flac")) && pkt->duration > 0)
	{
		int64_t* samples = (int64_t*)iw3_array_at(&ctx->flac_samples, (size_t)index);
		const AVRational sr_tb = {1, st->codecpar->sample_rate > 1 ? st->codecpar->sample_rate : 1};
		*samples += av_rescale_q(pkt->duration, st->time_base, sr_tb);

		uint8_t info[IW3_FLAC_STREAMINFO_SIZE];
		if (make_flac_streaminfo(st->codecpar, *samples, info))
		{
			uint8_t* side = av_packet_new_side_data(pkt, AV_PKT_DATA_NEW_EXTRADATA, sizeof info);
			if (side != NULL)
			{
				memcpy(side, info, sizeof info);
			}
		}
	}

	av_packet_rescale_ts(pkt, st->time_base, os->time_base);
	pkt->stream_index = os->index;
	pkt->pos = -1;

	int64_t* previous = (int64_t*)iw3_array_at(&ctx->last_dts, (size_t)os->index);

	if (ctx->edits->repair && pkt->dts != AV_NOPTS_VALUE && pkt->pts != AV_NOPTS_VALUE && pkt->dts > pkt->pts)
	{
		const int64_t next = *previous != AV_NOPTS_VALUE ? *previous + 1 : pkt->pts;
		int64_t lo = pkt->pts < pkt->dts ? pkt->pts : pkt->dts;
		if (next < lo)
		{
			lo = next;
		}
		int64_t hi = pkt->pts > pkt->dts ? pkt->pts : pkt->dts;
		if (next > hi)
		{
			hi = next;
		}
		const int64_t mid = pkt->pts + pkt->dts + next - lo - hi;
		pkt->pts = mid;
		pkt->dts = mid;
	}

	if (pkt->dts != AV_NOPTS_VALUE && *previous != AV_NOPTS_VALUE)
	{
		const int64_t least = *previous + (ctx->strict_dts ? 1 : 0);

		if (pkt->dts < least)
		{
			if (least - pkt->dts > av_rescale_q(AV_TIME_BASE, AV_TIME_BASE_Q, os->time_base))
			{
				if (!ctx->has_timing_restart)
				{
					ctx->has_timing_restart = true;
					if (ctx->copied_to == AV_NOPTS_VALUE)
					{
						ctx->timing_restarts_at = 0.0;
					}
					else
					{
						const double sec = (double)(ctx->copied_to - ctx->origin) / (double)AV_TIME_BASE;
						ctx->timing_restarts_at = sec > 0.0 ? sec : 0.0;
					}
				}
				return AVERROR(ERANGE);
			}

			if (pkt->pts != AV_NOPTS_VALUE && pkt->pts >= pkt->dts && least > pkt->pts)
			{
				pkt->pts = least;
			}
			pkt->dts = least;
		}
	}

	if (pkt->dts != AV_NOPTS_VALUE)
	{
		*previous = pkt->dts;
	}

	const int32_t written = av_interleaved_write_frame(oc, pkt);
	if (written >= 0)
	{
		if (!is_attached_picture(st))
		{
			ctx->packets_written += 1;
		}
		ctx->refused_in_a_row = 0;
		if (until != AV_NOPTS_VALUE && (ctx->copied_to == AV_NOPTS_VALUE || until > ctx->copied_to))
		{
			ctx->copied_to = until;
		}
	}
	return written;
}

static bool remux_leaves_out_refused(remux_ctx* ctx)
{
	enum
	{
		MOST_REFUSED_IN_A_ROW = 256
	};
	if (!ctx->edits->repair || ctx->out.failed || ++ctx->refused_in_a_row > MOST_REFUSED_IN_A_ROW)
	{
		return false;
	}
	ctx->result.repairs.skipped += 1;
	return true;
}

static bool remux_past_end(remux_ctx* ctx, AVPacket* pkt)
{
	const int32_t index = pkt->stream_index;
	uint8_t* fin = (uint8_t*)iw3_array_at(&ctx->finished, (size_t)index);
	if (*fin != 0)
	{
		return true;
	}
	if (!ctx->has_end)
	{
		return false;
	}

	const AVStream* st = ctx->in.fc->streams[index];
	const enum AVMediaType type = st->codecpar->codec_type;
	const int64_t decoded_at = to_av_time(pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts, st->time_base);
	const int64_t shown_at = packet_time(pkt, st->time_base);
	const int64_t at = type == AVMEDIA_TYPE_VIDEO ? decoded_at : shown_at;

	if (at != AV_NOPTS_VALUE && at >= ctx->end)
	{
		*fin = 1;
		if (remux_is_timeline_stream(ctx->in.fc, (uint32_t)index))
		{
			ctx->streams_left -= 1;
		}
		return true;
	}

	if (type == AVMEDIA_TYPE_SUBTITLE && shown_at != AV_NOPTS_VALUE && pkt->duration > 0)
	{
		const int64_t until = shown_at + to_av_time(pkt->duration, st->time_base);
		if (until > ctx->end)
		{
			pkt->duration = av_rescale_q(ctx->end - shown_at, AV_TIME_BASE_Q, st->time_base);
		}
	}

	return false;
}

static bool remux_before_its_key(remux_ctx* ctx, const AVPacket* pkt)
{
	const int32_t index = pkt->stream_index;
	uint8_t* awaits = (uint8_t*)iw3_array_at(&ctx->awaits_key, (size_t)index);
	if (*awaits == 0)
	{
		return false;
	}

	const int64_t t = packet_time(pkt, ctx->in.fc->streams[index]->time_base);
	if ((pkt->flags & AV_PKT_FLAG_KEY) == 0 || t == AV_NOPTS_VALUE || t < ctx->cut)
	{
		return true;
	}

	*awaits = 0;
	return false;
}

static bool remux_resize_stream_arrays(remux_ctx* ctx, uint32_t nb_streams)
{
	const size_t prev = ctx->mapping.count;
	if (iw3_array_reserve(&ctx->mapping, nb_streams) != DD_OK ||
	    iw3_array_reserve(&ctx->flac_samples, nb_streams) != DD_OK ||
	    iw3_array_reserve(&ctx->finished, nb_streams) != DD_OK ||
	    iw3_array_reserve(&ctx->awaits_key, nb_streams) != DD_OK ||
	    iw3_array_reserve(&ctx->goes_on, nb_streams) != DD_OK)
	{
		return false;
	}
	ctx->mapping.count = nb_streams;
	ctx->flac_samples.count = nb_streams;
	ctx->finished.count = nb_streams;
	ctx->awaits_key.count = nb_streams;
	ctx->goes_on.count = nb_streams;
	for (size_t i = prev; i < nb_streams; ++i)
	{
		*(int32_t*)iw3_array_at(&ctx->mapping, i) = -1;
		*(int64_t*)iw3_array_at(&ctx->flac_samples, i) = 0;
		*(uint8_t*)iw3_array_at(&ctx->finished, i) = 0;
		*(uint8_t*)iw3_array_at(&ctx->awaits_key, i) = 0;
		*(uint8_t*)iw3_array_at(&ctx->goes_on, i) = 0;
	}
	return true;
}

static void remux_run(remux_ctx* ctx, dd_string source, dd_string destination, const iw3_cancel* cancel,
                      uint32_t cancel_gen)
{
	ctx->muxer = iw3_av_edit_muxer(sys_path_extension(destination));
	if (ctx->muxer.len == 0)
	{
		remux_fail(ctx, "Edit does not write this format");
		return;
	}

	const bool converts = !dd_string_eq(ctx->muxer, iw3_av_edit_muxer(sys_path_extension(source)));

	if (!remux_source_open(&ctx->in, source, cancel, cancel_gen))
	{
		if (!remux_source_should_stop(&ctx->in))
		{
			remux_fail(ctx, "the file could not be read");
		}
		else
		{
			ctx->result.status = IW3_AV_REMUX_CANCELLED;
		}
		return;
	}

	if (!remux_destination_create(&ctx->out, destination, ctx->muxer))
	{
		remux_fail(ctx, "the copy could not be created");
		return;
	}

	AVFormatContext* ic = ctx->in.fc;
	AVFormatContext* oc = ctx->out.oc;

	if (!remux_resize_stream_arrays(ctx, ic->nb_streams))
	{
		remux_fail(ctx, "out of memory");
		return;
	}

	ctx->key_stream = -1;
	int32_t first_audio = -1;

	for (uint32_t i = 0; i < ic->nb_streams; ++i)
	{
		const AVStream* st = ic->streams[i];
		const enum AVMediaType type = st->codecpar->codec_type;

		if (ctx->edits->remove_audio && type == AVMEDIA_TYPE_AUDIO)
		{
			continue;
		}
		if (!muxer_keeps(oc->oformat, ctx->muxer, st, ic->metadata))
		{
			continue;
		}

		AVStream* os = avformat_new_stream(oc, NULL);
		if (os == NULL || avcodec_parameters_copy(os->codecpar, st->codecpar) < 0)
		{
			remux_fail(ctx, "a stream could not be copied");
			return;
		}

		os->codecpar->codec_tag = keeps_codec_tag(oc->oformat, st->codecpar) ? st->codecpar->codec_tag : 0;
		av_dict_copy(&os->metadata, st->metadata, 0);
		os->disposition = st->disposition;
		os->time_base = st->time_base;
		os->avg_frame_rate = st->avg_frame_rate;
		os->r_frame_rate = st->r_frame_rate;

		const AVRational aspect = st->sample_aspect_ratio.num != 0 ? st->sample_aspect_ratio
		                                                           : st->codecpar->sample_aspect_ratio;
		os->sample_aspect_ratio = aspect;
		if (type == AVMEDIA_TYPE_VIDEO)
		{
			os->codecpar->sample_aspect_ratio = aspect;
		}
		*(int32_t*)iw3_array_at(&ctx->mapping, i) = os->index;

		if (is_attached_picture(st) && dd_string_eq(ctx->muxer, iw3_cs("matroska")) && !as_matroska_attachment(os, st))
		{
			remux_fail(ctx, "the cover art could not be copied");
			return;
		}

		if (is_attached_picture(st))
		{
			continue;
		}

		if (type == AVMEDIA_TYPE_VIDEO)
		{
			if (ctx->key_stream < 0)
			{
				ctx->key_stream = (int32_t)i;
			}
			if (iw3_av_edits_is_turned(ctx->edits) && turns_in_muxer(ctx->muxer) &&
			    !set_display_matrix(os, turned_display_matrix(st, ctx->edits->quarter_turns)))
			{
				remux_fail(ctx, "the turn could not be set");
				return;
			}
		}
		else if (type == AVMEDIA_TYPE_AUDIO && first_audio < 0)
		{
			first_audio = (int32_t)i;
		}
	}

	if (ctx->key_stream < 0)
	{
		ctx->key_stream = first_audio;
	}
	if (ctx->key_stream < 0)
	{
		remux_fail(ctx, "the file has no picture or sound the copy can keep");
		return;
	}

	av_dict_copy(&oc->metadata, ic->metadata, 0);

	if (is_iso_media_muxer(ctx->muxer))
	{
		static const char* const iso_keys[3] = {"major_brand", "minor_version", "compatible_brands"};
		for (size_t ki = 0; ki < 3; ++ki)
		{
			av_dict_set(&oc->metadata, iso_keys[ki], NULL, 0);
		}

		const bool qt = writes_quicktime_keys(ctx->muxer, ic->metadata);
		const bool faststart = ctx->edits != NULL && ctx->edits->index_first;
		if (qt && faststart)
		{
			av_dict_set(&ctx->options, "movflags", "+use_metadata_tags+faststart", 0);
		}
		else if (qt)
		{
			av_dict_set(&ctx->options, "movflags", "+use_metadata_tags", 0);
		}
		else if (faststart)
		{
			av_dict_set(&ctx->options, "movflags", "+faststart", 0);
		}
	}
	else if (dd_string_eq(ctx->muxer, iw3_cs("mpegts")))
	{
		const dd_string ext = sys_path_extension(destination);
		if (is_extension_eq(ext, iw3_cs("m2ts")) || is_extension_eq(ext, iw3_cs("mts")))
		{
			av_dict_set(&ctx->options, "mpegts_m2ts_mode", "1", 0);
		}
	}
	else if (dd_string_eq(ctx->muxer, iw3_cs("mp3")))
	{
		av_dict_set(&ctx->options, "id3v2_version", "3", 0);
	}
	else if (dd_string_eq(ctx->muxer, iw3_cs("wav")))
	{
		if (av_dict_get(oc->metadata, "time_reference", NULL, 0) != NULL ||
		    av_dict_get(oc->metadata, "originator", NULL, 0) != NULL)
		{
			av_dict_set(&ctx->options, "write_bext", "1", 0);
		}
	}

	ctx->origin = presentation_origin(ic);
	const bool trims_start = ctx->edits->start > 0.0;
	ctx->start = ctx->origin + llround(ctx->edits->start * (double)AV_TIME_BASE);
	ctx->end = ctx->edits->end > 0.0 ? ctx->origin + llround(ctx->edits->end * (double)AV_TIME_BASE) : INT64_MAX;
	ctx->has_end = ctx->end != INT64_MAX;

	if (trims_start)
	{
		int64_t key_time = 0;

		if (!read_from_key_frame(ic, ctx->key_stream, ctx->start, &ctx->mapping, &ctx->in, &ctx->pending, &key_time))
		{
			if (remux_source_should_stop(&ctx->in))
			{
				ctx->result.status = IW3_AV_REMUX_CANCELLED;
				return;
			}
			remux_fail(ctx, "no key frame was found before the start");
			return;
		}

		if (!remux_resize_stream_arrays(ctx, ic->nb_streams))
		{
			remux_fail(ctx, "out of memory");
			return;
		}

		ctx->cut = is_iso_media_muxer(ctx->muxer) ? nearest_frame_time(ic, ctx->key_stream, &ctx->pending, ctx->start)
		                                          : key_time;

		const double copied_from = (double)(ctx->cut - ctx->origin) / (double)AV_TIME_BASE;
		ctx->result.actual_start = copied_from > 0.0 ? copied_from : 0.0;
		advance_timecode(&oc->metadata, ic->streams[ctx->key_stream]->avg_frame_rate, copied_from);

		for (uint32_t i = 0; i < ic->nb_streams; ++i)
		{
			const int32_t mapped = *(const int32_t*)iw3_array_at(&ctx->mapping, i);
			if (mapped < 0)
			{
				continue;
			}
			const AVStream* st = ic->streams[i];
			const AVRational rate = st->avg_frame_rate.num > 0 ? st->avg_frame_rate : st->r_frame_rate;
			advance_timecode(&oc->streams[mapped]->metadata, rate, copied_from);
		}
	}
	else if (converts)
	{
		ctx->cut = ctx->origin;
	}

	for (uint32_t i = 0; i < ic->nb_chapters; ++i)
	{
		const AVChapter* ch = ic->chapters[i];
		const int64_t ch_start = to_av_time(ch->start, ch->time_base);
		const int64_t ch_end = to_av_time(ch->end, ch->time_base);
		if (ch_end <= ctx->cut || ch_start >= ctx->end)
		{
			continue;
		}

		AVChapter* copy = (AVChapter*)av_mallocz(sizeof(AVChapter));
		if (copy == NULL)
		{
			remux_fail(ctx, "a chapter could not be copied");
			return;
		}

		copy->id = ch->id;
		copy->time_base = AV_TIME_BASE_Q;
		copy->start = (ch_start > ctx->cut ? ch_start : ctx->cut) - ctx->cut;
		copy->end = (ch_end < ctx->end ? ch_end : ctx->end) - ctx->cut;
		av_dict_copy(&copy->metadata, ch->metadata, 0);

		AVChapter** chapters = (AVChapter**)av_realloc_array(oc->chapters, oc->nb_chapters + 1, sizeof(*oc->chapters));
		if (chapters == NULL)
		{
			av_dict_free(&copy->metadata);
			av_free(copy);
			remux_fail(ctx, "a chapter could not be copied");
			return;
		}

		oc->chapters = chapters;
		oc->chapters[oc->nb_chapters++] = copy;
	}

	const int32_t hdr_res = avformat_write_header(oc, &ctx->options);
	if (hdr_res < 0)
	{
		char err[AV_ERROR_MAX_STRING_SIZE];
		char msg[IW3_LINE_CAP];
		ffmpeg_error_text(hdr_res, err, sizeof err);
		snprintf(msg, sizeof msg, "the copy's header could not be written: %s", err);
		remux_fail(ctx, msg);
		return;
	}

	if (iw3_array_reserve(&ctx->last_dts, oc->nb_streams) != DD_OK)
	{
		remux_fail(ctx, "out of memory");
		return;
	}
	ctx->last_dts.count = oc->nb_streams;
	for (uint32_t i = 0; i < oc->nb_streams; ++i)
	{
		*(int64_t*)iw3_array_at(&ctx->last_dts, i) = AV_NOPTS_VALUE;
	}

	ctx->strict_dts = (oc->oformat->flags & AVFMT_TS_NONSTRICT) == 0;
	ctx->copied_to = AV_NOPTS_VALUE;

	for (uint32_t i = 0; i < ic->nb_streams; ++i)
	{
		const AVStream* st = ic->streams[i];
		const int32_t mapped = *(const int32_t*)iw3_array_at(&ctx->mapping, i);
		if (mapped < 0 || !is_attached_picture(st) || st->attached_pic.size <= 0)
		{
			continue;
		}
		if (oc->streams[mapped]->codecpar->codec_type == AVMEDIA_TYPE_ATTACHMENT)
		{
			continue;
		}

		AVPacket* pkt = av_packet_alloc();
		if (pkt == NULL || av_packet_ref(pkt, &st->attached_pic) < 0)
		{
			av_packet_free(&pkt);
			remux_fail(ctx, "the cover art could not be copied");
			return;
		}
		pkt->stream_index = (int)i;
		const int32_t r = remux_write_packet(ctx, pkt);
		av_packet_free(&pkt);
		if (r < 0)
		{
			char err[AV_ERROR_MAX_STRING_SIZE];
			char msg[IW3_LINE_CAP];
			ffmpeg_error_text(r, err, sizeof err);
			snprintf(msg, sizeof msg, "the cover art could not be written: %s", err);
			remux_fail(ctx, msg);
			return;
		}
	}

	for (uint32_t i = 0; i < ic->nb_streams; ++i)
	{
		if (*(const int32_t*)iw3_array_at(&ctx->mapping, i) >= 0 && remux_is_timeline_stream(ic, i))
		{
			ctx->streams_left += 1;
		}
	}

	if (trims_start)
	{
		for (size_t pi = 0; pi < ctx->pending.count; ++pi)
		{
			const AVPacket* pkt = *(const AVPacket* const*)iw3_array_at(&ctx->pending, pi);
			const int32_t index = pkt->stream_index;
			if (!is_other_picture(ic, &ctx->mapping, index, ctx->key_stream))
			{
				continue;
			}
			const AVStream* st = ic->streams[index];
			const int64_t t = packet_time(pkt, st->time_base);
			const int64_t dur_av = to_av_time(pkt->duration, st->time_base);
			const int64_t duration = dur_av > 0 ? dur_av : 0;
			if (t != AV_NOPTS_VALUE && (duration > 0 ? t + duration : t + 1) > ctx->cut)
			{
				*(uint8_t*)iw3_array_at(&ctx->goes_on, (size_t)index) = 1;
			}
		}

		for (uint32_t i = 0; i < ic->nb_streams; ++i)
		{
			const uint8_t on = *(const uint8_t*)iw3_array_at(&ctx->goes_on, i);
			const bool other = is_other_picture(ic, &ctx->mapping, (int32_t)i, ctx->key_stream);
			*(uint8_t*)iw3_array_at(&ctx->awaits_key, i) = (other && !(is_iso_media_muxer(ctx->muxer) && on != 0)) ? 1
			                                                                                                       : 0;
		}
	}

	for (size_t pi = 0; pi < ctx->pending.count; ++pi)
	{
		AVPacket* pkt = *(AVPacket**)iw3_array_at(&ctx->pending, pi);
		const int32_t index = pkt->stream_index;
		const AVStream* st = ic->streams[index];
		const int64_t t = packet_time(pkt, st->time_base);

		if (is_other_picture(ic, &ctx->mapping, index, ctx->key_stream))
		{
			if (remux_before_its_key(ctx, pkt))
			{
				continue;
			}
		}
		else if (index != ctx->key_stream && t != AV_NOPTS_VALUE)
		{
			const int64_t dur_av = to_av_time(pkt->duration, st->time_base);
			const int64_t duration = dur_av > 0 ? dur_av : 0;
			const int64_t ends = duration > 0 ? t + duration : t + 1;
			if (ends <= ctx->cut)
			{
				continue;
			}

			if (st->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE && t < ctx->cut)
			{
				pkt->pts = av_rescale_q(ctx->cut, AV_TIME_BASE_Q, st->time_base);
				pkt->dts = pkt->pts;
				pkt->duration = av_rescale_q(ends - ctx->cut, AV_TIME_BASE_Q, st->time_base);
			}
		}

		if (remux_past_end(ctx, pkt))
		{
			continue;
		}

		const int64_t pts = pkt->pts;
		const int64_t dts = pkt->dts;

		const int32_t r = remux_write_packet(ctx, pkt);
		if (r < 0 && !remux_leaves_out_refused(ctx))
		{
			char msg[IW3_LINE_CAP];
			remux_format_refusal(ctx, remux_media_kind(st), pts, dts, r, msg, sizeof msg);
			remux_fail(ctx, msg);
			return;
		}
	}

	free_packet_array(&ctx->pending);

	enum
	{
		MOST_FAILED_READS = 1000
	};
	int32_t failed_reads = 0;
	bool read_to_end = true;

	while (!ctx->has_end || ctx->streams_left > 0)
	{
		if (remux_source_should_stop(&ctx->in))
		{
			ctx->result.status = IW3_AV_REMUX_CANCELLED;
			return;
		}

		AVPacket* pkt = av_packet_alloc();
		if (pkt == NULL)
		{
			remux_fail(ctx, "out of memory");
			return;
		}

		const int r = av_read_frame(ic, pkt);
		if (r == AVERROR_EOF)
		{
			av_packet_free(&pkt);
			if (failed_reads > 0)
			{
				read_to_end = false;
			}
			break;
		}

		if (r < 0)
		{
			av_packet_free(&pkt);
			if (remux_source_should_stop(&ctx->in))
			{
				ctx->result.status = IW3_AV_REMUX_CANCELLED;
				return;
			}

			if (!ctx->edits->repair)
			{
				char err[AV_ERROR_MAX_STRING_SIZE];
				char msg[IW3_LINE_CAP];
				ffmpeg_error_text(r, err, sizeof err);
				snprintf(msg, sizeof msg, "the file could not be read: %s", err);
				remux_fail(ctx, msg);
				return;
			}

			if (++failed_reads >= MOST_FAILED_READS)
			{
				read_to_end = false;
				break;
			}

			remux_source_clear_error(&ctx->in);
			continue;
		}

		if (failed_reads > 0)
		{
			ctx->result.repairs.skipped += 1;
			failed_reads = 0;
		}

		const int32_t index = pkt->stream_index;
		if (index < 0 || (size_t)index >= ctx->mapping.count ||
		    *(const int32_t*)iw3_array_at(&ctx->mapping, (size_t)index) < 0)
		{
			av_packet_free(&pkt);
			continue;
		}

		const AVStream* st = ic->streams[index];
		if (is_attached_picture(st) || remux_past_end(ctx, pkt) || remux_before_its_key(ctx, pkt))
		{
			av_packet_free(&pkt);
			continue;
		}

		const int64_t pts = pkt->pts;
		const int64_t dts = pkt->dts;

		const int32_t w = remux_write_packet(ctx, pkt);
		av_packet_free(&pkt);
		if (w < 0 && !remux_leaves_out_refused(ctx))
		{
			char msg[IW3_LINE_CAP];
			remux_format_refusal(ctx, remux_media_kind(st), pts, dts, w, msg, sizeof msg);
			remux_fail(ctx, msg);
			return;
		}
	}

	if (ctx->in.failed)
	{
		if (!ctx->edits->repair)
		{
			remux_fail(ctx, "the file could not be read to its end");
			return;
		}
		if (ctx->result.repairs.skipped == 0)
		{
			read_to_end = false;
		}
	}

	if (ctx->edits->repair && ctx->packets_written == 0)
	{
		remux_fail(ctx, "nothing in the file could be read");
		return;
	}

	if (!read_to_end)
	{
		if (ctx->copied_to != AV_NOPTS_VALUE)
		{
			const double sec = (double)(ctx->copied_to - ctx->origin) / (double)AV_TIME_BASE;
			ctx->result.repairs.ended_at = sec > 0.0 ? sec : 0.0;
		}
		else
		{
			ctx->result.repairs.ended_at = 0.0;
		}
	}

	const int trailer_res = av_write_trailer(oc);
	if (trailer_res < 0)
	{
		char err[AV_ERROR_MAX_STRING_SIZE];
		char msg[IW3_LINE_CAP];
		ffmpeg_error_text(trailer_res, err, sizeof err);
		snprintf(msg, sizeof msg, "the copy could not be finished: %s", err);
		remux_fail(ctx, msg);
		return;
	}

	if (!remux_destination_finish(&ctx->out))
	{
		remux_fail(ctx, "the copy could not be written to disk");
		return;
	}

	ctx->result.status = IW3_AV_REMUX_DONE;
}

iw3_av_remux_result iw3_av_remux_stage(dd_string source, dd_string destination, dd_slice_u8 stage,
                                       const iw3_av_edits* edits, const iw3_cancel* cancel, uint32_t cancel_gen)
{
	remux_ctx ctx;
	memset(&ctx, 0, sizeof ctx);
	ctx.edits = edits;
	ctx.result.status = IW3_AV_REMUX_FAILED;
	ctx.result.repairs.ended_at = -1.0;

	iw3_array_init(&ctx.mapping, sizeof(int32_t));
	iw3_array_init(&ctx.pending, sizeof(AVPacket*));
	iw3_array_init(&ctx.flac_samples, sizeof(int64_t));
	iw3_array_init(&ctx.last_dts, sizeof(int64_t));
	iw3_array_init(&ctx.finished, sizeof(uint8_t));
	iw3_array_init(&ctx.awaits_key, sizeof(uint8_t));
	iw3_array_init(&ctx.goes_on, sizeof(uint8_t));

	char suffix_buf[40];
	const dd_string suffix = iw3_unique_suffix(dd_slice_of(suffix_buf, sizeof suffix_buf));
	const dd_string ext = sys_path_extension(destination);
	const int n = snprintf((char*)stage.p, stage.len, "%.*s.iw3tmp.%.*s%.*s", (int)destination.len,
	                       (const char*)destination.p, (int)suffix.len, (const char*)suffix.p, (int)ext.len,
	                       (const char*)ext.p);
	dd_string path = iw3_string_empty();
	if (n <= 0 || (size_t)n >= stage.len || ext.len == 0)
	{
		remux_fail(&ctx, "Choose a shorter filename with a supported media extension.");
	}
	else if (edits != NULL)
	{
		path = dd_string_make(stage.p, (size_t)n);
		remux_run(&ctx, source, path, cancel, cancel_gen);
	}
	else
	{
		remux_fail(&ctx, "invalid arguments");
	}

	free_packet_array(&ctx.pending);
	iw3_array_free(&ctx.pending);
	iw3_array_free(&ctx.mapping);
	iw3_array_free(&ctx.flac_samples);
	iw3_array_free(&ctx.last_dts);
	iw3_array_free(&ctx.finished);
	iw3_array_free(&ctx.awaits_key);
	iw3_array_free(&ctx.goes_on);
	av_dict_free(&ctx.options);
	remux_destination_close(&ctx.out);
	remux_source_close(&ctx.in);
	if (ctx.out.created && ctx.result.status != IW3_AV_REMUX_DONE)
	{
		(void)sys_path_delete(path, NULL);
	}
	return ctx.result;
}

/* ---- ISO BMFF index-first (moov before mdat) ----------------------------------------------------------------- */

static uint32_t iso_box_type(const char name[4])
{
	return ((uint32_t)(uint8_t)name[0] << 24) | ((uint32_t)(uint8_t)name[1] << 16) | ((uint32_t)(uint8_t)name[2] << 8) |
	       (uint32_t)(uint8_t)name[3];
}

typedef struct iso_box
{
	uint32_t type;
	uint64_t start;
	uint64_t size;
	uint64_t header;
} iso_box;

static bool iso_read_box_file(const sys_file* f, uint64_t pos, uint64_t size, iso_box* out)
{
	uint8_t h[16];
	size_t got = 0;
	if (size - pos < 8 || sys_file_read_at(f, pos, dd_slice_u8_make(h, 8), &got, NULL) != DD_OK || got != 8)
	{
		return false;
	}

	iso_box b = {AV_RB32(h + 4), pos, AV_RB32(h), 8};
	if (b.size == 1)
	{
		if (size - pos < 16 || sys_file_read_at(f, pos + 8, dd_slice_u8_make(h + 8, 8), &got, NULL) != DD_OK ||
		    got != 8)
		{
			return false;
		}
		b.size = AV_RB64(h + 8);
		b.header = 16;
	}
	else if (b.size == 0)
	{
		b.size = size - pos;
	}

	if (b.size < b.header || b.size > size - pos)
	{
		return false;
	}
	*out = b;
	return true;
}

static bool iso_read_box_mem(dd_view_u8 data, uint64_t pos, iso_box* out)
{
	if (data.len - pos < 8)
	{
		return false;
	}
	const uint8_t* h = data.p + pos;
	iso_box b = {AV_RB32(h + 4), pos, AV_RB32(h), 8};

	if (b.size == 1)
	{
		if (data.len - pos < 16)
		{
			return false;
		}
		b.size = AV_RB64(h + 8);
		b.header = 16;
	}
	else if (b.size == 0)
	{
		b.size = data.len - pos;
	}

	if (b.size < b.header || b.size > data.len - pos)
	{
		return false;
	}
	*out = b;
	return true;
}

typedef struct iso_layout
{
	bool has_moov;
	bool has_mdat;
	iso_box moov;
	iso_box mdat;
} iso_layout;

static iso_layout read_iso_layout(const sys_file* f)
{
	iso_layout layout;
	memset(&layout, 0, sizeof layout);

	uint64_t size = 0;
	if (sys_file_size(f, &size, NULL) != DD_OK)
	{
		return layout;
	}

	const uint32_t moov_type = iso_box_type("moov");
	const uint32_t mdat_type = iso_box_type("mdat");

	for (uint64_t pos = 0; pos < size;)
	{
		iso_box b;
		if (!iso_read_box_file(f, pos, size, &b))
		{
			break;
		}

		if (b.type == moov_type && !layout.has_moov)
		{
			layout.has_moov = true;
			layout.moov = b;
		}
		if (b.type == mdat_type && !layout.has_mdat)
		{
			layout.has_mdat = true;
			layout.mdat = b;
		}
		pos += b.size;
	}

	return layout;
}

static bool shift_chunk_offsets(dd_slice_u8 boxes, uint64_t from, uint64_t to, uint64_t shift, int32_t depth)
{
	if (depth > 8)
	{
		return false;
	}

	const uint32_t trak_type = iso_box_type("trak");
	const uint32_t mdia_type = iso_box_type("mdia");
	const uint32_t minf_type = iso_box_type("minf");
	const uint32_t stbl_type = iso_box_type("stbl");
	const uint32_t saio_type = iso_box_type("saio");
	const uint32_t co64_type = iso_box_type("co64");
	const uint32_t stco_type = iso_box_type("stco");

	for (uint64_t pos = 0; pos < boxes.len;)
	{
		iso_box b;
		if (!iso_read_box_mem(dd_view_u8_make(boxes.p, boxes.len), pos, &b))
		{
			return false;
		}

		dd_slice_u8 body = dd_slice_u8_make(boxes.p + (size_t)(b.start + b.header), (size_t)(b.size - b.header));
		pos += b.size;

		if (b.type == trak_type || b.type == mdia_type || b.type == minf_type || b.type == stbl_type)
		{
			if (!shift_chunk_offsets(body, from, to, shift, depth + 1))
			{
				return false;
			}
			continue;
		}

		if (b.type == saio_type)
		{
			return false;
		}

		const bool wide = b.type == co64_type;
		if (!wide && b.type != stco_type)
		{
			continue;
		}

		const uint64_t entry = wide ? 8 : 4;
		if (body.len < 8)
		{
			return false;
		}
		const uint64_t count = AV_RB32(body.p + 4);
		if ((body.len - 8) / entry < count)
		{
			return false;
		}

		for (uint64_t i = 0; i < count; ++i)
		{
			uint8_t* p = body.p + 8 + i * entry;
			const uint64_t offset = wide ? AV_RB64(p) : (uint64_t)AV_RB32(p);
			if (offset < from || offset >= to)
			{
				continue;
			}

			const uint64_t moved = offset + shift;
			if (!wide && moved > UINT32_MAX)
			{
				return false;
			}

			if (wide)
			{
				for (size_t byte_i = 0; byte_i < 8; ++byte_i)
				{
					p[byte_i] = (uint8_t)((moved >> (56u - byte_i * 8u)) & 0xFFu);
				}
			}
			else
			{
				const uint32_t moved32 = (uint32_t)moved;
				for (size_t byte_i = 0; byte_i < 4; ++byte_i)
				{
					p[byte_i] = (uint8_t)((moved32 >> (24u - byte_i * 8u)) & 0xFFu);
				}
			}
		}
	}

	return true;
}

bool iw3_av_index_first(dd_string path)
{
	if (!is_iso_media_muxer(iw3_av_edit_muxer(sys_path_extension(path))))
	{
		return false;
	}

	sys_file f;
	const sys_open_mode mode = {
		.access = SYS_ACCESS_READ,
		.disposition = SYS_OPEN_EXISTING,
		.share = SYS_SHARE_ALL,
		.sequential = false,
	};
	if (sys_file_open(path, mode, &f, NULL) != DD_OK)
	{
		return false;
	}

	const iso_layout layout = read_iso_layout(&f);
	sys_file_close(&f);
	return layout.has_moov && layout.has_mdat && layout.moov.start < layout.mdat.start;
}

static bool copy_file_range(const sys_file* in, uint64_t* out_pos, const sys_file* out, uint64_t from, uint64_t to,
                            dd_slice_u8 buffer, const iw3_cancel* cancel, uint32_t cancel_gen, bool* was_cancelled)
{
	while (from < to)
	{
		if (iw3_async_exiting() || (cancel != NULL && iw3_cancelled(cancel, cancel_gen)))
		{
			*was_cancelled = true;
			return false;
		}

		const uint64_t rem = to - from;
		const size_t n = rem < buffer.len ? (size_t)rem : buffer.len;
		size_t got = 0;
		size_t written = 0;
		if (sys_file_read_at(in, from, dd_slice_u8_make(buffer.p, n), &got, NULL) != DD_OK || got != n)
		{
			return false;
		}
		if (sys_file_write_at(out, *out_pos, dd_view_u8_make(buffer.p, n), &written, NULL) != DD_OK || written != n)
		{
			return false;
		}
		from += n;
		*out_pos += n;
	}
	return true;
}

iw3_av_index_move iw3_av_move_index_first(dd_string path, dd_string moved, const iw3_cancel* cancel,
                                          uint32_t cancel_gen)
{
	if (!is_iso_media_muxer(iw3_av_edit_muxer(sys_path_extension(path))))
	{
		return IW3_AV_INDEX_UNCHANGED;
	}

	sys_file in;
	const sys_open_mode in_mode = {
		.access = SYS_ACCESS_READ,
		.disposition = SYS_OPEN_EXISTING,
		.share = SYS_SHARE_ALL,
		.sequential = false,
	};
	if (sys_file_open(path, in_mode, &in, NULL) != DD_OK)
	{
		return IW3_AV_INDEX_FAILED;
	}

	const iso_layout layout = read_iso_layout(&in);
	if (!layout.has_moov || !layout.has_mdat || layout.moov.start < layout.mdat.start)
	{
		sys_file_close(&in);
		return IW3_AV_INDEX_UNCHANGED;
	}

	const uint64_t largest_index = UINT64_C(256) * 1024 * 1024;
	if (layout.moov.size > largest_index)
	{
		sys_file_close(&in);
		return IW3_AV_INDEX_UNCHANGED;
	}

	uint64_t in_size = 0;
	if (sys_file_size(&in, &in_size, NULL) != DD_OK)
	{
		sys_file_close(&in);
		return IW3_AV_INDEX_FAILED;
	}

	const dd_allocator* alloc = iw3_alloc();
	const size_t index_size = (size_t)layout.moov.size;
	uint8_t* index = (uint8_t*)dd_alloc(alloc, index_size);
	if (index == NULL)
	{
		sys_file_close(&in);
		return IW3_AV_INDEX_FAILED;
	}

	size_t index_got = 0;
	if (sys_file_read_at(&in, layout.moov.start, dd_slice_u8_make(index, index_size), &index_got, NULL) != DD_OK ||
	    index_got != index_size)
	{
		dd_free(alloc, index, index_size);
		sys_file_close(&in);
		return IW3_AV_INDEX_FAILED;
	}

	const uint64_t insert_at = layout.mdat.start;
	dd_slice_u8 boxes = dd_slice_u8_make(index + (size_t)layout.moov.header, index_size - (size_t)layout.moov.header);
	if (!shift_chunk_offsets(boxes, insert_at, layout.moov.start, layout.moov.size, 0))
	{
		dd_free(alloc, index, index_size);
		sys_file_close(&in);
		return IW3_AV_INDEX_UNCHANGED;
	}

	sys_file out;
	const sys_open_mode out_mode = {
		.access = SYS_ACCESS_WRITE,
		.disposition = SYS_CREATE_ALWAYS,
		.share = SYS_SHARE_READ,
		.sequential = false,
	};
	if (sys_file_open(moved, out_mode, &out, NULL) != DD_OK)
	{
		dd_free(alloc, index, index_size);
		sys_file_close(&in);
		return IW3_AV_INDEX_FAILED;
	}

	const size_t buf_size = 256 * 1024 * 16;
	uint8_t* buffer = (uint8_t*)dd_alloc(alloc, buf_size);
	if (buffer == NULL)
	{
		sys_file_close(&out);
		dd_free(alloc, index, index_size);
		sys_file_close(&in);
		return IW3_AV_INDEX_FAILED;
	}

	bool was_cancelled = false;
	uint64_t out_pos = 0;
	size_t idx_written = 0;
	const dd_slice_u8 buf_slice = dd_slice_u8_make(buffer, buf_size);

	const bool ok = copy_file_range(&in, &out_pos, &out, 0, insert_at, buf_slice, cancel, cancel_gen, &was_cancelled) &&
	                sys_file_write_at(&out, out_pos, dd_view_u8_make(index, index_size), &idx_written, NULL) == DD_OK &&
	                idx_written == index_size;

	bool written = false;
	if (ok)
	{
		out_pos += idx_written;
		written = copy_file_range(&in, &out_pos, &out, insert_at, layout.moov.start, buf_slice, cancel, cancel_gen,
		                          &was_cancelled) &&
		          copy_file_range(&in, &out_pos, &out, layout.moov.start + layout.moov.size, in_size, buf_slice, cancel,
		                          cancel_gen, &was_cancelled) &&
		          sys_file_flush(&out, NULL) == DD_OK;
	}

	dd_free(alloc, buffer, buf_size);
	sys_file_close(&out);
	dd_free(alloc, index, index_size);
	sys_file_close(&in);

	if (was_cancelled)
	{
		return IW3_AV_INDEX_CANCELLED;
	}
	return written ? IW3_AV_INDEX_MOVED : IW3_AV_INDEX_FAILED;
}
