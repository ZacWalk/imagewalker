#include "iw_app.h"
#include "iw_dib_scale.h"

#include <libfiles/document.h>
#include <libfiles/result.h>

/* The most a DIB's pixels may take (CDib::Create), and the most pixels a scale cache may hold (CDibScale): 256 MiB. */
static const uint64_t dib_byte_limit = UINT64_C(256) << 20;
static const uint64_t dib_scale_pixel_limit = (UINT64_C(256) << 20) / sizeof(uint32_t);
static const uint32_t dib_dimension_limit = 0x7fffffffu;

static void dib_log(iw_log_level level, iw_string first, iw_string second)
{
	uint8_t text[1024];
	iw_string_buf out = iw_string_buf_make(iw_slice_u8_make(text, sizeof text));
	iw_string_buf_add(&out, first);
	iw_string_buf_add(&out, second);
	iw_log_write(level, iw_string_buf_text(&out));
}

static bool dib_depth_valid(uint32_t bpp)
{
	return bpp == 1 || bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32;
}

/* The depths the drawing functions blend. A 16-bit source is not drawn (CDibDC's switch). */
static bool dib_depth_drawable(uint32_t bpp)
{
	return bpp == 1 || bpp == 4 || bpp == 8 || bpp == 24 || bpp == 32;
}

/* The bytes in one row, DWORD aligned (CalcStorageWidth): 0 when they do not fit a positive 32-bit count. */
static int32_t dib_storage_width(uint32_t width, uint32_t bpp)
{
	const uint64_t bits = (uint64_t)width * bpp;
	const uint64_t bytes = (((bits + 7) / 8) + 3) & ~UINT64_C(3);
	return bytes > UINT64_C(0x7fffffff) ? 0 : (int32_t)bytes;
}

static uint32_t dib_load_u32(const uint8_t* p)
{
	uint32_t value;
	memcpy(&value, p, sizeof value);
	return value;
}

static void dib_store_u32(uint8_t* p, uint32_t value)
{
	memcpy(p, &value, sizeof value);
}

static bool rect_is_empty(RECT r)
{
	return r.left >= r.right || r.top >= r.bottom;
}

/* The overlap of a and b, which is all zero when there is none (IntersectRect). */
static RECT rect_meet(RECT a, RECT b)
{
	RECT r;
	r.left = a.left > b.left ? a.left : b.left;
	r.top = a.top > b.top ? a.top : b.top;
	r.right = a.right < b.right ? a.right : b.right;
	r.bottom = a.bottom < b.bottom ? a.bottom : b.bottom;
	if (rect_is_empty(r)) r.left = r.top = r.right = r.bottom = 0;
	return r;
}

static RECT rect_moved(RECT r, LONG dx, LONG dy)
{
	r.left += dx;
	r.top += dy;
	r.right += dx;
	r.bottom += dy;
	return r;
}

/* The colour of pixel x of a row at depth bpp, as BGRA: the palette entry an indexed pixel names, opaque for 24 bits,
   and the stored pixel for 32 (the iterators' GetPixel and GetLine). */
static uint32_t dib_pixel_at(uint32_t bpp, const uint8_t* row, const uint32_t* palette, uint32_t x)
{
	switch (bpp)
	{
	case 1: return palette[(row[x >> 3] >> (7 - (x & 7))) & 1];
	case 4: return palette[(x & 1) ? (row[x >> 1] & 0x0f) : (row[x >> 1] >> 4)];
	case 8: return palette[row[x]];
	case 24:
	{
		const uint8_t* p = row + (size_t)x * 3;
		return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | UINT32_C(0xff000000);
	}
	default: return dib_load_u32(row + (size_t)x * 4);
	}
}

void iw_blend24(uint8_t* destination, uint32_t source)
{
	const uint32_t alpha = source >> 24;
	if (alpha == 0) return;
	if (alpha == 255)
	{
		destination[0] = (uint8_t)source;
		destination[1] = (uint8_t)(source >> 8);
		destination[2] = (uint8_t)(source >> 16);
		return;
	}
	for (uint32_t channel = 0; channel < 3; ++channel)
	{
		const uint32_t value = (source >> (channel * 8)) & 255;
		destination[channel] = (uint8_t)((value * alpha + destination[channel] * (255 - alpha) + 127) / 255);
	}
}

void iw_dib_close(iw_dib* dib)
{
	if (dib->hbitmap != NULL) DeleteObject(dib->hbitmap);
	iw_mem_free(dib->block);
	dib->hbitmap = NULL;
	dib->block = NULL;
	dib->info = NULL;
	dib->bits = NULL;
	dib->storage_width = 0;
	dib->size_original.cx = 0;
	dib->size_original.cy = 0;
	dib->jpeg_scale = 0;
}

uint32_t iw_dib_width(const iw_dib* dib)
{
	return dib->info != NULL ? (uint32_t)dib->info->bmiHeader.biWidth : 0;
}

uint32_t iw_dib_height(const iw_dib* dib)
{
	return dib->info != NULL ? (uint32_t)dib->info->bmiHeader.biHeight : 0;
}

uint32_t iw_dib_bpp(const iw_dib* dib)
{
	return dib->info != NULL ? (uint32_t)dib->info->bmiHeader.biBitCount : 0;
}

bool iw_dib_is_open(const iw_dib* dib)
{
	return dib->info != NULL && dib->bits != NULL && iw_dib_width(dib) != 0 && iw_dib_height(dib) != 0;
}

SIZE iw_dib_size(const iw_dib* dib)
{
	SIZE size;
	size.cx = (LONG)iw_dib_width(dib);
	size.cy = (LONG)iw_dib_height(dib);
	return size;
}

SIZE iw_dib_original_size(const iw_dib* dib)
{
	return dib->size_original.cx > 0 && dib->size_original.cy > 0 ? dib->size_original : iw_dib_size(dib);
}

RGBQUAD* iw_dib_palette(const iw_dib* dib)
{
	return dib->info != NULL ? (RGBQUAD*)((uint8_t*)dib->info + sizeof(BITMAPINFOHEADER)) : NULL;
}

uint8_t* iw_dib_row(const iw_dib* dib, uint32_t line)
{
	const uint32_t height = iw_dib_height(dib);
	IW_CHECK(dib->bits != NULL && line < height);
	return dib->bits + (size_t)dib->storage_width * (height - 1 - line);
}

uint8_t* iw_dib_pixel(const iw_dib* dib, uint32_t x, uint32_t y)
{
	IW_CHECK(x < iw_dib_width(dib));
	return iw_dib_row(dib, y) + (size_t)x * (iw_dib_bpp(dib) / 8);
}

bool iw_dib_create(iw_dib* dib, uint32_t width, uint32_t height, uint32_t bpp, bool hbitmap)
{
	dib->size_original.cx = 0;
	dib->size_original.cy = 0;
	dib->jpeg_scale = 0;
	if (iw_dib_is_open(dib) && iw_dib_width(dib) == width && iw_dib_height(dib) == height && bpp == iw_dib_bpp(dib) &&
	    hbitmap == (dib->hbitmap != NULL))
		return true;

	iw_dib_close(dib);
	if (width == 0 || height == 0 || width > dib_dimension_limit || height > dib_dimension_limit ||
	    !dib_depth_valid(bpp))
	{
		iw_log_write(IW_LOG_WARN, IW_STR("Invalid DIB dimensions or pixel depth"));
		return false;
	}

	const uint32_t colours = bpp <= 8 ? UINT32_C(1) << bpp : 0;
	const int32_t storage = dib_storage_width(width, bpp);
	const uint64_t image = (uint64_t)storage * height;
	dib->storage_width = storage;
	if (storage <= 0 || image > dib_byte_limit)
	{
		iw_log_write(IW_LOG_WARN, IW_STR("Refusing an implausible DIB size"));
		return false;
	}

	const size_t header_bytes = sizeof(BITMAPINFOHEADER) + (size_t)colours * sizeof(RGBQUAD);
	const size_t alloc_bytes = hbitmap ? header_bytes : header_bytes + (size_t)image + 4;
	uint8_t* block = (uint8_t*)iw_mem_alloc(alloc_bytes);
	if (block == NULL)
	{
		dib->storage_width = 0;
		iw_log_write(IW_LOG_ERROR, IW_STR("Out of memory for DIB header"));
		return false;
	}
	dib->block = block;
	dib->info = (BITMAPINFO*)block;

	BITMAPINFOHEADER* info_header = &dib->info->bmiHeader;
	info_header->biSize = (DWORD)sizeof(BITMAPINFOHEADER);
	info_header->biWidth = (LONG)width;
	info_header->biHeight = (LONG)height;
	info_header->biPlanes = 1;
	info_header->biBitCount = (WORD)bpp;
	info_header->biCompression = BI_RGB;
	info_header->biSizeImage = (DWORD)image;
	info_header->biXPelsPerMeter = 0;
	info_header->biYPelsPerMeter = 0;
	info_header->biClrUsed = colours;
	info_header->biClrImportant = 0;

	if (bpp <= 8)
	{
		RGBQUAD* palette = iw_dib_palette(dib);
		for (uint32_t i = 0; i < colours; ++i)
		{
			palette[i].rgbBlue = palette[i].rgbGreen = palette[i].rgbRed = (BYTE)i;
			palette[i].rgbReserved = 0xff;
		}
	}

	if (!hbitmap)
	{
		dib->bits = block + header_bytes;
		return true;
	}

	void* section_bits = NULL;
	dib->hbitmap = CreateDIBSection(NULL, dib->info, DIB_RGB_COLORS, &section_bits, NULL, 0);
	dib->bits = (uint8_t*)section_bits;
	if (dib->hbitmap == NULL || dib->bits == NULL)
	{
		iw_log_last_error(IW_STR("CreateDIBSection"));
		iw_dib_close(dib);
		return false;
	}
	return true;
}

void iw_dib_copy(iw_dib* dst, const iw_dib* src)
{
	if (dst == src) return;
	if (!iw_dib_is_open(src))
	{
		iw_dib_close(dst);
		return;
	}
	const uint32_t width = iw_dib_width(src);
	const uint32_t height = iw_dib_height(src);
	const uint32_t bpp = iw_dib_bpp(src);
	if (!iw_dib_create(dst, width, height, bpp, false)) return;
	if (bpp <= 8) memcpy(iw_dib_palette(dst), iw_dib_palette(src), ((size_t)1 << bpp) * sizeof(RGBQUAD));
	memcpy(dst->bits, src->bits, (size_t)src->storage_width * height);
	dst->size_original = src->size_original;
	dst->jpeg_scale = src->jpeg_scale;
	dst->info_text = src->info_text;
}

void iw_dib_attach(iw_dib* dst, iw_dib* src)
{
	if (dst == src) return;
	iw_dib_close(dst);
	dst->info = src->info;
	dst->bits = src->bits;
	dst->hbitmap = src->hbitmap;
	dst->block = src->block;
	dst->storage_width = src->storage_width;
	dst->size_original = src->size_original;
	dst->jpeg_scale = src->jpeg_scale;
	dst->info_text = src->info_text;
	src->info = NULL;
	src->bits = NULL;
	src->hbitmap = NULL;
	src->block = NULL;
	src->storage_width = 0;
	src->jpeg_scale = 0;
	src->info_text.len = 0;
}

bool iw_dib_load_resource(iw_dib* dib, uint32_t resource_id, SIZE size)
{
	iw_dib_close(dib);
	return iw_load_resource(dib, resource_id, NULL, size.cx > 0 && size.cy > 0);
}

void iw_dib_draw(const iw_dib* dib, HDC dc, POINT point, RECT rect)
{
	if (!iw_dib_is_open(dib)) return;
	const LONG width = rect.right - rect.left;
	const LONG height = rect.bottom - rect.top;
	StretchDIBits(dc, point.x, point.y, width, height, rect.left, (LONG)iw_dib_height(dib) - rect.top - height, width,
	              height, dib->bits, dib->info, DIB_RGB_COLORS, SRCCOPY);
}

/* Where output pixel x of a target of size target falls in a source of size source: the two source pixels it lies
   between, and its weight toward the second out of 256 (CDibScale's Locate). */
static iw_dib_sample dib_locate(uint32_t x, uint32_t source, uint32_t target)
{
	const double center = ((double)x + 0.5) * (double)source / (double)target - 0.5;
	const double last = (double)(source - 1);
	const double position = center < 0.0 ? 0.0 : (last < center ? last : center);
	iw_dib_sample sample;
	sample.first = (uint32_t)position;
	sample.second = sample.first + 1 < source - 1 ? sample.first + 1 : source - 1;
	sample.weight = (uint32_t)((position - (double)sample.first) * 256 + 0.5);
	return sample;
}

/* Interpolates four BGRA colours with alpha-weighted RGB, so transparent edges do not bleed into the result. */
uint32_t iw_dib_interpolate(const uint32_t colours[4], uint32_t x, uint32_t y)
{
	const uint32_t weights[4] = {(256 - x) * (256 - y), x * (256 - y), (256 - x) * y, x * y};
	uint32_t alpha = 0;
	uint32_t blue = 0;
	uint32_t green = 0;
	uint32_t red = 0;
	for (uint32_t i = 0; i < 4; ++i)
	{
		const uint32_t a = weights[i] * (colours[i] >> 24);
		alpha += a;
		blue += a * (colours[i] & 255);
		green += a * ((colours[i] >> 8) & 255);
		red += a * ((colours[i] >> 16) & 255);
	}
	if (alpha == 0) return 0;
	const uint32_t half = alpha / 2;
	return (((alpha + 32768) >> 16) << 24) | (((red + half) / alpha) << 16) | (((green + half) / alpha) << 8) |
	       ((blue + half) / alpha);
}

static bool dib_read_row(const iw_dib* src, const lf_pixel_rows* frame, uint32_t line, uint32_t* row)
{
	lf_pixel_rows single = *frame;
	single.height = 1;
	single.pixels.p = iw_dib_row(src, line);
	single.pixels.len = frame->stride;
	const dd_slice_u32 out = {row, frame->width};
	dd_error error;
	memset(&error, 0, sizeof error);
	if (lf_copy_bgra(&single, out, frame->width, false, &error) == DD_OK) return true;
	dib_log(IW_LOG_ERROR, IW_STR("Invalid image storage: "), iw_string_cstr(error.text));
	return false;
}

static void dib_scale_scalar_row(dd_view_u32 top, dd_view_u32 bottom, iw_dib_samples columns, uint32_t y,
                                 dd_slice_u8 dst)
{
	for (size_t x = 0; x < columns.len; ++x)
	{
		const iw_dib_sample column = columns.p[x];
		const uint32_t colours[4] = {top.p[column.first], top.p[column.second], bottom.p[column.first],
		                             bottom.p[column.second]};
		dib_store_u32(dst.p + x * sizeof(uint32_t), iw_dib_interpolate(colours, column.weight, y));
	}
}

static iw_dib_bilinear_row dib_scale_row_for_cpu(void)
{
	iw_dib_bilinear_row row = iw_dib_bilinear_sse2();
	return row != NULL ? row : dib_scale_scalar_row;
}

static bool dib_scale_rows(const iw_dib* src, const lf_pixel_rows* frame, SIZE size, const iw_status* status,
                           iw_dib* result, iw_arena* arena)
{
	if (!iw_dib_create(result, (uint32_t)size.cx, (uint32_t)size.cy, 32, false)) return false;
	const uint32_t result_width = iw_dib_width(result);
	const uint32_t result_height = iw_dib_height(result);
	iw_dib_sample* columns = iw_arena_array(arena, result_width, sizeof(*columns), _Alignof(iw_dib_sample));
	uint32_t* row0 = iw_arena_array(arena, frame->width, sizeof(uint32_t), _Alignof(uint32_t));
	uint32_t* row1 = iw_arena_array(arena, frame->width, sizeof(uint32_t), _Alignof(uint32_t));
	if (columns == NULL || row0 == NULL || row1 == NULL)
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Not enough memory to scale the image"));
		return false;
	}
	for (uint32_t x = 0; x < result_width; ++x) columns[x] = dib_locate(x, frame->width, result_width);

	const iw_dib_bilinear_row scale_row = dib_scale_row_for_cpu();
	uint32_t first = UINT32_MAX;
	uint32_t second = UINT32_MAX;
	for (uint32_t y = 0; y < result_height; ++y)
	{
		if (iw_status_report(status, (int32_t)y, size.cy)) return false;
		const iw_dib_sample vertical = dib_locate(y, frame->height, result_height);
		if (vertical.first != first)
		{
			if (vertical.first == second)
			{
				uint32_t* spare = row0;
				row0 = row1;
				row1 = spare;
				second = first;
			}
			else if (!dib_read_row(src, frame, vertical.first, row0))
			{
				return false;
			}
			first = vertical.first;
		}
		if (vertical.second != first && vertical.second != second)
		{
			if (!dib_read_row(src, frame, vertical.second, row1)) return false;
			second = vertical.second;
		}

		const uint32_t* lower = vertical.second == first ? row0 : row1;
		uint8_t* row = iw_dib_row(result, y);
		scale_row((dd_view_u32){row0, frame->width}, (dd_view_u32){lower, frame->width},
		          (iw_dib_samples){columns, result_width}, vertical.weight,
		          (dd_slice_u8){row, (size_t)result_width * sizeof(uint32_t)});
	}
	return !iw_status_stale(status);
}

static bool dib_frame(const iw_dib* src, lf_pixel_rows* frame)
{
	*frame = (lf_pixel_rows){.width = iw_dib_width(src), .height = iw_dib_height(src),
	                        .stride = (size_t)src->storage_width};
	const uint32_t bpp = iw_dib_bpp(src);
	switch (bpp)
	{
	case 1: frame->storage = LF_DOCUMENT_STORAGE_INDEXED1; break;
	case 4: frame->storage = LF_DOCUMENT_STORAGE_INDEXED4; break;
	case 8: frame->storage = LF_DOCUMENT_STORAGE_INDEXED8; break;
	case 16: frame->storage = LF_DOCUMENT_STORAGE_BGR555; break;
	case 24: frame->storage = LF_DOCUMENT_STORAGE_BGR24; break;
	case 32: frame->storage = LF_DOCUMENT_STORAGE_BGRA32; break;
	default: iw_log_write(IW_LOG_ERROR, IW_STR("Unsupported DIB storage for image scaling")); return false;
	}
	if (bpp <= 8)
	{
		frame->palette.p = (const uint32_t*)iw_dib_palette(src);
		frame->palette.len = (size_t)1 << bpp;
	}
	return true;
}

/* One mip step. Replicate the edge on an odd axis, and average in premultiplied colour. */
static bool dib_half(const iw_dib* src, const lf_pixel_rows* frame, SIZE size, const iw_status* status, iw_dib* out,
                     iw_arena* arena)
{
	uint32_t* top = iw_arena_array(arena, frame->width, sizeof(uint32_t), _Alignof(uint32_t));
	uint32_t* bottom = iw_arena_array(arena, frame->width, sizeof(uint32_t), _Alignof(uint32_t));
	if (top == NULL || bottom == NULL)
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Not enough memory to downsample the image"));
		return false;
	}
	if (!iw_dib_create(out, (uint32_t)size.cx, (uint32_t)size.cy, 32, false)) return false;
	for (uint32_t y = 0; y < (uint32_t)size.cy; ++y)
	{
		if (iw_status_stale(status) || !dib_read_row(src, frame, y * 2, top)) return false;
		const bool has_bottom = y * 2 + 1 < frame->height;
		if (has_bottom && !dib_read_row(src, frame, y * 2 + 1, bottom)) return false;
		const uint32_t* lower = has_bottom ? bottom : top;
		uint8_t* row = iw_dib_row(out, y);
		for (uint32_t x = 0; x < (uint32_t)size.cx; ++x)
		{
			const uint32_t left = x * 2;
			const uint32_t right = left + 1 < frame->width ? left + 1 : left;
			const uint32_t colours[4] = {top[left], top[right], lower[left], lower[right]};
			dib_store_u32(row + (size_t)x * 4, iw_dib_interpolate(colours, 128, 128));
		}
	}
	return true;
}

bool iw_dib_scale_to(const iw_dib* src, SIZE size, const iw_status* status, iw_dib* dst)
{
	if (!iw_dib_is_open(src) || size.cx <= 0 || size.cy <= 0)
	{
		iw_log_write(IW_LOG_WARN, IW_STR("Invalid image scaling request"));
		return false;
	}
	if (iw_status_stale(status)) return false;
	if ((uint64_t)size.cx * (uint64_t)size.cy > dib_scale_pixel_limit) return false;

	lf_pixel_rows frame;
	if (!dib_frame(src, &frame)) return false;
	iw_dib level = {0};
	iw_dib result = {0};
	iw_arena arena;
	iw_arena_init_growable(&arena, 0);
	const iw_dib* input = src;
	for (;;)
	{
		const SIZE half = {(LONG)((frame.width + 1) / 2), (LONG)((frame.height + 1) / 2)};
		if (half.cx < size.cx || half.cy < size.cy || (frame.width == 1 && frame.height == 1)) break;
		iw_dib next = {0};
		const iw_arena_mark mark = iw_arena_save(&arena);
		const bool made = dib_half(input, &frame, half, status, &next, &arena);
		iw_arena_restore(&arena, mark);
		if (!made)
		{
			iw_dib_close(&next);
			break;
		}
		iw_dib_attach(&level, &next);
		input = &level;
		if (!dib_frame(input, &frame)) break;
	}
	bool ok = false;
	if (!iw_status_stale(status))
	{
		if (input == &level && frame.width == (uint32_t)size.cx && frame.height == (uint32_t)size.cy)
		{
			iw_dib_attach(&result, &level);
			ok = true;
		}
		else
		{
			ok = dib_scale_rows(input, &frame, size, status, &result, &arena);
		}
	}
	iw_dib_close(&level);
	iw_arena_free(&arena);
	if (!ok)
	{
		iw_dib_close(&result);
		return false;
	}
	result.size_original = iw_dib_original_size(src);
	result.info_text = src->info_text;
	iw_dib_attach(dst, &result);
	(void)iw_status_report(status, size.cy, size.cy);
	return true;
}

/* The DC's visible part of rect: inside the clip and inside the picture, whatever the clip claims. */
static RECT ddc_visible(const iw_ddc* ddc, RECT rect)
{
	RECT bounds;
	bounds.left = 0;
	bounds.top = 0;
	bounds.right = (LONG)iw_dib_width(&ddc->dib);
	bounds.bottom = (LONG)iw_dib_height(&ddc->dib);
	return rect_meet(rect_meet(ddc->clip, rect), bounds);
}

/* A paint buffer is sized in 128-pixel steps, so a slightly larger view reuses it (EnsurePaintBuffer). */
static LONG ddc_reserve(LONG pixels)
{
	return pixels < INT32_MAX - 127 ? ((pixels + 127) / 128) * 128 : pixels;
}

bool iw_ddc_create(iw_ddc* ddc, int32_t x, int32_t y, int32_t bpp)
{
	if (ddc->dc != NULL)
	{
		if (ddc->previous != NULL) SelectObject(ddc->dc, ddc->previous);
		DeleteDC(ddc->dc);
		ddc->dc = NULL;
		ddc->previous = NULL;
	}

	if (!iw_dib_create(&ddc->dib, (uint32_t)x, (uint32_t)y, (uint32_t)bpp, true)) return false;
	ddc->dc = CreateCompatibleDC(NULL);
	if (ddc->dc == NULL) return false;
	const HGDIOBJ previous = SelectObject(ddc->dc, ddc->dib.hbitmap);
	if (previous == NULL || previous == HGDI_ERROR)
	{
		DeleteDC(ddc->dc);
		ddc->dc = NULL;
		ddc->previous = NULL;
		return false;
	}
	ddc->previous = previous;
	SetBkMode(ddc->dc, TRANSPARENT);

	RECT all;
	all.left = 0;
	all.top = 0;
	all.right = x;
	all.bottom = y;
	iw_ddc_set_clip(ddc, all);
	return true;
}

void iw_ddc_close(iw_ddc* ddc)
{
	if (ddc->dc != NULL)
	{
		if (ddc->previous != NULL) SelectObject(ddc->dc, ddc->previous);
		DeleteDC(ddc->dc);
	}
	ddc->dc = NULL;
	ddc->previous = NULL;
	iw_dib_close(&ddc->dib);
}

bool iw_ddc_ensure(iw_ddc* ddc, SIZE size)
{
	if (ddc->dc != NULL && iw_dib_is_open(&ddc->dib) && (LONG)iw_dib_width(&ddc->dib) >= size.cx &&
	    (LONG)iw_dib_height(&ddc->dib) >= size.cy)
		return true;
	return iw_ddc_create(ddc, ddc_reserve(size.cx), ddc_reserve(size.cy), 24) ||
	       iw_ddc_create(ddc, size.cx, size.cy, 24);
}

void iw_ddc_set_mapping(iw_ddc* ddc, POINT scroll, RECT rect)
{
	ddc->mapping = scroll;
	ddc->mapping_rect = rect;
	SetViewportOrgEx(ddc->dc, -scroll.x, -scroll.y, NULL);
	iw_ddc_set_clip(ddc, rect);
}

void iw_ddc_set_clip(iw_ddc* ddc, RECT rect)
{
	ddc->clip = rect;
	const HRGN region = CreateRectRgnIndirect(&rect);
	if (region != NULL)
	{
		SelectClipRgn(ddc->dc, region);
		DeleteObject(region);
	}
}

POINT iw_ddc_viewport_origin(const iw_ddc* ddc)
{
	POINT point = {0, 0};
	GetViewportOrgEx(ddc->dc, &point);
	return point;
}

void iw_ddc_fill(iw_ddc* ddc, RECT rect, uint32_t rgb)
{
	IW_CHECK(iw_dib_bpp(&ddc->dib) == 24);
	const POINT origin = iw_ddc_viewport_origin(ddc);
	const RECT r = ddc_visible(ddc, rect_moved(rect, origin.x, origin.y));
	if (rect_is_empty(r)) return;
	/* A tint may read pixels just drawn by GDI (for example, the selected thumbnail's caption). */
	GdiFlush();
	const uint32_t width = (uint32_t)(r.right - r.left);
	const uint32_t height = (uint32_t)(r.bottom - r.top);
	for (uint32_t y = 0; y < height; ++y)
	{
		uint8_t* out = iw_dib_pixel(&ddc->dib, (uint32_t)r.left, (uint32_t)r.top + y);
		for (uint32_t x = 0; x < width; ++x)
		{
			iw_blend24(out, rgb);
			out += 3;
		}
	}
}

void iw_ddc_frame_focus(iw_ddc* ddc, RECT rect)
{
	SetDCBrushColor(ddc->dc, RGB(45, 141, 255));
	FrameRect(ddc->dc, &rect, (HBRUSH)GetStockObject(DC_BRUSH));
}

void iw_ddc_draw_dib(iw_ddc* ddc, const iw_dib* dib, POINT point)
{
	if (!iw_dib_is_open(dib) || iw_dib_bpp(&ddc->dib) != 24 || !dib_depth_drawable(iw_dib_bpp(dib))) return;
	const POINT origin = iw_ddc_viewport_origin(ddc);
	const LONG left = point.x + origin.x;
	const LONG top = point.y + origin.y;
	RECT source;
	source.left = left;
	source.top = top;
	source.right = left + (LONG)iw_dib_width(dib);
	source.bottom = top + (LONG)iw_dib_height(dib);
	const RECT r = ddc_visible(ddc, source);
	if (rect_is_empty(r)) return;

	const uint32_t bpp = iw_dib_bpp(dib);
	const uint32_t* palette = bpp <= 8 ? (const uint32_t*)iw_dib_palette(dib) : NULL;
	const uint32_t width = (uint32_t)(r.right - r.left);
	const uint32_t height = (uint32_t)(r.bottom - r.top);
	const uint32_t first_x = (uint32_t)(r.left - left);
	const uint32_t first_y = (uint32_t)(r.top - top);
	for (uint32_t y = 0; y < height; ++y)
	{
		uint8_t* out = iw_dib_pixel(&ddc->dib, (uint32_t)r.left, (uint32_t)r.top + y);
		const uint8_t* in = iw_dib_row(dib, first_y + y);
		if (bpp == 24)
		{
			memcpy(out, in + (size_t)first_x * 3, (size_t)width * 3);
			continue;
		}
		for (uint32_t x = 0; x < width; ++x)
		{
			iw_blend24(out, dib_pixel_at(bpp, in, palette, first_x + x));
			out += 3;
		}
	}
}

void iw_ddc_draw_scaled(iw_ddc* ddc, const iw_dib* dib, RECT rect)
{
	if (!iw_dib_is_open(dib) || iw_dib_bpp(&ddc->dib) != 24 || !dib_depth_drawable(iw_dib_bpp(dib))) return;
	const POINT origin = iw_ddc_viewport_origin(ddc);
	const RECT dst = rect_moved(rect, origin.x, origin.y);
	const RECT draw = ddc_visible(ddc, dst);
	if (rect_is_empty(draw)) return;

	const uint64_t src_width = iw_dib_width(dib);
	const uint64_t src_height = iw_dib_height(dib);
	const uint64_t dst_width = (uint64_t)(dst.right - dst.left);
	const uint64_t dst_height = (uint64_t)(dst.bottom - dst.top);
	const uint32_t draw_width = (uint32_t)(draw.right - draw.left);
	const uint32_t draw_height = (uint32_t)(draw.bottom - draw.top);
	const uint32_t left = (uint32_t)(draw.left - dst.left);
	const uint32_t top = (uint32_t)(draw.top - dst.top);
	const uint32_t bpp = iw_dib_bpp(dib);
	const uint32_t* palette = bpp <= 8 ? (const uint32_t*)iw_dib_palette(dib) : NULL;
	for (uint32_t y = 0; y < draw_height; ++y)
	{
		uint8_t* out = iw_dib_pixel(&ddc->dib, (uint32_t)draw.left, (uint32_t)draw.top + y);
		const uint8_t* in = iw_dib_row(dib, (uint32_t)(((uint64_t)(y + top) * src_height) / dst_height));
		for (uint32_t x = 0; x < draw_width; ++x)
		{
			const uint32_t source_x = (uint32_t)(((uint64_t)(x + left) * src_width) / dst_width);
			iw_blend24(out, dib_pixel_at(bpp, in, palette, source_x));
			out += 3;
		}
	}
}

static bool dib_draw_filtered(iw_ddc* ddc, const iw_dib* dib, RECT dst, RECT draw, iw_arena* scratch)
{
	lf_pixel_rows frame;
	if (!dib_frame(dib, &frame)) return false;
	const uint32_t width = (uint32_t)(draw.right - draw.left);
	const uint32_t target_width = (uint32_t)(dst.right - dst.left);
	const uint32_t target_height = (uint32_t)(dst.bottom - dst.top);
	const uint32_t left = (uint32_t)(draw.left - dst.left);
	iw_dib_sample* columns = iw_arena_array(scratch, width, sizeof(*columns), _Alignof(iw_dib_sample));
	uint32_t* pixels = iw_arena_array(scratch, (size_t)frame.width * 2, sizeof(*pixels), _Alignof(uint32_t));
	uint32_t* row = iw_arena_array(scratch, width, sizeof(*row), _Alignof(uint32_t));
	if (columns == NULL || pixels == NULL || row == NULL)
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Not enough memory to smooth the thumbnail"));
		return false;
	}
	for (uint32_t x = 0; x < width; ++x) columns[x] = dib_locate(left + x, frame.width, target_width);
	const iw_dib_bilinear_row scale_row = dib_scale_row_for_cpu();
	uint32_t cached[2] = {UINT32_MAX, UINT32_MAX};
	for (LONG y = draw.top; y < draw.bottom; ++y)
	{
		const iw_dib_sample v = dib_locate((uint32_t)(y - dst.top), frame.height, target_height);
		const uint32_t lines[] = {v.first, v.second};
		for (size_t i = 0; i < ARRAYSIZE(lines); ++i)
		{
			const uint32_t slot = lines[i] % 2;
			if (cached[slot] == lines[i]) continue;
			if (!dib_read_row(dib, &frame, lines[i], pixels + (size_t)slot * frame.width)) return false;
			cached[slot] = lines[i];
		}
		const dd_view_u32 top = {pixels + (size_t)(v.first % 2) * frame.width, frame.width};
		const dd_view_u32 bottom = {pixels + (size_t)(v.second % 2) * frame.width, frame.width};
		scale_row(top, bottom, (iw_dib_samples){columns, width}, v.weight,
		          (dd_slice_u8){(uint8_t*)row, (size_t)width * sizeof(*row)});
		uint8_t* out = iw_dib_pixel(&ddc->dib, (uint32_t)draw.left, (uint32_t)y);
		for (uint32_t x = 0; x < width; ++x) iw_blend24(out + (size_t)x * 3, row[x]);
	}
	return true;
}

void iw_ddc_draw_filtered(iw_ddc* ddc, const iw_dib* dib, RECT rect, iw_arena* scratch)
{
	if (!iw_dib_is_open(dib) || iw_dib_bpp(&ddc->dib) != 24) return;
	const POINT origin = iw_ddc_viewport_origin(ddc);
	const RECT dst = rect_moved(rect, origin.x, origin.y);
	const RECT draw = ddc_visible(ddc, dst);
	if (rect_is_empty(draw)) return;
	const iw_arena_mark mark = iw_arena_save(scratch);
	const bool smooth = dib_draw_filtered(ddc, dib, dst, draw, scratch);
	iw_arena_restore(scratch, mark);
	if (!smooth) iw_ddc_draw_scaled(ddc, dib, rect);
}

void iw_ddc_tile(iw_ddc* ddc, const iw_dib* dib, POINT offset)
{
	if (!iw_dib_is_open(dib)) return;
	const LONG cx = (LONG)iw_dib_width(dib);
	const LONG cy = (LONG)iw_dib_height(dib);
	RECT r = ddc->mapping_rect;
	if (rect_is_empty(r))
	{
		r.left = 0;
		r.top = 0;
		r.right = cx;
		r.bottom = cy;
	}
	const POINT origin = iw_ddc_viewport_origin(ddc);
	r = rect_moved(r, -origin.x, -origin.y);

	const LONG x_start = r.left - (((r.left - offset.x) % cx) + cx) % cx;
	const LONG y_start = r.top - (((r.top - offset.y) % cy) + cy) % cy;
	for (LONG y = y_start; y < r.bottom; y += cy)
	{
		for (LONG x = x_start; x < r.right; x += cx)
		{
			const POINT point = {x, y};
			iw_ddc_draw_dib(ddc, dib, point);
		}
	}
}
