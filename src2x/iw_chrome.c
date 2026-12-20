/* ImageWalker 2.0, 2.2 and 2.3 in C: the chrome rows and the logo (iw_chrome.h).

   The row layout is the legacy's CChromeLayout (include\iw\chromelayout.h). The logo is the plasma of its logowindow.h,
   kept bit for bit: the palette ramps, the plasma step and the cosine table are the original arithmetic. */

#include "iw_chrome.h"

#include "iw_app.h"
#include "iw_style.h"

#include <string.h>
#include <windows.h>

#include <commctrl.h>

#define IW_CHROME_EDGE_X 4 /* the outside padding of a row block, and the gap between items, at 96 dpi */
#define IW_CHROME_EDGE_Y 3
#define IW_CHROME_GAP_X 4
#define IW_CHROME_GAP_Y 3
#define IW_CHROME_TOOLBAR_MIN 22
#define IW_LOGO_WIDTH 50
#define IW_LOGO_HEIGHT 20
#define IW_LOGO_ICON 16

static int iw_chrome_scale(int n)
{
	return iw_ui_px(n);
}

void iw_chrome_clear(iw_chrome_rows* chrome)
{
	chrome->count = 0;
}

void iw_chrome_add(iw_chrome_rows* chrome, int32_t row, HWND window, iw_chrome_kind kind, iw_chrome_align align,
                   int32_t priority, bool wanted, int32_t width)
{
	if (window == NULL || !IsWindow(window) || chrome->count >= IW_CHROME_ITEMS) return;
	iw_row_item* item = &chrome->items[chrome->count++];
	item->row = row;
	item->window = window;
	item->kind = kind;
	item->align = align;
	item->priority = priority;
	item->wanted = wanted;
	item->width = width;
}

static int iw_chrome_measure_height(const iw_row_item* item)
{
	switch (item->kind)
	{
	case IW_CHROME_TOOLBAR:
	{
		const DWORD size = (DWORD)SendMessageW(item->window, TB_GETBUTTONSIZE, 0, 0);
		const int cy = (int)HIWORD(size);
		return cy > 0 ? cy + iw_ui_px(2) : iw_ui_px(IW_CHROME_TOOLBAR_MIN);
	}
	case IW_CHROME_COMBO:
	{
		int cy = (int)SendMessageW(item->window, CB_GETITEMHEIGHT, (WPARAM)-1, 0);
		if (cy <= 0) cy = iw_ui_px(16);
		return cy + 2 * iw_ui_metric(SM_CYEDGE) + iw_ui_px(2);
	}
	default:
	{
		RECT rc;
		GetWindowRect(item->window, &rc);
		return rc.bottom - rc.top;
	}
	}
}

static int iw_chrome_measure_width(const iw_row_item* item, int cy_row)
{
	if (item->kind == IW_CHROME_TOOLBAR)
	{
		SIZE size = {0, 0};
		if (SendMessageW(item->window, TB_GETMAXSIZE, 0, (LPARAM)&size) && size.cx > 0) return size.cx;
	}
	return item->width > 0 ? item->width : cy_row * 4;
}

static void iw_chrome_hide(HWND window)
{
	SetWindowPos(window, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW);
}

/* Places a chrome item in its row cell. Combo containers size their own child combo's dropped height. */
static void iw_chrome_place(const iw_row_item* item, int x, int y, int cx, int cy)
{
	SetWindowPos(item->window, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

/* One row: the items it holds, dropped by priority until they fit, then placed. */
static void iw_chrome_layout_row(const iw_chrome_rows* chrome, int32_t row, RECT* rect)
{
	const iw_row_item* list[IW_CHROME_ITEMS];
	size_t n = 0;
	for (size_t i = 0; i < chrome->count; ++i)
	{
		if (chrome->items[i].row == row) list[n++] = &chrome->items[i];
	}
	if (n == 0) return;

	int cy_row = 0;
	for (size_t i = 0; i < n; ++i)
	{
		if (!list[i]->wanted) continue;
		const int height = iw_chrome_measure_height(list[i]);
		if (height > cy_row) cy_row = height;
	}

	/* A row where nothing is wanted still has to put its windows away. */
	if (cy_row <= 0)
	{
		for (size_t i = 0; i < n; ++i) iw_chrome_hide(list[i]->window);
		return;
	}

	const int edge = iw_chrome_scale(IW_CHROME_EDGE_X);
	const int gap = iw_chrome_scale(IW_CHROME_GAP_X);
	const int cx_row = (rect->right - rect->left) - 2 * edge;

	bool shown[IW_CHROME_ITEMS];
	for (size_t i = 0; i < n; ++i) shown[i] = list[i]->wanted;

	/* Decide what fits. Stretch items are never dropped, only squeezed. */
	for (;;)
	{
		int required = 0;
		for (size_t i = 0; i < n; ++i)
		{
			if (!shown[i]) continue;
			required += (list[i]->align == IW_CHROME_STRETCH ? cy_row * 6 : iw_chrome_measure_width(list[i], cy_row)) +
			            gap;
		}
		if (required > 0) required -= gap;
		if (required <= cx_row) break;

		size_t drop = n;
		for (size_t i = 0; i < n; ++i)
		{
			if (!shown[i] || list[i]->align == IW_CHROME_STRETCH) continue;
			if (drop == n || list[i]->priority < list[drop]->priority) drop = i;
		}
		if (drop == n) break; /* only stretch items are left: let them squeeze */
		shown[drop] = false;
	}

	int x_left = rect->left + edge;
	int x_right = rect->right - edge;

	/* Right-aligned items first, so the stretch item knows its budget. */
	for (size_t k = n; k-- > 0;)
	{
		const iw_row_item* item = list[k];
		if (item->align != IW_CHROME_RIGHT) continue;
		if (!shown[k])
		{
			iw_chrome_hide(item->window);
			continue;
		}
		const int cx = iw_chrome_measure_width(item, cy_row);
		x_right -= cx;
		iw_chrome_place(item, x_right, rect->top, cx, cy_row);
		x_right -= gap;
	}

	for (size_t k = 0; k < n; ++k)
	{
		const iw_row_item* item = list[k];
		if (item->align != IW_CHROME_LEFT) continue;
		if (!shown[k])
		{
			iw_chrome_hide(item->window);
			continue;
		}
		const int cx = iw_chrome_measure_width(item, cy_row);
		iw_chrome_place(item, x_left, rect->top, cx, cy_row);
		x_left += cx + gap;
	}

	for (size_t k = 0; k < n; ++k)
	{
		const iw_row_item* item = list[k];
		if (item->align != IW_CHROME_STRETCH) continue;
		if (!shown[k])
		{
			iw_chrome_hide(item->window);
			continue;
		}
		iw_chrome_place(item, x_left, rect->top, x_right > x_left ? x_right - x_left : 0, cy_row);
	}

	bool any = false;
	for (size_t i = 0; i < n; ++i) any = any || shown[i];
	if (any) rect->top += cy_row + iw_chrome_scale(IW_CHROME_GAP_Y);
}

void iw_chrome_layout(const iw_chrome_rows* chrome, RECT* rect)
{
	if (chrome->count == 0) return;
	int32_t max_row = 0;
	for (size_t i = 0; i < chrome->count; ++i)
	{
		if (chrome->items[i].row > max_row) max_row = chrome->items[i].row;
	}
	rect->top += iw_chrome_scale(IW_CHROME_EDGE_Y);
	for (int32_t row = 0; row <= max_row; ++row) iw_chrome_layout_row(chrome, row, rect);
	rect->top += iw_chrome_scale(IW_CHROME_EDGE_Y);
}

/* The logo. The arithmetic below is the legacy's, kept as it was. ------------------------------------------------------- */

typedef struct iw_logo_palette
{
	BITMAPINFOHEADER header;
	RGBQUAD colors[256];
} iw_logo_palette;

static struct
{
	HWND window;
	HICON icon;
	int cx;
	int cy;
	int stride;
	int fade; /* the palette's fade step: +2 while it brightens, -1 while it fades, 0 at rest */
	int bias;
	bool working;
	bool hover;
	uint8_t p1;
	uint8_t p2;
	uint8_t p3;
	uint8_t p4;
	uint8_t* pixels;
	size_t pixel_bytes;
	iw_logo_palette bmi;
	bool class_registered;
} iw_logo_state;

/* (127 * cos(i * PI / 64)) + 128, quantised, as the original spelled it out. */
static const uint8_t iw_logo_cosinus_table[256] = {
	0xFF, 0xFE, 0xFE, 0xFD, 0xFC, 0xFB, 0xF9, 0xF7, 0xF5, 0xF2, 0xF0, 0xEC, 0xE9, 0xE6, 0xE2, 0xDE, 0xD9, 0xD5, 0xD0,
	0xCB, 0xC6, 0xC1, 0xBB, 0xB6, 0xB0, 0xAA, 0xA4, 0x9E, 0x98, 0x92, 0x8C, 0x86, 0x7F, 0x79, 0x73, 0x6D, 0x67, 0x61,
	0x5B, 0x55, 0x4F, 0x49, 0x44, 0x3E, 0x39, 0x34, 0x2F, 0x2A, 0x26, 0x21, 0x1D, 0x19, 0x16, 0x13, 0x0F, 0x0D, 0x0A,
	0x08, 0x06, 0x04, 0x03, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x02, 0x03, 0x04, 0x06, 0x08, 0x0A, 0x0D, 0x0F, 0x13,
	0x16, 0x19, 0x1D, 0x21, 0x26, 0x2A, 0x2F, 0x34, 0x39, 0x3E, 0x44, 0x49, 0x4F, 0x55, 0x5B, 0x61, 0x67, 0x6D, 0x73,
	0x79, 0x80, 0x86, 0x8C, 0x92, 0x98, 0x9E, 0xA4, 0xAA, 0xB0, 0xB6, 0xBB, 0xC1, 0xC6, 0xCB, 0xD0, 0xD5, 0xD9, 0xDE,
	0xE2, 0xE6, 0xE9, 0xEC, 0xF0, 0xF2, 0xF5, 0xF7, 0xF9, 0xFB, 0xFC, 0xFD, 0xFE, 0xFE, 0xFF, 0xFE, 0xFE, 0xFD, 0xFC,
	0xFB, 0xF9, 0xF7, 0xF5, 0xF2, 0xF0, 0xEC, 0xE9, 0xE6, 0xE2, 0xDE, 0xD9, 0xD5, 0xD0, 0xCB, 0xC6, 0xC1, 0xBB, 0xB6,
	0xB0, 0xAA, 0xA4, 0x9E, 0x98, 0x92, 0x8C, 0x86, 0x7F, 0x79, 0x73, 0x6D, 0x67, 0x61, 0x5B, 0x55, 0x4F, 0x49, 0x44,
	0x3E, 0x39, 0x34, 0x2F, 0x2A, 0x26, 0x21, 0x1D, 0x19, 0x16, 0x13, 0x0F, 0x0D, 0x0A, 0x08, 0x06, 0x04, 0x03, 0x02,
	0x01, 0x01, 0x01, 0x01, 0x01, 0x02, 0x03, 0x04, 0x06, 0x08, 0x0A, 0x0D, 0x0F, 0x13, 0x16, 0x19, 0x1D, 0x21, 0x26,
	0x2A, 0x2F, 0x34, 0x39, 0x3E, 0x44, 0x49, 0x4F, 0x55, 0x5B, 0x61, 0x67, 0x6D, 0x73, 0x79, 0x80, 0x86, 0x8C, 0x92,
	0x98, 0x9E, 0xA4, 0xAA, 0xB0, 0xB6, 0xBB, 0xC1, 0xC6, 0xCB, 0xD0, 0xD5, 0xD9, 0xDE, 0xE2, 0xE6, 0xE9, 0xEC, 0xF0,
	0xF2, 0xF5, 0xF7, 0xF9, 0xFB, 0xFC, 0xFD, 0xFE, 0xFE,
};

static int iw_logo_cosinus(uint8_t n)
{
	return iw_logo_cosinus_table[n];
}

/* The palette is the animation: the pixel data is a fixed interference pattern and the ramp is what fades it. */
static void iw_logo_init_palette(void)
{
	if (iw_logo_state.fade > 0)
	{
		iw_logo_state.bias += iw_logo_state.fade;
		if (iw_logo_state.bias >= 20)
		{
			iw_logo_state.fade = 0;
			iw_logo_state.bias = 20;
		}
	}
	else if (iw_logo_state.fade < 0)
	{
		iw_logo_state.bias += iw_logo_state.fade;
		if (iw_logo_state.bias <= 0)
		{
			iw_logo_state.fade = 0;
			iw_logo_state.bias = 0;
		}
	}

	for (int i = 0; i < 256; i++)
	{
		const int c1 = iw_logo_cosinus((uint8_t)i);
		const int c2 = iw_logo_cosinus((uint8_t)((i + 32) & 0xff));
		const int c3 = iw_logo_cosinus((uint8_t)((i + 64) & 0xff));
		const int base = ((c1 + c2 + c3) >> 2) + 64;

		int r = 0;
		int g = 0;
		int b = 0;
		const int bias = iw_logo_state.bias;
		if (bias <= 0)
		{
			r = g = b = base;
		}
		else if (bias <= 4)
		{
			const int c = base * 15;
			r = (c + c1) >> 4;
			g = (c + c2) >> 4;
			b = (c + c3) >> 4;
		}
		else if (bias <= 8)
		{
			const int c = base * 7;
			r = (c + c1) >> 3;
			g = (c + c2) >> 3;
			b = (c + c3) >> 3;
		}
		else if (bias <= 12)
		{
			const int c = base * 3;
			r = (c + c1) >> 2;
			g = (c + c2) >> 2;
			b = (c + c3) >> 2;
		}
		else if (bias <= 16)
		{
			r = (base + c1) >> 1;
			g = (base + c2) >> 1;
			b = (base + c3) >> 1;
		}
		else
		{
			r = c1;
			g = c2;
			b = c3;
		}

		/* The original stored a COLORREF straight into the RGBQUAD slots, so the red and blue ramps land swapped. Kept,
		   because that is the colour the plasma has always been. */
		iw_logo_state.bmi.colors[i].rgbBlue = (BYTE)r;
		iw_logo_state.bmi.colors[i].rgbGreen = (BYTE)g;
		iw_logo_state.bmi.colors[i].rgbRed = (BYTE)b;
		iw_logo_state.bmi.colors[i].rgbReserved = 0;
	}
}

static void iw_logo_step(void)
{
	if (iw_logo_state.pixels == NULL) return;
	uint8_t* video = iw_logo_state.pixels;
	size_t v = 0;
	uint8_t t1 = iw_logo_state.p1;
	uint8_t t2 = iw_logo_state.p2;

	for (int y = 0; y < iw_logo_state.cy; y++)
	{
		uint8_t t3 = iw_logo_state.p3;
		uint8_t t4 = iw_logo_state.p4;
		const int t = iw_logo_cosinus(t1) + iw_logo_cosinus(t2);

		for (int x = 0; x < iw_logo_state.stride; x += 4)
		{
			uint32_t c = (uint32_t)((t + iw_logo_cosinus(t3++) + iw_logo_cosinus(t4)) >> 2);
			t4 += 3;
			c |= ((uint32_t)(t + iw_logo_cosinus(t3++) + iw_logo_cosinus(t4)) << 6) & 0x0000ff00u;
			t4 += 3;
			c |= ((uint32_t)(t + iw_logo_cosinus(t3++) + iw_logo_cosinus(t4)) << 14) & 0x00ff0000u;
			t4 += 3;
			c |= ((uint32_t)(t + iw_logo_cosinus(t3++) + iw_logo_cosinus(t4)) << 22) & 0xff000000u;
			t4 += 3;

			video[v + 0] = (uint8_t)c;
			video[v + 1] = (uint8_t)(c >> 8);
			video[v + 2] = (uint8_t)(c >> 16);
			video[v + 3] = (uint8_t)(c >> 24);
			v += 4;
		}

		t1 += 2;
		t2 += 1;
	}

	iw_logo_state.p1 += 1;
	iw_logo_state.p2 -= 2;
	iw_logo_state.p3 += 3;
	iw_logo_state.p4 -= 4;
}

static void iw_logo_set_fade_step(void)
{
	iw_logo_state.fade = (iw_logo_state.working || iw_logo_state.hover) ? 2 : -1;
}

static void iw_logo_rebuild(void)
{
	RECT rc = {0, 0, 0, 0};
	GetClientRect(iw_logo_state.window, &rc);
	const int cx = rc.right - rc.left;
	const int cy = rc.bottom - rc.top;
	if (cx <= 0 || cy <= 0 || (cx == iw_logo_state.cx && cy == iw_logo_state.cy)) return;

	iw_logo_state.cx = cx;
	iw_logo_state.cy = cy;
	iw_logo_state.stride = (cx + 3) & ~3; /* step writes whole DWORDs per row */

	const size_t bytes = (size_t)iw_logo_state.stride * (size_t)cy;
	if (bytes > iw_logo_state.pixel_bytes)
	{
		iw_mem_free(iw_logo_state.pixels);
		iw_logo_state.pixels = (uint8_t*)iw_mem_alloc(bytes);
		iw_logo_state.pixel_bytes = iw_logo_state.pixels != NULL ? bytes : 0;
	}
	if (iw_logo_state.pixels == NULL) return;
	memset(iw_logo_state.pixels, 0, bytes);

	memset(&iw_logo_state.bmi, 0, sizeof iw_logo_state.bmi);
	iw_logo_state.bmi.header.biSize = sizeof(BITMAPINFOHEADER);
	iw_logo_state.bmi.header.biWidth = iw_logo_state.stride;
	iw_logo_state.bmi.header.biHeight = cy;
	iw_logo_state.bmi.header.biPlanes = 1;
	iw_logo_state.bmi.header.biBitCount = 8;
	iw_logo_state.bmi.header.biCompression = BI_RGB;
	iw_logo_state.bmi.header.biClrUsed = 256;
	iw_logo_state.bmi.header.biClrImportant = 256;

	iw_logo_init_palette();
	iw_logo_step();
}

/* Double-buffered, so the overlay does not flicker over the plasma. */
static void iw_logo_paint(HDC hdc)
{
	RECT rc = {0, 0, 0, 0};
	GetClientRect(iw_logo_state.window, &rc);
	const int cx = rc.right - rc.left;
	const int cy = rc.bottom - rc.top;
	if (cx <= 0 || cy <= 0 || iw_logo_state.cx <= 0 || iw_logo_state.cy <= 0 || iw_logo_state.pixels == NULL) return;

	HDC memory = CreateCompatibleDC(hdc);
	if (memory == NULL) return;
	HBITMAP bitmap = CreateCompatibleBitmap(hdc, cx, cy);
	if (bitmap == NULL)
	{
		DeleteDC(memory);
		return;
	}
	HGDIOBJ old = SelectObject(memory, bitmap);

	StretchDIBits(memory, 0, 0, cx, cy, 0, 0, iw_logo_state.cx, iw_logo_state.cy, iw_logo_state.pixels,
	              (const BITMAPINFO*)&iw_logo_state.bmi, DIB_RGB_COLORS, SRCCOPY);
	if (iw_logo_state.icon != NULL)
	{
		const int32_t icon = iw_ui_px(IW_LOGO_ICON);
		DrawIconEx(memory, (cx - icon) / 2, (cy - icon) / 2, iw_logo_state.icon, icon, icon, 0, NULL, DI_NORMAL);
	}
	BitBlt(hdc, 0, 0, cx, cy, memory, 0, 0, SRCCOPY);

	SelectObject(memory, old);
	DeleteObject(bitmap);
	DeleteDC(memory);
}

static LRESULT CALLBACK iw_logo_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE:
	case WM_SIZE: iw_logo_rebuild(); break;

	case WM_ERASEBKGND: return 1;

	case WM_PAINT:
	case WM_PRINTCLIENT:
		if (wparam != 0)
		{
			iw_logo_paint((HDC)wparam);
		}
		else
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hwnd, &ps);
			iw_logo_paint(dc);
			EndPaint(hwnd, &ps);
		}
		return 0;

	case WM_MOUSEMOVE:
		if (!iw_logo_state.hover)
		{
			iw_logo_state.hover = true;
			iw_logo_set_fade_step();
			TRACKMOUSEEVENT tme;
			memset(&tme, 0, sizeof tme);
			tme.cbSize = sizeof tme;
			tme.dwFlags = TME_LEAVE;
			tme.hwndTrack = hwnd;
			TrackMouseEvent(&tme);
		}
		return 0;

	case WM_MOUSELEAVE:
		iw_logo_state.hover = false;
		iw_logo_set_fade_step();
		return 0;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool iw_logo_create(HWND parent, HWND* out)
{
	if (!iw_logo_state.class_registered)
	{
		WNDCLASSEXW cls;
		memset(&cls, 0, sizeof cls);
		cls.cbSize = sizeof cls;
		cls.style = CS_HREDRAW | CS_VREDRAW;
		cls.lpfnWndProc = iw_logo_proc;
		cls.hInstance = app.ui.instance;
		cls.lpszClassName = IW_CLASS_LOGO;
		if (RegisterClassExW(&cls) == 0) return false;
		iw_logo_state.class_registered = true;
	}
	iw_logo_state.icon = iw_style_icon(IW_ICON_IMAGEWALKER);
	HWND window = CreateWindowExW(0, IW_CLASS_LOGO, NULL, WS_CHILD | WS_VISIBLE, 0, 0, iw_ui_px(IW_LOGO_WIDTH),
	                              iw_ui_px(IW_LOGO_HEIGHT), parent, NULL, app.ui.instance, NULL);
	if (window == NULL) return false;
	iw_logo_state.window = window;
	*out = window;
	return true;
}

void iw_logo_free(void)
{
	iw_mem_free(iw_logo_state.pixels);
	iw_logo_state.pixels = NULL;
	iw_logo_state.pixel_bytes = 0;
	iw_logo_state.window = NULL;
}

void iw_logo_set_dpi(void)
{
	if (iw_logo_state.window != NULL)
		SetWindowPos(iw_logo_state.window, NULL, 0, 0, iw_ui_px(IW_LOGO_WIDTH), iw_ui_px(IW_LOGO_HEIGHT),
		             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* Steps the plasma and repaints, but only while the logo is visible, so a hidden logo costs nothing. */
void iw_logo_tick(void)
{
	if (iw_logo_state.window == NULL || !IsWindowVisible(iw_logo_state.window)) return;
	if (iw_logo_state.fade != 0) iw_logo_init_palette();
	iw_logo_step();
	InvalidateRect(iw_logo_state.window, NULL, FALSE);
}

void iw_logo_set_working(bool working)
{
	if (iw_logo_state.working != working)
	{
		iw_logo_state.working = working;
		iw_logo_set_fade_step();
	}
}
