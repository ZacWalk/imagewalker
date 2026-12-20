/* ImageWalker 2.0, 2.2 and 2.3 in C: the clipboard, and the device-independent bitmaps (DIBs) that carry pictures through it. The
   reference is Legacy.h (IW::Image::CopyToHandle, Image::Copy(HGLOBAL) and Image::Copy(BITMAPINFO)), Imaging.h
   (CImageBitmapInfoHeader, PixelFormat, CalcStorageWidth), DibSurface.h (RenderToSurface into a 24-bit page), and the
   clipboard code of ViewFolderCtrl.h (Paste), ViewNormal.h (CopyFilePaths), ViewModelImage.h (OnEditCopy and Copy). */

#define COBJMACROS
#include "iw_shell.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* ---- Pixel formats, as the legacy's PixelFormat numbers them ------------------------------------------------------------ */

static uint32_t pixel_bpp(iw_pixel_format pf)
{
	switch (pf)
	{
	case IW_PF_PALETTE1: return 1;
	case IW_PF_PALETTE2: return 2;
	case IW_PF_PALETTE4: return 4;
	case IW_PF_PALETTE8:
	case IW_PF_PALETTE8_ALPHA:
	case IW_PF_GRAY8: return 8;
	case IW_PF_555: return 15;
	case IW_PF_565: return 16;
	case IW_PF_24: return 24;
	default: return 32;
	}
}

static bool has_palette(iw_pixel_format pf)
{
	return iw_palette_entries(pf) != 0;
}

/* PixelFormat::FromBpp: 15 and 16 bits are 555, and anything else that is not a palette depth is 32. */
static iw_pixel_format pixel_format_of_bpp(uint32_t bpp)
{
	switch (bpp)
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

/* CalcStorageWidth: a row of width pixels, padded to a DWORD. 0 when the row cannot be represented. */
static uint32_t storage_stride(int32_t width, iw_pixel_format pf)
{
	uint32_t stride = 0;
	return iw_storage_width(pf, width, &stride) ? stride : 0;
}

/* ---- Pictures made from a bitmap ---------------------------------------------------------------------------------------- */

/* Makes the image's one page and sets its size, as the legacy's CreatePage did. The page's bitmap and palette are in the image's
   arena. NULL when memory is refused or the page is too large (the legacy's 1 GiB page ceiling, which iw_page_alloc applies). */
static iw_page* page_create(iw_image* image, int32_t width, int32_t height, iw_pixel_format pf)
{
	iw_page page;
	if (iw_page_alloc(&image->arena, pf, 0, 0, width, height, &page) != IW_OK) return NULL;
	if (iw_image_append_page(image, &page) != IW_OK) return NULL;
	image->width = width;
	image->height = height;
	image->original_width = width;
	image->original_height = height;
	image->orientation = 1;
	return &image->pages[image->page_count - 1];
}

/* A bitmap through GDI, as the legacy's Copy(BITMAPINFO) did for the layouts it does not read by itself (planes other than
   one, compression other than BI_RGB, and the bit masks): StretchDIBits into a top-down 32-bit section, then the rows into a
   24-bit page. */
static iw_status image_from_gdi(iw_image* out, const uint8_t* block, const BITMAPINFOHEADER* info, const uint8_t* bytes,
                                size_t bytes_max)
{
	if (info->biSizeImage > 0 && bytes_max < info->biSizeImage) return IW_FAILED;
	const LONG width = info->biWidth;
	const LONG height = info->biHeight < 0 ? -info->biHeight : info->biHeight;

	BITMAPINFO section_info;
	memset(&section_info, 0, sizeof section_info);
	section_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	section_info.bmiHeader.biWidth = width;
	section_info.bmiHeader.biHeight = -height;
	section_info.bmiHeader.biPlanes = 1;
	section_info.bmiHeader.biBitCount = 32;
	section_info.bmiHeader.biCompression = BI_RGB;

	HDC screen = GetDC(NULL);
	void* pixels = NULL;
	HBITMAP section = CreateDIBSection(screen, &section_info, DIB_RGB_COLORS, &pixels, NULL, 0);
	ReleaseDC(NULL, screen);
	if (section == NULL || pixels == NULL)
	{
		if (section != NULL) DeleteObject(section);
		return IW_FAILED;
	}

	HDC memory = CreateCompatibleDC(NULL);
	HGDIOBJ previous = SelectObject(memory, section);
	const int copied = StretchDIBits(memory, 0, 0, width, height, 0, 0, width, height, bytes, (const BITMAPINFO*)block,
	                                 DIB_RGB_COLORS, SRCCOPY);
	iw_status status = IW_FAILED;
	if (copied > 0 && copied != GDI_ERROR)
	{
		iw_page* page = page_create(out, width, height, IW_PF_24);
		if (page != NULL)
		{
			const uint8_t* source = (const uint8_t*)pixels;
			for (LONG y = 0; y < height; ++y)
			{
				const uint8_t* row = source + (size_t)y * (size_t)width * 4;
				uint8_t* target = page->bits + (size_t)(height - 1 - y) * page->stride;
				for (LONG x = 0; x < width; ++x)
				{
					target[3 * x] = row[4 * x];
					target[3 * x + 1] = row[4 * x + 1];
					target[3 * x + 2] = row[4 * x + 2];
				}
			}
			status = IW_OK;
		}
	}
	SelectObject(memory, previous);
	DeleteDC(memory);
	DeleteObject(section);
	return status;
}

/* Copy(BITMAPINFO): the header must be the 40-byte one. Planar and compressed bitmaps go through GDI; BI_RGB keeps its bit
   depth, with a bottom-up or top-down source copied into bottom-up rows. block is the start of the header and its colours. */
static iw_status image_from_bitmap(iw_image* out, const uint8_t* block, const BITMAPINFOHEADER* info,
                                   const uint8_t* bytes, size_t bytes_max)
{
	if (info->biSize != sizeof(BITMAPINFOHEADER) || info->biHeight == INT_MIN) return IW_FAILED;
	const LONG width = info->biWidth;
	const LONG height = info->biHeight < 0 ? -info->biHeight : info->biHeight;
	if (width <= 0 || height <= 0 || width > 65535 || height > 65535) return IW_FAILED;
	if (info->biPlanes != 1 || info->biCompression != BI_RGB) return image_from_gdi(out, block, info, bytes, bytes_max);

	const iw_pixel_format pf = pixel_format_of_bpp(info->biBitCount);
	const uint32_t stride = storage_stride(width, pf);
	if (stride == 0) return IW_FAILED;
	const uint64_t total = (uint64_t)stride * (uint64_t)height;
	if (total > (UINT64_C(1) << 30)) return IW_FAILED;
	iw_page* page = page_create(out, width, height, pf);
	if (page == NULL) return IW_FAILED;

	uint32_t colours = info->biClrUsed;
	const uint32_t max = iw_palette_entries(pf);
	if (colours == 0 || colours > max) colours = max;
	if (colours != 0 && has_palette(pf))
		memcpy(page->palette, block + info->biSize, (size_t)colours * sizeof(uint32_t));

	const size_t total_bytes = (size_t)total;
	const size_t n = bytes_max < total_bytes ? bytes_max : total_bytes;
	if (n < total_bytes) memset(page->bits, 0, total_bytes);
	if (n == 0) return IW_OK;
	if (info->biHeight < 0)
	{
		const size_t rows_there = n / stride;
		const size_t rows = rows_there < (size_t)height ? rows_there : (size_t)height;
		for (size_t y = 0; y < rows; ++y)
		{
			memcpy(page->bits + (size_t)(height - 1 - (LONG)y) * stride, bytes + y * stride, stride);
		}
	}
	else
	{
		memcpy(page->bits, bytes, n);
	}
	return IW_OK;
}

/* ---- Bitmaps made from a picture ----------------------------------------------------------------------------------------- */

typedef struct iw_dib_header
{
	BITMAPINFOHEADER header;
	uint32_t colours[256];
} iw_dib_header;

/* The header CImageBitmapInfoHeader made for a page: the palette for palette formats, the grey ramp for grey, and the bit
   masks for 555, 565 and 32 bits. */
static void dib_header_of(const iw_page* page, iw_dib_header* out)
{
	memset(out, 0, sizeof *out);
	const iw_pixel_format pf = page->format;
	const uint32_t entries = iw_palette_entries(pf);
	const uint32_t stride = storage_stride(page->width, pf);
	out->header.biSize = sizeof(BITMAPINFOHEADER);
	out->header.biWidth = page->width;
	out->header.biHeight = page->height;
	out->header.biPlanes = 1;
	out->header.biBitCount = (WORD)pixel_bpp(pf);
	out->header.biCompression = BI_RGB;
	out->header.biSizeImage = stride * (DWORD)page->height;
	out->header.biClrUsed = entries;

	if (entries != 0)
	{
		memcpy(out->colours, page->palette, (size_t)entries * sizeof(uint32_t));
		return;
	}
	switch (pf)
	{
	case IW_PF_GRAY8:
		for (uint32_t i = 0; i < 256; ++i) out->colours[i] = i * 0x010101u;
		out->header.biClrUsed = 256;
		break;
	case IW_PF_555:
		out->colours[0] = 0x00007c00u;
		out->colours[1] = 0x000003e0u;
		out->colours[2] = 0x0000001fu;
		out->header.biBitCount = 16;
		out->header.biCompression = BI_BITFIELDS;
		break;
	case IW_PF_565:
		out->colours[0] = 0x0000f800u;
		out->colours[1] = 0x000007e0u;
		out->colours[2] = 0x0000001fu;
		out->header.biBitCount = 16;
		out->header.biCompression = BI_BITFIELDS;
		break;
	case IW_PF_32:
	case IW_PF_32_ALPHA:
		out->colours[0] = 0x00ff0000u;
		out->colours[1] = 0x0000ff00u;
		out->colours[2] = 0x000000ffu;
		out->header.biBitCount = 32;
		out->header.biCompression = BI_BITFIELDS;
		break;
	default: break;
	}
}

iw_status iw_dib_from_image(const iw_image* image, HGLOBAL* out)
{
	*out = NULL;
	if (image->page_count == 0 || image->pages == NULL) return IW_FAILED;
	const iw_page* page = &image->pages[0];
	if (page->width <= 0 || page->height <= 0 || page->bits == NULL) return IW_FAILED;

	iw_dib_header head;
	dib_header_of(page, &head);
	const uint32_t colours = head.header.biCompression == BI_BITFIELDS ? 3u : head.header.biClrUsed;
	const size_t header_bytes = sizeof(BITMAPINFOHEADER) + (size_t)colours * sizeof(uint32_t);
	const size_t image_bytes = head.header.biSizeImage;
	const uint32_t stride = head.header.biSizeImage / (DWORD)page->height;
	size_t total;
	if (!iw_add_size(header_bytes, image_bytes, &total)) return IW_FAILED;

	HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE | GMEM_ZEROINIT, total);
	if (memory == NULL) return IW_FAILED;
	uint8_t* bytes = (uint8_t*)GlobalLock(memory);
	if (bytes == NULL)
	{
		GlobalFree(memory);
		return IW_FAILED;
	}
	memcpy(bytes, &head.header, sizeof(BITMAPINFOHEADER));
	memcpy(bytes + sizeof(BITMAPINFOHEADER), head.colours, (size_t)colours * sizeof(uint32_t));

	/* The page's rows are bottom-up, as a DIB's are, so they copy in order. */
	uint8_t* rows = bytes + header_bytes;
	const size_t copy = stride < page->stride ? stride : page->stride;
	for (int32_t y = 0; y < page->height; ++y)
	{
		memcpy(rows + (size_t)y * stride, page->bits + (size_t)y * page->stride, copy);
	}
	GlobalUnlock(memory);
	*out = memory;
	return IW_OK;
}

iw_status iw_image_from_dib(HGLOBAL dib, iw_image* out, iw_error* error)
{
	iw_status status = IW_FAILED;
	const SIZE_T size = GlobalSize(dib);
	const uint8_t* block = (const uint8_t*)GlobalLock(dib);
	if (block != NULL)
	{
		const BITMAPINFOHEADER* info = (const BITMAPINFOHEADER*)block;
		if (size >= sizeof(BITMAPINFOHEADER) && info->biSize >= sizeof(BITMAPINFOHEADER) && info->biSize <= size)
		{
			const iw_pixel_format pf = pixel_format_of_bpp(info->biBitCount);
			uint32_t colours = info->biClrUsed;
			const uint32_t max = iw_palette_entries(pf);
			if (colours == 0 || colours > max) colours = max;
			if (info->biCompression == BI_BITFIELDS) colours = 3;
			const size_t offset = info->biSize + (size_t)colours * sizeof(uint32_t);
			if (offset < size)
			{
				status = image_from_bitmap(out, block, info, block + offset, size - offset);
			}
			if (status == IW_OK)
			{
				out->x_pels_per_meter = info->biXPelsPerMeter;
				out->y_pels_per_meter = info->biYPelsPerMeter;
			}
		}
		GlobalUnlock(dib);
	}

	if (status != IW_OK)
	{
		iw_image_free(out);
		iw_image_init(out);
	}
	if (error != NULL)
	{
		memset(error, 0, sizeof *error);
		error->status = status;
	}
	return status;
}

/* ---- The clipboard ------------------------------------------------------------------------------------------------------- */

iw_status iw_clipboard_set_object(IDataObject* data)
{
	return SUCCEEDED(OleSetClipboard(data)) ? IW_OK : IW_FAILED;
}

iw_status iw_clipboard_set_dib(HWND owner, const iw_image* image)
{
	HGLOBAL dib = NULL;
	if (iw_dib_from_image(image, &dib) != IW_OK) return IW_FAILED;
	if (!OpenClipboard(owner))
	{
		GlobalFree(dib);
		return IW_FAILED;
	}
	EmptyClipboard();
	const bool set = SetClipboardData(CF_DIB, dib) != NULL;
	CloseClipboard();
	if (!set) GlobalFree(dib);
	return set ? IW_OK : IW_FAILED;
}

iw_status iw_clipboard_set_text(HWND owner, iw_wstring text)
{
	const SIZE_T bytes = (text.len + 1) * sizeof(wchar_t);
	HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
	if (memory == NULL) return IW_FAILED;
	wchar_t* chars = (wchar_t*)GlobalLock(memory);
	if (chars == NULL)
	{
		GlobalFree(memory);
		return IW_FAILED;
	}
	if (text.len != 0) memcpy(chars, text.p, text.len * sizeof(wchar_t));
	chars[text.len] = 0;
	GlobalUnlock(memory);

	if (!OpenClipboard(owner))
	{
		GlobalFree(memory);
		return IW_FAILED;
	}
	EmptyClipboard();
	const bool set = SetClipboardData(CF_UNICODETEXT, memory) != NULL;
	CloseClipboard();
	if (!set) GlobalFree(memory);
	return set ? IW_OK : IW_FAILED;
}

bool iw_clipboard_has_format(UINT format)
{
	return IsClipboardFormatAvailable(format) != FALSE;
}

iw_status iw_clipboard_read_image(HWND owner, iw_image* out, iw_error* error)
{
	if (!OpenClipboard(owner)) return IW_FAILED;
	const HGLOBAL dib = GetClipboardData(CF_DIB);
	iw_status status = IW_FAILED;
	if (dib != NULL) status = iw_image_from_dib(dib, out, error);
	CloseClipboard();
	return status;
}
