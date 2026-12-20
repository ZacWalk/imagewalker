/* ImageWalker 2.0, 2.2 and 2.3 in C: drawing pages and resampling them through the render path (WP4).

   This is the legacy's RenderImage (include\iw\legacy\RenderImage.h) with its scalar blitter (ImagingBlitter.h), and the
   DrawToDC of src23\ViewRender.cpp that calls it. The canvas is either a page (the optimised scale draws into one) or a
   32-bit top-down DIB (the composite path of DrawToDC). Rows are read and written as the legacy's GetLine and SetLine do,
   so a page's bytes reach the canvas unchanged. Scratch line buffers come from the arena the caller passes; iw_draw_page
   makes one for its call and frees it before it returns. */

#include "iw_image.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define IW_RENDER_SCRATCH_CHUNK (64u * 1024u)
#define IW_RENDER_HALFTONE_PIXELS 2000000

/* The sums of one output column: the legacy's blitter SUM, eight WORD fields. */
typedef struct iw_sum
{
	uint16_t r;
	uint16_t g;
	uint16_t b;
	uint16_t a;
	uint16_t cr;
	uint16_t cg;
	uint16_t cb;
	uint16_t ca;
} iw_sum;

/* Where a draw writes: a page (its rows and columns are its own coordinates) or a 32-bit DIB whose rows are words_stride
   words apart. Coordinates are relative to the clip's top-left, as the legacy's canvases use. */
typedef struct iw_canvas
{
	RECT clip;
	bool stores_alpha;
	iw_page* page;
	uint32_t* words;
	size_t words_stride;
} iw_canvas;

/* The BITMAPINFO of a page for StretchDIBits: the legacy's CImageBitmapInfoHeader, with room for 256 table entries. */
typedef struct iw_bitmap_info
{
	BITMAPINFOHEADER header;
	uint32_t colors[256];
} iw_bitmap_info;

static uint32_t iw_makelong(uint32_t low, uint32_t high)
{
	return (low & 0xFFFFu) | ((high & 0xFFFFu) << 16);
}

static uint32_t iw_loword(uint32_t value)
{
	return value & 0xFFFFu;
}

static uint32_t iw_hiword(uint32_t value)
{
	return value >> 16;
}

static int32_t iw_clamp_255(int32_t value)
{
	return value < 0 ? 0 : value > 255 ? 255 : value;
}

static bool iw_rect_empty(RECT rect)
{
	return rect.right <= rect.left || rect.bottom <= rect.top;
}

/* IntersectRect: the overlap of a and b, or an empty rectangle (all zeros) when they do not meet. */
static bool iw_rect_intersect(RECT a, RECT b, RECT* out)
{
	out->left = a.left > b.left ? a.left : b.left;
	out->top = a.top > b.top ? a.top : b.top;
	out->right = a.right < b.right ? a.right : b.right;
	out->bottom = a.bottom < b.bottom ? a.bottom : b.bottom;
	if (iw_rect_empty(*out))
	{
		out->left = 0;
		out->top = 0;
		out->right = 0;
		out->bottom = 0;
		return false;
	}
	return true;
}

static void iw_canvas_get_line(const iw_canvas* canvas, int32_t y, int32_t x, int32_t count, uint32_t* out)
{
	if (count <= 0) return;
	if (canvas->page != NULL)
	{
		iw_page_get_line(canvas->page, y, x, count, out);
	}
	else
	{
		memcpy(out, canvas->words + (size_t)y * canvas->words_stride + (size_t)x, (size_t)count * sizeof(uint32_t));
	}
}

static void iw_canvas_set_line(iw_canvas* canvas, int32_t y, int32_t x, int32_t count, const uint32_t* in)
{
	if (count <= 0) return;
	if (canvas->page != NULL)
	{
		iw_page_set_line(canvas->page, y, x, count, in);
	}
	else
	{
		memcpy(canvas->words + (size_t)y * canvas->words_stride + (size_t)x, in, (size_t)count * sizeof(uint32_t));
	}
}

/* CompositeLine: source-over of count words onto dst. A destination without alpha counts as opaque. */
static void iw_composite_line(uint32_t* dst, const uint32_t* src, int32_t count, bool dst_alpha)
{
	int32_t x;

	for (x = 0; x < count; ++x)
	{
		const uint32_t pixel = src[x];
		const uint32_t alpha = iw_b3(pixel);
		uint32_t background;
		uint32_t background_alpha;
		uint32_t background_weight;
		uint32_t denominator;
		uint32_t channel[3];
		int k;

		if (alpha == 0) continue;
		if (alpha == 255)
		{
			dst[x] = pixel;
			continue;
		}
		background = dst[x];
		background_alpha = dst_alpha ? iw_b3(background) : 255;
		background_weight = background_alpha * (255 - alpha);
		denominator = alpha * 255 + background_weight;
		for (k = 0; k < 3; ++k)
		{
			const uint32_t shift = (uint32_t)(8 * k);
			channel[k] = (((pixel >> shift) & 255u) * alpha * 255u +
			              ((background >> shift) & 255u) * background_weight + denominator / 2) /
			             denominator;
		}
		dst[x] = iw_word(channel[0], channel[1], channel[2], (denominator + 127) / 255);
	}
}

/* InterpolateAlpha: each byte of two words mixed by a weight out of 255, rounded. */
static uint32_t iw_interpolate_alpha(uint32_t first, uint32_t second, uint32_t first_weight)
{
	uint32_t result = 0;
	uint32_t second_weight;
	uint32_t shift;

	if (first_weight > 255) first_weight = 255;
	second_weight = 255 - first_weight;
	for (shift = 0; shift < 32; shift += 8)
	{
		result |= ((((first >> shift) & 255u) * first_weight + ((second >> shift) & 255u) * second_weight + 127u) /
		           255u)
		          << shift;
	}
	return result;
}

/* ScaleDownLine (and ScaleDownLineFast, which does the same): every source word adds to the output column the walk
   assigns it, while that column has fewer than 255 samples. The walk starts at half an output column. */
static void iw_blit_scale_down_line(iw_sum* sums, const uint32_t* line_in, int32_t cx_in, int32_t cx_out)
{
	int32_t x = (cx_out >> 1) + cx_in;
	int32_t column = 0;
	int32_t i;

	for (i = 0; i < cx_in; ++i)
	{
		iw_sum* sum = &sums[column];
		if (sum->cr < 0xFF)
		{
			const uint32_t c = line_in[i];
			sum->r = (uint16_t)(sum->r + iw_b0(c));
			sum->g = (uint16_t)(sum->g + iw_b1(c));
			sum->b = (uint16_t)(sum->b + iw_b2(c));
			sum->a = (uint16_t)(sum->a + iw_b3(c));
			sum->cr++;
			sum->cg++;
			sum->cb++;
			sum->ca++;
		}
		x -= cx_out;
		if (x < cx_out)
		{
			if (column + 1 < cx_out) ++column;
			x += cx_in;
		}
	}
}

/* RenderScaleDownLine: the average of each column, composited over what is already in out when it has alpha. */
static void iw_blit_render_scale_down_line(uint32_t* out, const iw_sum* sums, int32_t width)
{
	int32_t x;

	for (x = 0; x < width; ++x)
	{
		const iw_sum* sum = &sums[x];
		const uint32_t count = sum->cr != 0 ? sum->cr : 1;
		uint32_t rr = sum->r / count;
		uint32_t gg = sum->g / count;
		uint32_t bb = sum->b / count;
		uint32_t aa = sum->a / count;
		const uint32_t a_out = 0xFF - aa;
		uint32_t c;

		if (aa == 0) continue;
		if (aa > 0xF0)
		{
			c = iw_word(rr, gg, bb, 0xFF);
		}
		else
		{
			const uint32_t dst = out[x];
			rr = rr * aa + iw_b0(dst) * a_out;
			gg = gg * aa + iw_b1(dst) * a_out;
			bb = bb * aa + iw_b2(dst) * a_out;
			aa = (aa << 8) + iw_b3(dst) * a_out;
			c = iw_word(rr >> 8, gg >> 8, bb >> 8, aa >> 8);
		}
		out[x] = c;
	}
}

/* CompositeSums: the averaged, premultiplied sums of a row, unpremultiplied and composited one column at a time. */
static void iw_composite_sums(uint32_t* dst, const iw_sum* sums, int32_t count, bool dst_alpha)
{
	int32_t x;

	for (x = 0; x < count; ++x)
	{
		const iw_sum* sum = &sums[x];
		uint32_t half;
		uint32_t pixel;

		if (sum->cr == 0) continue;
		half = sum->cr / 2;
		pixel = iw_unpremultiply_straight(iw_word((sum->r + half) / sum->cr, (sum->g + half) / sum->cr,
		                                          (sum->b + half) / sum->cr, (sum->a + half) / sum->cr));
		iw_composite_line(dst + x, &pixel, 1, dst_alpha);
	}
}

/* InterpolateLine between two rows with their weights: each channel is the weighted sum shifted down 8, alpha 0xFF. */
static void iw_blit_interpolate_pair(uint32_t* out, const uint32_t* first, const uint32_t* second, uint32_t a1,
                                     uint32_t a2, int32_t count)
{
	int32_t x;

	for (x = 0; x < count; ++x)
	{
		const uint32_t c1 = first[x];
		const uint32_t c2 = second[x];
		out[x] = iw_word((iw_b0(c1) * a1 + iw_b0(c2) * a2) >> 8, (iw_b1(c1) * a1 + iw_b1(c2) * a2) >> 8,
		                 (iw_b2(c1) * a1 + iw_b2(c2) * a2) >> 8, 0xFF);
	}
}

/* InterpolateLine with the lookup tables: each output column mixes the two source columns that bracket it. */
static void iw_blit_interpolate_lookup(uint32_t* out, const uint32_t* line, const uint32_t* lookup_x,
                                       const uint32_t* lookup_diff, int32_t count)
{
	int32_t x;

	for (x = 0; x < count; ++x)
	{
		const uint32_t c1 = line[iw_loword(lookup_x[x])];
		const uint32_t c2 = line[iw_hiword(lookup_x[x])];
		const uint32_t a1 = iw_loword(lookup_diff[x]);
		const uint32_t a2 = iw_hiword(lookup_diff[x]);
		out[x] = iw_word((iw_b0(c1) * a1 + iw_b0(c2) * a2) >> 8, (iw_b1(c1) * a1 + iw_b1(c2) * a2) >> 8,
		                 (iw_b2(c1) * a1 + iw_b2(c2) * a2) >> 8, 0xFF);
	}
}

/* DrawImageNoScale and DrawImageNoScaleBlend: source and destination of equal size, one row at a time. */
static iw_status iw_draw_no_scale(iw_canvas* canvas, const iw_page* source, RECT dst, RECT src, int32_t width,
                                  int32_t height, bool blend, iw_arena* scratch)
{
	uint32_t* line = (uint32_t*)iw_arena_array(scratch, (size_t)width + 1, sizeof(uint32_t), 4);
	uint32_t* in = blend ? (uint32_t*)iw_arena_array(scratch, (size_t)width + 1, sizeof(uint32_t), 4) : NULL;
	int32_t y;

	if (line == NULL || (blend && in == NULL)) return IW_RESOURCE_LIMIT;
	for (y = 0; y < height; ++y)
	{
		if (blend)
		{
			iw_canvas_get_line(canvas, y + dst.top, dst.left, width, line);
			iw_page_read_straight_line(source, y + src.top, src.left, width, in);
			iw_composite_line(line, in, width, canvas->stores_alpha);
		}
		else
		{
			iw_page_render_line(source, y + src.top, src.left, width, line);
		}
		iw_canvas_set_line(canvas, y + dst.top, dst.left, width, line);
	}
	return IW_OK;
}

/* DrawImageScaleUp: the destination is narrower than the source, so each output row averages the source rows that fall in
   it (a walk over the rows) and the averaged row is written. dst is canvas-relative and clipped; src is the source
   rectangle; src_top is the source rectangle's top as the caller gave it. */
static iw_status iw_draw_shrink(iw_canvas* canvas, const iw_page* source, RECT dst, RECT src, int32_t src_top,
                                int32_t offset_y, int32_t height_in, int32_t height_out, bool blend,
                                int32_t size_src_cx, int32_t size_dst_cx, iw_arena* scratch)
{
	iw_sum* sums = (iw_sum*)iw_arena_array(scratch, (size_t)size_dst_cx, sizeof(iw_sum), _Alignof(iw_sum));
	uint32_t* line_in = (uint32_t*)iw_arena_array(scratch, (size_t)size_src_cx + 1, sizeof(uint32_t), 4);
	uint32_t* line_buffer = (uint32_t*)iw_arena_array(scratch, (size_t)size_dst_cx + 1, sizeof(uint32_t), 4);
	int32_t y_out = dst.top - offset_y;
	int32_t y_sum = height_out >> 1;
	int32_t yy = 0;

	if (sums == NULL || line_in == NULL || line_buffer == NULL) return IW_RESOURCE_LIMIT;
	while (yy < height_in)
	{
		int32_t count = 0;

		memset(sums, 0, (size_t)size_dst_cx * sizeof(iw_sum));
		y_sum += height_in;
		if (y_out >= dst.top && y_out < dst.bottom)
		{
			while (y_sum >= height_out)
			{
				if (blend)
				{
					int32_t x;
					iw_page_read_straight_line(source, yy + src_top, src.left, size_src_cx, line_in);
					for (x = 0; x < size_src_cx; ++x) line_in[x] = iw_premultiply(line_in[x]);
				}
				else
				{
					iw_page_render_line(source, yy + src_top, src.left, size_src_cx, line_in);
				}
				iw_blit_scale_down_line(sums, line_in, size_src_cx, size_dst_cx);
				++yy;
				++count;
				y_sum -= height_out;
			}
			if (count != 0)
			{
				if (blend)
				{
					iw_canvas_get_line(canvas, y_out, dst.left, size_dst_cx, line_buffer);
					iw_composite_sums(line_buffer, sums, size_dst_cx, canvas->stores_alpha);
				}
				else
				{
					iw_blit_render_scale_down_line(line_buffer, sums, size_dst_cx);
				}
				iw_canvas_set_line(canvas, y_out, dst.left, size_dst_cx, line_buffer);
			}
		}
		else
		{
			while (y_sum >= height_out)
			{
				++yy;
				y_sum -= height_out;
			}
		}
		++y_out;
	}
	return IW_OK;
}

/* One source row for DrawImageScaleDown (its readRow): converted to the output columns through the lookup tables. */
static void iw_enlarge_read_row(const iw_page* source, int32_t source_y, RECT src_in, int32_t width_in, int32_t inter_w,
                                const uint32_t* lookup_x, const uint32_t* lookup_diff, bool blend, uint32_t* line,
                                uint32_t* target)
{
	int32_t i;

	if (blend)
	{
		iw_page_read_straight_line(source, source_y + src_in.top, src_in.left, width_in, line);
		for (i = 0; i < width_in; ++i) line[i] = iw_premultiply(line[i]);
		for (i = 0; i < inter_w; ++i)
		{
			target[i] = iw_interpolate_alpha(line[iw_loword(lookup_x[i])], line[iw_hiword(lookup_x[i])],
			                                 iw_loword(lookup_diff[i]));
		}
	}
	else
	{
		iw_page_render_line(source, source_y + src_in.top, src_in.left, width_in, line);
		iw_blit_interpolate_lookup(target, line, lookup_x, lookup_diff, inter_w);
	}
}

/* DrawImageScaleDown: the destination is wider than the source, so each column interpolates between the two source
   columns that bracket it, and each row between the two source rows that bracket it. dst is the destination in canvas
   coordinates before clipping; the canvas clip bounds what is written. */
static iw_status iw_draw_enlarge(iw_canvas* canvas, const iw_page* source, RECT dst, RECT src_in, int32_t width_in,
                                 int32_t width_out, int32_t height_in, int32_t height_out, bool blend,
                                 int32_t size_dst_cx, iw_arena* scratch)
{
	const RECT clip = canvas->clip;
	RECT image;
	RECT inter;
	int32_t inter_w;
	int32_t inter_h;
	uint32_t* line_in;
	uint32_t* line_buffer;
	uint32_t* lookup_x;
	uint32_t* lookup_diff;
	uint32_t* line_not_scaled;
	uint32_t* first;
	uint32_t* second;
	int32_t xx;
	int32_t x;
	int32_t x_src_line = 0;
	int32_t x_src_line_last = 0;
	int32_t y;
	int32_t y_src_line = 0;
	int32_t y_src_line_last = 0;
	int32_t yy;

	image.left = dst.left - clip.left;
	image.top = dst.top - clip.top;
	if (!iw_rect_intersect(dst, clip, &inter)) return IW_OK;
	inter.left -= clip.left;
	inter.right -= clip.left;
	inter.top -= clip.top;
	inter.bottom -= clip.top;
	inter_w = inter.right - inter.left;
	inter_h = inter.bottom - inter.top;
	if (inter_w <= 0 || inter_h <= 0) return IW_OK;

	line_in = (uint32_t*)iw_arena_array(scratch, (size_t)size_dst_cx + 1, sizeof(uint32_t), 4);
	line_buffer = (uint32_t*)iw_arena_array(scratch, (size_t)size_dst_cx + 1, sizeof(uint32_t), 4);
	lookup_x = (uint32_t*)iw_arena_array(scratch, (size_t)inter_w + 1, sizeof(uint32_t), 4);
	lookup_diff = (uint32_t*)iw_arena_array(scratch, (size_t)inter_w + 1, sizeof(uint32_t), 4);
	line_not_scaled = (uint32_t*)iw_arena_array(scratch, (size_t)width_in + 1, sizeof(uint32_t), 4);
	first = (uint32_t*)iw_arena_array(scratch, (size_t)inter_w + 1, sizeof(uint32_t), 4);
	second = (uint32_t*)iw_arena_array(scratch, (size_t)inter_w + 1, sizeof(uint32_t), 4);
	if (line_in == NULL || line_buffer == NULL || lookup_x == NULL || lookup_diff == NULL || line_not_scaled == NULL ||
	    first == NULL || second == NULL)
	{
		return IW_RESOURCE_LIMIT;
	}

	/* The columns: where each output column falls between two source columns, and the weights of the pair. */
	xx = image.left;
	x = width_out / 2;
	for (; xx < 0; xx++)
	{
		x -= width_in;
		if (x < width_in)
		{
			x_src_line_last = x_src_line;
			x += width_out;
			if (width_in - 1 > x_src_line) x_src_line++;
		}
	}
	for (xx = 0; xx < inter_w; xx++)
	{
		int32_t strength1;

		x -= width_in;
		strength1 = iw_clamp_255(iw_mul_div(width_out - x, 255, width_out));
		lookup_diff[xx] = iw_makelong((uint32_t)strength1, (uint32_t)(255 - strength1));
		lookup_x[xx] = iw_makelong((uint32_t)x_src_line, (uint32_t)x_src_line_last);
		while (x < width_in)
		{
			x_src_line_last = x_src_line;
			x += width_out;
			if (width_in - 1 > x_src_line) x_src_line++;
		}
	}

	/* The rows: the walk to the first visible row, then the two source rows that bracket each output row. */
	y = height_out / 2;
	yy = image.top;
	for (; yy < 0; yy++)
	{
		y -= height_in;
		while (y < height_in)
		{
			y_src_line_last = y_src_line;
			y += height_out;
			if (height_in - 1 > y_src_line) y_src_line++;
		}
	}

	iw_enlarge_read_row(source, y_src_line, src_in, width_in, inter_w, lookup_x, lookup_diff, blend, line_not_scaled,
	                    first);
	iw_enlarge_read_row(source, y_src_line_last, src_in, width_in, inter_w, lookup_x, lookup_diff, blend,
	                    line_not_scaled, second);

	for (yy = 0; yy < inter_h; yy++)
	{
		int32_t strength1;
		int32_t column;

		y -= height_in;
		strength1 = iw_clamp_255(iw_mul_div(height_out - y, 0xFF, height_out));

		if (blend)
		{
			for (column = 0; column < inter_w; ++column)
			{
				line_in[column] = iw_unpremultiply_straight(
					iw_interpolate_alpha(first[column], second[column], (uint32_t)strength1));
			}
			iw_canvas_get_line(canvas, yy + inter.top, inter.left, inter_w, line_buffer);
			iw_composite_line(line_buffer, line_in, inter_w, canvas->stores_alpha);
		}
		else
		{
			iw_blit_interpolate_pair(line_buffer, first, second, (uint32_t)strength1, (uint32_t)(255 - strength1),
			                         inter_w);
		}

		if (y < height_in)
		{
			const int32_t previous = y_src_line;
			uint32_t* swap;

			while (y < height_in)
			{
				y_src_line_last = y_src_line;
				y += height_out;
				if (height_in - 1 > y_src_line) y_src_line++;
			}
			if (y_src_line_last == previous)
			{
				swap = first;
				first = second;
				second = swap;
				iw_enlarge_read_row(source, y_src_line, src_in, width_in, inter_w, lookup_x, lookup_diff, blend,
				                    line_not_scaled, first);
			}
			else
			{
				iw_enlarge_read_row(source, y_src_line, src_in, width_in, inter_w, lookup_x, lookup_diff, blend,
				                    line_not_scaled, first);
				iw_enlarge_read_row(source, y_src_line_last, src_in, width_in, inter_w, lookup_x, lookup_diff, blend,
				                    line_not_scaled, second);
			}
		}
		iw_canvas_set_line(canvas, yy + inter.top, inter.left, inter_w, line_buffer);
	}
	return IW_OK;
}

/* RenderImage::DrawImage: dst_in is in canvas coordinates and src_in in the source page's. The legacy's four paths are
   chosen by the sizes: no scale, shrink in x (with the rows averaged), enlarge in x (interpolated). */
static iw_status iw_draw_core(iw_canvas* canvas, const iw_page* source, RECT dst_in, RECT src_in, iw_arena* scratch)
{
	const int32_t width_in = src_in.right - src_in.left;
	const int32_t height_in = src_in.bottom - src_in.top;
	const int32_t width_out = dst_in.right - dst_in.left;
	const int32_t height_out = dst_in.bottom - dst_in.top;
	const bool blend = iw_page_has_source_alpha(source);
	const RECT clip = canvas->clip;
	RECT dst;
	RECT src;
	int32_t offset_x;
	int32_t offset_y;
	int32_t size_dst_cx;
	int32_t size_src_cx;
	int32_t size_src_cy;

	if (width_in <= 0 || height_in <= 0 || width_out <= 0 || height_out <= 0) return IW_OK;
	if (!iw_rect_intersect(dst_in, clip, &dst)) return IW_OK;
	offset_x = dst.left - dst_in.left;
	offset_y = dst.top - dst_in.top;
	src.left = iw_mul_div(offset_x, width_in, width_out) + src_in.left;
	src.top = iw_mul_div(offset_y, height_in, height_out) + src_in.top;
	src.right = iw_mul_div(dst.right - dst_in.left, width_in, width_out) + src_in.left;
	src.bottom = iw_mul_div(dst.bottom - dst_in.top, height_in, height_out) + src_in.top;

	dst.left -= clip.left;
	dst.right -= clip.left;
	dst.top -= clip.top;
	dst.bottom -= clip.top;
	size_dst_cx = dst.right - dst.left;
	size_src_cx = src.right - src.left;
	size_src_cy = src.bottom - src.top;

	if (width_out == width_in && height_out == height_in)
	{
		return iw_draw_no_scale(canvas, source, dst, src, size_src_cx, size_src_cy, blend, scratch);
	}
	if (width_out < width_in)
	{
		return iw_draw_shrink(canvas, source, dst, src, src_in.top, offset_y, height_in, height_out, blend, size_src_cx,
		                      size_dst_cx, scratch);
	}
	return iw_draw_enlarge(canvas, source, dst_in, src_in, width_in, width_out, height_in, height_out, blend,
	                       size_dst_cx, scratch);
}

iw_status iw_render_to_page(iw_page* canvas_page, const iw_page* source, RECT destination, RECT source_rect,
                            iw_arena* scratch)
{
	iw_canvas canvas;
	iw_arena_mark mark = iw_arena_save(scratch);
	iw_status status;

	canvas.clip.left = canvas_page->left;
	canvas.clip.top = canvas_page->top;
	canvas.clip.right = canvas_page->left + canvas_page->width;
	canvas.clip.bottom = canvas_page->top + canvas_page->height;
	canvas.stores_alpha = iw_format_has_alpha(canvas_page->format);
	canvas.page = canvas_page;
	canvas.words = NULL;
	canvas.words_stride = 0;
	status = iw_draw_core(&canvas, source, destination, source_rect, scratch);
	iw_arena_restore(scratch, mark);
	return status;
}

/* CImageBitmapInfoHeader: the page's header and colour table, as StretchDIBits reads them. */
static void iw_bitmap_info_make(const iw_page* page, iw_bitmap_info* info)
{
	const uint32_t entries = iw_palette_entries(page->format);
	uint32_t i;

	memset(info, 0, sizeof *info);
	info->header.biSize = sizeof(BITMAPINFOHEADER);
	info->header.biWidth = page->width;
	info->header.biHeight = page->height;
	info->header.biPlanes = 1;
	info->header.biCompression = BI_RGB;
	info->header.biSizeImage = (DWORD)((uint64_t)page->stride * (uint64_t)(uint32_t)page->height);
	info->header.biClrUsed = entries;
	switch (page->format)
	{
	case IW_PF_PALETTE1: info->header.biBitCount = 1; break;
	case IW_PF_PALETTE2: info->header.biBitCount = 2; break;
	case IW_PF_PALETTE4: info->header.biBitCount = 4; break;
	case IW_PF_PALETTE8:
	case IW_PF_PALETTE8_ALPHA:
	case IW_PF_GRAY8: info->header.biBitCount = 8; break;
	case IW_PF_24: info->header.biBitCount = 24; break;
	default: info->header.biBitCount = 32; break;
	}
	if (entries != 0)
	{
		for (i = 0; i < entries; ++i) info->colors[i] = page->palette[i];
		return;
	}
	switch (page->format)
	{
	case IW_PF_GRAY8:
		for (i = 0; i < 256; ++i) info->colors[i] = iw_word(i, i, i, 0);
		info->header.biClrUsed = 256;
		break;
	case IW_PF_555:
		info->colors[0] = 0x00007C00u;
		info->colors[1] = 0x000003E0u;
		info->colors[2] = 0x0000001Fu;
		info->header.biBitCount = 16;
		info->header.biCompression = BI_BITFIELDS;
		break;
	case IW_PF_565:
		info->colors[0] = 0x0000F800u;
		info->colors[1] = 0x000007E0u;
		info->colors[2] = 0x0000001Fu;
		info->header.biBitCount = 16;
		info->header.biCompression = BI_BITFIELDS;
		break;
	case IW_PF_32:
	case IW_PF_32_ALPHA:
		info->colors[0] = 0x00FF0000u;
		info->colors[1] = 0x0000FF00u;
		info->colors[2] = 0x000000FFu;
		info->header.biBitCount = 32;
		info->header.biCompression = BI_BITFIELDS;
		break;
	default: break;
	}
}

/* The composite branch of DrawToDC: a DIB of the visible destination is filled with the page's background, the page is
   drawn over it, and the result is copied to dc. */
static void iw_draw_composite(HDC dc, const iw_page* page, RECT destination, RECT drawn)
{
	const int32_t width = drawn.right - drawn.left;
	const int32_t height = drawn.bottom - drawn.top;
	const size_t count = (size_t)width * (size_t)height;
	const uint32_t bg = page->background;
	const uint32_t fill = iw_word(iw_b2(bg), iw_b1(bg), iw_b0(bg), iw_b3(bg));
	BITMAPINFO info;
	HDC memory;
	HBITMAP bitmap;
	HGDIOBJ previous;
	void* bits = NULL;
	iw_canvas canvas;
	iw_arena scratch;
	RECT source;
	size_t i;

	memset(&info, 0, sizeof info);
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = width;
	info.bmiHeader.biHeight = -height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;

	memory = CreateCompatibleDC(dc);
	if (memory == NULL) return;
	bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	if (bitmap == NULL || bits == NULL)
	{
		if (bitmap != NULL) DeleteObject(bitmap);
		DeleteDC(memory);
		return;
	}
	previous = SelectObject(memory, bitmap);

	for (i = 0; i < count; ++i) ((uint32_t*)bits)[i] = fill;
	canvas.clip = drawn;
	canvas.stores_alpha = false;
	canvas.page = NULL;
	canvas.words = (uint32_t*)bits;
	canvas.words_stride = (size_t)width;
	source.left = 0;
	source.top = 0;
	source.right = page->width;
	source.bottom = page->height;

	iw_arena_init_growable(&scratch, IW_RENDER_SCRATCH_CHUNK);
	(void)iw_draw_core(&canvas, page, destination, source, &scratch);
	iw_arena_free(&scratch);

	BitBlt(dc, drawn.left, drawn.top, width, height, memory, 0, 0, SRCCOPY);
	SelectObject(memory, previous);
	DeleteObject(bitmap);
	DeleteDC(memory);
}

static void iw_draw_page_internal(HDC dc, const iw_page* page, RECT destination, bool placeholder)
{
	RECT clip = {0, 0, 0, 0};
	RECT drawn;
	RECT source;
	int32_t width_dst;
	int32_t height_dst;
	int32_t width_src;
	int32_t height_src;
	const int32_t width_in = destination.right - destination.left;
	const int32_t height_in = destination.bottom - destination.top;
	int32_t old_mode;
	int32_t mode;
	iw_bitmap_info info;
	LONG adjusted_top;

	(void)GetClipBox(dc, &clip);
	if (iw_rect_empty(clip))
	{
		drawn = destination;
	}
	else
	{
		(void)iw_rect_intersect(clip, destination, &drawn);
	}
	if (width_in <= 0 || height_in <= 0) return;

	source.left = iw_mul_div(drawn.left - destination.left, page->width, width_in);
	source.top = iw_mul_div(drawn.top - destination.top, page->height, height_in);
	source.right = iw_mul_div(drawn.right - destination.left, page->width, width_in);
	source.bottom = iw_mul_div(drawn.bottom - destination.top, page->height, height_in);

	width_dst = drawn.right - drawn.left;
	height_dst = drawn.bottom - drawn.top;
	width_src = source.right - source.left;
	height_src = source.bottom - source.top;
	if (width_dst < 1 || height_dst < 1) return;

	mode = COLORONCOLOR;
	if (width_src > width_dst && height_src > height_dst &&
	    (int64_t)width_src * (int64_t)height_src < IW_RENDER_HALFTONE_PIXELS)
	{
		mode = HALFTONE;
	}
	old_mode = SetStretchBltMode(dc, mode);
	if (mode == HALFTONE) SetBrushOrgEx(dc, 0, 0, NULL);

	if ((placeholder && (width_in > page->width || height_in > page->height)) || iw_format_has_alpha(page->format) ||
	    (page->flags & IW_PAGE_HAS_TRANSPARENT) != 0)
	{
		iw_draw_composite(dc, page, destination, drawn);
	}
	else
	{
		iw_bitmap_info_make(page, &info);
		adjusted_top = source.top;
		if (info.header.biHeight > 0) adjusted_top = info.header.biHeight - source.bottom;
		StretchDIBits(dc, drawn.left, drawn.top, width_dst, height_dst, source.left, adjusted_top, width_src,
		              height_src, page->bits, (BITMAPINFO*)&info, DIB_RGB_COLORS, SRCCOPY);
	}
	SetStretchBltMode(dc, old_mode);
}

void iw_draw_page(HDC dc, const iw_page* page, RECT destination)
{
	iw_draw_page_internal(dc, page, destination, false);
}

void iw_draw_placeholder(HDC dc, const iw_page* page, RECT destination)
{
	iw_draw_page_internal(dc, page, destination, true);
}

void iw_draw_image(HDC dc, const iw_image* image, RECT destination)
{
	if (image->page_count == 0) return;
	iw_draw_page(dc, &image->pages[0], destination);
}
