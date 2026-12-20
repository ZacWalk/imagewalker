/* ImageWalker 2.0, 2.2 and 2.3 in C: the 2.3 skin (iw_skin.h). The gradient is shared by the skinned bars in every release. The
   caption, the black borders and the buttons are 2.3's, and the frame window carries them (ViewSkin.h): its non-client area is
   painted here, and its client area starts below the caption and the borders. */

#include "iw_skin.h"

#include "iw_app.h"
#include "iw_style.h"

#include "resource.h"

#include <commctrl.h>
#include <stdbool.h>
#include <stdint.h>
#include <windowsx.h>

#include <windows.h>

/* COLOR16 is a 16-bit channel: the 8-bit channel shifted up, as the legacy's GetR(c) << 8 does. */
static TRIVERTEX iw_skin_vertex(int32_t x, int32_t y, COLORREF colour)
{
	TRIVERTEX vertex;
	vertex.x = x;
	vertex.y = y;
	vertex.Red = (COLOR16)(GetRValue(colour) << 8);
	vertex.Green = (COLOR16)(GetGValue(colour) << 8);
	vertex.Blue = (COLOR16)(GetBValue(colour) << 8);
	vertex.Alpha = 0;
	return vertex;
}

void iw_skin_draw_gradient(HDC dc, const RECT* rect, COLORREF top, COLORREF bottom)
{
	TRIVERTEX vertices[2];
	vertices[0] = iw_skin_vertex(rect->left, rect->top, top);
	vertices[1] = iw_skin_vertex(rect->right, rect->bottom, bottom);
	GRADIENT_RECT span = {0, 1};
	GradientFill(dc, vertices, 2, &span, 1, GRADIENT_FILL_RECT_V);
}

static void iw_skin_draw_arrow(HDC dc, const RECT* rc, COLORREF text_colour)
{
	HPEN pen = CreatePen(PS_SOLID, 0, iw_style_emphasize(text_colour, 32));
	HBRUSH brush = CreateSolidBrush(text_colour);
	HGDIOBJ old_pen = SelectObject(dc, pen);
	HGDIOBJ old_brush = SelectObject(dc, brush);
	const int mid_x = rc->left - 1 + (rc->right - rc->left) / 2;
	const int mid_y = rc->top + (rc->bottom - rc->top) / 2;
	const POINT pts[3] = {{mid_x - 2, mid_y - 2}, {mid_x + 2, mid_y - 2}, {mid_x, mid_y + 1}};
	Polygon(dc, pts, 3);
	SelectObject(dc, old_pen);
	SelectObject(dc, old_brush);
	DeleteObject(pen);
	DeleteObject(brush);
}

static void iw_skin_draw_bitmap_disabled(HDC dc, HIMAGELIST images, int x, int y, int index)
{
	IMAGELISTDRAWPARAMS params;
	memset(&params, 0, sizeof params);
	params.cbSize = sizeof params;
	params.himl = images;
	params.i = index;
	params.hdcDst = dc;
	params.x = x;
	params.y = y;
	params.fStyle = ILD_TRANSPARENT;
	params.fState = ILS_SATURATE;
	ImageList_DrawIndirect(&params);
}

void iw_skin_draw_button(NMTBCUSTOMDRAW* draw, HIMAGELIST images, int32_t fallback_cx, int32_t fallback_cy,
                         bool draw_arrows)
{
	RECT r = draw->nmcd.rc;
	HWND tb = draw->nmcd.hdr.hwndFrom;
	HDC dc = draw->nmcd.hdc;
	const iw_colours* colours = iw_style_colours();

	int img_cx = fallback_cx;
	int img_cy = fallback_cy;
	if (images != NULL)
	{
		int cx = 0;
		int cy = 0;
		if (ImageList_GetIconSize(images, &cx, &cy) && cx > 0 && cy > 0)
		{
			img_cx = cx;
			img_cy = cy;
		}
	}

	wchar_t text[200];
	text[0] = L'\0';
	TBBUTTONINFOW info;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.dwMask = TBIF_TEXT | TBIF_IMAGE | TBIF_STYLE | TBIF_STATE;
	info.pszText = text;
	info.cchText = (int)(sizeof text / sizeof text[0]);
	SendMessageW(tb, TB_GETBUTTONINFOW, (WPARAM)draw->nmcd.dwItemSpec, (LPARAM)&info);

	if ((info.fsStyle & BTNS_SEP) != 0)
	{
		const int mid = r.left + (r.right - r.left) / 2;
		RECT sep = {mid, r.top + 3, mid + 1, r.bottom - 3};
		if (sep.bottom > sep.top) FillRect(dc, &sep, iw_style_brush(iw_style_emphasize(colours->window, 48)));
		return;
	}

	const bool hot = (draw->nmcd.uItemState & CDIS_HOT) != 0;
	const bool checked = (info.fsState & TBSTATE_CHECKED) != 0;
	const bool pressed = (info.fsState & TBSTATE_PRESSED) != 0;
	const bool disabled = (info.fsState & TBSTATE_ENABLED) == 0;
	const bool drop_down = (info.fsStyle & BTNS_DROPDOWN) != 0;
	const bool drop_whole = (info.fsStyle & BTNS_WHOLEDROPDOWN) != 0;

	HBRUSH frame_brush = iw_style_brush(iw_style_emphasize(colours->highlight, 32));
	COLORREF clr_text = colours->window_text;
	if (disabled)
	{
		clr_text = 0x808080;
	}
	else if (pressed)
	{
		FillRect(dc, &r, iw_style_brush(colours->highlight));
		FrameRect(dc, &r, frame_brush);
		clr_text = colours->highlight_text;
	}
	else if (hot)
	{
		FillRect(dc, &r, iw_style_brush(iw_style_average(colours->highlight, colours->window)));
		FrameRect(dc, &r, frame_brush);
		clr_text = colours->highlight_text;
	}
	else if (checked)
	{
		FillRect(dc, &r, iw_style_brush(iw_style_average(colours->highlight, colours->window)));
		clr_text = colours->window_text;
	}
	draw->clrText = clr_text;

	HFONT font = (HFONT)SendMessageW(tb, WM_GETFONT, 0, 0);
	HGDIOBJ old_font = font != NULL ? SelectObject(dc, font) : NULL;

	const int cx_thumb = 10;
	RECT r_arrow = r;
	r_arrow.left = r_arrow.right - cx_thumb;
	if (draw_arrows)
	{
		if (drop_down && (pressed || hot)) FrameRect(dc, &r_arrow, frame_brush);
		if (drop_whole || drop_down)
		{
			iw_skin_draw_arrow(dc, &r_arrow, clr_text);
			r.right -= cx_thumb;
		}
	}

	const int y = r.top + ((r.bottom - r.top - img_cy) / 2);
	const bool has_text = text[0] != L'\0';
	if (has_text)
	{
		RECT r_text = r;
		DrawTextW(dc, text, -1, &r_text, DT_SINGLELINE | DT_VCENTER | DT_CALCRECT);
		int width = r_text.right - r_text.left;
		if (images != NULL && info.iImage >= 0) width += img_cx + 2;
		if (width < r.right - r.left) r.left += ((r.right - r.left) - width) / 2;
	}
	else
	{
		r.left += ((r.right - r.left) - img_cx) / 2;
	}

	if (images != NULL && info.iImage >= 0)
	{
		if (disabled) iw_skin_draw_bitmap_disabled(dc, images, r.left, y, info.iImage);
		else ImageList_Draw(images, info.iImage, dc, r.left, y, ILD_TRANSPARENT);
		r.left += img_cx + 2;
	}

	if (has_text)
	{
		SetTextColor(dc, clr_text);
		SetBkMode(dc, TRANSPARENT);
		DrawTextW(dc, text, -1, &r, DT_SINGLELINE | DT_VCENTER);
	}

	if (old_font != NULL) SelectObject(dc, old_font);
}

#ifdef IDB_CAPTION_BACKGROUND

/* The caption is 28 pixels tall, with its icon and title in it. The bitmap's ends are curved, so each end is 3 pixels of the
   bitmap's own edge and the middle is stretched across (DrawCaption). The buttons are 12 pixel cells of their image lists, drawn
   2 pixels lower and to the right while pressed on the pointer (CalcCaptionRect, DrawCaptionButton). */
#define IW_SKIN_TITLE 28
#define IW_SKIN_CURVE 3
#define IW_SKIN_BUTTON 12
#define IW_SKIN_KEY RGB(255, 0, 255)

enum
{
	IW_SKIN_MINIMISE,
	IW_SKIN_MAXIMISE,
	IW_SKIN_CLOSE,
	IW_SKIN_BUTTONS
};

/* The one frame the skin is attached to. */
static struct
{
	HWND frame;
	WNDPROC previous;
	HBITMAP caption;
	HIMAGELIST buttons;
	HIMAGELIST buttons_hover;
	bool active;
	bool used[IW_SKIN_BUTTONS];
	RECT anchor[IW_SKIN_BUTTONS]; /* in the window's own coordinates, its top left at 0, 0 */
	int32_t image[IW_SKIN_BUTTONS];
	int32_t hover; /* the button under the pointer, or -1 */
	int32_t down;  /* the button pressed, or -1 */
} skin;

/* CalcCaptionRect: the band the buttons sit in, inside the frame's sides and below its top border. */
static RECT iw_skin_caption_rect(void)
{
	RECT window;
	GetWindowRect(skin.frame, &window);
	RECT rect;
	rect.left = iw_ui_metric(SM_CXSIZEFRAME);
	rect.right = window.right - window.left - rect.left;
	rect.top = iw_ui_metric(SM_CYSIZEFRAME);
	rect.bottom = rect.top + iw_ui_metric(SM_CYCAPTION) - iw_ui_metric(SM_CYBORDER);
	return rect;
}

static void iw_skin_set_button(int32_t button, RECT rect, int32_t image)
{
	skin.used[button] = true;
	skin.anchor[button] = rect;
	skin.image[button] = image;
}

/* The buttons the window's style asks for, placed from the right: close, then maximise or restore, then minimise. */
static void iw_skin_layout_buttons(void)
{
	for (int32_t i = 0; i < IW_SKIN_BUTTONS; ++i)
	{
		skin.used[i] = false;
	}
	const DWORD style = (DWORD)GetWindowLongPtrW(skin.frame, GWL_STYLE);
	if ((style & WS_CAPTION) != WS_CAPTION)
	{
		return;
	}
	const RECT caption = iw_skin_caption_rect();
	const int32_t width = iw_ui_metric(SM_CXSIZE);
	const int32_t margin = iw_ui_px(2);
	RECT pos;
	pos.top = caption.top + margin;
	pos.bottom = caption.bottom - margin;
	pos.right = caption.right - margin;
	pos.left = caption.right - width;
	iw_skin_set_button(IW_SKIN_CLOSE, pos, 3);
	if ((style & WS_MAXIMIZEBOX) == WS_MAXIMIZEBOX)
	{
		OffsetRect(&pos, -width, 0);
		iw_skin_set_button(IW_SKIN_MAXIMISE, pos, IsZoomed(skin.frame) ? 2 : 1);
	}
	if ((style & WS_MINIMIZEBOX) == WS_MINIMIZEBOX)
	{
		OffsetRect(&pos, -width, 0);
		iw_skin_set_button(IW_SKIN_MINIMISE, pos, 0);
	}
}

/* The client area starts below the caption and inside the side and bottom borders (the NCCALCSIZE rectangle). */
static void iw_skin_inset(RECT* rect)
{
	const int32_t border = iw_ui_metric(SM_CXSIZEFRAME);
	rect->left += border;
	rect->top += iw_ui_px(IW_SKIN_TITLE);
	rect->right -= border;
	rect->bottom -= border;
}

static int32_t iw_skin_button_at(POINT point)
{
	RECT window;
	GetWindowRect(skin.frame, &window);
	for (int32_t i = 0; i < IW_SKIN_BUTTONS; ++i)
	{
		if (!skin.used[i]) continue;
		RECT rect = skin.anchor[i];
		OffsetRect(&rect, window.left, window.top);
		if (PtInRect(&rect, point)) return i;
	}
	return -1;
}

/* The hit-test code of a button, and the button a code names (-1 for none). */
static int32_t iw_skin_code_button(WPARAM code)
{
	switch (code)
	{
	case HTREDUCE: return IW_SKIN_MINIMISE;
	case HTZOOM: return IW_SKIN_MAXIMISE;
	case HTCLOSE: return IW_SKIN_CLOSE;
	default: return -1;
	}
}

/* OnNcHitTest: the buttons, then the resize edges (none when zoomed), then the caption band and the client area. */
static LRESULT iw_skin_hit_test(POINT point)
{
	const int32_t button = iw_skin_button_at(point);
	if (button >= 0)
	{
		static const UINT codes[IW_SKIN_BUTTONS] = {HTREDUCE, HTZOOM, HTCLOSE};
		return codes[button];
	}
	RECT window;
	GetWindowRect(skin.frame, &window);
	const int32_t edge = iw_ui_metric(SM_CXSIZEFRAME);
	const int32_t grip = iw_ui_metric(SM_CXSIZE);
	if (!IsZoomed(skin.frame))
	{
		if (point.x >= window.right - grip && point.y >= window.bottom - grip) return HTBOTTOMRIGHT;
		if (point.x < window.left + edge)
		{
			if (point.y < window.top + edge) return HTTOPLEFT;
			if (point.y >= window.bottom - edge) return HTBOTTOMLEFT;
			return HTLEFT;
		}
		if (point.x >= window.right - edge)
		{
			if (point.y < window.top + edge) return HTTOPRIGHT;
			if (point.y >= window.bottom - edge) return HTBOTTOMRIGHT;
			return HTRIGHT;
		}
		if (point.y < window.top + edge)
		{
			if (point.x < window.left + edge) return HTTOPLEFT;
			if (point.x >= window.right - edge) return HTTOPRIGHT;
			return HTTOP;
		}
		if (point.y >= window.bottom - edge)
		{
			if (point.x < window.left + edge) return HTBOTTOMLEFT;
			if (point.x >= window.right - edge) return HTBOTTOMRIGHT;
			return HTBOTTOM;
		}
	}
	RECT client = window;
	iw_skin_inset(&client);
	if (point.y < client.top) return HTCAPTION;
	return PtInRect(&client, point) ? HTCLIENT : HTBORDER;
}

static void iw_skin_track(void)
{
	TRACKMOUSEEVENT track;
	memset(&track, 0, sizeof track);
	track.cbSize = sizeof track;
	track.dwFlags = TME_LEAVE | TME_NONCLIENT;
	track.hwndTrack = skin.frame;
	TrackMouseEvent(&track);
}

/* DrawCaption: the left end, the stretched middle and the right end, from the caption bitmap. */
static void iw_skin_draw_caption(HDC dc, RECT rect)
{
	BITMAP bitmap;
	if (GetObjectW(skin.caption, sizeof bitmap, &bitmap) == 0) return;
	HDC memory = CreateCompatibleDC(dc);
	if (memory == NULL) return;
	HGDIOBJ previous = SelectObject(memory, skin.caption);
	const int old_mode = SetStretchBltMode(dc, HALFTONE);
	const int32_t width = rect.right - rect.left;
	const int32_t height = rect.bottom - rect.top;
	const int32_t curve = iw_ui_px(IW_SKIN_CURVE);
	StretchBlt(dc, rect.left, rect.top, curve, height, memory, 0, 0, IW_SKIN_CURVE, bitmap.bmHeight, SRCCOPY);
	StretchBlt(dc, rect.left + curve, rect.top, width - 2 * curve, height, memory, IW_SKIN_CURVE, 0,
	           bitmap.bmWidth - 2 * IW_SKIN_CURVE, bitmap.bmHeight, SRCCOPY);
	StretchBlt(dc, rect.right - curve, rect.top, curve, height, memory, bitmap.bmWidth - IW_SKIN_CURVE, 0,
	           IW_SKIN_CURVE, bitmap.bmHeight, SRCCOPY);
	SetStretchBltMode(dc, old_mode);
	SelectObject(memory, previous);
	DeleteDC(memory);
}

/* PaintCaption: the frame's icon at the left, and its title in the heading font, white, clipped with an ellipsis. */
static void iw_skin_draw_title(HDC dc, RECT caption)
{
	const HICON icon = (HICON)GetClassLongPtrW(skin.frame, GCLP_HICONSM);
	const int32_t title = iw_ui_px(IW_SKIN_TITLE);
	if (icon != NULL)
	{
		const int32_t size = iw_ui_px(16);
		const int32_t offset = (title - size) / 2;
		DrawIconEx(dc, offset, offset, icon, size, size, 0, NULL, DI_NORMAL | DI_COMPAT);
	}
	wchar_t text[256];
	const int length = GetWindowTextW(skin.frame, text, (int)(sizeof text / sizeof text[0]));
	SetTextColor(dc, RGB(255, 255, 255));
	SetBkMode(dc, TRANSPARENT);
	HGDIOBJ previous = SelectObject(dc, iw_style_font(IW_FONT_HEADING));
	RECT rect = {title, 0, caption.right - title, title};
	DrawTextW(dc, text, length, &rect, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
	SelectObject(dc, previous);
}

/* DrawCaptionButton for each button in use: the hover image while the pointer is on it, shifted while it is pressed there. */
static void iw_skin_draw_buttons(HDC dc)
{
	const int32_t button = iw_ui_px(IW_SKIN_BUTTON);
	for (int32_t i = 0; i < IW_SKIN_BUTTONS; ++i)
	{
		if (!skin.used[i]) continue;
		const bool hover = skin.hover == i;
		const bool pressed = skin.down == i;
		int32_t x = (skin.anchor[i].left + skin.anchor[i].right) / 2 - button / 2;
		int32_t y = (skin.anchor[i].top + skin.anchor[i].bottom) / 2 - button / 2;
		if (pressed && hover)
		{
			x += iw_ui_px(2);
			y += iw_ui_px(2);
		}
		IMAGELISTDRAWPARAMS image = {.cbSize = sizeof image,
		                             .himl = hover ? skin.buttons_hover : skin.buttons,
		                             .i = skin.image[i],
		                             .hdcDst = dc,
		                             .x = x,
		                             .y = y,
		                             .cx = button,
		                             .cy = button,
		                             .fStyle = ILD_TRANSPARENT | ILD_SCALE};
		ImageList_DrawIndirect(&image);
	}
}

/* Paint: the black side and bottom borders, then the caption band with its title and buttons. */
static void iw_skin_paint(bool active)
{
	skin.active = active;
	iw_skin_layout_buttons();
	RECT window;
	GetWindowRect(skin.frame, &window);
	const int32_t width = window.right - window.left;
	const int32_t height = window.bottom - window.top;
	const int32_t border = iw_ui_metric(SM_CXSIZEFRAME);
	HDC dc = GetWindowDC(skin.frame);
	if (dc == NULL) return;
	HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
	RECT edge;
	edge.left = 0;
	edge.top = iw_ui_px(IW_SKIN_TITLE);
	edge.right = border;
	edge.bottom = height;
	FillRect(dc, &edge, black);
	edge.left = width - border;
	edge.right = width;
	FillRect(dc, &edge, black);
	edge.left = 0;
	edge.top = height - border;
	edge.right = width;
	edge.bottom = height;
	FillRect(dc, &edge, black);
	RECT caption = {0, 0, width, iw_ui_px(IW_SKIN_TITLE)};
	iw_skin_draw_caption(dc, caption);
	iw_skin_draw_title(dc, caption);
	iw_skin_draw_buttons(dc);
	ReleaseDC(skin.frame, dc);
}

/* OnGetMinMaxInfo: a maximised frame covers the work area, with its borders beyond the screen edges as the legacy's does. */
static void iw_skin_max_info(MINMAXINFO* info)
{
	MONITORINFO monitor = {.cbSize = sizeof monitor};
	if (!GetMonitorInfoW(MonitorFromWindow(skin.frame, MONITOR_DEFAULTTONEAREST), &monitor)) return;
	RECT adjusted = monitor.rcWork;
	OffsetRect(&adjusted, -monitor.rcMonitor.left, -monitor.rcMonitor.top);
	const int32_t border = iw_ui_metric(SM_CXSIZEFRAME);
	adjusted.left -= border;
	adjusted.top -= iw_ui_px(IW_SKIN_TITLE);
	adjusted.right += border;
	adjusted.bottom += border;
	info->ptMaxPosition.x = adjusted.left;
	info->ptMaxPosition.y = adjusted.top;
	info->ptMaxSize.x = adjusted.right - adjusted.left;
	info->ptMaxSize.y = adjusted.bottom - adjusted.top;
}

static LRESULT CALLBACK iw_skin_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_NCCALCSIZE:
		if (wparam != 0)
		{
			iw_skin_inset(&((NCCALCSIZE_PARAMS*)lparam)->rgrc[0]);
		}
		else
		{
			iw_skin_inset((RECT*)lparam);
		}
		return 0;

	case WM_NCPAINT: iw_skin_paint(skin.active); return 0;

	case WM_NCACTIVATE: iw_skin_paint(wparam != 0); return wparam != 0 ? 0 : 1;

	case WM_NCHITTEST:
	{
		POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
		return iw_skin_hit_test(point);
	}

	case WM_NCLBUTTONDOWN:
	{
		const int32_t button = iw_skin_code_button(wparam);
		if (button < 0) break;
		skin.hover = skin.down = button;
		iw_skin_paint(skin.active);
		iw_skin_track();
		return 0;
	}

	case WM_NCLBUTTONUP:
		if (skin.down < 0) break;
		if (skin.down == skin.hover)
		{
			switch (skin.down)
			{
			case IW_SKIN_MINIMISE: PostMessageW(skin.frame, WM_SYSCOMMAND, SC_MINIMIZE, 0); break;
			case IW_SKIN_MAXIMISE:
				PostMessageW(skin.frame, WM_SYSCOMMAND, IsZoomed(skin.frame) ? SC_RESTORE : SC_MAXIMIZE, 0);
				break;
			case IW_SKIN_CLOSE: PostMessageW(skin.frame, WM_SYSCOMMAND, SC_CLOSE, 0); break;
			default: break;
			}
		}
		skin.hover = skin.down = -1;
		iw_skin_paint(skin.active);
		return 0;

	case WM_NCMOUSEMOVE:
	{
		int32_t button = iw_skin_code_button(wparam);
		if (skin.down >= 0 && skin.down != button)
		{
			if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) skin.down = -1;
			button = -1;
		}
		if (button != skin.hover)
		{
			skin.hover = button;
			iw_skin_paint(skin.active);
			iw_skin_track();
		}
		return 0;
	}

	case WM_NCMOUSELEAVE:
		if (skin.hover != -1)
		{
			skin.hover = -1;
			iw_skin_paint(skin.active);
		}
		return 0;

	case WM_GETMINMAXINFO:
	{
		const LRESULT result = CallWindowProcW(skin.previous, window, message, wparam, lparam);
		iw_skin_max_info((MINMAXINFO*)lparam);
		return result;
	}

	case WM_SETTEXT:
	{
		const LRESULT result = CallWindowProcW(skin.previous, window, message, wparam, lparam);
		iw_skin_paint(skin.active);
		return result;
	}

	default: break;
	}
	return CallWindowProcW(skin.previous, window, message, wparam, lparam);
}

/* The 2.3 chrome entry (iw_release_ops.h): the frame's non-client area is the skin's from now on. The frame is re-measured so
   its client area starts below the caption and inside the borders. */
iw_status iw_skin_attach(HWND frame)
{
	if (frame == NULL) return IW_FAILED;
	if (skin.frame != NULL) return IW_OK;
	skin.caption = LoadBitmapW(app.ui.instance, MAKEINTRESOURCEW(IDB_CAPTION_BACKGROUND));
	skin.buttons = ImageList_LoadImageW(app.ui.instance, MAKEINTRESOURCEW(IDB_CAPTION_BUTTONS), IW_SKIN_BUTTON, 1,
	                                    IW_SKIN_KEY, IMAGE_BITMAP, LR_DEFAULTCOLOR);
	skin.buttons_hover = ImageList_LoadImageW(app.ui.instance, MAKEINTRESOURCEW(IDB_CAPTION_BUTTONS_HOVER),
	                                          IW_SKIN_BUTTON, 1, IW_SKIN_KEY, IMAGE_BITMAP, LR_DEFAULTCOLOR);
	if (skin.caption == NULL || skin.buttons == NULL || skin.buttons_hover == NULL) return IW_FAILED;
	skin.frame = frame;
	skin.active = true;
	skin.hover = -1;
	skin.down = -1;
	skin.previous = (WNDPROC)SetWindowLongPtrW(frame, GWLP_WNDPROC, (LONG_PTR)iw_skin_proc);
	SetWindowPos(frame, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	return IW_OK;
}

#endif
