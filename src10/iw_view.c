/* The scrolling pane both views share (CViewBase): the scroll bars in their gutters, the offscreen picture and the
   paint. A derived view supplies draw (its OnDraw) and, when it has a strip of its own, layout (LayoutControls). */

#include "iw_app.h"

#include "resource.h"

enum
{
	IW_BAR_RANGE = 10000, /* kBarRange: the scroll bars' span, whatever the content */
	IW_LINE_DEFAULT = 16, /* m_nScrollLineY: one wheel notch or arrow press, until a grid sets it */
	IW_LINE_ACROSS = 16,  /* the horizontal bar's arrow step */
	IW_WHEEL_LINES = 3,   /* the lines a wheel notch scrolls when the system reports none */
};

static int32_t view_max(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static int32_t view_min(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

/* n held to [0, limit] (CViewBase::Clamp). */
static int32_t view_clamp(int32_t n, int32_t limit)
{
	limit = view_max(limit, 0);
	return n < 0 ? 0 : (n > limit ? limit : n);
}

/* n as a fraction of total, on the bars' scale (CViewBase::Fraction). */
static int32_t view_fraction(int32_t n, int32_t total)
{
	return total > 0 ? MulDiv(n, IW_BAR_RANGE, total) : 0;
}

static int32_t rect_width(const RECT* r)
{
	return r->right - r->left;
}

static int32_t rect_height(const RECT* r)
{
	return r->bottom - r->top;
}

static bool window_is_visible_style(HWND window)
{
	return (GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) != 0;
}

static void set_bar_info(HWND bar, bool show, int32_t page, int32_t total, int32_t pos)
{
	if (!show || !IsWindow(bar)) return;

	SCROLLINFO info = {(UINT)sizeof(SCROLLINFO), SIF_PAGE | SIF_RANGE | SIF_POS};
	info.nMin = 0;
	info.nMax = IW_BAR_RANGE;
	info.nPage = (UINT)view_fraction(page, total);
	info.nPos = view_fraction(pos, total);
	SCROLLINFO current = {.cbSize = sizeof current, .fMask = info.fMask};
	if (GetScrollInfo(bar, SB_CTL, &current) && current.nMin == info.nMin && current.nMax == info.nMax &&
	    current.nPage == info.nPage && current.nPos == info.nPos)
		return;
	SetScrollInfo(bar, SB_CTL, &info, FALSE);
	InvalidateRect(bar, NULL, FALSE);
}

void iw_view_place_control(HWND control, RECT rect)
{
	if (!IsWindow(control)) return;

	RECT current;
	GetWindowRect(control, &current);
	MapWindowPoints(NULL, GetParent(control), (POINT*)&current, 2);
	if (EqualRect(&current, &rect) && window_is_visible_style(control)) return;

	SetWindowPos(control, NULL, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
	             SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void iw_view_hide_control(HWND control)
{
	if (IsWindow(control) && window_is_visible_style(control)) ShowWindow(control, SW_HIDE);
}

static void layout_gutters(iw_view_base* view, bool bar_v, bool bar_h)
{
	RECT client;
	GetClientRect(view->hwnd, &client);
	if (view->layout != NULL) view->layout(view, client);

	const int32_t cx = view->gutter.cx;
	const int32_t cy = view->gutter.cy;
	if (bar_v && cx > 0)
		iw_view_place_control(view->bar_v, (RECT){client.right - cx, 0, client.right,
		                                          view_max(rect_height(&client) - cy - view->reserved_bottom, 0)});
	else iw_view_hide_control(view->bar_v);

	if (bar_h && cy > 0)
		iw_view_place_control(view->bar_h,
		                      (RECT){0, client.bottom - cy,
		                             view_max(rect_width(&client) - cx - view->reserved_right, 0), client.bottom});
	else iw_view_hide_control(view->bar_h);
}

RECT iw_view_rect(const iw_view_base* view)
{
	RECT r;
	GetClientRect(view->hwnd, &r);
	r.right = view_max(r.right - view->gutter.cx, 0);
	r.bottom = view_max(r.bottom - view->gutter.cy, 0);
	return r;
}

void iw_view_scroll_to(iw_view_base* view, int32_t x, int32_t y)
{
	const RECT r = iw_view_rect(view);
	y = view_clamp(y, view->scroll_size.cy - rect_height(&r));
	x = view_clamp(x, view->scroll_size.cx - rect_width(&r));

	if (y != view->scroll.y)
	{
		const int32_t yo = view->scroll.y - y;
		view->scroll.y = y;
		if (IsWindowVisible(view->bar_v))
			SetScrollPos(view->bar_v, SB_CTL, view_fraction(y, view->scroll_size.cy), TRUE);
		ScrollWindowEx(view->hwnd, 0, yo, &r, &r, NULL, NULL, SW_INVALIDATE);
		if (view->scrolled != NULL) view->scrolled();
	}

	if (x != view->scroll.x)
	{
		const int32_t xo = view->scroll.x - x;
		view->scroll.x = x;
		if (IsWindowVisible(view->bar_h))
			SetScrollPos(view->bar_h, SB_CTL, view_fraction(x, view->scroll_size.cx), TRUE);
		ScrollWindowEx(view->hwnd, xo, 0, &r, &r, NULL, NULL, SW_INVALIDATE);
	}
}

/* Publishes the content size and re-lays the gutters. A bar appearing takes room from the view, which can make the
   other bar necessary, so two passes settle it. */
void iw_view_set_scroll_size(iw_view_base* view, int32_t cx, int32_t cy, iw_view_just just)
{
	view->scroll_size.cx = view_max(cx, 0);
	view->scroll_size.cy = view_max(cy, 0);

	RECT client;
	GetClientRect(view->hwnd, &client);

	bool bar_v = false;
	bool bar_h = false;
	for (int pass = 0; pass < 2; ++pass)
	{
		const int32_t view_w = rect_width(&client) - view_max(view->gutter_min.cx, bar_v ? view->bar_cx : 0);
		const int32_t view_h = rect_height(&client) - view_max(view->gutter_min.cy, bar_h ? view->bar_cy : 0);
		bar_v = view->scroll_size.cy > view_h;
		bar_h = view->scroll_size.cx > view_w;
	}

	view->gutter.cx = view_max(view->gutter_min.cx, bar_v ? view->bar_cx : 0);
	view->gutter.cy = view_max(view->gutter_min.cy, bar_h ? view->bar_cy : 0);
	layout_gutters(view, bar_v, bar_h);

	const RECT rect_view = iw_view_rect(view);
	const POINT center = {(view->scroll_size.cx - rect_width(&rect_view)) / 2,
	                      (view->scroll_size.cy - rect_height(&rect_view)) / 2};
	switch (just)
	{
	case IW_JUST_CENTER: view->scroll = center; break;
	case IW_JUST_CENTERX: view->scroll.x = center.x; break;
	case IW_JUST_TOP:
		view->scroll.x = center.x;
		view->scroll.y = 0;
		break;
	default: break;
	}

	view->scroll.x = view_clamp(view->scroll.x, view->scroll_size.cx - rect_width(&rect_view));
	view->scroll.y = view_clamp(view->scroll.y, view->scroll_size.cy - rect_height(&rect_view));

	set_bar_info(view->bar_v, bar_v, rect_height(&rect_view), view->scroll_size.cy, view->scroll.y);
	set_bar_info(view->bar_h, bar_h, rect_width(&rect_view), view->scroll_size.cx, view->scroll.x);
}

static void view_vscroll(iw_view_base* view, UINT code, int16_t pos, HWND bar)
{
	if (bar != view->bar_v) return;

	const RECT r = iw_view_rect(view);
	int32_t n = view->scroll.y;
	switch (code)
	{
	case SB_TOP: n = 0; break;
	case SB_BOTTOM: n = view->scroll_size.cy; break;
	case SB_LINEUP: n -= view->line_y; break;
	case SB_LINEDOWN: n += view->line_y; break;
	case SB_PAGEUP: n -= rect_height(&r); break;
	case SB_PAGEDOWN: n += rect_height(&r); break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION: n = MulDiv(pos, view->scroll_size.cy, IW_BAR_RANGE); break;
	default: return;
	}
	iw_view_scroll_to(view, view->scroll.x, n);
}

static void view_hscroll(iw_view_base* view, UINT code, int16_t pos, HWND bar)
{
	if (bar != view->bar_h) return;

	const RECT r = iw_view_rect(view);
	int32_t n = view->scroll.x;
	switch (code)
	{
	case SB_LEFT: n = 0; break;
	case SB_RIGHT: n = view->scroll_size.cx; break;
	case SB_LINELEFT: n -= IW_LINE_ACROSS; break;
	case SB_LINERIGHT: n += IW_LINE_ACROSS; break;
	case SB_PAGELEFT: n -= rect_width(&r); break;
	case SB_PAGERIGHT: n += rect_width(&r); break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION: n = MulDiv(pos, view->scroll_size.cx, IW_BAR_RANGE); break;
	default: return;
	}
	iw_view_scroll_to(view, n, view->scroll.y);
}

static void view_mousewheel(iw_view_base* view, int16_t delta)
{
	UINT lines = IW_WHEEL_LINES;
	if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0) || lines == 0) lines = IW_WHEEL_LINES;

	const RECT r = iw_view_rect(view);
	const int32_t amount = lines == WHEEL_PAGESCROLL ? rect_height(&r) : (int32_t)lines * view->line_y;
	iw_view_scroll_to(view, view->scroll.x, view->scroll.y - MulDiv(delta, amount, WHEEL_DELTA));
}

void iw_view_draw_to(iw_view_base* view, HDC dc, RECT dirty)
{
	const RECT view_rect = iw_view_rect(view);
	const HBRUSH brush = GetSysColorBrush(COLOR_BTNFACE);
	const RECT right_edge = {view_rect.right, 0, dirty.right, view_rect.bottom};
	const RECT bottom_edge = {0, view_rect.bottom, dirty.right, dirty.bottom};

	RECT right;
	RECT bottom;
	RECT rect;
	IntersectRect(&right, &dirty, &right_edge);
	IntersectRect(&bottom, &dirty, &bottom_edge);
	if (!IsRectEmpty(&right)) FillRect(dc, &right, brush);
	if (!IsRectEmpty(&bottom)) FillRect(dc, &bottom, brush);

	IntersectRect(&rect, &dirty, &view_rect);
	if (IsRectEmpty(&rect)) return;

	const SIZE view_size = {rect_width(&view_rect), rect_height(&view_rect)};
	if (!iw_ddc_ensure(&view->ddc, view_size))
	{
		FillRect(dc, &rect, brush);
		return;
	}

	iw_ddc_set_mapping(&view->ddc, view->scroll, rect);
	RECT logical = rect;
	OffsetRect(&logical, view->scroll.x, view->scroll.y);

	/* The offscreen DC's viewport is already at the scroll origin, so the logical rectangle is filled as it is. */
	if (view->background != NULL) FillRect(view->ddc.dc, &logical, view->background);
	else
	{
		iw_dib* tile = iw_view_background_tile();
		if (iw_dib_is_open(tile)) iw_ddc_tile(&view->ddc, tile, view->scroll);
		else FillRect(view->ddc.dc, &logical, GetSysColorBrush(COLOR_BTNSHADOW));
	}

	IW_CHECK(view->draw != NULL);
	GdiFlush();
	view->draw(view, &view->ddc);

	GdiFlush();
	ImageList_DragShowNolock(FALSE);
	iw_dib_draw(&view->ddc.dib, dc, (POINT){rect.left, rect.top}, rect);
	ImageList_DragShowNolock(TRUE);
}

static void view_paint(iw_view_base* view)
{
	PAINTSTRUCT paint;
	const HDC dc = BeginPaint(view->hwnd, &paint);
	RECT dirty;
	GetClipBox(dc, &dirty);
	if (!IsRectEmpty(&dirty)) iw_view_draw_to(view, dc, dirty);
	EndPaint(view->hwnd, &paint);
}

static void view_print_client(iw_view_base* view, HDC dc)
{
	if (dc == NULL) return;

	RECT client;
	GetClientRect(view->hwnd, &client);
	iw_view_draw_to(view, dc, client);
}

bool iw_view_message(iw_view_base* view, UINT message, WPARAM wparam, LPARAM lparam, LRESULT* result)
{
	switch (message)
	{
	case WM_PAINT:
		view_paint(view);
		*result = 0;
		return true;
	case WM_PRINTCLIENT:
		view_print_client(view, (HDC)wparam);
		*result = 0;
		return true;
	case WM_ERASEBKGND: *result = TRUE; return true;
	case WM_VSCROLL:
		view_vscroll(view, LOWORD(wparam), (int16_t)HIWORD(wparam), (HWND)lparam);
		*result = 0;
		return true;
	case WM_HSCROLL:
		view_hscroll(view, LOWORD(wparam), (int16_t)HIWORD(wparam), (HWND)lparam);
		*result = 0;
		return true;
	case WM_MOUSEWHEEL:
		view_mousewheel(view, GET_WHEEL_DELTA_WPARAM(wparam));
		*result = TRUE;
		return true;
	default: return false;
	}
}

bool iw_view_create_bars(iw_view_base* view)
{
	const HINSTANCE instance = GetModuleHandleW(NULL);
	view->bar_v = CreateWindowExW(0, L"SCROLLBAR", NULL, WS_CHILD | SBS_VERT, 0, 0, 0, 0, view->hwnd,
	                              (HMENU)(UINT_PTR)IW_ID_SCROLL_V, instance, NULL);
	if (view->bar_v == NULL) return false;

	view->bar_h = CreateWindowExW(0, L"SCROLLBAR", NULL, WS_CHILD | SBS_HORZ, 0, 0, 0, 0, view->hwnd,
	                              (HMENU)(UINT_PTR)IW_ID_SCROLL_H, instance, NULL);
	return view->bar_h != NULL;
}

void iw_view_init(iw_view_base* view, HWND hwnd)
{
	*view = (iw_view_base){.hwnd = hwnd};
	iw_view_set_dpi(view);
}

void iw_view_set_dpi(iw_view_base* view)
{
	view->bar_cx = iw_dpi_metric(SM_CXVSCROLL, iw_app.frame.dpi);
	view->bar_cy = iw_dpi_metric(SM_CYHSCROLL, iw_app.frame.dpi);
	view->line_y = iw_ui_px(IW_LINE_DEFAULT);
}

iw_dib* iw_view_background_tile(void)
{
	static iw_dib tile;
	if (!iw_dib_is_open(&tile) && iw_dib_load_resource(&tile, IDR_BACKGROUND, (SIZE){0, 0}) && iw_dib_bpp(&tile) == 8)
	{
		const RGBQUAD* palette = iw_dib_palette(&tile);
		for (size_t i = 0; i < 256; ++i)
			if (palette[i].rgbReserved != 255) return &tile;

		/* Repaints can copy the opaque wallpaper a row at a time. */
		iw_dib opaque = {0};
		const uint32_t w = iw_dib_width(&tile), h = iw_dib_height(&tile);
		if (iw_dib_create(&opaque, w, h, 24, false))
		{
			for (uint32_t y = 0; y < h; ++y)
			{
				const uint8_t* in = iw_dib_row(&tile, y);
				uint8_t* out = iw_dib_row(&opaque, y);
				for (uint32_t x = 0; x < w; ++x) memcpy(out + (size_t)x * 3, &palette[in[x]], 3);
			}
			iw_dib_attach(&tile, &opaque);
		}
	}
	return &tile;
}
