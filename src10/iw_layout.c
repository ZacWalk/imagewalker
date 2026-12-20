#include "iw_app.h"

#include <float.h>
#include <math.h>

/* Diffractor's ui::layout_collage, ported: the sizes are packed by splitting on the heavier half, with the cell whose
   aspect best matches the box weighted most. The recursion is an explicit stack; each cell is written once, so the
   order in which the splits are taken does not change the result. */

#define IW_LAYOUT_GOLDEN 1.6180339887498948482

typedef struct iw_layout_span
{
	size_t start;
	size_t end;
	RECT area;
} iw_layout_span;

static double iw_layout_weight_sum(const double* weights, size_t start, size_t end)
{
	double sum = 0.0;
	for (size_t i = start; i < end; ++i) sum += weights[i];
	return sum;
}

static int32_t iw_layout_clamp(int32_t value, int32_t low, int32_t high)
{
	return value < low ? low : (high < value ? high : value);
}

static void iw_layout_push(iw_layout_span* stack, size_t* top, size_t start, size_t end, RECT area)
{
	stack[*top].start = start;
	stack[*top].end = end;
	stack[*top].area = area;
	++*top;
}

size_t iw_layout_collage(RECT box, iw_view_size sizes, iw_slice_rect out)
{
	const size_t count = sizes.len < IW_MAX_CELLS ? sizes.len : IW_MAX_CELLS;
	const int32_t box_width = box.right - box.left;
	const int32_t box_height = box.bottom - box.top;
	double aspects[IW_MAX_CELLS];
	double weights[IW_MAX_CELLS];
	iw_layout_span stack[IW_MAX_CELLS];
	size_t top = 0;
	size_t feature = 0;
	double canvas;
	double closest;

	IW_CHECK(out.len >= count);
	if (count == 0 || box_width <= 0 || box_height <= 0) return 0;
	if (count == 1)
	{
		out.p[0] = box;
		return 1;
	}

	for (size_t i = 0; i < count; ++i)
	{
		const SIZE extent = sizes.p[i];
		aspects[i] = extent.cx > 0 && extent.cy > 0 ? (double)extent.cx / extent.cy : 1.0;
	}
	canvas = (double)box_width / box_height;
	closest = fabs(log(aspects[0] / canvas));
	for (size_t i = 1; i < count; ++i)
	{
		const double distance = fabs(log(aspects[i] / canvas));
		if (distance < closest)
		{
			closest = distance;
			feature = i;
		}
	}

	for (size_t i = 0; i < count; ++i) weights[i] = 1.0;
	weights[feature] = IW_LAYOUT_GOLDEN * IW_LAYOUT_GOLDEN;
	if (count >= 6) weights[(feature + count / 2) % count] = IW_LAYOUT_GOLDEN;

	iw_layout_push(stack, &top, 0, count, box);
	while (top > 0)
	{
		const iw_layout_span span = stack[--top];
		const RECT area = span.area;
		const int32_t width = area.right - area.left;
		const int32_t height = area.bottom - area.top;
		double total;
		double balance = DBL_MAX;
		size_t divide = span.start + 1;
		double fraction;

		if (span.end - span.start == 1)
		{
			out.p[span.start] = area;
			continue;
		}

		total = iw_layout_weight_sum(weights, span.start, span.end);
		for (size_t candidate = span.start + 1; candidate < span.end; ++candidate)
		{
			const double offset = fabs(iw_layout_weight_sum(weights, span.start, candidate) / total - 0.5);
			if (offset < balance)
			{
				balance = offset;
				divide = candidate;
			}
		}
		fraction = iw_layout_weight_sum(weights, span.start, divide) / total;

		if (width > 1 && (width >= height || height <= 1))
		{
			const int32_t x = iw_layout_clamp(area.left + (int32_t)round(width * fraction), area.left + 1,
			                                  area.right - 1);
			iw_layout_push(stack, &top, span.start, divide, (RECT){area.left, area.top, x, area.bottom});
			iw_layout_push(stack, &top, divide, span.end, (RECT){x, area.top, area.right, area.bottom});
		}
		else if (height > 1)
		{
			const int32_t y = iw_layout_clamp(area.top + (int32_t)round(height * fraction), area.top + 1,
			                                  area.bottom - 1);
			iw_layout_push(stack, &top, span.start, divide, (RECT){area.left, area.top, area.right, y});
			iw_layout_push(stack, &top, divide, span.end, (RECT){area.left, y, area.right, area.bottom});
		}
		else
		{
			for (size_t index = span.start; index < span.end; ++index) out.p[index] = area;
		}
	}
	return count;
}
