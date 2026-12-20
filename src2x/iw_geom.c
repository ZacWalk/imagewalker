/* ImageWalker 2.0, 2.2 and 2.3 in C: quarter turns, mirrors and the orientation of a picture (WP4).

   Rotate90, Rotate180, Rotate270, MirrorLR and MirrorTB are the legacy's (Legacy.h about 4935-5100, 1972 and 1948), and
   iw_image_upright is the pixel part of IW::Image::FixOrientation (about 1519-1560). A pixel moves through
   iw_page_get_line and iw_page_set_line as the legacy's GetLine and SetLine move it; MirrorTB copies whole rows
   instead. */

#include "iw_image.h"

#include <string.h>

/* Pixels move in runs of this many, so no buffer is sized by the picture. */
#define IW_GEOM_RUN 64

static int32_t run_length(int32_t remaining)
{
	return remaining < IW_GEOM_RUN ? remaining : IW_GEOM_RUN;
}

static void reverse_words(uint32_t* words, int32_t count)
{
	int32_t i = 0;
	int32_t j = count - 1;

	while (i < j)
	{
		const uint32_t t = words[i];
		words[i] = words[j];
		words[j] = t;
		++i;
		--j;
	}
}

/* The page a turn makes of the source. A quarter turn swaps the sides, so the page takes the legacy's CRect(top, left,
   bottom, right); a half turn and a mirror keep the rectangle. */
static iw_status new_page(iw_arena* arena, const iw_page* source, bool sideways, iw_page* out)
{
	if (sideways)
	{
		return iw_page_alloc(arena, source->format, source->top, source->left, source->height, source->width, out);
	}
	return iw_page_alloc(arena, source->format, source->left, source->top, source->width, source->height, out);
}

/* The palette and the flags, background, transparent index and delay that CopyExtraInfo carries across. */
static void copy_extra_info(iw_page* out, const iw_page* source)
{
	const uint32_t entries = iw_palette_entries(out->format);

	if (entries != 0) memcpy(out->palette, source->palette, sizeof(uint32_t) * entries);
	out->flags = source->flags;
	out->background = source->background;
	out->transparent = source->transparent;
	out->time_delay_ms = source->time_delay_ms;
}

static void half_turn(const iw_page* in, iw_page* out)
{
	uint32_t run[IW_GEOM_RUN];
	int32_t y;
	int32_t x0;

	for (y = 0; y < in->height; ++y)
	{
		for (x0 = 0; x0 < in->width; x0 += IW_GEOM_RUN)
		{
			const int32_t n = run_length(in->width - x0);

			iw_page_get_line(in, y, x0, n, run);
			reverse_words(run, n);
			iw_page_set_line(out, in->height - 1 - y, in->width - x0 - n, n, run);
		}
	}
}

/* A quarter turn, clockwise or not. Clockwise, source column x becomes output row x, read from the bottom of the run
   up; counter-clockwise, source row y becomes column y of row W - 1 - x. Output is written in runs. */
static void quarter_turn(const iw_page* in, iw_page* out, bool clockwise)
{
	uint32_t run[IW_GEOM_RUN];
	int32_t y0;
	int32_t x;
	int32_t j;

	for (y0 = 0; y0 < in->height; y0 += IW_GEOM_RUN)
	{
		const int32_t n = run_length(in->height - y0);

		for (x = 0; x < in->width; ++x)
		{
			if (clockwise)
			{
				for (j = 0; j < n; ++j) iw_page_get_line(in, y0 + n - 1 - j, x, 1, &run[j]);
				iw_page_set_line(out, x, in->height - y0 - n, n, run);
			}
			else
			{
				for (j = 0; j < n; ++j) iw_page_get_line(in, y0 + j, x, 1, &run[j]);
				iw_page_set_line(out, in->width - 1 - x, y0, n, run);
			}
		}
	}
}

iw_status iw_rotate_page(const iw_page* source, int32_t quarter_turns_clockwise, iw_arena* arena, iw_page* out)
{
	iw_status status;

	if (quarter_turns_clockwise < 1 || quarter_turns_clockwise > 3) return IW_FAILED;
	status = new_page(arena, source, quarter_turns_clockwise != 2, out);
	if (status != IW_OK) return status;
	copy_extra_info(out, source);
	if (quarter_turns_clockwise == 2) half_turn(source, out);
	else quarter_turn(source, out, quarter_turns_clockwise == 1);
	return IW_OK;
}

static void mirror_row_left_right(const iw_page* in, iw_page* out, int32_t y)
{
	uint32_t run[IW_GEOM_RUN];
	int32_t x0;

	for (x0 = 0; x0 < in->width; x0 += IW_GEOM_RUN)
	{
		const int32_t n = run_length(in->width - x0);

		iw_page_get_line(in, y, x0, n, run);
		reverse_words(run, n);
		iw_page_set_line(out, y, in->width - x0 - n, n, run);
	}
}

iw_status iw_mirror_page(const iw_page* source, bool left_right, iw_arena* arena, iw_page* out)
{
	iw_status status = new_page(arena, source, false, out);
	int32_t y;

	if (status != IW_OK) return status;
	copy_extra_info(out, source);
	for (y = 0; y < source->height; ++y)
	{
		if (left_right) mirror_row_left_right(source, out, y);
		else memcpy(iw_page_row(out, source->height - 1 - y), iw_page_row(source, y), source->stride);
	}
	return IW_OK;
}

/* IW::Image::Normalize: when the pages do not start at the origin, all of them move so their common corner does. */
static void normalise_pages(iw_page* pages, uint32_t count)
{
	int32_t left;
	int32_t top;
	uint32_t i;

	if (count == 0) return;
	left = pages[0].left;
	top = pages[0].top;
	for (i = 1; i < count; ++i)
	{
		if (pages[i].left < left) left = pages[i].left;
		if (pages[i].top < top) top = pages[i].top;
	}
	if (left == 0 && top == 0) return;
	for (i = 0; i < count; ++i)
	{
		pages[i].left -= left;
		pages[i].top -= top;
	}
}

/* One step of the orientation fix: the quarter turns clockwise first, then the mirror (0: none, 1: left and right,
   2: top and bottom). */
typedef struct upright_plan
{
	int32_t turns;
	int32_t mirror;
} upright_plan;

static upright_plan upright_plan_for(uint32_t orientation)
{
	switch (orientation)
	{
	case 2: return (upright_plan){0, 1};
	case 3: return (upright_plan){2, 0};
	case 4: return (upright_plan){0, 2};
	case 5: return (upright_plan){1, 1};
	case 6: return (upright_plan){1, 0};
	case 7: return (upright_plan){1, 2};
	case 8: return (upright_plan){3, 0};
	default: return (upright_plan){0, 0};
	}
}

/* Turns or mirrors every page of in into out, which holds count pages, and normalises the result. */
static iw_status transform_pages(const iw_page* in, uint32_t count, int32_t turns, int32_t mirror, iw_arena* arena,
                                 iw_page* out)
{
	uint32_t i;

	for (i = 0; i < count; ++i)
	{
		iw_status status;

		if (mirror != 0) status = iw_mirror_page(&in[i], mirror == 1, arena, &out[i]);
		else status = iw_rotate_page(&in[i], turns, arena, &out[i]);
		if (status != IW_OK) return status;
	}
	normalise_pages(out, count);
	return IW_OK;
}

iw_status iw_image_upright(iw_image* image, iw_arena* scratch, iw_error* error)
{
	const uint32_t orientation = image->orientation;
	const upright_plan plan = upright_plan_for(orientation);
	const uint32_t count = image->page_count;
	const iw_page* source = image->pages;
	iw_arena_mark mark;
	iw_page* turned = NULL;
	iw_page* result = NULL;
	iw_status status = IW_OK;

	if ((plan.turns == 0 && plan.mirror == 0) || count == 0) return IW_OK;

	mark = iw_arena_save(scratch);
	if (plan.turns != 0 && plan.mirror != 0)
	{
		turned = (iw_page*)iw_arena_array(scratch, count, sizeof(iw_page), _Alignof(iw_page));
		if (turned == NULL) status = IW_RESOURCE_LIMIT;
		else status = transform_pages(source, count, plan.turns, 0, scratch, turned);
		source = turned;
	}
	if (status == IW_OK)
	{
		result = (iw_page*)iw_arena_array(&image->arena, count, sizeof(iw_page), _Alignof(iw_page));
		if (result == NULL) status = IW_RESOURCE_LIMIT;
		else status = transform_pages(source, count, plan.turns, plan.mirror, &image->arena, result);
	}
	iw_arena_restore(scratch, mark);

	if (status != IW_OK)
	{
		iw_error_set(error, status,
		             status == IW_RESOURCE_LIMIT ? "Not enough memory to turn the picture upright."
		                                         : "The picture could not be turned upright.");
		return status;
	}

	image->pages = result;
	image->orientation = 1;
	if (orientation >= 5)
	{
		const int32_t swap = image->original_width;
		image->original_width = image->original_height;
		image->original_height = swap;
	}
	image->width = result[0].width;
	image->height = result[0].height;
	return IW_OK;
}
