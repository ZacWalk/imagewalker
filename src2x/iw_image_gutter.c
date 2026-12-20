/* ImageWalker 2.0 and 2.2 in C: the gutter of the image pane (WP9). The gutter is the row along the bottom of the pane, one scroll bar
   tall: the scale readout (an edit box that takes "Fit", "Up", "Down", "n%" or "n:m"), the mode button that opens the Image menu's
   scale list, the horizontal scroll bar taking the rest of the row, the toolbar of Fit, 100% and Navigate (a drop-down that opens the
   navigation popup), and the film strip toggle. The vertical scroll bar stands on the right edge above the row. These are the legacy
   CImageCtrl's child windows (src20\ViewImageCtrl.h), laid out as its LayoutGutter does. The gutter is one static state; its windows
   are children of the image pane, made by iw_image_gutter_attach when the normal view exists. */

#include "iw_app.h"
#include "iw_frames.h"
#include "iw_image_pane.h"
#include "iw_style.h"
#include "iw_ui.h"
#include "resource.h"

#include <commctrl.h>
#include <string.h>

/* The gutter's child IDs (the legacy's kGutterId, kScaleEditId), its scale readout width and its glyphs: the seven frames of
   IDB_IMAGE_GUTTER_BUTTONS, then IDB_FOLDER_VIEW_BUTTONS's frame 1 as the eighth (the film strip). */
#define IW_GUTTER_BAR_ID 0x7f40
#define IW_GUTTER_EDIT_ID 0x7f42
#define IW_GUTTER_SCROLL_ID 0x7f43
#define IW_GUTTER_SCROLLV_ID 0x7f44
#define IW_GUTTER_EDIT_WIDTH 50
#define IW_GUTTER_EDIT_CHARS 19
#define IW_GUTTER_MIN_HEIGHT 18
#define IW_GUTTER_GLYPH_NAVIGATE 3
#define IW_GUTTER_GLYPH_ACTUAL 4
#define IW_GUTTER_GLYPH_FIT 5
#define IW_GUTTER_GLYPH_FILM 8
#define IW_GUTTER_MAGENTA RGB(255, 0, 255)

static struct
{
	HWND edit;
	HWND mode;
	HWND scroll_h;
	HWND scroll_v;
	HWND bar;
	HIMAGELIST glyphs;
	HIMAGELIST mode_images;
	bool scale_update;
	wchar_t shown[IW_GUTTER_EDIT_CHARS + 1];
} iw_gutter;

/* The gutter's height: the scroll bar's, and at least 18 pixels (the legacy GutterHeight). */
int32_t iw_image_gutter_height(void)
{
	const int32_t height = iw_ui_metric(SM_CYHSCROLL);
	const int32_t minimum = iw_ui_px(IW_GUTTER_MIN_HEIGHT);
	const int32_t font_height = app.text_extent + iw_ui_px(6);
	const int32_t control_height = height > minimum ? height : minimum;
	return control_height > font_height ? control_height : font_height;
}

static void iw_gutter_create_bar(HWND pane, int32_t cy)
{
	static const TBBUTTON buttons[] = {
	    {IW_GUTTER_GLYPH_FILM, ID_VIEW_FILMSTRIP, TBSTATE_ENABLED | TBSTATE_HIDDEN, BTNS_CHECK, {0}, 0, 0},
	    {IW_GUTTER_GLYPH_FIT, ID_SCALE_FIT, TBSTATE_ENABLED, BTNS_BUTTON, {0}, 0, 0},
	    {IW_GUTTER_GLYPH_ACTUAL, ID_SCALE_100, TBSTATE_ENABLED, BTNS_BUTTON, {0}, 0, 0},
	    {IW_GUTTER_GLYPH_NAVIGATE, ID_NAVIGATE, TBSTATE_ENABLED, BTNS_BUTTON | BTNS_DROPDOWN, {0}, 0, 0},
	};
	HBITMAP folder = NULL;

	iw_gutter.bar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
	                                WS_CHILD | WS_VISIBLE | CCS_NORESIZE | CCS_NOPARENTALIGN | CCS_NODIVIDER | CCS_TOP |
	                                    TBSTYLE_TOOLTIPS,
	                                0, 0, 0, 0, pane, (HMENU)(UINT_PTR)IW_GUTTER_BAR_ID, app.ui.instance, NULL);
	if (iw_gutter.bar == NULL) return;
	SendMessageW(iw_gutter.bar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	SendMessageW(iw_gutter.bar, TB_SETMAXTEXTROWS, 0, 0);

	iw_gutter.glyphs = ImageList_LoadImageW(app.ui.instance, MAKEINTRESOURCEW(IDB_IMAGE_GUTTER_BUTTONS), 8, 1,
	                                        IW_GUTTER_MAGENTA, IMAGE_BITMAP, LR_CREATEDIBSECTION);
	folder = (HBITMAP)LoadImageW(app.ui.instance, MAKEINTRESOURCEW(IDB_FOLDER_VIEW_BUTTONS), IMAGE_BITMAP, 0, 0, 0);
	if (iw_gutter.glyphs != NULL && folder != NULL) ImageList_AddMasked(iw_gutter.glyphs, folder, IW_GUTTER_MAGENTA);
	if (folder != NULL) DeleteObject(folder);
	SendMessageW(iw_gutter.bar, TB_SETIMAGELIST, 0, (LPARAM)iw_gutter.glyphs);
	SendMessageW(iw_gutter.bar, TB_SETBITMAPSIZE, 0, MAKELPARAM(8, 8));
	SendMessageW(iw_gutter.bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(cy, cy));
	SendMessageW(iw_gutter.bar, TB_ADDBUTTONS, (WPARAM)(sizeof buttons / sizeof buttons[0]), (LPARAM)buttons);
}

iw_status iw_image_gutter_attach(HWND frame)
{
	HWND pane = iw_image_pane_window();
	const int32_t cy = iw_image_gutter_height();

	(void)frame;
	if (pane == NULL) return IW_FAILED;
	if (iw_gutter.edit != NULL) return IW_OK;
	memset(&iw_gutter, 0, sizeof iw_gutter);

	iw_gutter.edit = CreateWindowExW(WS_EX_STATICEDGE, L"EDIT", NULL,
	                                 WS_CHILD | WS_VISIBLE | ES_RIGHT | ES_AUTOHSCROLL, 0, 0, 0, 0, pane,
	                                 (HMENU)(UINT_PTR)IW_GUTTER_EDIT_ID, app.ui.instance, NULL);
	if (iw_gutter.edit == NULL) return IW_FAILED;
	SendMessageW(iw_gutter.edit, WM_SETFONT, (WPARAM)iw_style_font(IW_FONT_STANDARD), FALSE);
	SendMessageW(iw_gutter.edit, EM_SETLIMITTEXT, IW_GUTTER_EDIT_CHARS, 0);

	iw_gutter.mode_images = ImageList_LoadImageW(app.ui.instance, MAKEINTRESOURCEW(IDB_IMAGE_MODE_BUTTON), 16, 1,
	                                             IW_GUTTER_MAGENTA, IMAGE_BITMAP, 0);
	iw_gutter.mode = CreateWindowExW(0, L"BUTTON", NULL, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, pane,
	                                 (HMENU)(UINT_PTR)IDR_MODE, app.ui.instance, NULL);
	if (iw_gutter.mode == NULL) return IW_FAILED;

	iw_gutter.scroll_h = CreateWindowExW(0, L"SCROLLBAR", NULL, WS_CHILD | WS_VISIBLE | SBS_HORZ, 0, 0, 0, 0, pane,
	                                     (HMENU)(UINT_PTR)IW_GUTTER_SCROLL_ID, app.ui.instance, NULL);
	iw_gutter.scroll_v = CreateWindowExW(0, L"SCROLLBAR", NULL, WS_CHILD | WS_VISIBLE | SBS_VERT, 0, 0, 0, 0, pane,
	                                     (HMENU)(UINT_PTR)IW_GUTTER_SCROLLV_ID, app.ui.instance, NULL);
	if (iw_gutter.scroll_h == NULL || iw_gutter.scroll_v == NULL) return IW_FAILED;

	iw_gutter_create_bar(pane, cy);
	if (iw_gutter.bar == NULL) return IW_FAILED;
	return IW_OK;
}

/* The vertical scroll bar uses the full height when the bottom row is hidden. */
void iw_image_gutter_arrange(RECT client, bool show_row, bool show_horizontal, int32_t cx_scroll, bool show_film_strip)
{
	const int32_t cy = iw_image_gutter_height();
	const int32_t y_top = client.bottom - (show_row ? cy : 0);
	int32_t left;
	int32_t right;
	int32_t cx_bar;
	int32_t cx_edit;
	int32_t cx_mode;

	cx_bar = cy * (show_film_strip ? 4 : 3);
	if (cx_bar > client.right - client.left) cx_bar = client.right - client.left;
	left = client.left;
	right = client.right - cx_bar;

	const int32_t edit_width = iw_ui_px(IW_GUTTER_EDIT_WIDTH);
	cx_edit = edit_width < right - left ? edit_width : right - left;
	cx_mode = cy < right - left - cx_edit ? cy : right - left - cx_edit;
	if (iw_gutter.bar != NULL)
	{
		const bool hidden = SendMessageW(iw_gutter.bar, TB_ISBUTTONHIDDEN, ID_VIEW_FILMSTRIP, 0) != 0;
		if (hidden == show_film_strip)
			SendMessageW(iw_gutter.bar, TB_HIDEBUTTON, ID_VIEW_FILMSTRIP, MAKELPARAM(!show_film_strip, 0));
		const DWORD size = (DWORD)SendMessageW(iw_gutter.bar, TB_GETBUTTONSIZE, 0, 0);
		if (LOWORD(size) != cy || HIWORD(size) != cy)
			SendMessageW(iw_gutter.bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(cy, cy));
	}
	const bool visible = show_row && y_top > client.top;
	const int32_t scroll_height = y_top > client.top ? y_top - client.top : 0;
	const int32_t scroll_left = left + cx_edit + cx_mode;
	const struct
	{
		HWND window;
		int32_t x, y, width, height;
		bool shown;
	} children[] = {
		{iw_gutter.edit, left, y_top, cx_edit, cy, visible},
		{iw_gutter.mode, left + cx_edit, y_top, cx_mode, cy, visible},
		{iw_gutter.scroll_h, scroll_left, y_top, right - scroll_left, cy, visible && show_horizontal},
		{iw_gutter.bar, right, y_top, cx_bar, cy, visible},
		{iw_gutter.scroll_v, client.right - cx_scroll, client.top, cx_scroll, scroll_height,
	     scroll_height > 0 && cx_scroll > 0},
	};
	HDWP batch = BeginDeferWindowPos((int)(sizeof children / sizeof children[0]));
	for (size_t i = 0; i < sizeof children / sizeof children[0] && batch != NULL; ++i)
	{
		if (children[i].window == NULL) continue;
		const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS |
		                   (children[i].shown ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
		batch = DeferWindowPos(batch, children[i].window, NULL, children[i].x, children[i].y, children[i].width,
		                       children[i].height, flags);
	}
	if (batch == NULL || !EndDeferWindowPos(batch))
	{
		for (size_t i = 0; i < sizeof children / sizeof children[0]; ++i)
		{
			if (children[i].window == NULL) continue;
			const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS |
			                   (children[i].shown ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
			SetWindowPos(children[i].window, NULL, children[i].x, children[i].y, children[i].width, children[i].height,
			             flags);
		}
	}
}

/* SetScrollInfo on one bar: the range is the canvas less one, the page the viewport, the position the scroll offset. */
void iw_image_gutter_set_range(bool vertical, int32_t canvas, int32_t viewport, int32_t position)
{
	SCROLLINFO info;
	HWND bar = vertical ? iw_gutter.scroll_v : iw_gutter.scroll_h;

	if (bar == NULL) return;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.fMask = SIF_PAGE | SIF_RANGE | SIF_POS;
	info.nMin = 0;
	info.nMax = canvas - 1 > 0 ? canvas - 1 : 0;
	info.nPage = viewport > 0 ? (UINT)viewport : 0;
	info.nPos = position;
	SetScrollInfo(bar, SB_CTL, &info, TRUE);
}

/* The scale readout: shows the percentage (the legacy shows "n%", never the mode), and takes the typed text back on EN_KILLFOCUS
   through the owner's SetScale. */
void iw_image_gutter_set_readout(const wchar_t* text)
{
	if (iw_gutter.edit == NULL || wcscmp(iw_gutter.shown, text) == 0) return;
	wcsncpy_s(iw_gutter.shown, IW_GUTTER_EDIT_CHARS + 1, text, _TRUNCATE);
	iw_gutter.scale_update = true;
	SetWindowTextW(iw_gutter.edit, text);
	iw_gutter.scale_update = false;
}

/* The edit box's text when its focus leaves, unless it is the readout itself (the legacy OnScaleEditChange). Returns true when the
   text is the user's and the owner should parse it. */
bool iw_image_gutter_typed_text(wchar_t* text, size_t capacity)
{
	if (iw_gutter.edit == NULL || iw_gutter.scale_update) return false;
	GetWindowTextW(iw_gutter.edit, text, (int)capacity);
	return wcscmp(text, iw_gutter.shown) != 0;
}

/* The toolbar's and the mode button's state (the legacy SetGutterState and the navigate button's enabled state). */
void iw_image_gutter_set_navigate(bool enabled)
{
	if (iw_gutter.bar != NULL) SendMessageW(iw_gutter.bar, TB_ENABLEBUTTON, ID_NAVIGATE, MAKELPARAM(enabled, 0));
}

HWND iw_image_gutter_mode_button(void)
{
	return iw_gutter.mode;
}

HWND iw_image_gutter_bar(void)
{
	return iw_gutter.bar;
}

HWND iw_image_gutter_scroll(bool vertical)
{
	return vertical ? iw_gutter.scroll_v : iw_gutter.scroll_h;
}

HIMAGELIST iw_image_gutter_mode_images(void)
{
	return iw_gutter.mode_images;
}

void iw_image_gutter_free(void)
{
	if (iw_gutter.glyphs != NULL) ImageList_Destroy(iw_gutter.glyphs);
	if (iw_gutter.mode_images != NULL) ImageList_Destroy(iw_gutter.mode_images);
	memset(&iw_gutter, 0, sizeof iw_gutter);
}
