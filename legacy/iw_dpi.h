#ifndef IW_LEGACY_DPI_H
#define IW_LEGACY_DPI_H

#include <stdbool.h>
#include <stdint.h>
#include <windows.h>
#include <commctrl.h>

enum
{
	IW_DPI_BASE = 96,
	IW_WM_DPICHANGED = 0x02E0
};

static inline int32_t iw_dpi_scale(int32_t value, UINT dpi)
{
	return dpi == 0 || dpi == IW_DPI_BASE ? value : MulDiv(value, (int32_t)dpi, IW_DPI_BASE);
}

static inline UINT iw_dpi_system(void)
{
	HDC dc = GetDC(NULL);
	if (dc == NULL) return IW_DPI_BASE;
	const int32_t dpi = GetDeviceCaps(dc, LOGPIXELSX);
	ReleaseDC(NULL, dc);
	return dpi > 0 ? (UINT)dpi : IW_DPI_BASE;
}

static inline UINT iw_dpi_window(HWND window)
{
	typedef UINT(WINAPI * iw_get_window_dpi_fn)(HWND);
	const iw_get_window_dpi_fn get = (iw_get_window_dpi_fn)GetProcAddress(GetModuleHandleW(L"user32.dll"),
	                                                                      "GetDpiForWindow");
	const UINT dpi = get != NULL ? get(window) : 0;
	if (dpi != 0) return dpi;
	typedef HRESULT(WINAPI * iw_get_monitor_dpi_fn)(HMONITOR, int, UINT*, UINT*);
	HMODULE shcore = LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (shcore != NULL)
	{
		const iw_get_monitor_dpi_fn monitor_dpi = (iw_get_monitor_dpi_fn)GetProcAddress(shcore, "GetDpiForMonitor");
		UINT x = 0;
		UINT y = 0;
		if (monitor_dpi != NULL) monitor_dpi(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), 0, &x, &y);
		FreeLibrary(shcore);
		if (x != 0) return x;
	}
	return iw_dpi_system();
}

static inline int32_t iw_dpi_metric(int32_t metric, UINT dpi)
{
	if (dpi == 0) return GetSystemMetrics(metric);
	typedef int(WINAPI * iw_get_dpi_metric_fn)(int, UINT);
	const iw_get_dpi_metric_fn get = (iw_get_dpi_metric_fn)GetProcAddress(GetModuleHandleW(L"user32.dll"),
	                                                                      "GetSystemMetricsForDpi");
	return get != NULL ? get(metric, dpi) : MulDiv(GetSystemMetrics(metric), (int32_t)dpi, (int32_t)iw_dpi_system());
}

static inline LOGFONTW iw_dpi_logfont(UINT dpi, UINT action)
{
	typedef BOOL(WINAPI * iw_spi_dpi_fn)(UINT, UINT, PVOID, UINT, UINT);
	const iw_spi_dpi_fn get = (iw_spi_dpi_fn)GetProcAddress(GetModuleHandleW(L"user32.dll"),
	                                                        "SystemParametersInfoForDpi");
	NONCLIENTMETRICSW metrics = {.cbSize = sizeof metrics};
	LOGFONTW font = {0};
	void* data = action == SPI_GETICONTITLELOGFONT ? (void*)&font : (void*)&metrics;
	const UINT size = action == SPI_GETICONTITLELOGFONT ? sizeof font : sizeof metrics;
	if (dpi != 0 && get != NULL && get(action, size, data, 0, dpi))
		return action == SPI_GETICONTITLELOGFONT ? font : metrics.lfMessageFont;
	if (SystemParametersInfoW(action, size, data, 0))
	{
		if (action != SPI_GETICONTITLELOGFONT) font = metrics.lfMessageFont;
	}
	else GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof font, &font);
	if (dpi != 0)
	{
		const int32_t system = (int32_t)iw_dpi_system();
		font.lfHeight = MulDiv(font.lfHeight, (int32_t)dpi, system);
		font.lfWidth = MulDiv(font.lfWidth, (int32_t)dpi, system);
	}
	return font;
}

static inline BOOL iw_dpi_place_window(HWND window, const RECT* bounds)
{
	return SetWindowPos(window, NULL, bounds->left, bounds->top, bounds->right - bounds->left,
	                    bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* Retain the bitmap's mask colour and keep the boundaries between glyphs exact. */
static inline HIMAGELIST iw_dpi_glyph_strip(HINSTANCE instance, UINT resource, int32_t cell, int32_t scaled,
                                            COLORREF mask)
{
	const LPCWSTR name = MAKEINTRESOURCEW(resource);
	const bool alpha = mask == CLR_NONE;
	if (!alpha && cell == scaled)
		return ImageList_LoadImageW(instance, name, cell, 1, mask, IMAGE_BITMAP, LR_CREATEDIBSECTION);
	HBITMAP source = LoadImageW(instance, name, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
	BITMAP bitmap = {0};
	HIMAGELIST images = NULL;
	if (source != NULL && GetObjectW(source, sizeof bitmap, &bitmap) == sizeof bitmap && bitmap.bmWidth >= cell &&
	    bitmap.bmHeight > 0)
	{
		const int32_t count = bitmap.bmWidth / cell;
		const int32_t height = MulDiv(bitmap.bmHeight, scaled, cell);
		BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
		                                 .biWidth = count * scaled,
		                                 .biHeight = height,
		                                 .biPlanes = 1,
		                                 .biBitCount = alpha ? 32 : 24}};
		void* pixels = NULL;
		HBITMAP target = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
		HDC from = alpha ? NULL : CreateCompatibleDC(NULL);
		HDC to = alpha ? NULL : CreateCompatibleDC(NULL);
		bool copied = false;
		if (alpha && target != NULL && bitmap.bmBitsPixel == 32 && bitmap.bmBits != NULL)
		{
			const uint8_t* source_bits = bitmap.bmBits;
			uint32_t* target_bits = pixels;
			for (int32_t y = 0; y < height; ++y)
			{
				const uint32_t* row = (const uint32_t*)(source_bits + (size_t)(y * bitmap.bmHeight / height) *
				                                                          (size_t)bitmap.bmWidthBytes);
				for (int32_t i = 0; i < count; ++i)
					for (int32_t x = 0; x < scaled; ++x)
						target_bits[(size_t)y * (size_t)(count * scaled) + (size_t)(i * scaled + x)] =
							row[i * cell + x * cell / scaled];
			}
			copied = true;
		}
		else if (!alpha && target != NULL && from != NULL && to != NULL)
		{
			HGDIOBJ old_from = SelectObject(from, source);
			HGDIOBJ old_to = SelectObject(to, target);
			if (old_from != NULL && old_to != NULL)
				copied = StretchBlt(to, 0, 0, count * scaled, height, from, 0, 0, count * cell, bitmap.bmHeight,
				                    SRCCOPY) != FALSE;
			if (old_to != NULL) SelectObject(to, old_to);
		}
		if (copied)
		{
			images = ImageList_Create(scaled, height, alpha ? ILC_COLOR32 : ILC_COLOR24 | ILC_MASK, count, 1);
			if (images != NULL &&
			    (alpha ? ImageList_Add(images, target, NULL) : ImageList_AddMasked(images, target, mask)) < 0)
			{
				ImageList_Destroy(images);
				images = NULL;
			}
		}
		if (from != NULL) DeleteDC(from);
		if (to != NULL) DeleteDC(to);
		if (target != NULL) DeleteObject(target);
	}
	if (source != NULL) DeleteObject(source);
	return images;
}

static inline BOOL iw_dpi_toolbar_glyphs(HWND bar, HINSTANCE instance, UINT resource, int32_t cell, UINT dpi)
{
	const int32_t size = iw_dpi_scale(cell, dpi);
	HIMAGELIST images = iw_dpi_glyph_strip(instance, resource, cell, size, RGB(255, 0, 255));
	if (images == NULL) return FALSE;
	HIMAGELIST old = (HIMAGELIST)SendMessageW(bar, TB_SETIMAGELIST, 0, (LPARAM)images);
	if (old != NULL) ImageList_Destroy(old);
	SendMessageW(bar, TB_SETBITMAPSIZE, 0, MAKELPARAM(size, size));
	return TRUE;
}

#endif
