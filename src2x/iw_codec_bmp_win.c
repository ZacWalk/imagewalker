/* ImageWalker 2.0, 2.2 and 2.3 in C: a compressed BMP, drawn by the Windows DIB routines (iw_codec.h's
   iw_bmp_compressed_decode). Fenced: StretchDIBits and the DIB surface are called from this file alone.

   The route is the legacy's CLoadBmp::Read for a DIB whose compression is not BI_RGB (FileBmp.h), with IW::Image::Copy
   for a compressed DIB (Legacy.h): the headers and palette are checked as the legacy checks them, the file's bits are drawn
   by StretchDIBits into a 32-bit top-down surface, and the surface is copied into one 24-bit page, which keeps no alpha.
   An uncompressed BMP never comes here: it goes to libfiles. */

#include "iw_codec.h"

#include <limits.h>
#include <string.h>

/* The legacy's kMaxImageDimension: a side of a DIB is at most this many pixels. */
#define IW_BMP_MAX_DIMENSION 65535
#define IW_BMP_PIXEL_LIMIT (UINT64_C(1) << 28)

static iw_status iw_bmp_fail(iw_error* error, iw_status status, const char* text)
{
	iw_error_set(error, status, text);
	return status;
}

/* The source format the legacy reports, even when GDI decodes to a different format. */
static iw_pixel_format iw_bmp_format(uint32_t bits)
{
	switch (bits)
	{
	case 1: return IW_PF_PALETTE1;
	case 2: return IW_PF_PALETTE2;
	case 4: return IW_PF_PALETTE4;
	case 8: return IW_PF_PALETTE8;
	case 15:
	case 16: return IW_PF_555;
	case 24: return IW_PF_24;
	default: return IW_PF_32;
	}
}

/* A 32-bit top-down DIB the bits are drawn into, as DibSurface::Create makes it. */
typedef struct iw_bmp_surface
{
	HDC dc;
	HBITMAP bitmap;
	HGDIOBJ old;
	uint32_t* pixels;
} iw_bmp_surface;

static void iw_bmp_surface_close(iw_bmp_surface* s)
{
	if (s->dc != NULL && s->old != NULL) SelectObject(s->dc, s->old);
	if (s->bitmap != NULL) DeleteObject(s->bitmap);
	if (s->dc != NULL) DeleteDC(s->dc);
	memset(s, 0, sizeof *s);
}

static bool iw_bmp_surface_open(iw_bmp_surface* s, int32_t width, int32_t height)
{
	BITMAPINFO info;
	void* pixels = NULL;

	memset(s, 0, sizeof *s);
	s->dc = CreateCompatibleDC(NULL);
	if (s->dc == NULL) return false;
	memset(&info, 0, sizeof info);
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = width;
	info.bmiHeader.biHeight = -height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	s->bitmap = CreateDIBSection(s->dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
	if (s->bitmap == NULL || pixels == NULL)
	{
		iw_bmp_surface_close(s);
		return false;
	}
	s->pixels = (uint32_t*)pixels;
	s->old = SelectObject(s->dc, s->bitmap);
	if (s->old == NULL || s->old == HGDI_ERROR)
	{
		s->old = NULL;
		iw_bmp_surface_close(s);
		return false;
	}
	return true;
}

iw_status iw_bmp_compressed_decode(iw_view_u8 bytes, iw_progress progress, iw_image* image, iw_error* error)
{
	BITMAPFILEHEADER file;
	BITMAPINFOHEADER header;
	uint32_t width, height, colors, y;
	uint64_t minimum, stride, needed;
	uint32_t offset;
	size_t available;
	iw_bmp_surface surface;
	iw_page page;
	iw_status status;
	int copied;

	if (bytes.len < sizeof file + sizeof header) return iw_bmp_fail(error, IW_MALFORMED, "The BMP could not be read.");
	memcpy(&file, bytes.p, sizeof file);
	memcpy(&header, bytes.p + sizeof file, sizeof header);
	if (file.bfType != 0x4d42 || header.biWidth <= 0 || header.biHeight == 0 || header.biHeight == INT32_MIN)
		return iw_bmp_fail(error, IW_MALFORMED, "Invalid BMP header or dimensions.");
	if (header.biSize != sizeof header || header.biPlanes != 1)
		return iw_bmp_fail(error, IW_MALFORMED, "The BMP could not be read.");

	const iw_pixel_format format = iw_bmp_format(header.biBitCount);
	width = (uint32_t)header.biWidth;
	height = (uint32_t)(header.biHeight < 0 ? -(int64_t)header.biHeight : header.biHeight);
	colors = (uint32_t)header.biClrUsed;
	const uint32_t palette = iw_palette_entries(format);
	if (colors == 0 || colors > palette)
		colors = palette;

	/* bfSize is often wrong, and a zero bfOffBits means "after the palette": a nonzero offset must still lie in the file. */
	minimum = sizeof file + sizeof header + (uint64_t)colors * sizeof(RGBQUAD) +
	          (header.biCompression == BI_BITFIELDS ? 3 * sizeof(DWORD) : 0);
	offset = file.bfOffBits != 0 ? file.bfOffBits : (uint32_t)minimum;
	stride = ((uint64_t)width * iw_pixel_bits(format) + 31) / 32 * 4;
	needed = height != 0 && stride > UINT64_MAX / height ? UINT64_MAX : stride * height;
	if (offset < minimum || offset >= bytes.len ||
	    ((header.biCompression == BI_RGB || header.biCompression == BI_BITFIELDS) &&
	     needed > (uint64_t)(bytes.len - offset)))
		return iw_bmp_fail(error, IW_MALFORMED, "The BMP pixel data is truncated or its offset is invalid.");

	/* Image::Copy for a compressed DIB: the sides are within the legacy's limit, and the file holds the image it states. */
	if (width > IW_BMP_MAX_DIMENSION || height > IW_BMP_MAX_DIMENSION || height == 0)
		return iw_bmp_fail(error, IW_MALFORMED, "The BMP could not be read.");
	available = bytes.len - offset;
	if (available > INT_MAX) available = INT_MAX;
	if (header.biSizeImage > 0 && available < header.biSizeImage)
		return iw_bmp_fail(error, IW_MALFORMED, "The BMP could not be read.");
	if ((uint64_t)width * height > IW_BMP_PIXEL_LIMIT)
		return iw_bmp_fail(error, IW_RESOURCE_LIMIT, "The BMP is too large to draw.");
	if (iw_progress_cancelled(&progress)) return iw_bmp_fail(error, IW_CANCELLED, "Image decoding was cancelled.");

	if (!iw_bmp_surface_open(&surface, (int32_t)width, (int32_t)height))
		return iw_bmp_fail(error, IW_RESOURCE_LIMIT, "The BMP is too large to draw.");
	copied = StretchDIBits(surface.dc, 0, 0, (int)width, (int)height, 0, 0, (int)width, (int)height, bytes.p + offset,
	                       (const BITMAPINFO*)(const void*)(bytes.p + sizeof file), DIB_RGB_COLORS, SRCCOPY);
	if (copied <= 0 || copied == GDI_ERROR)
	{
		iw_bmp_surface_close(&surface);
		return iw_bmp_fail(error, IW_MALFORMED, "The BMP could not be read.");
	}
	GdiFlush();

	status = iw_page_alloc(&image->arena, IW_PF_24, 0, 0, (int32_t)width, (int32_t)height, &page);
	for (y = 0; status == IW_OK && y < height; ++y)
		iw_page_set_line(&page, (int32_t)y, 0, (int32_t)width, surface.pixels + (size_t)y * width);
	iw_bmp_surface_close(&surface);
	if (status != IW_OK) return iw_bmp_fail(error, status, "The BMP is too large to draw.");

	status = iw_image_append_page(image, &page);
	if (status != IW_OK) return iw_bmp_fail(error, status, "The BMP is too large to draw.");
	image->width = (int32_t)width;
	image->height = (int32_t)height;
	image->original_width = (int32_t)width;
	image->original_height = (int32_t)height;
	image->original_format = format;
	image->orientation = 1;
	image->x_pels_per_meter = (int32_t)header.biXPelsPerMeter;
	image->y_pels_per_meter = (int32_t)header.biYPelsPerMeter;
	iw_progress_report(&progress, height, height);
	return IW_OK;
}
