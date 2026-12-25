/* ImageWalker 2.0, 2.2 and 2.3 in C: the image model, its pages and arithmetic helpers (WP4).

   Every page is allocated from an arena the caller names, and an image's arena holds its pages, palettes and bytes, so an
   image is freed whole. Sizes are checked before anything is allocated (the legacy's kMaxImageDimension and kMaxPageBytes). */

#include "iw_image.h"

#include <stdio.h>
#include <string.h>

#define IW_IMAGE_MAX_DIMENSION 65535
#define IW_IMAGE_ARENA_CHUNK (64u * 1024u)
#define IW_IMAGE_DEFAULT_PELS 2834

void iw_image_init(iw_image* image)
{
	memset(image, 0, sizeof *image);
	iw_arena_init_growable(&image->arena, IW_IMAGE_ARENA_CHUNK);
	image->orientation = 1;
	image->x_pels_per_meter = IW_IMAGE_DEFAULT_PELS;
	image->y_pels_per_meter = IW_IMAGE_DEFAULT_PELS;
	image->original_format = IW_PF_24;
}

void iw_image_free(iw_image* image)
{
	iw_arena_free(&image->arena);
	memset(image, 0, sizeof *image);
}

bool iw_storage_width(iw_pixel_format format, int32_t width, uint32_t* stride)
{
	uint64_t bits;
	uint64_t bytes;

	if (width <= 0 || format >= IW_PF_COUNT) return false;
	bits = (uint64_t)(uint32_t)width * iw_pixel_bits(format);
	bytes = ((bits + 31) / 32) * 4;
	if (bytes > UINT32_MAX) return false;
	*stride = (uint32_t)bytes;
	return true;
}

iw_status iw_page_alloc(iw_arena* arena, iw_pixel_format format, int32_t left, int32_t top, int32_t width,
                        int32_t height, iw_page* out)
{
	uint32_t stride;
	uint64_t bytes;
	uint32_t entries;
	uint8_t* bits;

	if (format >= IW_PF_COUNT || width <= 0 || height <= 0) return IW_FAILED;
	if (width > IW_IMAGE_MAX_DIMENSION || height > IW_IMAGE_MAX_DIMENSION) return IW_RESOURCE_LIMIT;
	if (!iw_storage_width(format, width, &stride)) return IW_RESOURCE_LIMIT;
	bytes = (uint64_t)stride * (uint64_t)(uint32_t)height;
	if (bytes > IW_PAGE_MAX_BYTES) return IW_RESOURCE_LIMIT;

	memset(out, 0, sizeof *out);
	entries = iw_palette_entries(format);
	bits = (uint8_t*)iw_arena_alloc(arena, (size_t)bytes, 4);
	if (bits == NULL) return IW_RESOURCE_LIMIT;
	if (entries != 0)
	{
		uint32_t i;
		out->palette = (uint32_t*)iw_arena_array(arena, entries, sizeof(uint32_t), 4);
		if (out->palette == NULL) return IW_RESOURCE_LIMIT;
		/* The legacy's default colour table (CreatePage): black and white for one bit, grey ramps for the rest. */
		for (i = 0; i < entries; ++i)
		{
			if (format == IW_PF_PALETTE1) out->palette[i] = i == 1 ? iw_word(0xFF, 0xFF, 0xFF, 0) : 0;
			else out->palette[i] = iw_word(i, i, i, 0);
		}
	}
	/* CreatePage gives every page the background 0xFFFFFFFF, whether or not it is flagged. */
	out->background = 0xFFFFFFFFu;
	out->format = format;
	out->left = left;
	out->top = top;
	out->width = width;
	out->height = height;
	out->stride = stride;
	out->bits = bits;
	out->bits_len = (size_t)bytes;
	return IW_OK;
}

iw_status iw_image_append_page(iw_image* image, const iw_page* page)
{
	iw_page* pages;
	size_t old_size = (size_t)image->page_count * sizeof(iw_page);
	size_t new_size = old_size + sizeof(iw_page);

	if (image->page_count == UINT32_MAX) return IW_RESOURCE_LIMIT;
	pages = (iw_page*)iw_arena_grow(&image->arena, image->pages, old_size, new_size, _Alignof(iw_page));
	if (pages == NULL) return IW_RESOURCE_LIMIT;
	pages[image->page_count] = *page;
	image->pages = pages;
	image->page_count++;
	return IW_OK;
}

void iw_image_size_from_pages(iw_image* image)
{
	if (image->page_count == 0) return;
	image->width = image->pages[0].width;
	image->height = image->pages[0].height;
	if (image->original_width == 0 && image->original_height == 0)
	{
		image->original_width = image->width;
		image->original_height = image->height;
	}
}

/* A copy of the bytes a view covers, in arena, or an empty view when the arena refuses. */
static iw_status iw_copy_view(iw_arena* arena, iw_view_u8 src, iw_view_u8* out)
{
	iw_slice_u8 copy;

	*out = (iw_view_u8){NULL, 0};
	if (src.len == 0) return IW_OK;
	copy = iw_arena_bytes(arena, src.len);
	if (copy.p == NULL) return IW_RESOURCE_LIMIT;
	memcpy(copy.p, src.p, src.len);
	out->p = copy.p;
	out->len = copy.len;
	return IW_OK;
}

iw_status iw_image_copy(iw_image* dst, const iw_image* src)
{
	uint32_t i;
	iw_status status;

	dst->flags = src->flags;
	dst->orientation = src->orientation;
	dst->width = src->width;
	dst->height = src->height;
	dst->original_width = src->original_width;
	dst->original_height = src->original_height;
	dst->original_format = src->original_format;
	dst->x_pels_per_meter = src->x_pels_per_meter;
	dst->y_pels_per_meter = src->y_pels_per_meter;
	dst->pages = NULL;
	dst->page_count = 0;

	dst->loader_key = iw_arena_string(&dst->arena, src->loader_key);
	if (dst->loader_key.p == NULL && src->loader_key.len != 0) return IW_RESOURCE_LIMIT;
	status = iw_copy_view(&dst->arena, src->raw_bytes, &dst->raw_bytes);
	if (status != IW_OK) return status;
	for (i = 0; i < 8; ++i)
	{
		status = iw_copy_view(&dst->arena, src->metadata[i], &dst->metadata[i]);
		if (status != IW_OK) return status;
	}

	for (i = 0; i < src->page_count; ++i)
	{
		const iw_page* in = &src->pages[i];
		iw_page out;

		status = iw_page_alloc(&dst->arena, in->format, in->left, in->top, in->width, in->height, &out);
		if (status != IW_OK) return status;
		if (in->palette != NULL && out.palette != NULL)
		{
			memcpy(out.palette, in->palette, sizeof(uint32_t) * iw_palette_entries(in->format));
		}
		if (in->bits_len != 0) memcpy(out.bits, in->bits, in->bits_len);
		out.flags = in->flags;
		out.background = in->background;
		out.transparent = in->transparent;
		out.time_delay_ms = in->time_delay_ms;
		status = iw_image_append_page(dst, &out);
		if (status != IW_OK) return status;
	}
	return IW_OK;
}

int32_t iw_mul_div(int32_t number, int32_t numerator, int32_t denominator)
{
	int64_t product;
	int64_t quotient;

	if (denominator == 0) return -1;
	product = (int64_t)number * (int64_t)numerator;
	/* Round half away from zero: the sign of the quotient decides which way the half goes. */
	if ((product < 0) != (denominator < 0)) product -= denominator / 2;
	else product += denominator / 2;
	quotient = product / denominator;
	if (quotient > INT32_MAX || quotient < INT32_MIN) return -1;
	return (int32_t)quotient;
}

void iw_error_set(iw_error* error, iw_status status, const char* text)
{
	if (error == NULL) return;
	error->status = status;
	(void)snprintf(error->text, sizeof error->text, "%s", text);
}

bool iw_progress_cancelled(const iw_progress* progress)
{
	return progress != NULL && progress->cancelled != NULL && progress->cancelled(progress->ctx);
}

void iw_progress_report(const iw_progress* progress, uint32_t done, uint32_t total)
{
	if (progress != NULL && progress->report != NULL) progress->report(progress->ctx, done, total);
}
