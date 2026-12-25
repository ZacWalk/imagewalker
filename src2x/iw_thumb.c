/* ImageWalker 2.0, 2.2 and 2.3 in C: thumbnails, previews and a folder's two thumbnail pools (WP4).

   A thumbnail is the legacy's ImageStreamThumbnailCore (ImagingStreams.h). Each source row becomes 32-bit words
   (Convert*to32), its samples are summed into the output columns they fall in (ToSums), and an output row is packed once
   the walk has passed it: SumLineTo32 for 32-bit output, SumLineTo16 for 15-bit. A picture that fits its box keeps its
   pixels, and a format a slot cannot hold is expanded to 32-bit. The legacy never applies the flags or background of a
   thumbnail's source to its page (its _dwPageFlags is only set), so a scaled thumbnail has no flags and the default
   background, and only a picture that passes through keeps its flags. */

#include "iw_folder.h"
#include "iw_image.h"

#include <stdint.h>
#include <string.h>

#define IW_THUMB_DIVISOR 0x1000
#define IW_PREVIEW_DIVISOR 0x8000
#define IW_THUMB_DEFAULT_BACKGROUND 0xFFFFFFFFu
#define IW_THUMB_KEPT_FLAGS                                                                                            \
	(IW_PAGE_HAS_BACKGROUND | IW_PAGE_HAS_TRANSPARENT | IW_PAGE_HAS_TIME_DELAY | IW_PAGE_DISPOSAL_MASK)
#define IW_THUMB_BOX_TEXT "Invalid thumbnail dimensions."
#define IW_THUMB_MEMORY_TEXT "The thumbnail buffers exceed the memory limit."

/* The legacy's RGBSUM: the samples of one output column. r, g and b sum the colour of the samples counted in c, and a sums
   the alpha of the samples that have any, counted over every sample in ac. */
typedef struct iw_rgbsum
{
	uint32_t r;
	uint32_t g;
	uint32_t b;
	uint32_t c;
	uint32_t a;
	uint32_t ac;
} iw_rgbsum;

/* One thumbnail being summed: the source page, the sizes, the output slot and the walk's position. */
typedef struct iw_thumb_job
{
	const iw_page* page;
	int32_t cx_in;
	int32_t cy_in;
	int32_t cx_out;
	int32_t cy_out;
	bool wide;
	iw_rgbsum* sums;
	uint32_t* line;
	uint8_t* out_line;
	uint8_t* slot;
	uint32_t stride;
	int32_t last_y_out;
	int32_t max_y_in;
} iw_thumb_job;

static bool iw_thumb_needs(const iw_page* page, const iw_thumb_request* request)
{
	return request->box_width < page->width || request->box_height < page->height;
}

/* ChannelAverage with rounding: (sum + count / 2) / count, clamped to a byte; 0 when nothing was counted. */
static uint32_t iw_thumb_average(uint32_t sum, uint32_t count)
{
	return iw_channel_average(sum, count, true);
}

/* SumLineTo32: each output pixel is its averaged colour and alpha, in the page's byte order. */
static void iw_thumb_sum_to_32(uint8_t* out, const iw_rgbsum* sums, int32_t count)
{
	int32_t x;

	for (x = 0; x < count; ++x)
	{
		const iw_rgbsum* sum = &sums[x];

		out[0] = (uint8_t)iw_thumb_average(sum->r, sum->c);
		out[1] = (uint8_t)iw_thumb_average(sum->g, sum->c);
		out[2] = (uint8_t)iw_thumb_average(sum->b, sum->c);
		out[3] = (uint8_t)iw_thumb_average(sum->a, sum->ac);
		out += 4;
	}
}

/* The 15-bit pixel of one column: each channel's floor average, its top five bits. */
static uint32_t iw_thumb_555_of(const iw_rgbsum* sum, uint32_t divisor)
{
	return (((sum->r / divisor) >> 3) & 0x1Fu) | ((((sum->g / divisor) >> 3) & 0x1Fu) << 5) |
	       ((((sum->b / divisor) >> 3) & 0x1Fu) << 10);
}

static uint32_t iw_thumb_divisor(const iw_rgbsum* sum)
{
	return sum->c > 1 ? sum->c : 1;
}

/* SumLineTo16: two 15-bit pixels to a word, the first in the low half, and an odd last column on its own. */
static void iw_thumb_sum_to_16(uint8_t* out, const iw_rgbsum* sums, int32_t count)
{
	int32_t x = 0;

	for (; x + 1 < count; x += 2)
	{
		const uint32_t first = iw_thumb_555_of(&sums[x], iw_thumb_divisor(&sums[x]));
		const uint32_t second = iw_thumb_555_of(&sums[x + 1], iw_thumb_divisor(&sums[x + 1]));
		const uint32_t word = first | (second << 16);

		out[0] = (uint8_t)word;
		out[1] = (uint8_t)(word >> 8);
		out[2] = (uint8_t)(word >> 16);
		out[3] = (uint8_t)(word >> 24);
		out += 4;
	}
	if (x < count)
	{
		const uint32_t value = iw_thumb_555_of(&sums[x], iw_thumb_divisor(&sums[x]));

		out[0] = (uint8_t)value;
		out[1] = (uint8_t)(value >> 8);
	}
}

/* ToSums. The high-quality walk (wide) counts a sample's colour only when it has alpha, and its alpha over every sample. The
   other walk takes every sample's colour when it is the first source row of its output row (first_y), and otherwise one
   sample per output column, the one at the column's start. Both step through the output columns with the legacy's DDA. */
static void iw_thumb_to_sums(iw_rgbsum* sums, const uint32_t* line, int32_t cx_out, int32_t cx_in, bool wide,
                             bool first_y)
{
	iw_rgbsum* sum = sums;
	iw_rgbsum* sum_end = sums + cx_out;
	int64_t x = (int64_t)(cx_out >> 1) + cx_in;
	int32_t i;

	if (wide)
	{
		for (i = 0; i < cx_in; ++i)
		{
			const uint32_t color = line[i];
			const uint32_t alpha = iw_b3(color);

			IW_CHECK(sum < sum_end);
			if (alpha != 0)
			{
				sum->r += iw_b0(color);
				sum->g += iw_b1(color);
				sum->b += iw_b2(color);
				sum->c++;
				sum->a += alpha;
			}
			sum->ac++;
			x -= cx_out;
			if (x < cx_out)
			{
				++sum;
				x += cx_in;
			}
		}
	}
	else if (first_y)
	{
		for (i = 0; i < cx_in; ++i)
		{
			const uint32_t color = line[i];

			IW_CHECK(sum < sum_end);
			sum->r += iw_b0(color);
			sum->g += iw_b1(color);
			sum->b += iw_b2(color);
			sum->c++;
			x -= cx_out;
			if (x < cx_out)
			{
				++sum;
				x += cx_in;
			}
		}
	}
	else
	{
		for (i = 0; i < cx_out; ++i)
		{
			const int32_t xx = (int32_t)(((int64_t)i * cx_in) / cx_out);
			const uint32_t color = line[xx];

			sums[i].r += iw_b0(color);
			sums[i].g += iw_b1(color);
			sums[i].b += iw_b2(color);
			sums[i].c++;
		}
	}
}

/* Convert*to32 for one source row (row y from the top): palette indexes take the palette colour, opaque except in a
   PALETTE8_ALPHA; grey is opaque; 15 and 16-bit pixels widen with plain shifts; 24-bit takes its bytes in place; and 32-bit
   words are read as they are, alpha included. */
static void iw_thumb_convert_row(const iw_page* page, int32_t y, uint32_t* out)
{
	const uint8_t* row = iw_page_row(page, y);
	const uint32_t* palette = page->palette;
	int32_t x;

	switch (page->format)
	{
	case IW_PF_PALETTE1:
		for (x = 0; x < page->width; ++x)
		{
			const uint32_t index = (row[x >> 3] >> (7 - (x & 7))) & 1u;
			out[x] = palette[index] | 0xFF000000u;
		}
		break;
	case IW_PF_PALETTE2:
		for (x = 0; x < page->width; ++x)
		{
			const uint32_t index = (row[x >> 2] >> (6 - 2 * (x & 3))) & 3u;
			out[x] = palette[index] | 0xFF000000u;
		}
		break;
	case IW_PF_PALETTE4:
		for (x = 0; x < page->width; ++x)
		{
			const uint32_t index = (x & 1) ? (row[x >> 1] & 0x0Fu) : (row[x >> 1] >> 4);
			out[x] = palette[index] | 0xFF000000u;
		}
		break;
	case IW_PF_PALETTE8:
		for (x = 0; x < page->width; ++x) out[x] = palette[row[x]] | 0xFF000000u;
		break;
	case IW_PF_PALETTE8_ALPHA:
		for (x = 0; x < page->width; ++x) out[x] = palette[row[x]];
		break;
	case IW_PF_GRAY8:
		for (x = 0; x < page->width; ++x)
		{
			const uint32_t c = row[x];
			out[x] = iw_word(c, c, c, 0xFFu);
		}
		break;
	case IW_PF_555:
	case IW_PF_565:
		for (x = 0; x < page->width; ++x)
		{
			const uint32_t v = (uint32_t)row[2 * x] | ((uint32_t)row[2 * x + 1] << 8);
			out[x] = page->format == IW_PF_555 ? iw_word_from_555(v) : iw_word_from_565(v);
		}
		break;
	case IW_PF_24:
		for (x = 0; x + 1 < page->width; ++x)
		{
			uint32_t word;

			memcpy(&word, row + 3 * (size_t)x, sizeof word);
			out[x] = (word & 0x00FFFFFFu) | 0xFF000000u;
		}
		if (page->width > 0)
		{
			x = page->width - 1;
			out[x] = iw_word(row[3 * x], row[3 * x + 1], row[3 * x + 2], 0xFFu);
		}
		break;
	case IW_PF_32:
	case IW_PF_32_ALPHA: memcpy(out, row, (size_t)page->width * sizeof(uint32_t)); break;
	default: IW_CHECK(0); break;
	}
}

/* MoveSumToPage: packs output rows up to limit, in order, into the slot. Rows are stored bottom-up, as the page is. */
static void iw_thumb_move(iw_thumb_job* job, int32_t limit)
{
	while (job->last_y_out < limit)
	{
		const int32_t row = ++job->last_y_out;
		const iw_rgbsum* sums = job->sums + (size_t)job->cx_out * (size_t)row;

		memset(job->out_line, 0, job->stride);
		if (job->wide) iw_thumb_sum_to_32(job->out_line, sums, job->cx_out);
		else iw_thumb_sum_to_16(job->out_line, sums, job->cx_out);
		memcpy(job->slot + (size_t)job->stride * (size_t)(job->cy_out - 1 - row), job->out_line, job->stride);
	}
}

/* The thumbnail's size in the box: the legacy's scale s, the smaller of the two MulDiv ratios on 0x1000, applied to both
   sides and clamped to at least a pixel and at most the box. */
static void iw_thumb_output_size(const iw_page* page, int32_t box_width, int32_t box_height, int32_t* cx_out,
                                 int32_t* cy_out)
{
	const int32_t sy = iw_mul_div(box_height < page->height ? box_height : page->height, IW_THUMB_DIVISOR,
	                              page->height);
	const int32_t sx = iw_mul_div(box_width < page->width ? box_width : page->width, IW_THUMB_DIVISOR, page->width);
	const int32_t s = sy < sx ? sy : sx;
	int32_t cx = iw_mul_div(page->width, s, IW_THUMB_DIVISOR);
	int32_t cy = iw_mul_div(page->height, s, IW_THUMB_DIVISOR);

	if (cx < 1) cx = 1;
	if (cy < 1) cy = 1;
	if (cx > box_width) cx = box_width;
	if (cy > box_height) cy = box_height;
	*cx_out = cx;
	*cy_out = cy;
}

/* A palette picture keeps its palette in a slot only when the 32-bit slot of the box holds its pixel rows and its palette. */
static bool iw_thumb_palette_fits(const iw_page* page, const iw_thumb_request* request)
{
	size_t slot_bytes;
	uint32_t stride;
	size_t need;

	if (!iw_thumb_slot_bytes(IW_THUMB_POOL_32, request->box_width, request->box_height, &slot_bytes)) return false;
	if (!iw_storage_width(page->format, page->width, &stride)) return false;
	need = ((size_t)stride * (size_t)page->height + 3u) & ~(size_t)3u;
	need += (size_t)iw_palette_entries(page->format) * sizeof(uint32_t);
	return need <= slot_bytes;
}

/* for_slot: the plan is for a folder's slot, where a palette picture that does not fit is expanded; a preview keeps every
   format. */
static iw_status iw_thumb_plan_page(const iw_page* page, const iw_thumb_request* request, bool for_slot,
                                    iw_thumb_shape* shape, iw_error* error)
{
	int32_t cx_out;
	int32_t cy_out;

	if (request->box_width <= 0 || request->box_height <= 0 || page->width <= 0 || page->height <= 0)
	{
		iw_error_set(error, IW_FAILED, IW_THUMB_BOX_TEXT);
		return IW_FAILED;
	}
	if (iw_thumb_needs(page, request))
	{
		iw_thumb_output_size(page, request->box_width, request->box_height, &cx_out, &cy_out);
		shape->format = iw_format_has_alpha(page->format) ? IW_PF_32_ALPHA
		                : request->high_quality           ? IW_PF_32
		                                                  : IW_PF_555;
		shape->width = cx_out;
		shape->height = cy_out;
		shape->flags = 0;
		shape->background = IW_THUMB_DEFAULT_BACKGROUND;
		shape->transparent = 0;
	}
	else
	{
		iw_pixel_format format = page->format;

		if (for_slot && iw_palette_entries(format) != 0 && !iw_thumb_palette_fits(page, request))
		{
			format = iw_page_has_source_alpha(page) ? IW_PF_32_ALPHA : IW_PF_32;
		}
		shape->format = format;
		shape->width = page->width;
		shape->height = page->height;
		shape->flags = page->flags & IW_THUMB_KEPT_FLAGS;
		shape->background = (page->flags & IW_PAGE_HAS_BACKGROUND) ? page->background : IW_THUMB_DEFAULT_BACKGROUND;
		shape->transparent = iw_palette_entries(format) != 0 ? page->transparent : 0;
	}
	if (!iw_storage_width(shape->format, shape->width, &shape->stride))
	{
		iw_error_set(error, IW_FAILED, IW_THUMB_BOX_TEXT);
		return IW_FAILED;
	}
	shape->pool = (shape->format == IW_PF_555 || shape->format == IW_PF_565 || shape->format == IW_PF_GRAY8)
	                  ? IW_THUMB_POOL_555
	                  : IW_THUMB_POOL_32;
	return IW_OK;
}

static iw_status iw_thumb_render_scaled(const iw_page* page, const iw_thumb_request* request,
                                        const iw_thumb_shape* shape, iw_slice_u8 slot, iw_arena* scratch,
                                        iw_error* error)
{
	const iw_arena_mark mark = iw_arena_save(scratch);
	const bool wide = iw_format_has_alpha(page->format) || request->high_quality;
	iw_thumb_job job;
	int32_t cx_out;
	int32_t cy_out;
	int32_t y;
	uint64_t count;

	iw_thumb_output_size(page, request->box_width, request->box_height, &cx_out, &cy_out);
	count = (uint64_t)cx_out * (uint64_t)cy_out;
	if (count > IW_PAGE_MAX_BYTES / sizeof(iw_rgbsum))
	{
		iw_error_set(error, IW_RESOURCE_LIMIT, IW_THUMB_MEMORY_TEXT);
		return IW_RESOURCE_LIMIT;
	}

	job.sums = (iw_rgbsum*)iw_arena_array(scratch, (size_t)count, sizeof(iw_rgbsum), _Alignof(iw_rgbsum));
	job.line = (uint32_t*)iw_arena_array(scratch, (size_t)page->width, sizeof(uint32_t), _Alignof(uint32_t));
	job.out_line = (uint8_t*)iw_arena_array(scratch, shape->stride, 1, _Alignof(uint32_t));
	if (job.sums == NULL || job.line == NULL || job.out_line == NULL)
	{
		iw_arena_restore(scratch, mark);
		iw_error_set(error, IW_RESOURCE_LIMIT, IW_THUMB_MEMORY_TEXT);
		return IW_RESOURCE_LIMIT;
	}

	job.page = page;
	job.cx_in = page->width;
	job.cy_in = page->height;
	job.cx_out = cx_out;
	job.cy_out = cy_out;
	job.wide = wide;
	job.slot = slot.p;
	job.stride = shape->stride;
	job.last_y_out = -1;
	job.max_y_in = -1;

	for (y = 0; y < job.cy_in; ++y)
	{
		const int64_t scaled = (int64_t)y * cy_out;
		const int32_t y_out = (int32_t)(scaled / job.cy_in);
		const bool first_row = (scaled % job.cy_in) == 0;

		iw_thumb_convert_row(page, y, job.line);
		iw_thumb_to_sums(job.sums + (size_t)cx_out * (size_t)y_out, job.line, cx_out, job.cx_in, wide, first_row);
		if (y_out > job.max_y_in) job.max_y_in = y_out;
		if (job.last_y_out < y_out - 1) iw_thumb_move(&job, y_out - 1);
	}
	iw_thumb_move(&job, job.max_y_in >= 0 ? job.max_y_in : cy_out - 1);

	iw_arena_restore(scratch, mark);
	return IW_OK;
}

/* The bytes a slot needs for a plan: its pixel rows, and for a palette picture its palette after them. */
static size_t iw_thumb_slot_need(const iw_thumb_shape* shape)
{
	const size_t entries = iw_palette_entries(shape->format);

	if (entries == 0) return (size_t)shape->stride * (size_t)shape->height;
	return iw_thumb_palette_offset(shape) + entries * sizeof(uint32_t);
}

/* A picture that fits its box: its rows as they are when the format is the slot's, else converted to 32-bit words. */
static void iw_thumb_render_as_is(const iw_page* page, const iw_thumb_shape* shape, iw_slice_u8 slot, iw_arena* scratch)
{
	const bool copy = page->format == shape->format;
	const iw_arena_mark mark = iw_arena_save(scratch);
	uint32_t* line = copy ? NULL : (uint32_t*)iw_arena_array(scratch, (size_t)page->width, sizeof(uint32_t), 4);
	int32_t y;

	for (y = 0; y < page->height; ++y)
	{
		uint8_t* dst = slot.p + (size_t)shape->stride * (size_t)(shape->height - 1 - y);

		if (copy)
		{
			memcpy(dst, iw_page_row(page, y), shape->stride);
		}
		else
		{
			iw_thumb_convert_row(page, y, line);
			memcpy(dst, line, shape->stride);
		}
	}
	if (copy && iw_palette_entries(page->format) != 0)
	{
		memcpy(slot.p + iw_thumb_palette_offset(shape), page->palette,
		       (size_t)iw_palette_entries(page->format) * sizeof(uint32_t));
	}
	iw_arena_restore(scratch, mark);
}

static iw_status iw_thumb_render_page(const iw_page* page, const iw_thumb_request* request, const iw_thumb_shape* shape,
                                      iw_slice_u8 slot, iw_arena* scratch, iw_error* error)
{
	iw_thumb_shape plan;
	iw_status status = iw_thumb_plan_page(page, request, true, &plan, error);

	if (status != IW_OK) return status;
	if (plan.pool != shape->pool || plan.format != shape->format || plan.width != shape->width ||
	    plan.height != shape->height || plan.stride != shape->stride)
	{
		iw_error_set(error, IW_FAILED, IW_THUMB_BOX_TEXT);
		return IW_FAILED;
	}
	if (slot.len < iw_thumb_slot_need(shape))
	{
		iw_error_set(error, IW_RESOURCE_LIMIT, IW_THUMB_MEMORY_TEXT);
		return IW_RESOURCE_LIMIT;
	}
	if (iw_thumb_needs(page, request)) return iw_thumb_render_scaled(page, request, shape, slot, scratch, error);
	iw_thumb_render_as_is(page, shape, slot, scratch);
	return IW_OK;
}

iw_status iw_thumb_plan(const iw_image* source, const iw_thumb_request* request, iw_thumb_shape* shape, iw_error* error)
{
	if (source == NULL || source->page_count == 0)
	{
		iw_error_set(error, IW_FAILED, "");
		return IW_FAILED;
	}
	return iw_thumb_plan_page(&source->pages[0], request, true, shape, error);
}

iw_status iw_thumb_render(const iw_image* source, const iw_thumb_request* request, const iw_thumb_shape* shape,
                          iw_slice_u8 slot, iw_arena* scratch, iw_error* error)
{
	if (source == NULL || source->page_count == 0)
	{
		iw_error_set(error, IW_FAILED, "");
		return IW_FAILED;
	}
	return iw_thumb_render_page(&source->pages[0], request, shape, slot, scratch, error);
}

iw_page iw_thumb_page(const iw_thumb_shape* shape, iw_slice_u8 slot)
{
	iw_page page;

	memset(&page, 0, sizeof page);
	page.format = shape->format;
	page.width = shape->width;
	page.height = shape->height;
	page.stride = shape->stride;
	page.bits = slot.p;
	page.bits_len = (size_t)shape->stride * (size_t)shape->height;
	page.flags = shape->flags;
	page.background = shape->background;
	page.transparent = shape->transparent;
	if (iw_palette_entries(shape->format) != 0)
	{
		page.palette = (uint32_t*)(slot.p + iw_thumb_palette_offset(shape));
	}
	return page;
}

/* A picture that fits a preview's box: its rows and palette, as they are. */
static void iw_thumb_copy_page(iw_page* dst, const iw_page* src)
{
	const size_t entries = iw_palette_entries(src->format);
	int32_t y;

	IW_CHECK(dst->stride == src->stride && dst->height == src->height);
	for (y = 0; y < src->height; ++y) memcpy(iw_page_row(dst, y), iw_page_row(src, y), src->stride);
	if (entries != 0) memcpy(dst->palette, src->palette, entries * sizeof(uint32_t));
}

/* CreatePreview: the box is first made to the picture's aspect ratio, from the bounding rectangle of its pages, and then
   every page is thumbnailed into the box. */
iw_status iw_create_preview(const iw_image* source, int32_t box_width, int32_t box_height, bool high_quality,
                            iw_arena* scratch, iw_image* out, iw_error* error)
{
	iw_thumb_request request;
	int32_t left = 0;
	int32_t top = 0;
	int32_t right = 0;
	int32_t bottom = 0;
	int32_t size_cx;
	int32_t size_cy;
	int32_t sx;
	int32_t sy;
	uint32_t i;

	if (source == NULL || out == NULL || source->page_count == 0 || box_width <= 0 || box_height <= 0) return IW_OK;

	for (i = 0; i < source->page_count; ++i)
	{
		const iw_page* page = &source->pages[i];

		if (i == 0 || page->left < left) left = page->left;
		if (i == 0 || page->top < top) top = page->top;
		if (i == 0 || page->left + page->width > right) right = page->left + page->width;
		if (i == 0 || page->top + page->height > bottom) bottom = page->top + page->height;
	}
	size_cx = right - left;
	size_cy = bottom - top;
	if (size_cx <= 0 || size_cy <= 0) return IW_OK;

	sx = iw_mul_div(box_width, IW_PREVIEW_DIVISOR, size_cx);
	sy = iw_mul_div(box_height, IW_PREVIEW_DIVISOR, size_cy);
	if (sy < sx)
	{
		const int32_t width = iw_mul_div(box_height, size_cx, size_cy);
		box_width = width < 1 ? 1 : width;
	}
	else
	{
		const int32_t height = iw_mul_div(box_width, size_cy, size_cx);
		box_height = height < 1 ? 1 : height;
	}

	request.box_width = box_width;
	request.box_height = box_height;
	request.high_quality = high_quality;
	for (i = 0; i < source->page_count; ++i)
	{
		iw_thumb_shape shape;
		iw_page page;
		iw_status status = iw_thumb_plan_page(&source->pages[i], &request, false, &shape, error);

		if (status != IW_OK) return status;
		status = iw_page_alloc(&out->arena, shape.format, 0, 0, shape.width, shape.height, &page);
		if (status != IW_OK)
		{
			iw_error_set(error, status, IW_THUMB_MEMORY_TEXT);
			return status;
		}
		if (iw_thumb_needs(&source->pages[i], &request))
		{
			status = iw_thumb_render_scaled(&source->pages[i], &request, &shape,
			                                iw_slice_u8_make(page.bits, page.bits_len), scratch, error);
		}
		else
		{
			iw_thumb_copy_page(&page, &source->pages[i]);
		}
		if (status != IW_OK) return status;
		page.flags = shape.flags;
		page.background = shape.background;
		page.transparent = shape.transparent;
		status = iw_image_append_page(out, &page);
		if (status != IW_OK)
		{
			iw_error_set(error, status, IW_THUMB_MEMORY_TEXT);
			return status;
		}
	}
	iw_image_size_from_pages(out);
	return IW_OK;
}

/* A folder's thumbnails: each pool's slots are the box at the pool's depth, and an item keeps only its slot index. */
bool iw_folder_thumbs_init(iw_folder_state* state, int32_t box_width, int32_t box_height)
{
	size_t bytes[IW_THUMB_POOL_COUNT];
	uint32_t pool;
	size_t i;

	iw_folder_thumbs_free(state);
	for (i = 0; i < state->item_count; ++i)
	{
		iw_item* item = &state->items[i];
		if (item->thumb_slot != IW_SLOT_NONE) item->flags |= IW_ITEM_THUMB_MISSING;
		item->thumb_slot = IW_SLOT_NONE;
		item->flags &= ~(uint32_t)IW_ITEM_LOADING;
	}
	for (pool = 0; pool < IW_THUMB_POOL_COUNT; ++pool)
	{
		if (!iw_thumb_slot_bytes((iw_thumb_pool)pool, box_width, box_height, &bytes[pool]) ||
		    !iw_pool_init(&state->thumbs[pool], bytes[pool], iw_thumb_slots_per_chunk(bytes[pool])))
		{
			iw_folder_thumbs_free(state);
			return false;
		}
	}
	return true;
}

void iw_folder_thumbs_free(iw_folder_state* state)
{
	uint32_t pool;

	for (pool = 0; pool < IW_THUMB_POOL_COUNT; ++pool) iw_pool_free(&state->thumbs[pool]);
}
