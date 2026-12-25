/* ImageWalker 2.0, 2.2 and 2.3 in C: metafile playback (iw_codec.h's iw_metafile_decode). Fenced: the GDI calls that play a
   WMF, an Aldus placeable WMF or an EMF are made here and nowhere else.

   The legacy plays a metafile into a 32-bit device-independent surface that starts white (DibSurface::Create, Fill, Play):
   a WMF is played through a window and viewport extent, an EMF into its rectangle. The page is the surface's size, PF32, as
   DibSurface::RenderToSurface copies it. The sizes are the legacy's: a WMF is 640 by 480; a placeable file takes its box at
   its inch, through the screen's device size; an EMF takes its frame at its device and millimetre sizes; each side is kept
   between 1 and 2000 pixels. */

#include "iw_codec.h"

#include <limits.h>
#include <string.h>

#define IW_METAFILE_MAX_SIDE 2000
/* A WMF, and an EMF with no millimetre size, is drawn at 640 by 480. */
#define IW_METAFILE_DEFAULT_WIDTH 640
#define IW_METAFILE_DEFAULT_HEIGHT 480
#define IW_METAFILE_APM_SIGNATURE 0x9AC6CDD7u
#define IW_METAFILE_APM_HEADER 22 /* the placeable header: key, hmf, bbox, inch, reserved, checksum */
#define IW_METAFILE_WMF_HEADER 18 /* METAHEADER */

/* A surface the metafile is played into: a 32-bit top-down DIB, selected into a memory DC. */
typedef struct iw_dib_surface
{
	HDC dc;
	HBITMAP bitmap;
	HGDIOBJ old;
	uint32_t* pixels;
	int32_t width;
	int32_t height;
} iw_dib_surface;

static void iw_dib_close(iw_dib_surface* s)
{
	if (s->dc != NULL && s->old != NULL) SelectObject(s->dc, s->old);
	if (s->bitmap != NULL) DeleteObject(s->bitmap);
	if (s->dc != NULL) DeleteDC(s->dc);
	memset(s, 0, sizeof *s);
}

/* Creates the surface, filled black as DibSurface::Create leaves it. False when the size is not drawable. */
static bool iw_dib_open(iw_dib_surface* s, int32_t width, int32_t height)
{
	BITMAPINFO info;
	void* pixels = NULL;

	memset(s, 0, sizeof *s);
	if (width <= 0 || height <= 0 || (uint64_t)width * (uint64_t)height > UINT64_C(1) << 28) return false;
	s->width = width;
	s->height = height;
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
		iw_dib_close(s);
		return false;
	}
	s->pixels = (uint32_t*)pixels;
	s->old = SelectObject(s->dc, s->bitmap);
	if (s->old == NULL || s->old == HGDI_ERROR)
	{
		s->old = NULL;
		iw_dib_close(s);
		return false;
	}
	memset(s->pixels, 0, (size_t)width * (size_t)height * sizeof(uint32_t));
	return true;
}

static void iw_dib_fill_white(iw_dib_surface* s)
{
	const size_t count = (size_t)s->width * (size_t)s->height;
	size_t i;

	for (i = 0; i < count; ++i) s->pixels[i] = 0xFFFFFFFFu;
}

/* A WMF, played through the logical extent the file gives, into the whole surface. */
static bool iw_dib_play_wmf(iw_dib_surface* s, HMETAFILE metafile, int32_t logical_width, int32_t logical_height)
{
	iw_dib_fill_white(s);
	if (!SetMapMode(s->dc, MM_ANISOTROPIC) || !SetWindowExtEx(s->dc, logical_width, logical_height, NULL) ||
	    !SetViewportExtEx(s->dc, s->width, s->height, NULL) || !PlayMetaFile(s->dc, metafile))
		return false;
	GdiFlush();
	return true;
}

/* An EMF, played into the surface's rectangle. */
static bool iw_dib_play_emf(iw_dib_surface* s, HENHMETAFILE metafile)
{
	RECT rectangle;

	iw_dib_fill_white(s);
	rectangle.left = 0;
	rectangle.top = 0;
	rectangle.right = s->width;
	rectangle.bottom = s->height;
	if (!PlayEnhMetaFile(s->dc, metafile, &rectangle)) return false;
	GdiFlush();
	return true;
}

/* Copies the surface into a new PF32 page of image (DibSurface::RenderToSurface): row for row, top to bottom. */
static iw_status iw_dib_to_page(const iw_dib_surface* s, iw_image* image)
{
	iw_page page;
	iw_status status;
	int32_t y;

	status = iw_page_alloc(&image->arena, IW_PF_32, 0, 0, s->width, s->height, &page);
	if (status != IW_OK) return status;
	for (y = 0; y < s->height; ++y)
		memcpy(iw_page_row(&page, y), s->pixels + (size_t)y * (size_t)s->width, (size_t)s->width * sizeof(uint32_t));
	return iw_image_append_page(image, &page);
}

/* Clamps one side of a drawn size to the legacy's 1 to 2000 pixels. */
static int32_t iw_metafile_side(int64_t value)
{
	if (value < 1) return 1;
	if (value > IW_METAFILE_MAX_SIDE) return IW_METAFILE_MAX_SIDE;
	return (int32_t)value;
}

/* extent * numerator / denominator, rounded, in 64 bits: a header's fields are the file's to choose, so neither the extent nor
   the product may wrap. -1 for a zero denominator or a result beyond int32_t. */
static int64_t iw_metafile_scale(int64_t extent, int64_t numerator, int64_t denominator)
{
	if (denominator <= 0 || numerator < 0) return -1;
	if (extent < 0) return -1;
	if (numerator != 0 && extent > (INT64_MAX - denominator) / numerator) return -1;
	const int64_t quotient = (extent * numerator + denominator / 2) / denominator;
	return quotient > INT32_MAX ? -1 : quotient;
}

static iw_status iw_metafile_fail(iw_error* error, iw_status status, const char* text)
{
	iw_error_set(error, status, text);
	return status;
}

/* A WMF: 640 by 480, played with that logical extent. */
static iw_status iw_metafile_wmf(iw_view_u8 bytes, iw_image* image, iw_error* error)
{
	const HMETAFILE metafile = SetMetaFileBitsEx((UINT)bytes.len, bytes.p);
	iw_dib_surface s;
	iw_status status;

	if (metafile == NULL) return iw_metafile_fail(error, IW_MALFORMED, "Could not render the metafile.");
	if (!iw_dib_open(&s, IW_METAFILE_DEFAULT_WIDTH, IW_METAFILE_DEFAULT_HEIGHT))
	{
		DeleteMetaFile(metafile);
		return iw_metafile_fail(error, IW_RESOURCE_LIMIT, "Not enough memory to render the metafile.");
	}
	if (!iw_dib_play_wmf(&s, metafile, IW_METAFILE_DEFAULT_WIDTH, IW_METAFILE_DEFAULT_HEIGHT))
	{
		DeleteMetaFile(metafile);
		iw_dib_close(&s);
		return iw_metafile_fail(error, IW_MALFORMED, "Could not render the metafile.");
	}
	status = iw_dib_to_page(&s, image);
	if (status == IW_OK)
	{
		image->width = s.width;
		image->height = s.height;
		/* The legacy sets no size for a WMF without a placeable header, so the file states none. */
		image->original_width = 0;
		image->original_height = 0;
	}
	DeleteMetaFile(metafile);
	iw_dib_close(&s);
	return status;
}

/* An Aldus placeable WMF: its box in 1/1440 inch at the file's inch, and the screen's device size for the surface. */
static iw_status iw_metafile_placeable(iw_view_u8 bytes, iw_image* image, iw_error* error)
{
	const uint8_t* p = bytes.p;
	const int32_t left = (int16_t)((uint16_t)p[6] | ((uint16_t)p[7] << 8));
	const int32_t top = (int16_t)((uint16_t)p[8] | ((uint16_t)p[9] << 8));
	const int32_t right = (int16_t)((uint16_t)p[10] | ((uint16_t)p[11] << 8));
	const int32_t bottom = (int16_t)((uint16_t)p[12] | ((uint16_t)p[13] << 8));
	const uint32_t inch = (uint32_t)p[14] | ((uint32_t)p[15] << 8);
	const HDC screen = GetDC(NULL);
	int32_t horz_size, vert_size, horz_res, vert_res;
	int64_t x_ext, y_ext, cx, cy;
	HMETAFILE metafile;
	iw_dib_surface s;
	iw_status status;

	if (screen == NULL) return iw_metafile_fail(error, IW_FAILED, "Could not render the metafile.");
	horz_size = GetDeviceCaps(screen, HORZSIZE);
	vert_size = GetDeviceCaps(screen, VERTSIZE);
	horz_res = GetDeviceCaps(screen, HORZRES);
	vert_res = GetDeviceCaps(screen, VERTRES);
	ReleaseDC(NULL, screen);
	if (inch == 0 || horz_size <= 0 || vert_size <= 0 || horz_res <= 0 || vert_res <= 0)
		return iw_metafile_fail(error, IW_MALFORMED, "Could not render the metafile.");
	x_ext = iw_metafile_scale((int64_t)right - left, 2540, inch);
	y_ext = iw_metafile_scale((int64_t)bottom - top, 2540, inch);
	if (x_ext <= 0 || y_ext <= 0) return iw_metafile_fail(error, IW_MALFORMED, "Could not render the metafile.");
	cx = iw_metafile_scale(x_ext, horz_res, (int64_t)horz_size * 100);
	cy = iw_metafile_scale(y_ext, vert_res, (int64_t)vert_size * 100);
	if (cx <= 0 || cy <= 0) return iw_metafile_fail(error, IW_MALFORMED, "Could not render the metafile.");
	metafile = SetMetaFileBitsEx((UINT)(bytes.len - IW_METAFILE_APM_HEADER), p + IW_METAFILE_APM_HEADER);
	if (metafile == NULL) return iw_metafile_fail(error, IW_MALFORMED, "Could not render the metafile.");
	if (!iw_dib_open(&s, iw_metafile_side(cx), iw_metafile_side(cy)))
	{
		DeleteMetaFile(metafile);
		return iw_metafile_fail(error, IW_RESOURCE_LIMIT, "Not enough memory to render the metafile.");
	}
	if (!iw_dib_play_wmf(&s, metafile, (int32_t)x_ext, (int32_t)y_ext))
	{
		DeleteMetaFile(metafile);
		iw_dib_close(&s);
		return iw_metafile_fail(error, IW_MALFORMED, "Could not render the metafile.");
	}
	status = iw_dib_to_page(&s, image);
	if (status == IW_OK)
	{
		image->width = s.width;
		image->height = s.height;
		image->original_width = (int32_t)cx;
		image->original_height = (int32_t)cy;
	}
	DeleteMetaFile(metafile);
	iw_dib_close(&s);
	return status;
}

/* An EMF: its frame at the device's size, through the millimetre size it states. */
static iw_status iw_metafile_enhanced(iw_view_u8 bytes, iw_image* image, iw_error* error)
{
	const HENHMETAFILE metafile = SetEnhMetaFileBits((UINT)bytes.len, bytes.p);
	ENHMETAHEADER header;
	int64_t right = IW_METAFILE_DEFAULT_WIDTH;
	int64_t bottom = IW_METAFILE_DEFAULT_HEIGHT;
	iw_dib_surface s;
	iw_status status;

	if (metafile == NULL) return iw_metafile_fail(error, IW_MALFORMED, "Could not render the enhanced metafile.");
	if (GetEnhMetaFileHeader(metafile, sizeof header, &header) && header.szlMillimeters.cx > 0 &&
	    header.szlMillimeters.cy > 0)
	{
		/* A frame the arithmetic cannot hold keeps the default size rather than a wrapped or negative one. */
		const int64_t cx = iw_metafile_scale((int64_t)header.rclFrame.right - header.rclFrame.left, header.szlDevice.cx,
		                                     (int64_t)header.szlMillimeters.cx * 100);
		const int64_t cy = iw_metafile_scale((int64_t)header.rclFrame.bottom - header.rclFrame.top, header.szlDevice.cy,
		                                     (int64_t)header.szlMillimeters.cy * 100);
		if (cx >= 0 && cy >= 0)
		{
			right = cx;
			bottom = cy;
		}
	}
	if (!iw_dib_open(&s, iw_metafile_side(right), iw_metafile_side(bottom)))
	{
		DeleteEnhMetaFile(metafile);
		return iw_metafile_fail(error, IW_RESOURCE_LIMIT, "Not enough memory to render the metafile.");
	}
	if (!iw_dib_play_emf(&s, metafile))
	{
		DeleteEnhMetaFile(metafile);
		iw_dib_close(&s);
		return iw_metafile_fail(error, IW_MALFORMED, "Could not render the enhanced metafile.");
	}
	status = iw_dib_to_page(&s, image);
	if (status == IW_OK)
	{
		image->width = s.width;
		image->height = s.height;
		image->original_width = s.width;
		image->original_height = s.height;
	}
	DeleteEnhMetaFile(metafile);
	iw_dib_close(&s);
	return status;
}

iw_status iw_metafile_decode(iw_view_u8 bytes, iw_progress progress, iw_image* image, iw_error* error)
{
	ENHMETAHEADER enhanced;
	uint32_t key;

	(void)progress;
	/* An enhanced metafile first, then a placeable one, then a Windows 3.x metafile, as CLoadMetaFile::Read tests them. */
	if (bytes.len > sizeof enhanced)
	{
		memcpy(&enhanced, bytes.p, sizeof enhanced);
		if (enhanced.dSignature == ENHMETA_SIGNATURE) return iw_metafile_enhanced(bytes, image, error);
	}
	if (bytes.len > IW_METAFILE_APM_HEADER + IW_METAFILE_WMF_HEADER)
	{
		key = (uint32_t)bytes.p[0] | ((uint32_t)bytes.p[1] << 8) | ((uint32_t)bytes.p[2] << 16) |
		      ((uint32_t)bytes.p[3] << 24);
		if (key == IW_METAFILE_APM_SIGNATURE) return iw_metafile_placeable(bytes, image, error);
	}
	if (bytes.len > IW_METAFILE_WMF_HEADER) return iw_metafile_wmf(bytes, image, error);
	return iw_metafile_fail(error, IW_MALFORMED, "The metafile is too short to read.");
}
