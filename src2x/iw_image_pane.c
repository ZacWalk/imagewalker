/* ImageWalker 2.0, 2.2 and 2.3 in C: the image pane (WP9). The window that shows one picture, a collage of the selection, a
   comparison of two pictures, or the text that stands in for an item that is not a picture. It owns the paint, the zoom and the
   scroll (the legacy CImageWindowImpl, ViewScale.h and ViewImageCtrl.h), the mouse tools, the keys that step and zoom, and the
   release's controls: the gutter of 2.0 and 2.2 (iw_image_gutter.c) or the strip, navigator, info panel and walker of 2.3. The
   normal view creates it and forwards the view interface's image calls to the entries of iw_image_pane.h.

   The pane is one static state. Its texts live in an arena, its collage cells in another that is freed when the selection
   changes, its render surface is one DIB section made again only when a paint needs another clip, and its fade is one back
   buffer made at each capture. Nothing else allocates. */

#include "iw_image_pane.h"

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_commands.h"
#include "iw_cursor.h"
#include "iw_dlg.h"
#include "iw_doc.h"
#include "iw_file.h"
#include "iw_folder_pane.h"
#include "iw_frames.h"
#include "iw_layers.h"
#include "iw_render_surface.h"
#include "iw_shell.h"
#include "iw_style.h"
#include "iw_ui.h"
#include "resource.h"

#include <commctrl.h>
#include <libfiles/decode.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windowsx.h>

/* The legacy's constants: the collage's cell gap, the caption band, the compare grip and its grab, the aspect tolerance (percent),
   the comparison's preview size, its settling time in ticks (300 ms at 50 ms), the navigation thumbnail's box, the cursor's idle
   delay, the zoom's limits, and the detail levels (Settings.h ImageDetailMax). */
#define IW_PANE_CELL_GAP 6
#define IW_PANE_CAPTION_HEIGHT 22
#define IW_PANE_COMPARE_GRIP 32
#define IW_PANE_COMPARE_GRAB 12
#define IW_PANE_COMPARE_PREVIEW 1600
#define IW_PANE_COMPARE_SETTLE 6
#define IW_PANE_THUMB_BOX 160
#define IW_PANE_CURSOR_DELAY 5000
#define IW_PANE_TEXT_CHARS 96
#define IW_PANE_DETAIL_MAX 2
#define IW_PANE_INFO_MARGIN 4
#define IW_PANE_LOGO_MAX 60
#define IW_PANE_LOGO_MIN 8
#define IW_PANE_CAPTION_CHARS 256
#define IW_PANE_GUTTER_ID 0x7f40
#define IW_PANE_EDIT_ID 0x7f42
#define IW_PANE_SCALE_CHARS 32

typedef enum iw_pane_tool
{
	IW_PANE_TOOL_NONE,
	IW_PANE_TOOL_SELECT,
	IW_PANE_TOOL_MOVE_SELECTION,
	IW_PANE_TOOL_MOVE_IMAGE,
	IW_PANE_TOOL_COMPARE
} iw_pane_tool;

/* One selected item of a collage: its thumbnail (or its decoded file, once full is set), its picture's size and its place. */
typedef struct iw_pane_cell
{
	iw_image image;
	iw_wstring path;
	RECT rect;
	iw_size size;
	int32_t item;
	bool focus;
	bool full;
} iw_pane_cell;

typedef struct iw_pane_state
{
	HWND window;
	iw_zoom zoom;
	iw_size client;      /* the viewport: the display rectangle's size (the legacy's _sizeClient) */
	iw_size window_size; /* the window's client size (the legacy's rectClient) */
	iw_size canvas;      /* the scrollable canvas, the legacy's _sizeAll */
	iw_size drawn;       /* the picture's drawn size, the legacy's _sizeDrawnImage */
	POINT origin;        /* where the drawn picture's canvas starts, the legacy's _pointOffset */
	POINT scroll;        /* the scroll offset, the legacy's _pointScroll */
	RECT selected;       /* the selection in page pixels, the legacy's _rectSelected; empty when none */
	int32_t frame;       /* the animation's page, the legacy's _nFrame */
	int32_t timer;       /* the animation's countdown in milliseconds, the legacy's _nTimer */
	bool paused;         /* the animation is paused by the user: Pause, or the step keys */
	iw_pane_tool tool;
	POINT tool_start;
	POINT tool_last;
	RECT tool_rect;
	POINT tool_scroll;
	iw_cursor_hide hide;
	iw_fade fade;
	iw_surface surface;
	iw_image thumb;
	iw_image mip;
	uint32_t preview_generation;
	uint32_t jpeg_mip_tier;
	uint32_t pending_tier;
	uint32_t failed_tier;
	bool upgrade_pending;
	bool live_resize;
	iw_nav_source nav;
	iw_nav_frame nav_frame;
	bool navigator_open;
	iw_info_panel info;
	iw_chip chip;
	iw_layer* walker;
	iw_layer* info_layer;
	iw_layer* chip_layer;
	iw_layer* strip;
	iw_layer* navigator;
	iw_layer* roots[5];
	uint32_t root_count;
	bool has_gutter;
	bool has_strip;
	bool has_walker;
	bool has_info;
	bool collage;
	iw_pane_cell cells[IW_PANE_MAX_CELLS];
	uint32_t cell_count;
	wchar_t caption[IW_PANE_CAPTION_CHARS];
	bool compare;
	bool split;
	int32_t divider;
	int32_t settle;
	RECT rect_split;
	iw_image split_a;
	iw_image split_b;
	iw_size split_for;
	iw_wstring no_title;
	iw_wstring no_detail;
	iw_arena text;
	iw_arena cell_text;
	iw_arena metadata_text;
	iw_metadata_table metadata;
	bool metadata_mode;
	int32_t metadata_width;
	int32_t metadata_height;
	RECT metadata_rect;
	bool tracking_mouse;
	bool created;
} iw_pane_state;

static iw_pane_state pane;

/* A progress callback that is absent: the codecs' and the document's progress arguments are passed by value. */
static const iw_progress iw_pane_no_progress = {NULL, NULL, NULL};

/* ---- Text helpers --------------------------------------------------------------------------------------------------------- */

static size_t iw_pane_load_string(UINT id, wchar_t* buffer, size_t capacity)
{
	return (size_t)LoadStringW(app.ui.instance, id, buffer, (int)capacity);
}

/* The file's name, without its folder: the legacy's FindFileName. */
static iw_wstring iw_pane_file_name(iw_wstring path)
{
	size_t i;

	for (i = path.len; i > 0; --i)
	{
		if (path.p[i - 1] == L'\\' || path.p[i - 1] == L'/') return iw_wstring_sub(path, i, path.len - i);
	}
	return path;
}

/* ---- The zoom's text and parse ------------------------------------------------------------------------------------------- */

/* The readout's text for a zoom: the mode's word from the string table, or "n%". */
static iw_wstring iw_pane_scale_text_for(const iw_zoom* zoom, wchar_t* buffer, size_t capacity)
{
	UINT id = 0;

	switch (zoom->mode)
	{
	case IW_ZOOM_FIT: id = IDS_FIT; break;
	case IW_ZOOM_FILL: id = IDS_FILL; break;
	case IW_ZOOM_UP: id = IDS_UP; break;
	case IW_ZOOM_DOWN: id = IDS_DOWN; break;
	default: break;
	}
	if (id != 0)
	{
		const size_t length = iw_pane_load_string(id, buffer, capacity);
		return iw_wstring_make(buffer, length);
	}
	swprintf_s(buffer, capacity, L"%d%%", zoom->percent);
	return iw_wstring_make(buffer, wcslen(buffer));
}

static wchar_t iw_pane_scale_buffer[IW_PANE_SCALE_CHARS];

iw_wstring iw_image_pane_scale_text(void)
{
	return iw_pane_scale_text_for(&pane.zoom, iw_pane_scale_buffer, IW_PANE_SCALE_CHARS);
}

/* Parses a text with the string table's words. */
bool iw_image_pane_parse_scale(iw_wstring text)
{
	wchar_t fill[IW_PANE_TEXT_CHARS];
	wchar_t fit[IW_PANE_TEXT_CHARS];
	wchar_t up[IW_PANE_TEXT_CHARS];
	wchar_t down[IW_PANE_TEXT_CHARS];
	size_t n_fill = iw_pane_load_string(IDS_FILL, fill, IW_PANE_TEXT_CHARS);
	size_t n_fit = iw_pane_load_string(IDS_FIT, fit, IW_PANE_TEXT_CHARS);
	size_t n_up = iw_pane_load_string(IDS_UP, up, IW_PANE_TEXT_CHARS);
	size_t n_down = iw_pane_load_string(IDS_DOWN, down, IW_PANE_TEXT_CHARS);

	return iw_zoom_parse_text(&pane.zoom, text, iw_wstring_make(fill, n_fill), iw_wstring_make(fit, n_fit),
	                          iw_wstring_make(up, n_up), iw_wstring_make(down, n_down));
}

/* ---- Release and picture state ------------------------------------------------------------------------------------------ */

static bool iw_pane_has_gutter(void)
{
	return app.rel->image_controls == IW_IMAGE_CONTROLS_GUTTER;
}

static bool iw_pane_shown(void)
{
	return app.doc.image.page_count != 0;
}

static iw_size iw_pane_picture_size(void)
{
	iw_size size = {0, 0};

	if (iw_pane_shown())
	{
		size.cx = app.doc.image.width;
		size.cy = app.doc.image.height;
	}
	return size;
}

static bool iw_pane_can_show_controls(void)
{
	return iw_pane_shown() && !pane.collage;
}

static bool iw_pane_metadata_mode(void)
{
	return app.ui.mode == IW_MODE_METADATA && !iw_frame_full_screen();
}

static RECT iw_pane_client(void)
{
	RECT rect = {0, 0, 0, 0};

	if (pane.window != NULL) GetClientRect(pane.window, &rect);
	return rect;
}

static iw_size iw_pane_size_of(RECT rect)
{
	iw_size size;

	size.cx = rect.right - rect.left;
	size.cy = rect.bottom - rect.top;
	return size;
}

/* The legacy's CanShowGutterItem, which the frame answers: the scroll bars show only outside full screen, and the film strip
   shows only in full screen, and only in a release that has one. */
typedef enum iw_pane_item
{
	IW_PANE_ITEM_SCROLL,
	IW_PANE_ITEM_SCROLLV,
	IW_PANE_ITEM_FILMSTRIP
} iw_pane_item;

static bool iw_pane_can_show_item(iw_pane_item item)
{
	const bool full = iw_frame_full_screen();

	if (item == IW_PANE_ITEM_FILMSTRIP) return full && app.rel->film_strip;
	return !full;
}

/* The gutter's vertical bar: shown when the scaled picture is taller than the viewport above the gutter (GutterWidth). */
static int32_t iw_pane_gutter_width(void)
{
	RECT rect;
	iw_size size;

	if (!iw_pane_has_gutter() || !iw_pane_can_show_item(IW_PANE_ITEM_SCROLLV)) return 0;
	if (iw_pane_metadata_mode()) return iw_ui_metric(SM_CXVSCROLL);
	if (!iw_pane_can_show_controls()) return 0;
	rect = iw_pane_client();
	rect.bottom = rect.bottom - iw_image_gutter_height() > rect.top ? rect.bottom - iw_image_gutter_height() : rect.top;
	size = iw_zoom_size(&pane.zoom, iw_pane_picture_size(), iw_pane_size_of(rect), pane.window_size);
	return size.cy > rect.bottom - rect.top ? iw_ui_metric(SM_CXVSCROLL) : 0;
}

/* GetImageClientRect and GetImageDisplayRect: the client less the gutter's row and the vertical bar. */
static RECT iw_pane_image_rect(void)
{
	RECT rect = iw_pane_client();

	if (iw_pane_has_gutter())
	{
		const int32_t cy = iw_pane_metadata_mode() ? 0 : iw_image_gutter_height();

		rect.bottom = rect.bottom - cy > rect.top ? rect.bottom - cy : rect.top;
		rect.right = rect.right - iw_pane_gutter_width() > rect.left ? rect.right - iw_pane_gutter_width() : rect.left;
	}
	return rect;
}

static RECT iw_pane_metadata_fit(RECT display)
{
	display.bottom = display.top + (display.bottom - display.top) * 3 / 5;
	return display;
}

iw_size iw_image_pane_preview_target(bool* allow_reduced)
{
	const bool metadata = iw_pane_metadata_mode();
	*allow_reduced = metadata || pane.zoom.mode == IW_ZOOM_FIT || pane.zoom.mode == IW_ZOOM_DOWN;
	if (pane.window == NULL || !iw_frame_items_mode()) return (iw_size){0, 0};
	const RECT display = iw_pane_image_rect();
	return iw_pane_size_of(metadata ? iw_pane_metadata_fit(display) : display);
}

static uint32_t iw_pane_jpeg_tier(iw_size size, const iw_page* page)
{
	for (uint32_t tier = 8; tier > 1; tier /= 2)
	{
		if (((uint32_t)size.cx + tier - 1) / tier == (uint32_t)page->width &&
		    ((uint32_t)size.cy + tier - 1) / tier == (uint32_t)page->height)
			return tier;
	}
	return 1;
}

static void iw_pane_refine_jpeg(void)
{
	if (!iw_pane_shown() || app.doc.dirty || pane.collage || !iw_frame_items_mode() || pane.upgrade_pending ||
	    pane.live_resize || pane.preview_generation != iw_loader_generation() || pane.drawn.cx <= 0 ||
	    pane.drawn.cy <= 0)
		return;
	const iw_loader* loader = iw_loader_for_extension(iw_path_extension(app.doc.path));
	if (loader == NULL || loader->route != IW_ROUTE_JPEG || app.doc.image.page_count != 1 ||
	    app.doc.image.orientation != 1)
		return;
	const iw_size size = iw_pane_picture_size();
	const uint32_t tier = lf_scale_denominator_for((uint32_t)size.cx, (uint32_t)size.cy, (uint32_t)pane.drawn.cx,
	                                               (uint32_t)pane.drawn.cy);
	const uint32_t shown = app.doc.placeholder ? iw_pane_jpeg_tier(size, &app.doc.image.pages[0]) : pane.jpeg_mip_tier;
	if (tier == pane.failed_tier || tier == shown || (!app.doc.placeholder && tier == 1)) return;

	iw_load_request* request = NULL;
	if (iw_load_request_create(&request, app.doc.path, -1, -1, 0, false) != IW_OK)
	{
		pane.failed_tier = tier;
		iw_log_error(&app.log, IW_WSTR("Not enough memory to queue the JPEG preview."));
		return;
	}
	request->upgrade = true;
	request->preview_only = !app.doc.placeholder;
	request->allow_reduced = tier > 1;
	if (request->allow_reduced) request->preview_target = (iw_size){size.cx / (int32_t)tier, size.cy / (int32_t)tier};
	pane.pending_tier = tier;
	pane.upgrade_pending = true;
	iw_loader_show(request);
	pane.preview_generation = iw_loader_generation();
}

static bool iw_pane_can_image_scroll(void)
{
	return iw_pane_shown() && (pane.canvas.cx - pane.client.cx > 0 || pane.canvas.cy - pane.client.cy > 0);
}

static bool iw_pane_is_resizing(void)
{
	return pane.zoom.mode != IW_ZOOM_NORMAL;
}

/* The zoom percentage as the readout shows it: the scale of the picture in the viewport (GetScale). */
static int32_t iw_pane_percent(void)
{
	const iw_size picture = iw_pane_picture_size();
	if (iw_pane_metadata_mode() && picture.cy > 0) return MulDiv(pane.drawn.cy, 100, picture.cy);
	const RECT display = iw_pane_image_rect();

	return iw_zoom_percent_of(&pane.zoom, picture, iw_pane_size_of(display), pane.client);
}

/* The picture's bounding rectangle and the drawn rectangle of one of its pages (the legacy GetDrawnImageRect). */
static RECT iw_pane_bounding(void)
{
	RECT rect = {0, 0, app.doc.image.width, app.doc.image.height};

	return rect;
}

static RECT iw_pane_drawn_rect(RECT bounding, RECT page)
{
	const int32_t bw = bounding.right - bounding.left;
	const int32_t bh = bounding.bottom - bounding.top;
	POINT at;
	iw_size size;
	RECT out;

	at.x = pane.origin.x + iw_mul_div(page.left - bounding.left, pane.drawn.cx, bw);
	at.y = pane.origin.y + iw_mul_div(page.top - bounding.top, pane.drawn.cy, bh);
	size.cx = iw_mul_div(page.right - page.left, pane.drawn.cx, bw);
	size.cy = iw_mul_div(page.bottom - page.top, pane.drawn.cy, bh);
	out.left = at.x - pane.scroll.x;
	out.top = at.y - pane.scroll.y;
	out.right = out.left + size.cx;
	out.bottom = out.top + size.cy;
	return out;
}

static const iw_page* iw_pane_current_page(void)
{
	const uint32_t count = app.doc.image.page_count;
	const bool animated = (app.doc.image.flags & IW_IMAGE_ANIMATE) != 0 && count > 1;

	if (animated && pane.frame >= 0 && (uint32_t)pane.frame < count) return &app.doc.image.pages[pane.frame];
	return &app.doc.image.pages[0];
}

static bool iw_pane_can_animate(void)
{
	return iw_pane_shown() && (app.doc.image.flags & IW_IMAGE_ANIMATE) != 0 && app.doc.image.page_count > 1;
}

/* ---- The layout ---------------------------------------------------------------------------------------------------------- */

/* The navigator's source, from the pane's geometry, before the navigator lays out or paints. */
static void iw_pane_update_nav(void)
{
	pane.nav.thumb = pane.thumb.page_count != 0 ? &pane.thumb : NULL;
	pane.nav.canvas = pane.drawn;
	pane.nav.client.cx = pane.client.cx < pane.drawn.cx ? pane.client.cx : pane.drawn.cx;
	pane.nav.client.cy = pane.client.cy < pane.drawn.cy ? pane.client.cy : pane.drawn.cy;
	pane.nav.scroll = iw_pane_clamp_scroll(pane.scroll, pane.nav.canvas, pane.nav.client);
	pane.nav.drawn = (RECT){0, 0, pane.drawn.cx, pane.drawn.cy};
}

static void iw_pane_scroll_to(POINT point);

static void iw_pane_scroll_to_point(POINT point)
{
	iw_pane_scroll_to(iw_pane_clamp_scroll(point, pane.nav.canvas, pane.nav.client));
}

static void iw_pane_layout_gutter(void)
{
	RECT client;
	bool show_horizontal;

	if (!iw_pane_has_gutter()) return;
	client = iw_pane_client();
	const bool show_row = !iw_pane_metadata_mode();
	show_horizontal = show_row && iw_pane_can_show_controls() && iw_pane_can_show_item(IW_PANE_ITEM_SCROLL) &&
	                  pane.canvas.cx > pane.client.cx;
	iw_image_gutter_arrange(client, show_row, show_horizontal, iw_pane_gutter_width(),
	                        iw_pane_can_show_item(IW_PANE_ITEM_FILMSTRIP));
}

static RECT iw_pane_layers_rect(void)
{
	RECT rect = iw_pane_client();
	InflateRect(&rect, -IW_LAYER_BORDER_GAP, -IW_LAYER_BORDER_GAP);
	return rect;
}

/* The readout of the zoom: the percentage on the gutter (2.0 and 2.2), the mode or the percentage on the strip (2.3). */
static void iw_pane_update_readout(void)
{
	if (iw_pane_has_gutter() && !iw_pane_metadata_mode())
	{
		wchar_t text[IW_PANE_SCALE_CHARS];
		const int32_t percent = iw_pane_percent() < 1 ? 1 : iw_pane_percent();

		swprintf_s(text, IW_PANE_SCALE_CHARS, L"%d%%", percent);
		iw_image_gutter_set_readout(text);
	}
	if (pane.has_strip && !iw_pane_metadata_mode())
	{
		wchar_t text[IW_PANE_SCALE_CHARS];

		iw_controls_set_scale_text(iw_pane_scale_text_for(&pane.zoom, text, IW_PANE_SCALE_CHARS));
	}
}

/* The gutter's scroll bars take the canvas and the viewport, and the Navigate button is live when there is something to navigate. */
static void iw_pane_update_bars(void)
{
	if (!iw_pane_has_gutter()) return;
	iw_pane_layout_gutter();
	iw_image_gutter_set_range(false, pane.canvas.cx, pane.client.cx, pane.scroll.x);
	iw_image_gutter_set_range(true, pane.canvas.cy, pane.client.cy, pane.scroll.y);
	iw_image_gutter_set_navigate(iw_pane_can_show_controls() && !iw_pane_metadata_mode());
}

static void iw_pane_set_scroll_sizes(bool center)
{
	const RECT client = iw_pane_client();
	const RECT display = iw_pane_image_rect();

	pane.window_size = iw_pane_size_of(client);
	pane.client = iw_pane_size_of(display);
	SetRectEmpty(&pane.metadata_rect);
	const bool metadata = iw_pane_metadata_mode();
	if (pane.has_strip) iw_controls_set_scale_visible(!metadata);
	if (metadata)
	{
		const RECT fit_bounds = iw_pane_metadata_fit(display);
		const RECT fit = iw_fit_centered(iw_pane_shown() ? iw_pane_picture_size() : (iw_size){0, 0}, fit_bounds);
		pane.drawn = iw_pane_size_of(fit);
		pane.origin = (POINT){fit.left, display.top};
		pane.canvas = pane.client;
		const int32_t margin = iw_ui_px(8);
		const int32_t available = pane.client.cx - 2 * margin;
		const int32_t max_width = iw_ui_px(720);
		const int32_t width = available < max_width ? available : max_width;
		if (pane.metadata.count != 0 && width >= 3)
		{
			if (pane.metadata_width != width)
			{
				pane.metadata_width = width;
				pane.metadata_height = iw_metadata_layout(&pane.metadata, width);
			}
			const int32_t left = display.left + (pane.client.cx - width) / 2;
			const bool no_preview = !iw_pane_shown() && pane.no_title.len != 0;
			const int32_t top = (no_preview ? fit_bounds.bottom : display.top + pane.drawn.cy) + margin;
			pane.metadata_rect = (RECT){left, top, left + width, top + pane.metadata_height};
			int32_t bottom_margin = margin;
			if (pane.strip != NULL && iw_pane_shown())
			{
				iw_layer_layout(pane.strip, iw_pane_layers_rect());
				bottom_margin += client.bottom - pane.strip->rect.top;
			}
			const int32_t height = pane.metadata_rect.bottom - display.top + bottom_margin;
			if (height > pane.canvas.cy) pane.canvas.cy = height;
		}
		pane.scroll = iw_pane_clamp_scroll(center ? (POINT){0, 0} : pane.scroll, pane.canvas, pane.client);
	}
	else
	{
		iw_pane_geometry geometry;
		iw_pane_geometry_compute(&pane.zoom, iw_pane_picture_size(), display, pane.client, pane.window_size, center,
		                         pane.scroll, &geometry);
		pane.drawn = geometry.drawn;
		pane.origin = geometry.origin;
		pane.scroll = geometry.scroll;
		pane.canvas = geometry.canvas;
	}
	iw_pane_refine_jpeg();
}

static void iw_pane_scroll_to(POINT point)
{
	pane.scroll = iw_pane_clamp_scroll(point, pane.canvas, pane.client);
	iw_pane_update_nav();
	iw_pane_update_bars();
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

static void iw_pane_show_frames(void)
{
	const bool shown = iw_pane_shown();
	const bool compact_info = !iw_frame_full_screen() && app.ui.mode != IW_MODE_METADATA &&
	                          app.settings.defaults.show_description;

	if (pane.strip != NULL) iw_layer_set_visible(pane.strip, pane.has_strip && shown && !pane.collage);
	if (pane.info_layer != NULL)
	{
		iw_layer_set_visible(pane.info_layer, compact_info && shown && !pane.collage);
		iw_layer_set_visible(pane.chip_layer, shown && !pane.collage);
	}
	if (pane.walker != NULL)
		iw_layer_set_visible(pane.walker, pane.has_walker && !shown && !pane.collage && pane.no_title.len == 0);
	if (pane.navigator != NULL)
		iw_layer_set_visible(pane.navigator,
		                     shown && !pane.collage && pane.navigator_open && pane.thumb.page_count != 0);
}

static void iw_pane_layout_frames(void)
{
	const RECT rect = iw_pane_layers_rect();
	uint32_t i;

	iw_pane_update_nav();
	for (i = 0; i < pane.root_count; ++i)
	{
		iw_layer* root = pane.roots[i];

		if (root == pane.info_layer)
		{
			if (root->visible)
			{
				iw_layer_layout(pane.chip_layer, rect);
				RECT below_chip = rect;
				below_chip.top = pane.chip_layer->rect.bottom + IW_LAYER_BORDER_GAP;
				iw_info_panel_layout(&pane.info, below_chip);
			}
		}
		else
		{
			iw_layer_layout(root, rect);
		}
	}
}

static void iw_pane_on_reset_frames(void)
{
	if (iw_pane_shown() && pane.has_info)
	{
		iw_info_panel_refresh(&pane.info, &app.doc.image, app.doc.path, app.settings.defaults.image_detail_level);
	}
	iw_pane_show_frames();
	iw_pane_update_readout();
	iw_pane_update_nav();
	iw_pane_layout_frames();
	iw_pane_update_bars();
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

static void iw_pane_on_scale_change(void)
{
	iw_pane_show_frames();
	iw_pane_update_readout();
	iw_pane_layout_frames();
	iw_pane_update_bars();
}

static void iw_pane_update_selection(void);

void iw_image_pane_refresh_metadata(void)
{
	if (pane.window == NULL) return;
	const bool show = iw_pane_metadata_mode();
	const bool changed = show != pane.metadata_mode;
	if (!show && !changed)
	{
		iw_pane_on_scale_change();
		InvalidateRect(pane.window, NULL, FALSE);
		return;
	}
	pane.metadata_mode = show;
	if (changed)
	{
		pane.navigator_open = false;
		pane.scroll = (POINT){0, 0};
	}
	iw_arena_free(&pane.metadata_text);
	if (show) iw_metadata_report(&pane.metadata_text, &pane.metadata);
	else pane.metadata = (iw_metadata_table){0};
	pane.metadata_width = 0;
	if (changed) iw_pane_update_selection();
	iw_pane_set_scroll_sizes(changed);
	iw_pane_on_scale_change();
	InvalidateRect(pane.window, NULL, FALSE);
}

void iw_image_pane_set_dpi(void)
{
	if (pane.window == NULL) return;
	pane.metadata_width = 0;
	iw_pane_set_scroll_sizes(false);
	iw_pane_on_scale_change();
	InvalidateRect(pane.window, NULL, FALSE);
}

static void iw_pane_set_scale_mode(iw_zoom_mode mode)
{
	if (iw_pane_metadata_mode()) return;
	pane.navigator_open = false;
	iw_zoom_set_mode(&pane.zoom, mode);
	iw_pane_set_scroll_sizes(true);
	iw_pane_on_scale_change();
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

static void iw_pane_set_percent_value(int32_t percent)
{
	if (iw_pane_metadata_mode()) return;
	if (percent != 100) pane.navigator_open = false;
	iw_zoom_set_percent(&pane.zoom, percent);
	iw_pane_set_scroll_sizes(true);
	iw_pane_on_scale_change();
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

/* SetScale(LPCTSTR): a parse that changed the zoom sets the scroll and the readout again. */
static void iw_pane_set_scale_text(iw_wstring text)
{
	if (iw_pane_metadata_mode()) return;
	if (!iw_image_pane_parse_scale(text)) return;
	if (pane.zoom.mode != IW_ZOOM_NORMAL || pane.zoom.percent != 100) pane.navigator_open = false;
	iw_pane_set_scroll_sizes(true);
	iw_pane_on_scale_change();
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

/* ToggleScale: Normal goes to Fit; Fit goes to Down when that may be chosen, and anything else goes back to 100 percent. */
static void iw_pane_toggle_scale(bool can_down)
{
	if (pane.zoom.mode == IW_ZOOM_NORMAL)
	{
		iw_pane_set_scale_mode(IW_ZOOM_FIT);
	}
	else if (pane.zoom.mode == IW_ZOOM_FIT && can_down)
	{
		iw_pane_set_scale_mode(IW_ZOOM_DOWN);
	}
	else
	{
		iw_pane_set_percent_value(100);
	}
}

void iw_image_pane_set_percent(int32_t percent)
{
	iw_pane_set_percent_value(percent);
}

/* ---- The collage and the comparison ----------------------------------------------------------------------------------- */

static void iw_pane_clear_cells(void)
{
	uint32_t i;

	for (i = 0; i < pane.cell_count; ++i) iw_image_free(&pane.cells[i].image);
	memset(pane.cells, 0, sizeof pane.cells);
	pane.cell_count = 0;
	iw_arena_free(&pane.cell_text);
	iw_arena_init_growable(&pane.cell_text, 0);
	pane.caption[0] = L'\0';
}

static void iw_pane_drop_split(void)
{
	iw_image_free(&pane.split_a);
	iw_image_free(&pane.split_b);
	iw_image_init(&pane.split_a);
	iw_image_init(&pane.split_b);
	pane.split_for.cx = pane.split_for.cy = 0;
}

static void iw_pane_reset_compare(void)
{
	pane.compare = false;
	pane.split = false;
	pane.divider = 50;
	pane.settle = 0;
	SetRectEmpty(&pane.rect_split);
	iw_pane_drop_split();
}

/* The caption's band across the top of the collage (CollageCaptionRect): 22 pixels, or nothing when there is no caption or the
   pane is too short for one. */
static RECT iw_pane_caption_rect(void)
{
	RECT rect = iw_pane_client();

	const int32_t height = iw_ui_px(IW_PANE_CAPTION_HEIGHT);
	if (pane.caption[0] == L'\0' || rect.bottom - rect.top < height * 3)
	{
		rect.bottom = rect.top;
		return rect;
	}
	rect.bottom = rect.top + height;
	return rect;
}

static bool iw_pane_can_split(void)
{
	return pane.compare && !IsRectEmpty(&pane.rect_split);
}

static int32_t iw_pane_divider_x(void)
{
	return pane.rect_split.left + iw_mul_div(pane.divider, pane.rect_split.right - pane.rect_split.left, 100);
}

static RECT iw_pane_grip_rect(void)
{
	RECT empty = {0, 0, 0, 0};
	RECT frame;
	int32_t x;
	int32_t mid;

	if (!iw_pane_can_split()) return empty;
	x = pane.split ? iw_pane_divider_x() : pane.cells[1].rect.left;
	frame = pane.split ? pane.rect_split : pane.cells[0].rect;
	mid = (frame.top + frame.bottom) / 2;
	empty.left = x - 4;
	empty.top = mid - IW_PANE_COMPARE_GRIP / 2;
	empty.right = x + 5;
	empty.bottom = mid + IW_PANE_COMPARE_GRIP / 2;
	return empty;
}

static bool iw_pane_on_compare_handle(POINT point)
{
	RECT grip;

	if (!iw_pane_can_split()) return false;
	if (pane.split)
	{
		return abs(point.x - iw_pane_divider_x()) <= IW_PANE_COMPARE_GRAB && point.y >= pane.rect_split.top &&
		       point.y <= pane.rect_split.bottom;
	}
	grip = iw_pane_grip_rect();
	InflateRect(&grip, IW_PANE_COMPARE_GRAB, IW_PANE_COMPARE_GRAB);
	return PtInRect(&grip, point) != FALSE;
}

static bool iw_pane_compare_aspects_match(void)
{
	if (pane.cell_count != 2) return false;
	if (pane.cells[0].image.page_count == 0 || pane.cells[1].image.page_count == 0) return false;
	return iw_pane_aspects_match(pane.cells[0].size, pane.cells[1].size);
}

static void iw_pane_arrange_compare(RECT view)
{
	const int32_t half = (view.right - view.left) / 2;
	RECT inner = view;

	pane.cells[0].rect.left = view.left;
	pane.cells[0].rect.top = view.top;
	pane.cells[0].rect.right = view.left + half;
	pane.cells[0].rect.bottom = view.bottom;
	pane.cells[1].rect.left = view.left + half;
	pane.cells[1].rect.top = view.top;
	pane.cells[1].rect.right = view.right;
	pane.cells[1].rect.bottom = view.bottom;
	SetRectEmpty(&pane.rect_split);
	if (!iw_pane_compare_aspects_match())
	{
		pane.split = false;
		return;
	}
	const int32_t gap = iw_ui_px(IW_PANE_CELL_GAP);
	InflateRect(&inner, -gap, -gap);
	pane.rect_split = iw_fit_centered(pane.cells[0].size, inner);
}

static void iw_pane_arrange_collage(void)
{
	RECT view;
	iw_size dims[IW_PANE_MAX_CELLS];
	RECT cells[IW_PANE_MAX_CELLS];
	size_t count;
	size_t i;

	if (pane.cell_count == 0) return;
	view = iw_pane_client();
	view.top = iw_pane_caption_rect().bottom;
	if (IsRectEmpty(&view)) return;
	if (pane.compare)
	{
		iw_pane_arrange_compare(view);
		return;
	}
	for (i = 0; i < pane.cell_count; ++i) dims[i] = pane.cells[i].size;
	count = iw_pane_layout_cells(dims, pane.cell_count, view, cells);
	for (i = 0; i < count; ++i) pane.cells[i].rect = cells[i];
}

/* The thumbnail of a selected item, copied into its cell's own image (the folder keeps the thumbnail). */
static void iw_pane_fetch_thumb(iw_pane_cell* cell, int32_t item)
{
	iw_image_free(&cell->image);
	iw_image_init(&cell->image);
	if (iw_folder_thumb_image(&app.folder, (size_t)item, &cell->image) != IW_OK)
	{
		iw_image_free(&cell->image);
		iw_image_init(&cell->image);
	}
	cell->size.cx = cell->image.page_count != 0 ? cell->image.width : 4;
	cell->size.cy = cell->image.page_count != 0 ? cell->image.height : 3;
}

/* Thumbnail completion can classify pictures after the selection was made. Known picture types need not wait for it. */
static bool iw_pane_compare_candidate(int32_t index)
{
	iw_item item;
	if (!iw_folder_item(&app.folder, (size_t)index, &item) || (item.shell_attributes & SFGAO_FOLDER)) return false;
	if (item.flags & IW_ITEM_IMAGE) return true;
	if (item.flags & IW_ITEM_LOADED) return false;
	const iw_loader* loader = iw_loader_for_extension(iw_path_extension(item.path));
	return loader != NULL && (loader->flags & IW_LOADER_THUMBONLY) == 0;
}

/* UpdateSelection: the selection of one picture shows the picture, two pictures a comparison, more a collage of them. */
static void iw_pane_update_selection(void)
{
	size_t selected = 0;
	size_t images = 0;
	uint64_t bytes = 0;
	int32_t focus;
	uint32_t wanted[IW_PANE_MAX_CELLS];
	uint32_t count = 0;
	size_t total;
	size_t i;
	bool same;
	wchar_t size_text[64];
	wchar_t format[IW_PANE_CAPTION_CHARS];

	iw_folder_selection_status(&app.folder, &selected, &images, &bytes);
	if (selected < 2 || iw_pane_metadata_mode())
	{
		if (!pane.collage) return;
		pane.collage = false;
		iw_pane_clear_cells();
		iw_pane_reset_compare();
		iw_pane_set_scroll_sizes(false);
		iw_pane_on_reset_frames();
		return;
	}

	total = iw_folder_count(&app.folder);
	for (i = 0; i < total && count < IW_PANE_MAX_CELLS; ++i)
	{
		if (iw_folder_item_flags(&app.folder, i) & IW_ITEM_SELECTED) wanted[count++] = (uint32_t)i;
	}
	if (count == 0) return;

	same = pane.collage && pane.cell_count == count;
	for (i = 0; same && i < count; ++i)
	{
		iw_item item;

		same = iw_folder_item(&app.folder, wanted[i], &item) && iw_wstring_eq_ci(pane.cells[i].path, item.path);
	}
	if (!same)
	{
		iw_pane_clear_cells();
		iw_pane_reset_compare();
	}

	focus = iw_folder_focus(&app.folder);
	for (i = 0; i < count; ++i)
	{
		iw_pane_cell* cell = &pane.cells[i];
		iw_item item;

		if (!same)
		{
			iw_image_init(&cell->image);
			if (iw_folder_item(&app.folder, wanted[i], &item))
				cell->path = iw_arena_wstring(&pane.cell_text, item.path);
		}
		cell->item = (int32_t)wanted[i];
		cell->focus = (int32_t)wanted[i] == focus;
		if (!cell->full) iw_pane_fetch_thumb(cell, (int32_t)wanted[i]);
	}
	pane.cell_count = count;
	pane.collage = true;
	pane.compare = count == 2 && selected == 2 && iw_pane_compare_candidate(pane.cells[0].item) &&
	               iw_pane_compare_candidate(pane.cells[1].item);
	if (pane.compare && (!pane.cells[0].full || !pane.cells[1].full)) pane.settle = IW_PANE_COMPARE_SETTLE;

	iw_folder_pane_size_text(bytes, size_text, 64);
	iw_pane_load_string(IDS_IMAGES_FILES_FOLDERS, format, IW_PANE_CAPTION_CHARS);
	swprintf_s(pane.caption, IW_PANE_CAPTION_CHARS, format, (int)images, (int)selected, size_text);
	if (pane.cell_count < selected)
	{
		const size_t used = wcslen(pane.caption);
		swprintf_s(pane.caption + used, IW_PANE_CAPTION_CHARS - used, L"      showing %d", (int)pane.cell_count);
	}

	iw_pane_on_reset_frames();
	iw_pane_arrange_collage();
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

/* OnThumbsLoaded: the cells that had no thumbnail take theirs, once the folder has made it. */
static void iw_pane_thumbnails_changed(void)
{
	bool changed = false;
	uint32_t i;
	size_t total;

	if (!pane.collage) return;
	if (!pane.compare && pane.cell_count == 2 && iw_pane_compare_candidate(pane.cells[0].item) &&
	    iw_pane_compare_candidate(pane.cells[1].item))
	{
		iw_pane_update_selection();
		return;
	}
	total = iw_folder_count(&app.folder);
	for (i = 0; i < pane.cell_count; ++i)
	{
		iw_pane_cell* cell = &pane.cells[i];
		iw_item item;

		if (cell->image.page_count != 0) continue;
		if (cell->item < 0 || (size_t)cell->item >= total) continue;
		if (!iw_folder_item(&app.folder, (size_t)cell->item, &item) || !iw_wstring_eq_ci(cell->path, item.path))
			continue;
		iw_pane_fetch_thumb(cell, cell->item);
		if (cell->image.page_count != 0) changed = true;
	}
	if (changed)
	{
		iw_pane_drop_split();
		iw_pane_arrange_collage();
		if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
	}
}

/* Both pictures of a comparison scaled to exactly the frame they share (BuildSplitImages). */
static void iw_pane_build_split(void)
{
	const iw_size size = {pane.rect_split.right - pane.rect_split.left, pane.rect_split.bottom - pane.rect_split.top};
	iw_pane_cell* a = &pane.cells[0];
	iw_pane_cell* b = &pane.cells[1];
	iw_page page;
	iw_error error;

	if (size.cx < 1 || size.cy < 1 || pane.cell_count != 2) return;
	if (pane.split_for.cx == size.cx && pane.split_for.cy == size.cy) return;
	iw_pane_drop_split();
	pane.split_for = size;
	if (a->image.page_count == 0 || b->image.page_count == 0) return;

	if (iw_scale_page(&a->image.pages[0], size.cx, size.cy, 0, &pane.split_a.arena, &page, iw_pane_no_progress,
	                  &error) == IW_OK &&
	    page.width == size.cx && page.height == size.cy)
	{
		iw_image_append_page(&pane.split_a, &page);
	}
	if (iw_scale_page(&b->image.pages[0], size.cx, size.cy, 0, &pane.split_b.arena, &page, iw_pane_no_progress,
	                  &error) == IW_OK &&
	    page.width == size.cx && page.height == size.cy)
	{
		iw_image_append_page(&pane.split_b, &page);
	}
	if (pane.split_a.page_count != 1 || pane.split_b.page_count != 1) iw_pane_drop_split();
}

/* The pane decodes the two pictures once the selection has stopped moving for 300 ms. The preview is capped at 1600 pixels. */
static void iw_pane_load_compare(void)
{
	iw_arena scratch;
	iw_error error;
	bool changed = false;
	uint32_t i;

	if (!pane.compare) return;
	iw_arena_init_growable(&scratch, 0);
	for (i = 0; i < pane.cell_count; ++i)
	{
		iw_pane_cell* cell = &pane.cells[i];
		iw_image decoded;

		if (cell->full || cell->path.len == 0) continue;
		iw_image_init(&decoded);
		if (!iw_load_jpeg_preview(cell->path, (iw_size){IW_PANE_COMPARE_PREVIEW, IW_PANE_COMPARE_PREVIEW},
		                          iw_pane_no_progress, 		                          &decoded, NULL))
		{
			iw_image_free(&decoded);
			if (iw_load_file(cell->path, &scratch, iw_pane_no_progress, &decoded, &error) != IW_OK ||
			    decoded.page_count == 0)
			{
				iw_image_free(&decoded);
				continue;
			}
		}
		const iw_size size = {decoded.width, decoded.height};
		if (decoded.pages[0].width <= IW_PANE_COMPARE_PREVIEW && decoded.pages[0].height <= IW_PANE_COMPARE_PREVIEW)
		{
			iw_image_free(&cell->image);
			cell->image = decoded;
		}
		else
		{
			iw_image preview;

			iw_image_init(&preview);
			if (iw_create_preview(&decoded, IW_PANE_COMPARE_PREVIEW, IW_PANE_COMPARE_PREVIEW, true, &scratch, &preview,
			                      &error) == IW_OK)
			{
				iw_image_free(&cell->image);
				cell->image = preview;
			}
			else
			{
				iw_image_free(&preview);
				iw_image_free(&decoded);
				continue;
			}
			iw_image_free(&decoded);
		}
		cell->size = size;
		cell->full = true;
		changed = true;
	}
	iw_arena_free(&scratch);
	if (changed)
	{
		iw_pane_drop_split();
		iw_pane_arrange_collage();
		if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
	}
}

static void iw_pane_begin_compare_split(void)
{
	if (pane.split || !iw_pane_can_split()) return;
	iw_pane_build_split();
	if (pane.split_a.page_count == 0 || pane.split_b.page_count == 0) return;
	pane.split = true;
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

static bool iw_pane_end_compare_split(void)
{
	if (!pane.split) return false;
	pane.split = false;
	pane.divider = 50;
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
	return true;
}

static void iw_pane_set_divider(int32_t x)
{
	int32_t n;

	if (!pane.split || pane.rect_split.right - pane.rect_split.left < 1) return;
	n = iw_pane_clamp(iw_mul_div(x - pane.rect_split.left, 100, pane.rect_split.right - pane.rect_split.left), 0, 100);
	if (n == pane.divider) return;
	pane.divider = n;
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

/* ---- The device rectangle of the selection --------------------------------------------------------------------------- */

static iw_size iw_pane_selection_size(void)
{
	if (app.doc.placeholder) return iw_pane_picture_size();
	const iw_page* page = &app.doc.image.pages[0];
	return (iw_size){page->width, page->height};
}

static RECT iw_pane_device_rect(void)
{
	RECT empty = {0, 0, 0, 0};
	POINT at;
	RECT out;

	if (IsRectEmpty(&pane.selected) || !iw_pane_shown()) return empty;
	const iw_size size = iw_pane_selection_size();
	at.x = pane.origin.x - pane.scroll.x;
	at.y = pane.origin.y - pane.scroll.y;
	out.left = at.x + iw_mul_div(pane.selected.left, pane.drawn.cx, size.cx);
	out.top = at.y + iw_mul_div(pane.selected.top, pane.drawn.cy, size.cy);
	out.right = at.x + iw_mul_div(pane.selected.right, pane.drawn.cx, size.cx);
	out.bottom = at.y + iw_mul_div(pane.selected.bottom, pane.drawn.cy, size.cy);
	return out;
}

/* SetDeviceRect: a rectangle on the screen becomes the selection, in page pixels. */
static void iw_pane_set_device_rect(RECT rect)
{
	RECT image;

	if (!iw_pane_shown()) return;
	if (rect.left > rect.right)
	{
		const LONG t = rect.left;
		rect.left = rect.right;
		rect.right = t;
	}
	if (rect.top > rect.bottom)
	{
		const LONG t = rect.top;
		rect.top = rect.bottom;
		rect.bottom = t;
	}
	image.left = pane.origin.x - pane.scroll.x;
	image.top = pane.origin.y - pane.scroll.y;
	image.right = image.left + pane.drawn.cx;
	image.bottom = image.top + pane.drawn.cy;
	const iw_size size = iw_pane_selection_size();
	pane.selected.left = iw_mul_div(rect.left - image.left, size.cx, pane.drawn.cx);
	pane.selected.top = iw_mul_div(rect.top - image.top, size.cy, pane.drawn.cy);
	pane.selected.right = iw_mul_div(rect.right - image.left, size.cx, pane.drawn.cx);
	pane.selected.bottom = iw_mul_div(rect.bottom - image.top, size.cy, pane.drawn.cy);
}

/* DrawSelectionRect: the rectangle and its centre third, XOR-drawn on the window. */
static void iw_pane_draw_selection_xor(HDC dc, RECT rect)
{
	RECT third;
	const int32_t cx = (rect.right - rect.left) / 3;
	const int32_t cy = (rect.bottom - rect.top) / 3;

	DrawFocusRect(dc, &rect);
	third.left = rect.left + cx;
	third.top = rect.top + cy;
	third.right = rect.right - cx;
	third.bottom = rect.bottom - cy;
	DrawFocusRect(dc, &third);
}

/* ---- The paint ------------------------------------------------------------------------------------------------------------ */

static void iw_pane_draw_logo(const iw_surface* s)
{
	const RECT client = iw_pane_client();
	const int32_t width = client.right - client.left;
	const int32_t height = client.bottom - client.top;
	int32_t size;
	int32_t cy;
	POINT centre;
	RECT green;
	RECT cyan;
	RECT red;
	RECT yellow;
	RECT text;
	const COLORREF border = RGB(0x40, 0x40, 0x40);

	if (width <= 0 || height <= 0) return;
	size = (width < height ? width : height) / 4;
	size = size < IW_PANE_LOGO_MAX ? size : IW_PANE_LOGO_MAX;
	if (size < IW_PANE_LOGO_MIN) return;
	centre.x = (client.left + client.right) / 2;
	centre.y = (client.top + client.bottom) / 2;
	cy = iw_mul_div(size * 2, 10, 45);

	green.left = centre.x - cy;
	green.top = centre.y - size;
	green.right = centre.x + cy;
	green.bottom = centre.y - size + 2 * cy;
	cyan.left = centre.x + size - 2 * cy;
	cyan.top = centre.y - cy;
	cyan.right = centre.x + size;
	cyan.bottom = centre.y + cy;
	red.left = centre.x - cy;
	red.top = centre.y + size - 2 * cy;
	red.right = centre.x + cy;
	red.bottom = centre.y + size;
	yellow.left = centre.x - size;
	yellow.top = centre.y - cy;
	yellow.right = centre.x - size + 2 * cy;
	yellow.bottom = centre.y + cy;

	iw_surface_rect(s, green, border, RGB(0x08, 0xD6, 0x08));
	iw_surface_rect(s, cyan, border, RGB(0x18, 0xD6, 0xD6));
	iw_surface_rect(s, red, border, RGB(0xD6, 0x18, 0x18));
	iw_surface_rect(s, yellow, border, RGB(0xDE, 0xDE, 0x08));

	text.left = client.left;
	text.top = centre.y + size + 8;
	text.right = client.right;
	text.bottom = centre.y + size + 32;
	iw_surface_text(s, app.rel->name, text, IW_FONT_HEADING, IW_TEXT_NORMAL_CENTRE, iw_style_colours()->window_text);
}

static void iw_pane_draw_no_preview(const iw_surface* s)
{
	RECT client = iw_pane_client();
	if (!IsRectEmpty(&pane.metadata_rect))
	{
		client = iw_pane_metadata_fit(iw_pane_image_rect());
		OffsetRect(&client, 0, -pane.scroll.y);
	}
	const COLORREF text = iw_style_colours()->window_text;
	RECT available = client;
	RECT title;
	RECT detail;
	RECT r;
	int32_t cy;
	int32_t inset = (client.right - client.left) / 10;

	if (inset < 8) inset = 8;
	InflateRect(&available, -inset, 0);
	title = iw_style_measure(IW_FONT_HEADING, IW_TEXT_NORMAL_CENTRE, pane.no_title, available);
	detail = iw_style_measure(IW_FONT_STANDARD, IW_TEXT_NORMAL_CENTRE, pane.no_detail, available);
	cy = (title.bottom - title.top) + IW_LAYER_PADDING_LARGE + (detail.bottom - detail.top);

	r = available;
	r.top = client.top + ((client.bottom - client.top) - cy) / 2;
	if (r.top < client.top) r.top = client.top;
	r.bottom = r.top + (title.bottom - title.top);
	if (r.bottom > client.bottom) r.bottom = client.bottom;
	iw_surface_text(s, pane.no_title, r, IW_FONT_HEADING, IW_TEXT_NORMAL_CENTRE, text);
	r.top = r.bottom + IW_LAYER_PADDING_LARGE;
	r.bottom = r.top + (detail.bottom - detail.top);
	if (r.bottom > client.bottom) r.bottom = client.bottom;
	if (r.top < r.bottom) iw_surface_text(s, pane.no_detail, r, IW_FONT_STANDARD, IW_TEXT_NORMAL_CENTRE, text);
}

static void iw_pane_draw_grip(const iw_surface* s)
{
	const RECT grip = iw_pane_grip_rect();

	if (IsRectEmpty(&grip)) return;
	iw_surface_rect(s, grip, RGB(0, 0, 0), RGB(255, 255, 255));
}

/* A sub-picture of a page: the columns from x0 on, as the legacy's source rectangle of DrawImage. Only 24 and 32 bit pages come
   out of the comparison's scaling, so the byte offset is exact. */
static bool iw_pane_sub_page(const iw_page* page, int32_t x0, int32_t width, iw_page* out)
{
	uint32_t bytes;

	if (page->format == IW_PF_24) bytes = 3;
	else if (page->format == IW_PF_32 || page->format == IW_PF_32_ALPHA) bytes = 4;
	else return false;
	*out = *page;
	out->bits = page->bits + (size_t)x0 * bytes;
	out->bits_len = page->bits_len > (size_t)x0 * bytes ? page->bits_len - (size_t)x0 * bytes : 0;
	out->left = 0;
	out->width = width;
	return true;
}

static void iw_pane_draw_name(const iw_surface* s, iw_wstring path, bool left)
{
	const iw_wstring name = iw_pane_file_name(path);
	RECT rc = pane.rect_split;
	RECT text;
	const RECT frame = pane.rect_split;

	InflateRect(&rc, -6, -6);
	rc.top = rc.bottom - 20;
	rc = iw_style_measure(IW_FONT_STANDARD, IW_TEXT_SINGLE_LINE, name, rc);
	InflateRect(&rc, 4, 2);
	if (left)
	{
		OffsetRect(&rc, frame.left + 6 - rc.left, frame.bottom - 6 - rc.bottom);
	}
	else
	{
		OffsetRect(&rc, frame.right - 6 - rc.right, frame.bottom - 6 - rc.bottom);
	}
	iw_surface_rect(s, rc, RGB(0, 0, 0), RGB(0, 0, 0));
	text = rc;
	InflateRect(&text, -4, -2);
	iw_surface_text(s, name, text, IW_FONT_STANDARD, IW_TEXT_SINGLE_LINE, RGB(255, 255, 255));
}

static void iw_pane_draw_split(const iw_surface* s)
{
	const RECT frame = pane.rect_split;
	const int32_t x = iw_pane_clamp(iw_pane_divider_x(), frame.left, frame.right);
	const int32_t width = frame.right - frame.left;
	iw_page part;

	if (x > frame.left && iw_pane_sub_page(&pane.split_a.pages[0], 0, x - frame.left, &part))
	{
		RECT dest = {frame.left, frame.top, x, frame.bottom};
		iw_surface_page(s, &part, dest);
	}
	if (x < frame.right && iw_pane_sub_page(&pane.split_b.pages[0], x - frame.left, width - (x - frame.left), &part))
	{
		RECT dest = {x, frame.top, frame.right, frame.bottom};
		iw_surface_page(s, &part, dest);
	}
	iw_surface_line(s, x, frame.top, x, frame.bottom, RGB(255, 255, 255), 2);
	iw_pane_draw_name(s, pane.cells[0].path, true);
	iw_pane_draw_name(s, pane.cells[1].path, false);
	iw_pane_draw_grip(s);
}

static void iw_pane_draw_collage(const iw_surface* s)
{
	const RECT caption = iw_pane_caption_rect();
	const COLORREF text = iw_style_colours()->window_text;
	uint32_t i;

	if (!IsRectEmpty(&caption) && pane.caption[0] != L'\0')
	{
		iw_surface_text(s, iw_wstring_cstr(pane.caption), caption, IW_FONT_STANDARD, IW_TEXT_NORMAL_CENTRE, text);
	}
	if (iw_pane_can_split() && pane.split)
	{
		iw_pane_build_split();
		if (pane.split_a.page_count != 0 && pane.split_b.page_count != 0)
		{
			iw_pane_draw_split(s);
			return;
		}
		pane.split = false;
	}
	for (i = 0; i < pane.cell_count; ++i)
	{
		const iw_pane_cell* cell = &pane.cells[i];
		RECT rect = cell->rect;

		const int32_t gap = iw_ui_px(IW_PANE_CELL_GAP / 2);
		InflateRect(&rect, -gap, -gap);
		if (IsRectEmpty(&rect)) continue;
		if (cell->image.page_count == 0)
		{
			iw_surface_text(s, iw_pane_file_name(cell->path), rect, IW_FONT_STANDARD, IW_TEXT_NORMAL_CENTRE, text);
		}
		else
		{
			const RECT fitted = iw_fit_centered(cell->size, rect);

			iw_surface_page(s, &cell->image.pages[0], fitted);
		}
		if (cell->focus) iw_surface_focus(s, rect);
	}
	if (pane.compare) iw_pane_draw_grip(s);
}

static void iw_pane_draw_image(const iw_surface* s)
{
	if (iw_pane_shown())
	{
		const iw_page* page = iw_pane_current_page();
		const RECT bounding = iw_pane_bounding();
		RECT page_rect;

		if (bounding.right <= bounding.left || bounding.bottom <= bounding.top) return;
		if (app.doc.placeholder)
		{
			iw_draw_placeholder(s->dc, page, iw_pane_drawn_rect(bounding, bounding));
			return;
		}
		if (pane.mip.page_count != 0 && pane.mip.pages[0].width >= pane.drawn.cx &&
		    pane.mip.pages[0].height >= pane.drawn.cy)
		{
			iw_surface_page(s, &pane.mip.pages[0], iw_pane_drawn_rect(bounding, bounding));
			return;
		}
		page_rect.left = page->left;
		page_rect.top = page->top;
		page_rect.right = page->left + page->width;
		page_rect.bottom = page->top + page->height;
		iw_surface_page(s, page, iw_pane_drawn_rect(bounding, page_rect));
	}
	else if (iw_pane_has_gutter())
	{
		iw_pane_draw_logo(s);
	}
}

static void iw_pane_paint(HDC dc, RECT clip)
{
	const iw_colours* colours = iw_style_colours();
	iw_surface* s = &pane.surface;
	uint32_t i;

	if (!iw_surface_valid(s) || !EqualRect(&s->clip, &clip))
	{
		iw_surface_free(s);
		if (!iw_surface_create(s, dc, clip)) return;
	}
	iw_surface_fill(s, colours->window, clip);
	if (pane.collage) iw_pane_draw_collage(s);
	else if (!iw_pane_shown() && pane.no_title.len != 0) iw_pane_draw_no_preview(s);
	else if (iw_pane_shown() || IsRectEmpty(&pane.metadata_rect)) iw_pane_draw_image(s);

	if (!IsRectEmpty(&pane.metadata_rect))
	{
		RECT text = pane.metadata_rect;
		OffsetRect(&text, 0, -pane.scroll.y);
		RECT visible;
		if (IntersectRect(&visible, &text, &clip))
			iw_metadata_draw(&pane.metadata, s, text);
	}

	iw_pane_update_nav();
	for (i = 0; i < pane.root_count; ++i)
	{
		if (pane.roots[i]->visible) iw_layer_erase(pane.roots[i], s);
	}
	for (i = 0; i < pane.root_count; ++i)
	{
		if (pane.roots[i]->visible) iw_layer_render(pane.roots[i], s);
	}
	iw_fade_draw(&pane.fade, pane.window, s->dc);
	if (iw_pane_has_gutter())
	{
		RECT gutter = iw_pane_client();
		gutter.top = iw_pane_image_rect().bottom;
		iw_surface_fill(s, GetSysColor(COLOR_BTNFACE), gutter);
	}
	iw_surface_flip(s, dc);
	if (!IsRectEmpty(&pane.selected) && iw_pane_shown())
	{
		const RECT device = iw_pane_device_rect();
		iw_pane_draw_selection_xor(dc, device);
	}
}

/* ---- The tools and the mouse ----------------------------------------------------------------------------------------- */

static iw_pane_tool iw_pane_tool_for_press(POINT point)
{
	RECT device;

	if (iw_pane_on_compare_handle(point)) return IW_PANE_TOOL_COMPARE;
	if (pane.collage || !iw_pane_shown()) return IW_PANE_TOOL_NONE;
	device = iw_pane_device_rect();
	if (PtInRect(&device, point)) return IW_PANE_TOOL_MOVE_SELECTION;
	if (!app.ui.control_down && iw_pane_can_image_scroll()) return IW_PANE_TOOL_MOVE_IMAGE;
	return IW_PANE_TOOL_SELECT;
}

static void iw_pane_set_tool_cursor(iw_pane_tool tool)
{
	switch (tool)
	{
	case IW_PANE_TOOL_SELECT: SetCursor(iw_style_cursor(IW_CURSOR_SELECT)); break;
	case IW_PANE_TOOL_MOVE_SELECTION: SetCursor(iw_style_cursor(IW_CURSOR_MOVE)); break;
	case IW_PANE_TOOL_MOVE_IMAGE: SetCursor(iw_style_cursor(IW_CURSOR_HAND_DOWN)); break;
	case IW_PANE_TOOL_COMPARE: SetCursor(iw_style_cursor(IW_CURSOR_LEFT_RIGHT)); break;
	default: break;
	}
}

static void iw_pane_tool_press(iw_pane_tool tool, POINT point)
{
	pane.tool = tool;
	pane.tool_start = point;
	pane.tool_last = point;
	pane.tool_scroll = pane.scroll;
	if (tool == IW_PANE_TOOL_SELECT)
	{
		HDC dc = GetDC(pane.window);

		pane.tool_last.x = point.x + 1;
		pane.tool_last.y = point.y + 1;
		iw_pane_draw_selection_xor(dc, iw_pane_device_rect());
		pane.tool_rect.left = point.x;
		pane.tool_rect.top = point.y;
		pane.tool_rect.right = point.x;
		pane.tool_rect.bottom = point.y;
		iw_pane_draw_selection_xor(dc, pane.tool_rect);
		ReleaseDC(pane.window, dc);
	}
	else if (tool == IW_PANE_TOOL_MOVE_SELECTION)
	{
		pane.tool_rect = iw_pane_device_rect();
	}
	else if (tool == IW_PANE_TOOL_COMPARE)
	{
		iw_pane_begin_compare_split();
		iw_pane_set_divider(point.x);
	}
	SetCapture(pane.window);
	iw_pane_set_tool_cursor(tool);
}

static void iw_pane_tool_move(POINT point)
{
	HDC dc;

	switch (pane.tool)
	{
	case IW_PANE_TOOL_SELECT:
	{
		RECT old = {pane.tool_start.x, pane.tool_start.y, pane.tool_last.x, pane.tool_last.y};
		RECT now = {pane.tool_start.x, pane.tool_start.y, point.x, point.y};

		dc = GetDC(pane.window);
		iw_pane_draw_selection_xor(dc, old);
		iw_pane_draw_selection_xor(dc, now);
		ReleaseDC(pane.window, dc);
		pane.tool_last = point;
		break;
	}
	case IW_PANE_TOOL_MOVE_SELECTION:
	{
		RECT device = iw_pane_device_rect();
		RECT moved = device;

		OffsetRect(&moved, point.x - pane.tool_start.x, point.y - pane.tool_start.y);
		dc = GetDC(pane.window);
		iw_pane_draw_selection_xor(dc, pane.tool_rect);
		iw_pane_draw_selection_xor(dc, moved);
		ReleaseDC(pane.window, dc);
		pane.tool_rect = moved;
		pane.tool_last = point;
		break;
	}
	case IW_PANE_TOOL_MOVE_IMAGE:
	{
		POINT to;

		pane.tool_last = point;
		to.x = pane.tool_scroll.x + pane.tool_start.x - point.x;
		to.y = pane.tool_scroll.y + pane.tool_start.y - point.y;
		iw_pane_scroll_to(to);
		break;
	}
	case IW_PANE_TOOL_COMPARE:
		pane.tool_last = point;
		iw_pane_set_divider(point.x);
		break;
	default:
		break;
	}
}

static void iw_pane_tool_release(POINT point)
{
	HDC dc;

	switch (pane.tool)
	{
	case IW_PANE_TOOL_SELECT:
	{
		RECT old = {pane.tool_start.x, pane.tool_start.y, pane.tool_last.x, pane.tool_last.y};
		RECT now = {pane.tool_start.x, pane.tool_start.y, point.x, point.y};

		iw_pane_set_device_rect(now);
		dc = GetDC(pane.window);
		iw_pane_draw_selection_xor(dc, old);
		ReleaseDC(pane.window, dc);
		break;
	}
	case IW_PANE_TOOL_MOVE_SELECTION:
	{
		RECT moved = iw_pane_device_rect();

		OffsetRect(&moved, point.x - pane.tool_start.x, point.y - pane.tool_start.y);
		iw_pane_set_device_rect(moved);
		dc = GetDC(pane.window);
		iw_pane_draw_selection_xor(dc, pane.tool_rect);
		ReleaseDC(pane.window, dc);
		break;
	}
	case IW_PANE_TOOL_MOVE_IMAGE:
		iw_pane_tool_move(point);
		break;
	case IW_PANE_TOOL_COMPARE:
		iw_pane_tool_move(point);
		break;
	default:
		break;
	}
}

/* The cursor over the picture: the compare handle, the selection, the hand when the picture can be dragged, or the arrow. */
static void iw_pane_show_feedback(POINT point)
{
	uint32_t i;
	RECT device;

	if (iw_pane_on_compare_handle(point))
	{
		SetCursor(iw_style_cursor(IW_CURSOR_LEFT_RIGHT));
		return;
	}
	for (i = 0; i < pane.root_count; ++i)
	{
		if (iw_layer_contains(pane.roots[i], point)) return;
	}
	device = iw_pane_device_rect();
	if (PtInRect(&device, point)) SetCursor(iw_style_cursor(IW_CURSOR_MOVE));
	else if (!app.ui.control_down && iw_pane_can_image_scroll()) SetCursor(iw_style_cursor(IW_CURSOR_HAND_UP));
	else SetCursor(iw_style_cursor(IW_CURSOR_NORMAL));
}

/* The mouse wheel: Ctrl steps the zoom by 6 percent a notch, otherwise the scroll runs along the longer axis of the picture. */
static void iw_pane_wheel(WPARAM wparam)
{
	const int32_t delta = GET_WHEEL_DELTA_WPARAM(wparam) / 2;

	if (app.ui.control_down && !iw_pane_metadata_mode())
	{
		iw_pane_set_percent_value(iw_pane_percent() + delta / 10);
	}
	else if (!IsRectEmpty(&pane.metadata_rect))
	{
		iw_pane_scroll_to((POINT){pane.scroll.x, pane.scroll.y - delta});
	}
	else if (pane.drawn.cy > pane.drawn.cx)
	{
		iw_pane_scroll_to((POINT){pane.scroll.x, pane.scroll.y + delta});
	}
	else
	{
		iw_pane_scroll_to((POINT){pane.scroll.x + delta, pane.scroll.y});
	}
}

static void iw_pane_mode_menu(void)
{
	HMENU menu = LoadMenuW(app.ui.instance, MAKEINTRESOURCEW(IDR_MODE));
	HMENU popup;
	RECT rect;

	if (menu == NULL) return;
	popup = GetSubMenu(menu, 0);
	if (popup != NULL)
	{
		CheckMenuItem(popup, ID_SCALE_FIT, MF_BYCOMMAND | (pane.zoom.mode == IW_ZOOM_FIT ? MF_CHECKED : MF_UNCHECKED));
		CheckMenuItem(popup, ID_SCALE_FILL,
		              MF_BYCOMMAND | (pane.zoom.mode == IW_ZOOM_FILL ? MF_CHECKED : MF_UNCHECKED));
		GetWindowRect(iw_image_gutter_mode_button(), &rect);
		iw_frame_track_popup(popup, TPM_LEFTALIGN | TPM_TOPALIGN, rect.left, rect.bottom);
	}
	DestroyMenu(menu);
}

static void iw_pane_draw_mode_button(DRAWITEMSTRUCT* item)
{
	HIMAGELIST images = iw_image_gutter_mode_images();
	const bool disabled = (item->itemState & ODS_DISABLED) != 0;
	const bool pressed = (item->itemState & ODS_SELECTED) != 0;
	const int32_t index = disabled ? 2 : pressed ? 1 : 0;
	const int32_t x = item->rcItem.left + (item->rcItem.right - item->rcItem.left - 16) / 2;
	const int32_t y = item->rcItem.top + (item->rcItem.bottom - item->rcItem.top - 16) / 2;

	FillRect(item->hDC, &item->rcItem, GetSysColorBrush(COLOR_BTNFACE));
	if (images != NULL) ImageList_Draw(images, index, item->hDC, x, y, ILD_NORMAL);
}

static bool iw_pane_prepare_navigator(void)
{
	if (!iw_pane_can_show_controls() || iw_pane_metadata_mode()) return false;
	if (pane.zoom.mode != IW_ZOOM_NORMAL || pane.zoom.percent != 100) iw_pane_set_percent_value(100);
	iw_pane_update_nav();
	if (pane.scroll.y != pane.nav.scroll.y) iw_pane_scroll_to_point(pane.scroll);
	if (pane.thumb.page_count == 0)
	{
		iw_image_init(&pane.thumb);
		const int32_t box = iw_ui_px(IW_PANE_THUMB_BOX);
		const iw_page* source = pane.mip.page_count != 0 ? &pane.mip.pages[0] : &app.doc.image.pages[0];
		const RECT fit = iw_fit_centered((iw_size){source->width, source->height}, (RECT){0, 0, box, box});
		iw_page page;
		iw_error error = {0};
		const int32_t width = fit.right > fit.left ? fit.right - fit.left : 1;
		const int32_t height = fit.bottom > fit.top ? fit.bottom - fit.top : 1;
		if (iw_scale_page(source, width, height, 0, &pane.thumb.arena, &page, iw_pane_no_progress, &error) != IW_OK ||
		    iw_image_append_page(&pane.thumb, &page) != IW_OK)
		{
			iw_image_free(&pane.thumb);
			iw_log_warn(&app.log, IW_WSTR("Could not build the navigator preview."));
			return false;
		}
		pane.thumb.width = page.width;
		pane.thumb.height = page.height;
	}
	iw_pane_update_nav();
	return true;
}

static void iw_pane_navigate_popup(RECT button)
{
	if (!iw_pane_prepare_navigator()) return;
	MapWindowPoints(iw_image_gutter_bar(), HWND_DESKTOP, (POINT*)&button, 2);
	iw_navigator_track(&pane.nav, button);
}

static void iw_pane_scroll_bar(WPARAM wparam, LPARAM lparam, bool vertical)
{
	HWND bar = (HWND)lparam;
	SCROLLINFO info;
	POINT point;
	int32_t position;
	int32_t line;

	if (bar == NULL || bar != iw_image_gutter_scroll(vertical)) return;
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.fMask = SIF_ALL;
	GetScrollInfo(bar, SB_CTL, &info);
	line = info.nPage / 10 > 1 ? (int32_t)(info.nPage / 10) : 1;
	position = info.nPos;
	switch (LOWORD(wparam))
	{
	case SB_LINEUP: position -= line; break;
	case SB_LINEDOWN: position += line; break;
	case SB_PAGEUP: position -= (int32_t)info.nPage; break;
	case SB_PAGEDOWN: position += (int32_t)info.nPage; break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION: position = info.nTrackPos; break;
	case SB_TOP: position = info.nMin; break;
	case SB_BOTTOM: position = info.nMax; break;
	default: return;
	}
	point = pane.scroll;
	if (vertical) point.y = position;
	else point.x = position;
	iw_pane_scroll_to(point);
}

/* ---- The keys and the commands -------------------------------------------------------------------------------------- */

static void iw_pane_frame_step(int32_t step)
{
	if (!iw_pane_can_animate()) return;
	pane.paused = true;
	pane.frame = (pane.frame + step) % (int32_t)app.doc.image.page_count;
	if (pane.frame < 0) pane.frame += (int32_t)app.doc.image.page_count;
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

static bool iw_pane_key(WPARAM key)
{
	if (!IsRectEmpty(&pane.metadata_rect))
	{
		POINT to = pane.scroll;
		switch (key)
		{
		case VK_UP: to.y -= app.text_extent; break;
		case VK_DOWN: to.y += app.text_extent; break;
		case VK_PRIOR: to.y -= pane.client.cy; break;
		case VK_NEXT: to.y += pane.client.cy; break;
		case VK_HOME: to.y = 0; break;
		case VK_END: to.y = pane.canvas.cy; break;
		default: goto image_key;
		}
		iw_pane_scroll_to(to);
		return true;
	}
image_key:
	switch (key)
	{
	case VK_RETURN: iw_frame_command(ID_VIEW_IMAGEFULLSCREEN); break;
	case VK_END:
		if (iw_frame_has_images()) iw_loader_load_item((int32_t)iw_folder_count(&app.folder) - 1, true);
		break;
	case VK_HOME:
		if (iw_frame_has_images()) iw_loader_load_item(0, true);
		break;
	case VK_LEFT:
	case VK_UP:
	case VK_PRIOR: iw_frame_command(ID_IMAGE_PREVIOUS); break;
	case VK_RIGHT:
	case VK_DOWN:
	case VK_NEXT: iw_frame_command(ID_IMAGE_NEXT); break;
	case VK_PAUSE:
		pane.paused = !pane.paused;
		break;
	case VK_SUBTRACT:
	case '-':
	case '_': iw_pane_frame_step(-1); break;
	case VK_ADD:
	case '=':
	case '+': iw_pane_frame_step(1); break;
	default: return false;
	}
	return true;
}

/* Shows an error's text in a message box: the error keeps its text in UTF-8, and the message box takes UTF-16. */
static void iw_pane_show_error(const iw_error* error)
{
	iw_arena scratch;
	iw_wstring text;

	if (error->text[0] == '\0') return;
	iw_arena_init_growable(&scratch, 0);
	text = iw_utf8_to_wide(&scratch, iw_string_cstr(error->text));
	if (text.len != 0) iw_ui_message(pane.window, text, iw_wstring_make(NULL, 0), MB_OK | MB_ICONWARNING);
	iw_arena_free(&scratch);
}

static bool iw_pane_promote(iw_image* image, const iw_file_stamp* stamp, iw_error* error)
{
	if (image->page_count != 1 || !iw_file_stamp_equal(&app.doc.loaded_stamp, stamp) || image->width != app.doc.image.width ||
	    image->height != app.doc.image.height)
	{
		iw_error_set(error, IW_CHANGED, "The file changed while it was open. Select it again to reload it.");
		return false;
	}
	iw_image_free(&pane.mip);
	pane.jpeg_mip_tier = iw_pane_jpeg_tier(iw_pane_picture_size(), &app.doc.image.pages[0]);
	pane.mip = app.doc.image;
	app.doc.image = *image;
	iw_image_init(image);
	app.doc.loaded_stamp = *stamp;
	app.doc.placeholder = false;
	pane.upgrade_pending = false;
	pane.failed_tier = 0;
	iw_pane_on_reset_frames();
	return true;
}

bool iw_image_pane_require_full(void)
{
	if (!app.doc.placeholder) return true;
	iw_error error = {0};
	if (pane.preview_generation != iw_loader_generation())
	{
		iw_error_set(&error, IW_CHANGED, "Wait for the current picture to finish loading.");
		iw_pane_show_error(&error);
		return false;
	}
	if (pane.upgrade_pending)
	{
		iw_loader_stop();
		pane.preview_generation = iw_loader_generation();
		pane.upgrade_pending = false;
	}
	iw_image image;
	iw_file_stamp stamp = {0};
	iw_image_init(&image);
	bool ready = iw_load_file(app.doc.path, NULL, iw_pane_no_progress, &image, &error) == IW_OK;
	if (ready)
	{
		(void)iw_file_stamp_take(&stamp, app.doc.path, true);
		ready = iw_pane_promote(&image, &stamp, &error);
	}
	iw_image_free(&image);
	if (!ready) iw_pane_show_error(&error);
	return ready;
}

/* Saves the shown picture, over its own file when it has one, and returns true when it was written. */
static bool iw_pane_save(void)
{
	iw_error error;
	iw_status status;

	if (!app.doc.dirty) return false;
	status = iw_doc_save(&app.doc, &app.settings.codec, iw_pane_no_progress, &error);
	if (status != IW_OK)
	{
		iw_pane_show_error(&error);
		return false;
	}
	iw_pane_on_reset_frames();
	return true;
}

static void iw_pane_save_as(void)
{
	iw_arena scratch;
	iw_wstring path = iw_wstring_make(NULL, 0);
	const iw_loader* loader = NULL;
	iw_error error;
	iw_status status;

	if (!iw_pane_shown() || !iw_image_pane_require_full()) return;
	iw_arena_init_growable(&scratch, 0);
	if (iw_dlg_save_file(pane.window, app.doc.path, app.doc.saved_key, &scratch, &path, &loader))
	{
		status = iw_doc_save_as(&app.doc, path, loader, &app.settings.codec, iw_pane_no_progress, &error);
		if (status != IW_OK)
		{
			iw_pane_show_error(&error);
		}
		else
		{
			iw_pane_on_reset_frames();
		}
	}
	iw_arena_free(&scratch);
}

static void iw_pane_undo(void)
{
	iw_error error;

	if (iw_doc_undo(&app.doc, &error) == IW_OK)
	{
		iw_image_pane_on_new_image(false);
	}
}

/* The paths of the image commands are the legacy's InvokeImageCommand; the file commands are the folder's (WP8). */
static bool iw_pane_invoke_command(uint32_t id)
{
	switch (id)
	{
	case ID_SCALE_100: iw_pane_set_scale_text(IW_WSTR("100%")); return true;
	case ID_SCALE_200: iw_pane_set_scale_text(IW_WSTR("200%")); return true;
	case ID_SCALE_50: iw_pane_set_scale_text(IW_WSTR("50%")); return true;
	case ID_SCALE_DOWN: iw_pane_set_scale_text(IW_WSTR("Down")); return true;
	case ID_SCALE_FIT: iw_pane_set_scale_text(IW_WSTR("Fit")); return true;
	case ID_SCALE_FILL: iw_pane_set_scale_text(IW_WSTR("Fill")); return true;
	case ID_SCALE_UP: iw_pane_set_scale_text(IW_WSTR("Up")); return true;
	case ID_SCALE_TOGGLE: iw_pane_toggle_scale(false); return true;
	case ID_NAVIGATE:
		if (pane.navigator != NULL)
		{
			pane.navigator_open = iw_pane_prepare_navigator();
			iw_pane_on_scale_change();
			InvalidateRect(pane.window, NULL, FALSE);
		}
		else
		{
			RECT button;
			if (SendMessageW(iw_image_gutter_bar(), TB_GETRECT, ID_NAVIGATE, (LPARAM)&button))
				iw_pane_navigate_popup(button);
		}
		return true;
	case ID_IMAGE_COPY:
		if (iw_pane_shown() && iw_image_pane_require_full()) iw_clipboard_set_dib(pane.window, &app.doc.image);
		return true;
	case ID_EDIT_UNDO_IMAGE: iw_pane_undo(); return true;
	case ID_EDIT_SAVE: iw_pane_save(); return true;
	case ID_EDIT_SAVE_MOVENEXT:
		if (iw_pane_save()) iw_frame_command(ID_IMAGE_NEXT);
		return true;
	case ID_EDIT_SAVEAS: iw_pane_save_as(); return true;
	case IW_COMMAND_IMAGE_INFO:
		if (!app.rel->info_panel) return false;
		app.settings.defaults.show_description = !app.settings.defaults.show_description;
		iw_pane_on_reset_frames();
		return true;
	case ID_VIEW_ADVANCEDIMAGE:
		if (pane.has_info && !app.settings.defaults.show_description) app.settings.defaults.show_description = true;
		else if (app.settings.defaults.image_detail_level < IW_PANE_DETAIL_MAX) ++app.settings.defaults.image_detail_level;
		iw_pane_on_reset_frames();
		return true;
	case ID_VIEW_LESSIMAGE:
		if (app.settings.defaults.image_detail_level > 0) --app.settings.defaults.image_detail_level;
		iw_pane_on_reset_frames();
		return true;
	default:
		return false;
	}
}

/* The readout's words for a checked scale command: the zoom's text equals the command's, ignoring case. */
static bool iw_pane_scale_is(iw_wstring text)
{
	wchar_t buffer[IW_PANE_SCALE_CHARS];

	return iw_wstring_eq_ci(iw_pane_scale_text_for(&pane.zoom, buffer, IW_PANE_SCALE_CHARS), text);
}

static bool iw_pane_command_state(uint32_t id, bool* enabled, bool* checked)
{
	const bool shown = iw_pane_shown();
	const bool ready = shown && !app.doc.placeholder;
	const bool zoom = shown && !iw_pane_metadata_mode();

	switch (id)
	{
	case ID_SCALE_100:
		*checked = zoom && iw_pane_scale_is(IW_WSTR("100%"));
		*enabled = zoom;
		return true;
	case ID_SCALE_200:
		*checked = zoom && iw_pane_scale_is(IW_WSTR("200%"));
		*enabled = zoom;
		return true;
	case ID_SCALE_50:
		*checked = zoom && iw_pane_scale_is(IW_WSTR("50%"));
		*enabled = zoom;
		return true;
	case ID_SCALE_DOWN:
		*checked = zoom && pane.zoom.mode == IW_ZOOM_DOWN;
		*enabled = zoom;
		return true;
	case ID_SCALE_FIT:
		*checked = iw_pane_metadata_mode() || pane.zoom.mode == IW_ZOOM_FIT;
		*enabled = zoom;
		return true;
	case ID_SCALE_FILL:
		*checked = zoom && pane.zoom.mode == IW_ZOOM_FILL;
		*enabled = zoom;
		return true;
	case ID_SCALE_UP:
		*checked = zoom && pane.zoom.mode == IW_ZOOM_UP;
		*enabled = zoom;
		return true;
	case ID_SCALE_TOGGLE: *enabled = zoom; return true;
	case ID_IMAGE_COPY:
	case ID_EDIT_SAVEAS: *enabled = shown; return true;
	case ID_EDIT_SAVE:
	case ID_EDIT_SAVE_MOVENEXT: *enabled = ready && app.doc.dirty; return true;
	case ID_EDIT_UNDO_IMAGE: *enabled = iw_doc_can_undo(&app.doc); return true;
	default: return false;
	}
}

/* ---- The timer, the fade and the cursor ------------------------------------------------------------------------------- */

static void iw_pane_on_timer_tick(void)
{
	uint32_t i;

	if (!pane.paused && pane.window != NULL && iw_pane_can_animate())
	{
		pane.timer -= 100;
		if (pane.timer <= 0)
		{
			const uint32_t count = app.doc.image.page_count;
			const int32_t next = (int32_t)(((uint32_t)pane.frame + 1) % count);
			const iw_page* page = &app.doc.image.pages[next];

			pane.timer = (int32_t)page->time_delay_ms;
			pane.frame = next;
			InvalidateRect(pane.window, NULL, FALSE);
		}
	}
	(void)iw_cursor_update(&pane.hide, pane.window, iw_frame_full_screen(), IW_PANE_CURSOR_DELAY);
	for (i = 0; i < pane.root_count; ++i) iw_layer_timer(pane.roots[i]);
	if (pane.settle > 0 && --pane.settle == 0) iw_pane_load_compare();
	if (iw_fade_animate(&pane.fade) && pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

/* ---- The window ---------------------------------------------------------------------------------------------------------- */

static LRESULT CALLBACK iw_pane_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

static bool iw_pane_register_class(void)
{
	WNDCLASSEXW wc;

	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
	wc.lpfnWndProc = iw_pane_proc;
	wc.hInstance = app.ui.instance;
	wc.lpszClassName = IW_CLASS_IMAGE_PANE;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
	return true;
}

/* ---- The overlays, the window and the entries of iw_image_pane.h ----------------------------------------------------- */

/* The release's overlays are made once, when the window is created, from the release's flags. The roots are laid out, painted
   and timed in the order they are added here. */
static void iw_pane_build_overlays(void)
{
	uint32_t n = 0;

	if (pane.has_info)
	{
		iw_info_panel_init(&pane.info);
		iw_chip_init(&pane.chip);
		pane.info_layer = iw_info_panel_layer(&pane.info);
		pane.chip_layer = &pane.chip.base;
		pane.roots[n++] = pane.info_layer;
		pane.roots[n++] = pane.chip_layer;
	}
	if (pane.has_strip)
	{
		iw_controls_init();
		iw_nav_frame_init(&pane.nav_frame, &pane.nav);
		pane.strip = iw_controls_layer();
		pane.navigator = &pane.nav_frame.base;
		pane.roots[n++] = pane.strip;
		pane.roots[n++] = pane.navigator;
	}
	if (pane.has_walker)
	{
		iw_walker_init();
		pane.walker = iw_walker_layer();
		pane.roots[n++] = pane.walker;
	}
	pane.root_count = n;
}

static bool iw_pane_on_create(HWND window)
{
	pane.window = window;
	iw_layers_bind(window);
	iw_zoom_init(&pane.zoom);
	iw_image_init(&pane.split_a);
	iw_image_init(&pane.split_b);
	iw_arena_init_growable(&pane.text, 0);
	iw_arena_init_growable(&pane.cell_text, 0);
	iw_arena_init_growable(&pane.metadata_text, 0);
	pane.divider = 50;
	pane.nav.scroll_to = iw_pane_scroll_to_point;
	pane.has_info = app.rel->info_panel;
	pane.has_walker = app.rel->mood_controls;
	pane.has_strip = app.rel->image_controls == IW_IMAGE_CONTROLS_STRIP;
	iw_pane_build_overlays();
	pane.created = true;
	return true;
}

static void iw_pane_on_destroy(void)
{
	iw_layers_bind(NULL);
	iw_pane_clear_cells();
	iw_pane_drop_split();
	iw_image_free(&pane.thumb);
	iw_image_free(&pane.mip);
	if (pane.has_info) iw_info_panel_free(&pane.info);
	if (pane.has_strip)
	{
		iw_nav_frame_free(&pane.nav_frame);
		iw_controls_free();
	}
	if (pane.has_walker) iw_walker_free();
	iw_fade_clear(&pane.fade);
	iw_surface_free(&pane.surface);
	iw_image_gutter_free();
	iw_arena_free(&pane.text);
	iw_arena_free(&pane.cell_text);
	iw_arena_free(&pane.metadata_text);
	memset(&pane, 0, sizeof pane);
}

/* The window's size changed: the viewport, the scroll and the gutter follow, and a collage is laid out again. */
static void iw_pane_on_resize(void)
{
	const bool reading = !IsRectEmpty(&pane.metadata_rect) && pane.scroll.y > pane.drawn.cy - pane.client.cy &&
	                     pane.scroll.y > 0;
	iw_pane_set_scroll_sizes(iw_pane_is_resizing() && !reading);
	iw_pane_on_scale_change();
	if (pane.collage) iw_pane_arrange_collage();
	if (pane.window != NULL) InvalidateRect(pane.window, NULL, FALSE);
}

static void iw_pane_on_mouse_move(HWND window, LPARAM lparam)
{
	const POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
	uint32_t i;

	if (!pane.tracking_mouse)
	{
		TRACKMOUSEEVENT track;

		memset(&track, 0, sizeof track);
		track.cbSize = sizeof track;
		track.dwFlags = TME_LEAVE;
		track.hwndTrack = window;
		pane.tracking_mouse = TrackMouseEvent(&track) != 0;
	}
	for (i = 0; i < pane.root_count; ++i) iw_layer_mouse_move(pane.roots[i], point);
	if (pane.tool != IW_PANE_TOOL_NONE) iw_pane_tool_move(point);
	else iw_pane_show_feedback(point);
}

static void iw_pane_on_mouse_leave(void)
{
	uint32_t i;

	pane.tracking_mouse = false;
	for (i = 0; i < pane.root_count; ++i) iw_layer_mouse_leave(pane.roots[i]);
}

/* A press goes to the overlays first; one they take ends it, and otherwise the pane's tool for the point starts. */
static void iw_pane_on_button_down(HWND window, LPARAM lparam)
{
	const POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
	iw_pane_tool tool;
	uint32_t i;

	SetFocus(window);
	for (i = 0; i < pane.root_count; ++i)
	{
		if (iw_layer_button_down(pane.roots[i], point)) return;
	}
	tool = iw_pane_tool_for_press(point);
	if (tool != IW_PANE_TOOL_NONE) iw_pane_tool_press(tool, point);
}

static void iw_pane_on_button_up(HWND window, LPARAM lparam)
{
	const POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
	uint32_t i;

	for (i = 0; i < pane.root_count; ++i) iw_layer_button_up(pane.roots[i], point);
	if (pane.tool != IW_PANE_TOOL_NONE)
	{
		iw_pane_tool_release(point);
		pane.tool = IW_PANE_TOOL_NONE;
	}
	if (GetCapture() == window) ReleaseCapture();
}

/* The mouse was taken away: the tool ends, and any overlay that was tracking lets go. */
static void iw_pane_on_capture_lost(void)
{
	uint32_t i;

	pane.tool = IW_PANE_TOOL_NONE;
	for (i = 0; i < pane.root_count; ++i)
	{
		if (pane.roots[i]->tracking) iw_layer_set_tracking(pane.roots[i], false);
	}
}

/* The gutter's controls: the scale readout's text when its focus leaves, the mode button's menu, and the toolbar's commands,
   which the frame runs. */
static LRESULT iw_pane_on_command(WPARAM wparam, LPARAM lparam)
{
	const UINT id = LOWORD(wparam);
	const UINT code = HIWORD(wparam);

	if (id == IW_PANE_EDIT_ID)
	{
		if (code == EN_KILLFOCUS)
		{
			wchar_t text[IW_PANE_SCALE_CHARS];

			if (iw_image_gutter_typed_text(text, IW_PANE_SCALE_CHARS))
			{
				iw_pane_set_scale_text(iw_wstring_make(text, wcslen(text)));
				iw_pane_update_readout();
			}
		}
		return 0;
	}
	if (id == IDR_MODE)
	{
		if (code == BN_CLICKED) iw_pane_mode_menu();
		return 0;
	}
	if (lparam != 0 && code == 0) iw_frame_command(id);
	return 0;
}

static LRESULT iw_pane_on_notify(LPARAM lparam)
{
	const NMHDR* header = (const NMHDR*)lparam;

	if (header->idFrom == (UINT_PTR)IW_PANE_GUTTER_ID && header->code == TBN_DROPDOWN)
	{
		const NMTOOLBARW* toolbar = (const NMTOOLBARW*)lparam;

		if (toolbar->iItem == ID_NAVIGATE)
		{
			iw_pane_navigate_popup(toolbar->rcButton);
			return TBDDRET_DEFAULT;
		}
	}
	return 0;
}

static iw_wstring iw_pane_context_path(HWND window, POINT screen)
{
	if (!pane.collage) return app.doc.path;
	if (screen.x != -1 || screen.y != -1)
	{
		ScreenToClient(window, &screen);
		for (uint32_t i = 0; i < pane.cell_count; ++i)
			if (PtInRect(&pane.cells[i].rect, screen)) return pane.cells[i].path;
		return (iw_wstring){0};
	}
	for (uint32_t i = 0; i < pane.cell_count; ++i)
		if (pane.cells[i].focus) return pane.cells[i].path;
	return (iw_wstring){0};
}

static void iw_pane_context_menu(HWND window, POINT screen)
{
	const iw_wstring target = iw_pane_context_path(window, screen);
	if (target.len == 0) return;
	iw_arena text;
	iw_arena_init_growable(&text, 0);
	const iw_wstring path = iw_arena_wstring(&text, target);
	const iw_wstring folder = iw_arena_wstring(&text, app.folder.path);
	const HMENU menu = CreatePopupMenu();
	if (menu != NULL && !text.failed)
	{
		const uint32_t ids[] = {ID_FILE_EXPLORE, ID_EDIT_COPY_PATHS};
		bool ready = true;
		for (size_t i = 0; i < sizeof ids / sizeof ids[0]; ++i)
		{
			wchar_t label[IW_PANE_TEXT_CHARS];
			if (iw_pane_load_string(ids[i], label, IW_PANE_TEXT_CHARS) == 0)
			{
				ready = false;
				break;
			}
			const wchar_t* title = wcsrchr(label, L'\n');
			if (!AppendMenuW(menu, MF_STRING, ids[i], title != NULL ? title + 1 : label)) ready = false;
		}
		if (screen.x == -1 && screen.y == -1)
		{
			screen = (POINT){iw_ui_px(8), iw_ui_px(8)};
			ClientToScreen(window, &screen);
		}
		if (ready)
		{
			const BOOL command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, screen.x,
			                                    screen.y, 0, window, NULL);
			if (command == ID_FILE_EXPLORE && iw_shell_show_in_folder(window, &text, path, folder) != IW_OK)
				iw_log_warn(&app.log, IW_WSTR("Could not open the picture in Windows Explorer."));
			if (command == ID_EDIT_COPY_PATHS && iw_clipboard_set_text(window, path) != IW_OK)
				iw_log_warn(&app.log, IW_WSTR("Could not copy the picture path."));
		}
		else iw_log_warn(&app.log, IW_WSTR("Could not build the picture context menu."));
	}
	else iw_log_warn(&app.log, IW_WSTR("Could not create the picture context menu."));
	if (menu != NULL) DestroyMenu(menu);
	iw_arena_free(&text);
}

static LRESULT CALLBACK iw_pane_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE: return iw_pane_on_create(window) ? 0 : -1;
	case WM_DESTROY:
		iw_pane_on_destroy();
		return 0;
	case WM_SIZE:
		iw_pane_on_resize();
		return 0;
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT:
	{
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(window, &ps);

		iw_pane_paint(dc, ps.rcPaint);
		EndPaint(window, &ps);
		return 0;
	}
	case WM_PRINTCLIENT:
	{
		RECT rect;

		GetClientRect(window, &rect);
		iw_pane_paint((HDC)wparam, rect);
		return 0;
	}
	case WM_MOUSEMOVE:
		iw_pane_on_mouse_move(window, lparam);
		return 0;
	case WM_MOUSELEAVE:
		iw_pane_on_mouse_leave();
		return 0;
	case WM_LBUTTONDOWN:
		iw_pane_on_button_down(window, lparam);
		return 0;
	case WM_LBUTTONDBLCLK:
		iw_pane_invoke_command(ID_SCALE_TOGGLE);
		return 0;
	case WM_LBUTTONUP:
		iw_pane_on_button_up(window, lparam);
		return 0;
	case WM_CONTEXTMENU:
		if ((HWND)wparam == window)
			iw_pane_context_menu(window, (POINT){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
		return 0;
	case WM_XBUTTONUP:
		if (GET_XBUTTON_WPARAM(wparam) == XBUTTON1) iw_frame_command(ID_IMAGE_PREVIOUS);
		else if (GET_XBUTTON_WPARAM(wparam) == XBUTTON2) iw_frame_command(ID_IMAGE_NEXT);
		return TRUE;
	case WM_MOUSEWHEEL:
		iw_pane_wheel(wparam);
		return 0;
	case WM_CAPTURECHANGED:
		iw_pane_on_capture_lost();
		return 0;
	case WM_SETCURSOR:
		if (LOWORD(lparam) == HTCLIENT)
		{
			POINT point;

			if (iw_cursor_on_set_cursor(&pane.hide, window, wparam, lparam)) return TRUE;
			GetCursorPos(&point);
			ScreenToClient(window, &point);
			iw_pane_show_feedback(point);
			return TRUE;
		}
		break;
	case WM_HSCROLL:
		iw_pane_scroll_bar(wparam, lparam, false);
		return 0;
	case WM_VSCROLL:
		iw_pane_scroll_bar(wparam, lparam, true);
		return 0;
	case WM_COMMAND:
		return iw_pane_on_command(wparam, lparam);
	case WM_NOTIFY:
		return iw_pane_on_notify(lparam);
	case WM_DRAWITEM:
		if (wparam == IDR_MODE)
		{
			iw_pane_draw_mode_button((DRAWITEMSTRUCT*)lparam);
			return TRUE;
		}
		break;
	default:
		break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

HWND iw_image_pane_create(HWND parent)
{
	if (pane.window != NULL) return pane.window;
	if (!iw_pane_register_class()) return NULL;
	return CreateWindowExW(0, IW_CLASS_IMAGE_PANE, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0,
	                       parent, NULL, app.ui.instance, NULL);
}

HWND iw_image_pane_window(void)
{
	return pane.window;
}

void iw_image_pane_on_new_image(bool scroll_to_centre)
{
	if (pane.window == NULL) return;
	iw_image_free(&pane.thumb);
	pane.navigator_open = false;
	iw_image_free(&pane.mip);
	pane.jpeg_mip_tier = 0;
	pane.frame = 0;
	pane.paused = false;
	pane.timer = iw_pane_shown() ? (int32_t)app.doc.image.pages[0].time_delay_ms : 0;
	iw_pane_set_scroll_sizes(scroll_to_centre);
	iw_pane_on_reset_frames();
	iw_image_pane_refresh_metadata();
}

void iw_image_pane_live_resize(bool active)
{
	if (pane.window == NULL || pane.live_resize == active) return;
	pane.live_resize = active;
	if (!active) iw_pane_refine_jpeg();
}

void iw_image_pane_on_activate(void)
{
	if (pane.window == NULL) return;
	iw_pane_set_scroll_sizes(iw_pane_is_resizing());
	iw_pane_on_reset_frames();
}

void iw_image_pane_on_deactivate(void)
{
	if (pane.window == NULL) return;
	(void)iw_cursor_show(&pane.hide, pane.window);
	iw_fade_clear(&pane.fade);
}

void iw_image_pane_on_timer(void)
{
	if (pane.window != NULL) iw_pane_on_timer_tick();
}

void iw_image_pane_on_options_changed(void)
{
	if (pane.window != NULL) iw_pane_on_reset_frames();
}

void iw_image_pane_on_selection_changed(void)
{
	if (pane.window != NULL) iw_pane_update_selection();
}

void iw_image_pane_on_thumbnails_changed(void)
{
	if (pane.window != NULL) iw_pane_thumbnails_changed();
}

/* The viewer's completion: the request's picture moves into the document when it decoded. A failed decode, or a document that
   cannot take the picture, closes the document and shows the file's name and the reason instead. */
void iw_image_pane_on_image_loaded(iw_load_request* request)
{
	iw_error error;
	iw_arena scratch;
	const iw_error* reason = &request->error;
	iw_status status = IW_FAILED;

	if (request->stopped)
	{
		if (request->upgrade) pane.upgrade_pending = false;
		return;
	}
	if (request->upgrade)
	{
		pane.upgrade_pending = false;
		if (app.doc.dirty || !iw_wstring_eq_ci(app.doc.path, request->path)) return;
		error = request->error;
		bool applied = false;
		if (request->loaded && request->reduced)
		{
			if (iw_file_stamp_equal(&app.doc.loaded_stamp, &request->stamp) &&
			    request->image.width == app.doc.image.width && request->image.height == app.doc.image.height)
			{
				iw_image* dest = app.doc.placeholder ? &app.doc.image : &pane.mip;
				iw_image_free(dest);
				*dest = request->image;
				iw_image_init(&request->image);
				const uint32_t tier = iw_pane_jpeg_tier(iw_pane_picture_size(), &dest->pages[0]);
				if (!app.doc.placeholder) pane.jpeg_mip_tier = tier;
				if (tier != pane.pending_tier) pane.failed_tier = pane.pending_tier;
				iw_pane_on_reset_frames();
				applied = true;
			}
			else iw_error_set(&error, IW_CHANGED, "The file changed while it was open. Select it again to reload it.");
		}
		else if (request->loaded && app.doc.placeholder)
			applied = iw_pane_promote(&request->image, &request->stamp, &error);
		if (!applied)
		{
			pane.failed_tier = pane.pending_tier;
			iw_arena_init_growable(&scratch, 0);
			const iw_wstring text = iw_utf8_to_wide(&scratch, iw_string_cstr(error.text));
			iw_ui_set_status_text_text(text);
			iw_log_error(&app.log, text);
			iw_arena_free(&scratch);
		}
		else iw_pane_refine_jpeg();
		return;
	}
	pane.preview_generation = request->generation;
	pane.failed_tier = 0;
	pane.upgrade_pending = false;
	if (request->loaded)
	{
		status = iw_doc_open(&app.doc, request->path, &request->stamp, &request->image, &error);
		reason = &error;
	}
	if (status == IW_OK)
	{
		app.doc.placeholder = request->reduced;
		iw_image_pane_on_new_image(true);
		iw_image_free(&pane.mip);
		pane.mip = request->mip;
		iw_image_init(&request->mip);
		return;
	}
	iw_arena_init_growable(&scratch, 0);
	iw_doc_close(&app.doc);
	iw_image_pane_set_no_preview(iw_pane_file_name(request->path),
	                             iw_utf8_to_wide(&scratch, iw_string_cstr(reason->text)));
	iw_arena_free(&scratch);
	iw_image_pane_on_new_image(true);
}

void iw_image_pane_begin_fade(int32_t steps)
{
	if (pane.window == NULL || !app.settings.defaults.use_effects) return;
	iw_fade_capture(&pane.fade, pane.window, steps);
}

/* The title and detail are copied before the old text is freed, so a caller may pass text that the pane itself holds. */
void iw_image_pane_set_no_preview(iw_wstring title, iw_wstring detail)
{
	iw_arena fresh;
	iw_wstring copied_title;
	iw_wstring copied_detail;

	iw_arena_init_growable(&fresh, 0);
	copied_title = iw_arena_wstring(&fresh, title);
	copied_detail = iw_arena_wstring(&fresh, detail);
	iw_arena_free(&pane.text);
	pane.text = fresh;
	pane.no_title = copied_title;
	pane.no_detail = copied_detail;
	if (pane.window != NULL) iw_pane_on_reset_frames();
}

void iw_image_pane_full_screen_changed(bool full_screen)
{
	if (pane.window == NULL) return;
	if (!full_screen) (void)iw_cursor_show(&pane.hide, pane.window);
	iw_image_pane_refresh_metadata();
	iw_pane_set_scroll_sizes(iw_pane_is_resizing());
	iw_pane_on_reset_frames();
}

void iw_image_pane_control_key(void)
{
	if (pane.window != NULL) iw_pane_on_reset_frames();
}

bool iw_image_pane_pre_translate(MSG* msg)
{
	if (pane.window == NULL || msg->message != WM_KEYDOWN || GetFocus() != pane.window) return false;
	return iw_pane_key(msg->wParam);
}

bool iw_image_pane_escape(void)
{
	if (pane.navigator_open)
	{
		pane.navigator_open = false;
		iw_pane_show_frames();
		InvalidateRect(pane.window, NULL, FALSE);
		return true;
	}
	return pane.window != NULL && iw_pane_end_compare_split();
}

bool iw_image_pane_invoke(uint32_t id)
{
	return pane.window != NULL && iw_pane_invoke_command(id);
}

bool iw_image_pane_command_state(uint32_t id, bool* enabled, bool* checked)
{
	return iw_pane_command_state(id, enabled, checked);
}

void iw_image_pane_load_settings(void)
{
	(void)iw_image_pane_parse_scale(app.settings.scale);
}

void iw_image_pane_save_settings(void)
{
	app.settings.scale = iw_arena_wstring(&app.settings.strings, iw_image_pane_scale_text());
}

