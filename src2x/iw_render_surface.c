/* ImageWalker 2.0, 2.2 and 2.3 in C: the render surface and the cross-fade (WP9). See iw_render_surface.h. */

#include "iw_render_surface.h"

#include <string.h>

/* The header of a 32-bit BI_BITFIELDS bitmap with its three masks after it, as the legacy's BITMAPINFOANDPALETTE lays them out. */
typedef struct iw_dib_info
{
	BITMAPINFOHEADER header;
	DWORD masks[3];
} iw_dib_info;

#define IW_SURFACE_R_MASK 0x00FF0000u
#define IW_SURFACE_G_MASK 0x0000FF00u
#define IW_SURFACE_B_MASK 0x000000FFu

/* Intersects r with the surface's clip. False when nothing is left. */
static bool iw_surface_clip_rect(const iw_surface* surface, RECT* r)
{
	if (r->left < surface->clip.left) r->left = surface->clip.left;
	if (r->top < surface->clip.top) r->top = surface->clip.top;
	if (r->right > surface->clip.right) r->right = surface->clip.right;
	if (r->bottom > surface->clip.bottom) r->bottom = surface->clip.bottom;
	return r->left < r->right && r->top < r->bottom;
}

bool iw_surface_create(iw_surface* surface, HDC target, RECT clip)
{
	iw_dib_info info;
	void* bits = NULL;
	int32_t width;
	int32_t height;

	memset(surface, 0, sizeof *surface);
	if (clip.right <= clip.left || clip.bottom <= clip.top)
	{
		clip.left = 0;
		clip.top = 0;
		clip.right = 1;
		clip.bottom = 1;
	}
	surface->clip = clip;
	width = clip.right - clip.left;
	height = clip.bottom - clip.top;

	surface->dc = CreateCompatibleDC(target);
	if (surface->dc == NULL)
	{
		iw_surface_free(surface);
		return false;
	}

	memset(&info, 0, sizeof info);
	info.header.biSize = sizeof(BITMAPINFOHEADER);
	info.header.biWidth = width;
	info.header.biHeight = -height;
	info.header.biPlanes = 1;
	info.header.biBitCount = 32;
	info.header.biCompression = BI_BITFIELDS;
	info.masks[0] = IW_SURFACE_R_MASK;
	info.masks[1] = IW_SURFACE_G_MASK;
	info.masks[2] = IW_SURFACE_B_MASK;

	surface->bitmap = CreateDIBSection(surface->dc, (const BITMAPINFO*)&info, DIB_RGB_COLORS, &bits, NULL, 0);
	if (surface->bitmap == NULL || bits == NULL)
	{
		iw_surface_free(surface);
		return false;
	}
	surface->bits = (uint8_t*)bits;
	surface->stride = (uint32_t)width * 4u;
	surface->previous = (HBITMAP)SelectObject(surface->dc, surface->bitmap);
	SetViewportOrgEx(surface->dc, -clip.left, -clip.top, NULL);
	SelectObject(surface->dc, GetStockObject(HOLLOW_BRUSH));
	SetBkMode(surface->dc, TRANSPARENT);
	return true;
}

void iw_surface_free(iw_surface* surface)
{
	if (surface->dc != NULL)
	{
		if (surface->bitmap != NULL)
		{
			SelectObject(surface->dc, surface->previous);
			DeleteObject(surface->bitmap);
		}
		DeleteDC(surface->dc);
	}
	surface->dc = NULL;
	surface->bitmap = NULL;
	surface->previous = NULL;
	surface->bits = NULL;
	surface->stride = 0;
	surface->clip.left = surface->clip.top = surface->clip.right = surface->clip.bottom = 0;
}

bool iw_surface_valid(const iw_surface* surface)
{
	return surface->dc != NULL && surface->bitmap != NULL;
}

void iw_surface_flip(const iw_surface* surface, HDC target)
{
	if (!iw_surface_valid(surface)) return;
	BitBlt(target, surface->clip.left, surface->clip.top, surface->clip.right - surface->clip.left,
	       surface->clip.bottom - surface->clip.top, surface->dc, surface->clip.left, surface->clip.top, SRCCOPY);
}

void iw_surface_flip_alpha(const iw_surface* surface, HDC target, RECT out, int32_t opacity)
{
	BLENDFUNCTION blend;
	const int32_t clamped = opacity < 0 ? 0 : opacity > 255 ? 255 : opacity;

	if (!iw_surface_valid(surface)) return;
	memset(&blend, 0, sizeof blend);
	blend.BlendOp = AC_SRC_OVER;
	blend.SourceConstantAlpha = (BYTE)clamped;
	AlphaBlend(target, out.left, out.top, out.right - out.left, out.bottom - out.top, surface->dc, surface->clip.left,
	           surface->clip.top, surface->clip.right - surface->clip.left, surface->clip.bottom - surface->clip.top,
	           blend);
}

void iw_surface_fill(const iw_surface* surface, COLORREF colour, RECT rect)
{
	HBRUSH brush;

	if (!iw_surface_valid(surface) || !iw_surface_clip_rect(surface, &rect)) return;
	brush = iw_style_brush(colour & 0xFFFFFFu);
	FillRect(surface->dc, &rect, brush);
}

void iw_surface_rect(const iw_surface* surface, RECT rect, COLORREF border, COLORREF fill)
{
	HGDIOBJ old_pen;
	HGDIOBJ old_brush;

	if (!iw_surface_valid(surface)) return;
	iw_surface_fill(surface, fill, rect);
	old_pen = SelectObject(surface->dc, iw_style_pen(border & 0xFFFFFFu, 0));
	old_brush = SelectObject(surface->dc, GetStockObject(HOLLOW_BRUSH));
	Rectangle(surface->dc, rect.left, rect.top, rect.right, rect.bottom);
	SelectObject(surface->dc, old_brush);
	SelectObject(surface->dc, old_pen);
}

void iw_surface_outline(const iw_surface* surface, RECT rect, COLORREF colour)
{
	HGDIOBJ old_pen;
	HGDIOBJ old_brush;

	if (!iw_surface_valid(surface)) return;
	old_pen = SelectObject(surface->dc, iw_style_pen(colour & 0xFFFFFFu, 0));
	old_brush = SelectObject(surface->dc, GetStockObject(HOLLOW_BRUSH));
	Rectangle(surface->dc, rect.left, rect.top, rect.right, rect.bottom);
	SelectObject(surface->dc, old_brush);
	SelectObject(surface->dc, old_pen);
}

void iw_surface_blend(const iw_surface* surface, COLORREF colour, RECT rect)
{
	/* The legacy swaps the colour's red and blue into the DIB's order, then halves every byte of both before adding them. */
	const uint32_t bgr = colour & 0xFFFFFFu;
	const uint32_t src = ((bgr & 0xFFu) << 16) | (bgr & 0x00FF00u) | ((bgr >> 16) & 0xFFu);
	const uint32_t half = (src & 0xFEFEFEFEu) >> 1;
	int32_t x;
	int32_t y;

	if (!iw_surface_valid(surface) || !iw_surface_clip_rect(surface, &rect)) return;
	for (y = rect.top; y < rect.bottom; ++y)
	{
		uint32_t* row = (uint32_t*)(surface->bits + (size_t)(y - surface->clip.top) * surface->stride);

		row += rect.left - surface->clip.left;
		for (x = rect.left; x < rect.right; ++x, ++row)
		{
			*row = ((*row & 0xFEFEFEFEu) >> 1) + half;
		}
	}
}

void iw_surface_line(const iw_surface* surface, int32_t x1, int32_t y1, int32_t x2, int32_t y2, COLORREF colour,
                     int32_t width)
{
	HGDIOBJ old_pen;

	if (!iw_surface_valid(surface)) return;
	old_pen = SelectObject(surface->dc, iw_style_pen(colour & 0xFFFFFFu, width < 0 ? 0 : width));
	MoveToEx(surface->dc, x1, y1, NULL);
	LineTo(surface->dc, x2, y2);
	SelectObject(surface->dc, old_pen);
}

void iw_surface_text(const iw_surface* surface, iw_wstring text, RECT rect, iw_font font, iw_text_style style,
                     COLORREF colour)
{
	HGDIOBJ old_font;

	if (!iw_surface_valid(surface) || text.len == 0) return;
	old_font = SelectObject(surface->dc, iw_style_font(font));
	SetTextColor(surface->dc, colour & 0xFFFFFFu);
	DrawTextW(surface->dc, text.p, (int)text.len, &rect, iw_style_text_flags(style));
	SelectObject(surface->dc, old_font);
}

void iw_surface_page(const iw_surface* surface, const iw_page* page, RECT rect)
{
	if (!iw_surface_valid(surface)) return;
	iw_draw_page(surface->dc, page, rect);
}

void iw_surface_focus(const iw_surface* surface, RECT rect)
{
	if (!iw_surface_valid(surface)) return;
	DrawFocusRect(surface->dc, &rect);
}

/* ---- The cross-fade ----------------------------------------------------------------------------------------------------- */

int32_t iw_fade_step_for(int32_t steps)
{
	const int32_t ticks = steps < 1 ? 1 : steps;
	const int32_t step = 255 / ticks;
	return step < 1 ? 1 : step;
}

static void iw_fade_release(iw_fade* fade)
{
	if (fade->dc != NULL)
	{
		SelectObject(fade->dc, fade->previous);
		if (fade->bitmap != NULL) DeleteObject(fade->bitmap);
		DeleteDC(fade->dc);
	}
	fade->dc = NULL;
	fade->bitmap = NULL;
	fade->previous = NULL;
}

bool iw_fade_active(const iw_fade* fade)
{
	return fade->alpha > 0;
}

void iw_fade_clear(iw_fade* fade)
{
	fade->alpha = 0;
	iw_fade_release(fade);
}

void iw_fade_capture(iw_fade* fade, HWND window, int32_t steps)
{
	RECT rect;
	HDC client;
	int32_t width;
	int32_t height;

	if (window == NULL || !IsWindow(window) || !IsWindowVisible(window)) return;
	if (!GetClientRect(window, &rect) || rect.right <= rect.left || rect.bottom <= rect.top) return;
	width = rect.right - rect.left;
	height = rect.bottom - rect.top;

	if (iw_fade_active(fade) && fade->dc != NULL && EqualRect(&rect, &fade->rect))
	{
		/* Mid-fade the composite on screen is the only truth, so it is read back rather than re-rendered. */
		UpdateWindow(window);
		client = GetDC(window);
		if (client != NULL)
		{
			BitBlt(fade->dc, rect.left, rect.top, width, height, client, rect.left, rect.top, SRCCOPY);
			ReleaseDC(window, client);
		}
	}
	else
	{
		/* The new buffer becomes live only once the window has painted into it, because that paint reads the old one. */
		HDC dc;
		HBITMAP bitmap;
		HBITMAP previous;

		client = GetDC(window);
		if (client == NULL) return;
		dc = CreateCompatibleDC(client);
		bitmap = dc != NULL ? CreateCompatibleBitmap(client, width, height) : NULL;
		ReleaseDC(window, client);
		if (dc == NULL || bitmap == NULL)
		{
			if (dc != NULL) DeleteDC(dc);
			if (bitmap != NULL) DeleteObject(bitmap);
			fade->alpha = 0;
			iw_fade_release(fade);
			return;
		}
		previous = (HBITMAP)SelectObject(dc, bitmap);
		SetWindowOrgEx(dc, rect.left, rect.top, NULL);
		SendMessageW(window, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT | PRF_CHILDREN);

		iw_fade_release(fade);
		fade->dc = dc;
		fade->bitmap = bitmap;
		fade->previous = previous;
		fade->rect = rect;
	}
	fade->alpha = 255;
	fade->step = iw_fade_step_for(steps);
}

void iw_fade_draw(iw_fade* fade, HWND window, HDC dc)
{
	RECT rect;
	BLENDFUNCTION blend;
	int32_t width;
	int32_t height;

	if (fade->alpha <= 0 || fade->dc == NULL) return;
	if (!GetClientRect(window, &rect) || !EqualRect(&rect, &fade->rect))
	{
		/* A resize part way through leaves a capture of the wrong shape. */
		fade->alpha = 0;
		return;
	}
	width = fade->rect.right - fade->rect.left;
	height = fade->rect.bottom - fade->rect.top;
	memset(&blend, 0, sizeof blend);
	blend.BlendOp = AC_SRC_OVER;
	blend.SourceConstantAlpha = (BYTE)(fade->alpha > 255 ? 255 : fade->alpha);
	AlphaBlend(dc, fade->rect.left, fade->rect.top, width, height, fade->dc, fade->rect.left, fade->rect.top, width,
	           height, blend);
}

bool iw_fade_animate(iw_fade* fade)
{
	if (fade->alpha <= 0) return false;
	fade->alpha -= fade->step;
	if (fade->alpha <= 0)
	{
		fade->alpha = 0;
		iw_fade_release(fade);
	}
	return true;
}
