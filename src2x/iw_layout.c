/* ImageWalker 2.0, 2.2 and 2.3 in C: fitting, the collage layout and the zoom arithmetic (WP4).

   fit_centered and layout_collage are core\util_layout.h's, which the legacy 2.x code uses. They keep its double arithmetic
   and std::lround's rounding, which halves away from zero. FitToRect is ImagingEdits.h's, which adds one half and truncates.
   The zoom is ViewScale.h's class Scale: percentages clamped to 1 to 1000, scales in 16.16, and MulDiv for every ratio. */

#include "iw_image.h"

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define IW_COLLAGE_MAX_CELLS 24
#define IW_COLLAGE_STACK_CAP 32
#define IW_ZOOM_MIN_PERCENT 1
#define IW_ZOOM_MAX_PERCENT 1000
#define IW_GOLDEN_RATIO 1.6180339887498948482

/* std::lround: the integer nearest x, halves away from zero. */
static int32_t iw_round_half_away(double x)
{
	const double magnitude = x < 0.0 ? -x : x;
	const double whole = floor(magnitude);
	const double rounded = magnitude - whole >= 0.5 ? whole + 1.0 : whole;
	return x < 0.0 ? -(int32_t)rounded : (int32_t)rounded;
}

static int32_t iw_clamp_i32(int32_t value, int32_t low, int32_t high)
{
	return value < low ? low : value > high ? high : value;
}

RECT iw_fit_centered(iw_size source, RECT bounds)
{
	const int32_t width = bounds.right - bounds.left;
	const int32_t height = bounds.bottom - bounds.top;
	RECT out;

	if (source.cx <= 0 || source.cy <= 0 || width <= 0 || height <= 0)
	{
		out.left = bounds.left;
		out.top = bounds.top;
		out.right = bounds.left;
		out.bottom = bounds.top;
		return out;
	}
	{
		const double by_width = (double)width / (double)source.cx;
		const double by_height = (double)height / (double)source.cy;
		const double scale = by_height < by_width ? by_height : by_width;
		int32_t fitted_width = iw_round_half_away((double)source.cx * scale);
		int32_t fitted_height = iw_round_half_away((double)source.cy * scale);
		int32_t left;
		int32_t top;

		if (fitted_width < 1) fitted_width = 1;
		if (fitted_height < 1) fitted_height = 1;
		left = bounds.left + (width - fitted_width) / 2;
		top = bounds.top + (height - fitted_height) / 2;
		out.left = left;
		out.top = top;
		out.right = left + fitted_width;
		out.bottom = top + fitted_height;
	}
	return out;
}

RECT iw_fit_to_rect(iw_size source, RECT bounds, double* scale_out)
{
	const int32_t width = bounds.right - bounds.left;
	const int32_t height = bounds.bottom - bounds.top;
	RECT out;
	double fit_x;
	double fit_y;
	double fit;
	int32_t cx;
	int32_t cy;
	int32_t left;
	int32_t top;

	*scale_out = 1.0;
	if (source.cx < 1 || source.cy < 1 || width < 1 || height < 1)
	{
		out.left = 0;
		out.top = 0;
		out.right = 0;
		out.bottom = 0;
		return out;
	}
	fit_x = (double)width / (double)source.cx;
	fit_y = (double)height / (double)source.cy;
	fit = fit_x < fit_y ? fit_x : fit_y;
	*scale_out = fit < 1.0 ? fit : 1.0;
	cx = (int32_t)((double)source.cx * (*scale_out) + 0.5);
	cy = (int32_t)((double)source.cy * (*scale_out) + 0.5);
	if (cx < 1) cx = 1;
	if (cy < 1) cy = 1;
	left = bounds.left + (width - cx) / 2;
	top = bounds.top + (height - cy) / 2;
	out.left = left;
	out.top = top;
	out.right = left + cx;
	out.bottom = top + cy;
	return out;
}

/* A run of cells, from start up to end, and the rectangle they share. */
typedef struct iw_collage_frame
{
	size_t start;
	size_t end;
	RECT area;
} iw_collage_frame;

/* The sum of weights from start up to end, added left to right as std::accumulate adds them. */
static double iw_collage_weight_sum(const double* weights, size_t start, size_t end)
{
	double sum = 0.0;
	size_t i;

	for (i = start; i < end; ++i) sum += weights[i];
	return sum;
}

size_t iw_layout_collage(const iw_size* dims, size_t count, RECT bounds, RECT* cells)
{
	const int32_t width = bounds.right - bounds.left;
	const int32_t height = bounds.bottom - bounds.top;
	const size_t n = count < IW_COLLAGE_MAX_CELLS ? count : IW_COLLAGE_MAX_CELLS;
	double aspects[IW_COLLAGE_MAX_CELLS];
	double weights[IW_COLLAGE_MAX_CELLS];
	iw_collage_frame stack[IW_COLLAGE_STACK_CAP];
	double canvas;
	size_t feature = 0;
	size_t top = 0;
	size_t i;

	if (n == 0 || width <= 0 || height <= 0) return 0;
	if (n == 1)
	{
		cells[0] = bounds;
		return 1;
	}

	for (i = 0; i < n; ++i)
	{
		aspects[i] = dims[i].cx > 0 && dims[i].cy > 0 ? (double)dims[i].cx / (double)dims[i].cy : 1.0;
	}
	canvas = (double)width / (double)height;
	{
		double best = fabs(log(aspects[0] / canvas));
		for (i = 1; i < n; ++i)
		{
			const double distance = fabs(log(aspects[i] / canvas));
			if (distance < best)
			{
				best = distance;
				feature = i;
			}
		}
	}

	for (i = 0; i < n; ++i) weights[i] = 1.0;
	weights[feature] = IW_GOLDEN_RATIO * IW_GOLDEN_RATIO;
	if (n >= 6) weights[(feature + n / 2) % n] = IW_GOLDEN_RATIO;

	/* The legacy recursion, with its own stack: each split hands the two halves of a run to the stack. */
	stack[0].start = 0;
	stack[0].end = n;
	stack[0].area = bounds;
	top = 1;
	while (top > 0)
	{
		const iw_collage_frame frame = stack[--top];
		const int32_t area_w = frame.area.right - frame.area.left;
		const int32_t area_h = frame.area.bottom - frame.area.top;
		double total;
		double balance = DBL_MAX;
		size_t divide = frame.start + 1;
		size_t candidate;
		double fraction;

		if (frame.end - frame.start == 1)
		{
			cells[frame.start] = frame.area;
			continue;
		}

		total = iw_collage_weight_sum(weights, frame.start, frame.end);
		for (candidate = frame.start + 1; candidate < frame.end; ++candidate)
		{
			const double offset = fabs(iw_collage_weight_sum(weights, frame.start, candidate) / total - 0.5);
			if (offset < balance)
			{
				balance = offset;
				divide = candidate;
			}
		}
		fraction = iw_collage_weight_sum(weights, frame.start, divide) / total;

		if (area_w > 1 && (area_w >= area_h || area_h <= 1))
		{
			const int32_t x = iw_clamp_i32(frame.area.left + iw_round_half_away((double)area_w * fraction),
			                               frame.area.left + 1, frame.area.right - 1);
			RECT first = frame.area;
			RECT second = frame.area;
			first.right = x;
			second.left = x;
			stack[top].start = frame.start;
			stack[top].end = divide;
			stack[top].area = first;
			++top;
			stack[top].start = divide;
			stack[top].end = frame.end;
			stack[top].area = second;
			++top;
		}
		else if (area_h > 1)
		{
			const int32_t y = iw_clamp_i32(frame.area.top + iw_round_half_away((double)area_h * fraction),
			                               frame.area.top + 1, frame.area.bottom - 1);
			RECT first = frame.area;
			RECT second = frame.area;
			first.bottom = y;
			second.top = y;
			stack[top].start = frame.start;
			stack[top].end = divide;
			stack[top].area = first;
			++top;
			stack[top].start = divide;
			stack[top].end = frame.end;
			stack[top].area = second;
			++top;
		}
		else
		{
			for (i = frame.start; i < frame.end; ++i) cells[i] = frame.area;
		}
	}
	return n;
}

void iw_zoom_init(iw_zoom* zoom)
{
	zoom->mode = IW_ZOOM_NORMAL;
	zoom->percent = 100;
}

void iw_zoom_set_mode(iw_zoom* zoom, iw_zoom_mode mode)
{
	zoom->mode = mode;
	zoom->percent = 100;
}

void iw_zoom_set_percent(iw_zoom* zoom, int32_t percent)
{
	zoom->percent = iw_clamp_i32(percent, IW_ZOOM_MIN_PERCENT, IW_ZOOM_MAX_PERCENT);
	zoom->mode = IW_ZOOM_NORMAL;
}

int32_t iw_zoom_scale(const iw_zoom* zoom, iw_size in, iw_size client, iw_size window)
{
	int32_t scale = iw_mul_div(zoom->percent, IW_ZOOM_ONE, 100);
	bool calc = false;
	iw_size max = client;

	switch (zoom->mode)
	{
	case IW_ZOOM_DOWN: calc = client.cx < in.cx || client.cy < in.cy; break;
	case IW_ZOOM_UP: calc = client.cx > in.cx && client.cy > in.cy; break;
	case IW_ZOOM_FILL:
		max = window;
		calc = true;
		break;
	case IW_ZOOM_FIT: calc = true; break;
	default: break;
	}
	if (calc)
	{
		const int32_t by_height = iw_mul_div(max.cy, IW_ZOOM_ONE, in.cy);
		const int32_t by_width = iw_mul_div(max.cx, IW_ZOOM_ONE, in.cx);
		scale = by_height < by_width ? by_height : by_width;
	}
	return scale;
}

iw_size iw_zoom_size(const iw_zoom* zoom, iw_size in, iw_size client, iw_size window)
{
	const int32_t scale = iw_zoom_scale(zoom, in, client, window);
	iw_size out;

	out.cx = iw_mul_div(in.cx, scale, IW_ZOOM_ONE);
	out.cy = iw_mul_div(in.cy, scale, IW_ZOOM_ONE);
	if (out.cx < 1) out.cx = 1;
	if (out.cy < 1) out.cy = 1;
	return out;
}

int32_t iw_zoom_percent_of(const iw_zoom* zoom, iw_size in, iw_size client, iw_size window)
{
	return iw_mul_div(100, iw_zoom_scale(zoom, in, client, window), IW_ZOOM_ONE);
}
