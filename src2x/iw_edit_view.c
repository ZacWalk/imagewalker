/* ImageWalker 2.0, 2.2 and 2.3 in C: the photo edit view (iw_edit_view.h).

   The legacy EditView (ViewEdit.h) is a splitter with the canvas on the left and the panel on the right. The view's root
   window holds the canvas, the splitter bar (iw_splitter.c) and a scroller, which holds the panel: the dialog IDD_EDIT_PANEL,
   run as a child with CreateDialogParamW. The edit stack is an iw_edits, and the source is the document's picture. The source
   is read and never changed: the stack is replayed over it for the preview, and a save replaces the document's picture
   through iw_doc.

   The module is one static state. The pictures the canvas shows (the scaled copy, the original at the comparison's scale and
   the preview) are iw_images of their own: rebuilt when the edits change, and freed when the view is hidden. */

#include "iw_edit_view.h"

#include "iw_app.h"
#include "iw_file.h"
#include "iw_folder.h"
#include "iw_rect.h"
#include "iw_release.h"
#include "iw_dlg.h"
#include "iw_render_surface.h"
#include "iw_splitter.h"
#include "iw_style.h"
#include "iw_text.h"

#include "resource.h"

#include <commctrl.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windowsx.h>
#include <windows.h>

/* ---- Constants ------------------------------------------------------------------------------------------------------- */

/* The canvas's sizes in pixels (ViewEdit.h:36-42). */
#define IW_EDIT_HANDLE_SIZE 9
#define IW_EDIT_HANDLE_GRAB 11
#define IW_EDIT_DIVIDER_GRAB 10
#define IW_EDIT_DIVIDER_GRIP 28
#define IW_EDIT_DRAG_SLOP 3
#define IW_EDIT_MIN_CROP 8
#define IW_EDIT_MARGIN 8
/* The canvas shows no picture when less than this is left on either axis (ViewEdit.h:506). */
#define IW_EDIT_MIN_CANVAS 32
/* The constant alpha of the dim over what a crop drops (ViewEdit.h:770). */
#define IW_EDIT_DIM_ALPHA 170
/* The divider starts at the middle, percent (ViewEdit.h:80 and 598). */
#define IW_EDIT_DIVIDER_START 50
/* The width the panel's height is first measured at (ViewEdit.h, EditView::OnCreate). */
#define IW_EDIT_PANEL_WIDTH 200
/* The panel's scroll step, and the lines a wheel notch scrolls. */
#define IW_EDIT_LINE_STEP 10
#define IW_EDIT_WHEEL_LINES 3
/* The panel's layout rhythm (CEditPanelDlg::Layout, ViewEdit.h:1228-1230). */
#define IW_EDIT_PAD 6
#define IW_EDIT_PAD_Y 10
#define IW_EDIT_PAD_SECTION 18
/* The longest path the edit keeps: an extended-length path (iw_path_extended). */
#define IW_EDIT_PATH_CHARS 32768

/* ImagingEdits.h:28-33: the slider extents. */
#define IW_EDIT_COLOUR_MIN (-100)
#define IW_EDIT_COLOUR_MAX 100
#define IW_EDIT_STRAIGHTEN_MIN (-450)
#define IW_EDIT_STRAIGHTEN_MAX 450
#define IW_EDIT_PERSPECTIVE_MIN (-100)
#define IW_EDIT_PERSPECTIVE_MAX 100

#define IW_EDIT_VIEW_CLASS L"ImageWalkerEditView"
#define IW_EDIT_CANVAS_CLASS L"ImageWalkerEditCanvas"
#define IW_EDIT_PANEL_CLASS L"ImageWalkerEditPanel"

/* ViewEdit.h:1145-1162: each slider's label, slider and readout controls, in the order of iw_edit_slider. */
static const struct
{
	int label;
	int slider;
	int value;
} edit_rows[IW_EDIT_SLIDER_COUNT] = {
	{IDC_EDIT_STRAIGHTEN_LBL, IDC_EDIT_STRAIGHTEN, IDC_EDIT_STRAIGHTEN_VAL},
	{IDC_EDIT_PERSPECTIVE_H_LBL, IDC_EDIT_PERSPECTIVE_H, IDC_EDIT_PERSPECTIVE_H_VAL},
	{IDC_EDIT_PERSPECTIVE_V_LBL, IDC_EDIT_PERSPECTIVE_V, IDC_EDIT_PERSPECTIVE_V_VAL},
	{IDC_EDIT_VIBRANCE_LBL, IDC_EDIT_VIBRANCE, IDC_EDIT_VIBRANCE_VAL},
	{IDC_EDIT_DARKS_LBL, IDC_EDIT_DARKS, IDC_EDIT_DARKS_VAL},
	{IDC_EDIT_MIDTONES_LBL, IDC_EDIT_MIDTONES, IDC_EDIT_MIDTONES_VAL},
	{IDC_EDIT_LIGHTS_LBL, IDC_EDIT_LIGHTS, IDC_EDIT_LIGHTS_VAL},
	{IDC_EDIT_CONTRAST_LBL, IDC_EDIT_CONTRAST, IDC_EDIT_CONTRAST_VAL},
	{IDC_EDIT_BRIGHTNESS_LBL, IDC_EDIT_BRIGHTNESS, IDC_EDIT_BRIGHTNESS_VAL},
	{IDC_EDIT_SATURATION_LBL, IDC_EDIT_SATURATION, IDC_EDIT_SATURATION_VAL},
	{IDC_EDIT_TEMPERATURE_LBL, IDC_EDIT_TEMPERATURE, IDC_EDIT_TEMPERATURE_VAL},
	{IDC_EDIT_TINT_LBL, IDC_EDIT_TINT, IDC_EDIT_TINT_VAL},
};

static const wchar_t edit_empty_text[] = L"";

/* ---- Helpers --------------------------------------------------------------------------------------------------------- */

static iw_wstring edit_empty(void)
{
	return iw_wstring_make(edit_empty_text, 0);
}

/* A string of the release's string table, copied into out (NUL-terminated): its length without the NUL, or 0. */
static size_t edit_string(uint32_t id, wchar_t* out, size_t capacity)
{
	HINSTANCE instance = app.ui.instance != NULL ? app.ui.instance : GetModuleHandleW(NULL);
	int n;

	out[0] = L'\0';
	n = LoadStringW(instance, id, out, (int)capacity);
	return n > 0 ? (size_t)n : 0;
}

static iw_wstring edit_string_view(uint32_t id, wchar_t* buffer, size_t capacity)
{
	return iw_wstring_make(buffer, edit_string(id, buffer, capacity));
}

/* IW::Clamp (CoreSupport.h): value kept within low and high, with low winning when they cross. */
static int32_t edit_clamp(int32_t value, int32_t low, int32_t high)
{
	return value < low ? low : (value > high ? high : value);
}

static bool edit_rect_equal(RECT a, RECT b)
{
	return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

/* CRect::PtInRect: the right and bottom edges are outside. */
static bool edit_point_in_rect(RECT rc, POINT pt)
{
	return pt.x >= rc.left && pt.x < rc.right && pt.y >= rc.top && pt.y < rc.bottom;
}

static iw_size edit_rect_size(RECT rc)
{
	iw_size size;

	size.cx = rc.right - rc.left;
	size.cy = rc.bottom - rc.top;
	return size;
}

static bool edit_size_equal(iw_size a, iw_size b)
{
	return a.cx == b.cx && a.cy == b.cy;
}

static iw_size edit_page_size(const iw_image* image)
{
	iw_size size = {0, 0};

	if (image->page_count != 0)
	{
		size.cx = image->pages[0].width;
		size.cy = image->pages[0].height;
	}
	return size;
}

/* ---- Edits ------------------------------------------------------------------------------------------------------------ */

static bool edit_has_crop(const iw_edits* edits)
{
	return !iw_rect_is_empty(edits->crop);
}

static bool edit_has_warp(const iw_edits* edits)
{
	return edits->straighten != 0 || edits->perspective_h != 0 || edits->perspective_v != 0;
}

/* ImageEdits::HasGeometry and HasColor. */
static bool edit_has_geometry(const iw_edits* edits)
{
	return edits->rotate != 0 || edit_has_warp(edits) || edit_has_crop(edits);
}

static bool edit_has_colour(const iw_edits* edits)
{
	return edits->brightness != 0 || edits->contrast != 0 || edits->darks != 0 || edits->midtones != 0 ||
	       edits->lights != 0 || edits->saturation != 0 || edits->vibrance != 0 || edits->temperature != 0 ||
	       edits->tint != 0;
}

static bool edit_is_empty(const iw_edits* edits)
{
	return !edit_has_geometry(edits) && !edit_has_colour(edits);
}

/* ImageEdits::ResetGeometry and ResetColor. */
static void edit_reset_geometry(iw_edits* edits)
{
	edits->rotate = 0;
	edits->straighten = 0;
	edits->perspective_h = 0;
	edits->perspective_v = 0;
	memset(&edits->crop, 0, sizeof edits->crop);
}

static void edit_reset_colour(iw_edits* edits)
{
	edits->brightness = 0;
	edits->contrast = 0;
	edits->darks = 0;
	edits->midtones = 0;
	edits->lights = 0;
	edits->saturation = 0;
	edits->vibrance = 0;
	edits->temperature = 0;
	edits->tint = 0;
}

static int32_t edit_slider_read(const iw_edits* edits, iw_edit_slider slider)
{
	switch (slider)
	{
	case IW_EDIT_SLIDER_STRAIGHTEN: return edits->straighten;
	case IW_EDIT_SLIDER_PERSPECTIVE_H: return edits->perspective_h;
	case IW_EDIT_SLIDER_PERSPECTIVE_V: return edits->perspective_v;
	case IW_EDIT_SLIDER_VIBRANCE: return edits->vibrance;
	case IW_EDIT_SLIDER_DARKS: return edits->darks;
	case IW_EDIT_SLIDER_MIDTONES: return edits->midtones;
	case IW_EDIT_SLIDER_LIGHTS: return edits->lights;
	case IW_EDIT_SLIDER_CONTRAST: return edits->contrast;
	case IW_EDIT_SLIDER_BRIGHTNESS: return edits->brightness;
	case IW_EDIT_SLIDER_SATURATION: return edits->saturation;
	case IW_EDIT_SLIDER_TEMPERATURE: return edits->temperature;
	default: return edits->tint;
	}
}

static void edit_slider_write(iw_edits* edits, iw_edit_slider slider, int32_t value)
{
	switch (slider)
	{
	case IW_EDIT_SLIDER_STRAIGHTEN: edits->straighten = value; break;
	case IW_EDIT_SLIDER_PERSPECTIVE_H: edits->perspective_h = value; break;
	case IW_EDIT_SLIDER_PERSPECTIVE_V: edits->perspective_v = value; break;
	case IW_EDIT_SLIDER_VIBRANCE: edits->vibrance = value; break;
	case IW_EDIT_SLIDER_DARKS: edits->darks = value; break;
	case IW_EDIT_SLIDER_MIDTONES: edits->midtones = value; break;
	case IW_EDIT_SLIDER_LIGHTS: edits->lights = value; break;
	case IW_EDIT_SLIDER_CONTRAST: edits->contrast = value; break;
	case IW_EDIT_SLIDER_BRIGHTNESS: edits->brightness = value; break;
	case IW_EDIT_SLIDER_SATURATION: edits->saturation = value; break;
	case IW_EDIT_SLIDER_TEMPERATURE: edits->temperature = value; break;
	default: edits->tint = value; break;
	}
}

void iw_edit_slider_range(iw_edit_slider slider, int32_t* min, int32_t* max)
{
	switch (slider)
	{
	case IW_EDIT_SLIDER_STRAIGHTEN:
		*min = IW_EDIT_STRAIGHTEN_MIN;
		*max = IW_EDIT_STRAIGHTEN_MAX;
		break;
	case IW_EDIT_SLIDER_PERSPECTIVE_H:
	case IW_EDIT_SLIDER_PERSPECTIVE_V:
		*min = IW_EDIT_PERSPECTIVE_MIN;
		*max = IW_EDIT_PERSPECTIVE_MAX;
		break;
	default:
		*min = IW_EDIT_COLOUR_MIN;
		*max = IW_EDIT_COLOUR_MAX;
		break;
	}
}

int32_t iw_edit_slider_value(const iw_edits* edits, iw_edit_slider slider)
{
	return edit_slider_read(edits, slider);
}

void iw_edit_slider_set(iw_edits* edits, iw_edit_slider slider, int32_t value)
{
	edit_slider_write(edits, slider, value);
}

size_t iw_edit_slider_text(iw_edit_slider slider, int32_t value, wchar_t* out, size_t capacity)
{
	int n;

	if (value == 0) n = swprintf(out, capacity, L"0");
	else if (slider == IW_EDIT_SLIDER_STRAIGHTEN) n = swprintf(out, capacity, L"%+.1f\u00B0", value / 10.0);
	else n = swprintf(out, capacity, L"%+d", value);
	return n > 0 ? (size_t)n : 0;
}

void iw_edit_values_reset(iw_edits* edits)
{
	memset(edits, 0, sizeof *edits);
}

bool iw_edit_has_changes(const iw_edits* edits, iw_size source)
{
	iw_edits copy = *edits;

	if (edit_has_crop(&copy))
	{
		const RECT bounds = iw_edit_crop_bounds(&copy, source);

		if (edit_rect_equal(copy.crop, bounds)) memset(&copy.crop, 0, sizeof copy.crop);
	}
	return !edit_is_empty(&copy);
}

/* ---- The canvas's layout and rules (pure) ---------------------------------------------------------------------------- */

iw_edit_frame iw_edit_frame_layout(RECT client, iw_size source, iw_size transformed, iw_edit_compare compare)
{
	iw_edit_frame out;
	RECT area = client;
	RECT after;
	RECT before;
	double before_scale = 1.0;

	memset(&out, 0, sizeof out);
	out.scale = 1.0;
	InflateRect(&area, -IW_EDIT_MARGIN, -IW_EDIT_MARGIN);
	if (area.right - area.left < IW_EDIT_MIN_CANVAS || area.bottom - area.top < IW_EDIT_MIN_CANVAS || source.cx < 1 ||
	    source.cy < 1)
	{
		return out;
	}

	after = area;
	before = area;
	if (compare == IW_EDIT_COMPARE_SIDE)
	{
		const int32_t half = (area.right - area.left) / 2;

		before.right = area.left + half - IW_EDIT_MARGIN / 2;
		after.left = area.left + half + IW_EDIT_MARGIN / 2;
	}
	out.preview = iw_fit_to_rect(transformed, after, &out.scale);
	if (compare != IW_EDIT_COMPARE_OFF)
	{
		if (compare == IW_EDIT_COMPARE_SIDE) out.before = iw_fit_to_rect(source, before, &before_scale);
		else out.before = iw_fit_to_rect(source, out.preview, &before_scale);
	}
	return out;
}

int32_t iw_edit_divider_x(const iw_edit_geometry* g)
{
	return g->frame.preview.left + iw_mul_div(g->divider, edit_rect_size(g->frame.preview).cx, 100);
}

static POINT edit_client_to_image(const iw_edit_geometry* g, POINT pt)
{
	const RECT preview = g->frame.preview;
	const iw_size size = edit_rect_size(preview);
	POINT out = {0, 0};

	if (size.cx < 1 || size.cy < 1) return out;
	out.x = iw_mul_div(pt.x - preview.left, g->transformed.cx, size.cx);
	out.y = iw_mul_div(pt.y - preview.top, g->transformed.cy, size.cy);
	return out;
}

static RECT edit_image_to_client(const iw_edit_geometry* g, RECT rc)
{
	const RECT preview = g->frame.preview;
	const iw_size size = edit_rect_size(preview);
	RECT out = {0, 0, 0, 0};

	if (g->transformed.cx < 1 || g->transformed.cy < 1) return out;
	out.left = preview.left + iw_mul_div(rc.left, size.cx, g->transformed.cx);
	out.top = preview.top + iw_mul_div(rc.top, size.cy, g->transformed.cy);
	out.right = preview.left + iw_mul_div(rc.right, size.cx, g->transformed.cx);
	out.bottom = preview.top + iw_mul_div(rc.bottom, size.cy, g->transformed.cy);
	return out;
}

/* The crop as the canvas uses it: the stored crop, or the whole bounds while none is set (EffectiveCrop). */
static RECT edit_effective_crop(const iw_edit_geometry* g)
{
	return iw_rect_is_empty(g->crop) ? g->bounds : g->crop;
}

/* The part of the canvas the edited picture occupies, which is the only part a crop applies to (AfterRegion). */
static RECT edit_after_region(const iw_edit_geometry* g)
{
	RECT rc = g->frame.preview;

	if (g->compare == IW_EDIT_COMPARE_SPLIT)
	{
		const int32_t divider = iw_edit_divider_x(g);

		if (rc.left < divider) rc.left = divider;
	}
	return rc;
}

iw_edit_grab iw_edit_hit_test(const iw_edit_geometry* g, POINT pt)
{
	RECT crop;
	RECT rc;
	POINT mid;
	const int32_t n = IW_EDIT_HANDLE_GRAB;
	bool left;
	bool right;
	bool top;
	bool bottom;
	bool mid_x;
	bool mid_y;
	bool span_x;
	bool span_y;

	if (!g->has_preview) return IW_EDIT_GRAB_NONE;

	if (g->compare == IW_EDIT_COMPARE_SPLIT && g->has_before)
	{
		const int32_t divider = iw_edit_divider_x(g);
		const POINT on_divider = {divider, pt.y};

		if (abs(pt.x - divider) <= IW_EDIT_DIVIDER_GRAB && edit_point_in_rect(g->frame.preview, on_divider))
			return IW_EDIT_GRAB_DIVIDER;
	}

	crop = edit_effective_crop(g);
	if (iw_rect_is_empty(crop)) return IW_EDIT_GRAB_NONE;

	rc = edit_image_to_client(g, crop);
	mid.x = (rc.left + rc.right) / 2;
	mid.y = (rc.top + rc.bottom) / 2;
	left = abs(pt.x - rc.left) <= n;
	right = abs(pt.x - rc.right) <= n;
	top = abs(pt.y - rc.top) <= n;
	bottom = abs(pt.y - rc.bottom) <= n;
	mid_x = abs(pt.x - mid.x) <= n;
	mid_y = abs(pt.y - mid.y) <= n;
	span_x = pt.x >= rc.left - n && pt.x <= rc.right + n;
	span_y = pt.y >= rc.top - n && pt.y <= rc.bottom + n;

	/* Corners first: at a small crop every handle overlaps the others, and a corner is the one a reader means. */
	if (left && top) return IW_EDIT_GRAB_TOP_LEFT;
	if (right && top) return IW_EDIT_GRAB_TOP_RIGHT;
	if (left && bottom) return IW_EDIT_GRAB_BOTTOM_LEFT;
	if (right && bottom) return IW_EDIT_GRAB_BOTTOM_RIGHT;

	if (top && mid_x) return IW_EDIT_GRAB_TOP;
	if (bottom && mid_x) return IW_EDIT_GRAB_BOTTOM;
	if (left && mid_y) return IW_EDIT_GRAB_LEFT;
	if (right && mid_y) return IW_EDIT_GRAB_RIGHT;

	if (top && span_x) return IW_EDIT_GRAB_TOP;
	if (bottom && span_x) return IW_EDIT_GRAB_BOTTOM;
	if (left && span_y) return IW_EDIT_GRAB_LEFT;
	if (right && span_y) return IW_EDIT_GRAB_RIGHT;

	if (edit_point_in_rect(rc, pt)) return IW_EDIT_GRAB_MOVE;
	return IW_EDIT_GRAB_NONE;
}

bool iw_edit_drag_begins(POINT press, POINT now)
{
	return abs(now.x - press.x) >= IW_EDIT_DRAG_SLOP || abs(now.y - press.y) >= IW_EDIT_DRAG_SLOP;
}

bool iw_edit_drag_crop(const iw_edit_geometry* g, iw_edit_grab grab, RECT start, POINT press, POINT now, RECT* crop)
{
	const RECT bounds = g->bounds;
	const POINT press_image = edit_client_to_image(g, press);
	const POINT now_image = edit_client_to_image(g, now);
	const POINT pt = {edit_clamp(now_image.x, 0, bounds.right), edit_clamp(now_image.y, 0, bounds.bottom)};
	RECT rc = start;

	switch (grab)
	{
	case IW_EDIT_GRAB_TOP_LEFT:
		rc.left = pt.x;
		rc.top = pt.y;
		break;
	case IW_EDIT_GRAB_TOP: rc.top = pt.y; break;
	case IW_EDIT_GRAB_TOP_RIGHT:
		rc.right = pt.x;
		rc.top = pt.y;
		break;
	case IW_EDIT_GRAB_RIGHT: rc.right = pt.x; break;
	case IW_EDIT_GRAB_BOTTOM_RIGHT:
		rc.right = pt.x;
		rc.bottom = pt.y;
		break;
	case IW_EDIT_GRAB_BOTTOM: rc.bottom = pt.y; break;
	case IW_EDIT_GRAB_BOTTOM_LEFT:
		rc.left = pt.x;
		rc.bottom = pt.y;
		break;
	case IW_EDIT_GRAB_LEFT: rc.left = pt.x; break;
	case IW_EDIT_GRAB_MOVE:
	{
		/* The offset is clamped, not the rectangle: intersecting a moved crop with the bounds would shrink it against
		   the edge instead of stopping it. */
		const int32_t dx = edit_clamp(pt.x - press_image.x, bounds.left - rc.left, bounds.right - rc.right);
		const int32_t dy = edit_clamp(pt.y - press_image.y, bounds.top - rc.top, bounds.bottom - rc.bottom);

		OffsetRect(&rc, dx, dy);
	}
	break;
	default: return false;
	}

	if (rc.left > rc.right)
	{
		const LONG swap = rc.left;

		rc.left = rc.right;
		rc.right = swap;
	}
	if (rc.top > rc.bottom)
	{
		const LONG swap = rc.top;

		rc.top = rc.bottom;
		rc.bottom = swap;
	}
	iw_rect_intersect(&rc, rc, bounds);
	if (rc.right - rc.left < IW_EDIT_MIN_CROP || rc.bottom - rc.top < IW_EDIT_MIN_CROP) return false;
	*crop = rc;
	return true;
}

bool iw_edit_key_crop(RECT* crop, RECT bounds, WPARAM key, bool shift, bool ctrl)
{
	const int32_t step = ctrl ? 10 : 1;
	int32_t dx = 0;
	int32_t dy = 0;

	switch (key)
	{
	case VK_LEFT: dx = -step; break;
	case VK_RIGHT: dx = step; break;
	case VK_UP: dy = -step; break;
	case VK_DOWN: dy = step; break;
	default: return false;
	}
	if (iw_rect_is_empty(*crop)) return true;

	if (shift)
	{
		crop->right = edit_clamp(crop->right + dx, crop->left + IW_EDIT_MIN_CROP, bounds.right);
		crop->bottom = edit_clamp(crop->bottom + dy, crop->top + IW_EDIT_MIN_CROP, bounds.bottom);
	}
	else
	{
		OffsetRect(crop, edit_clamp(dx, bounds.left - crop->left, bounds.right - crop->right),
		           edit_clamp(dy, bounds.top - crop->top, bounds.bottom - crop->bottom));
	}
	return true;
}

iw_wstring iw_edit_readout(iw_arena* a, iw_size size, double scale)
{
	wchar_t zoom[64];
	wchar_t text[256];
	const int32_t percent = (int32_t)(scale * 100.0 + 0.5);
	const size_t zoom_len = edit_string(IDS_EDIT_ZOOM, zoom, 64);
	const int n = swprintf(text, 256, L"%d x %d\r\n%ls %d%%", size.cx, size.cy, zoom, percent);

	if (n <= 0 || zoom_len == 0) return edit_empty();
	return iw_arena_wstring(a, iw_wstring_make(text, (size_t)n));
}

/* ---- The save core (pure, no dialog) --------------------------------------------------------------------------------- */

iw_status iw_edit_result(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_image* out,
                         iw_error* error)
{
	iw_edits applied = *edits;

	if (source->page_count == 0)
	{
		iw_error_set(error, IW_FAILED, "There is no picture to edit.");
		return IW_FAILED;
	}
	if (!edit_has_crop(&applied)) applied.crop = iw_edit_crop_bounds(edits, edit_page_size(source));
	return iw_apply_edits(source, &applied, scratch, out, error);
}

iw_status iw_edit_write(iw_doc_state* doc, iw_image* result, iw_wstring destination, const iw_loader* loader,
                        const iw_codec_settings* settings, iw_error* error)
{
	const iw_undo_block* before = doc->undo_count != 0 ? doc->undo[doc->undo_count - 1] : NULL;
	iw_progress progress;
	iw_error undo_error;
	iw_status status;
	bool recorded;

	memset(&progress, 0, sizeof progress);
	(void)iw_doc_set_with_history(doc, result, IW_WSTR("Edit"), error);
	/* The snapshot is the newest entry that is new: a full list still changes its newest entry, and a snapshot that could not
	   be kept leaves the list as it was. */
	recorded = doc->undo_count != 0 && doc->undo[doc->undo_count - 1] != before;

	if (destination.len == 0) status = iw_doc_save(doc, settings, progress, error);
	else status = iw_doc_save_as(doc, destination, loader, settings, progress, error);

	if (status != IW_OK && recorded)
	{
		memset(&undo_error, 0, sizeof undo_error);
		(void)iw_doc_undo(doc, &undo_error);
	}
	return status;
}

/* ---- The view's state ------------------------------------------------------------------------------------------------ */

typedef struct iw_edit_state
{
	iw_view view; /* the frame's interface: the first member, so the frame's pointer is this state */
	bool attached;
	HWND root;
	HWND canvas;
	HWND splitter;
	HWND panel;  /* the scroller that holds the dialog */
	HWND dialog; /* the panel's dialog, IDD_EDIT_PANEL */
	int32_t split;
	int32_t panel_height;
	int32_t panel_offset;
	bool setting;
	bool saving;

	iw_edits edits;
	bool has_source;
	wchar_t source_path[IW_EDIT_PATH_CHARS];
	wchar_t path_buffer[IW_EDIT_PATH_CHARS];
	iw_file_stamp source_stamp;
	iw_size source_size;

	iw_edit_compare compare;
	int32_t divider;
	iw_edit_grab grab;
	bool dragging;
	POINT grab_client;
	RECT grab_start;

	iw_size transformed;
	RECT bounds;
	iw_edit_frame frame;
	bool has_preview;
	bool has_before;
	iw_image preview;
	const iw_image* work;
	iw_image scaled;
	iw_size scaled_for;
	bool scaled_valid;
	const iw_image* before_source;
	iw_image before;
	iw_size before_for;
	bool before_valid;

	iw_surface dim;
	iw_surface paint;
	iw_arena scratch;
	bool scratch_ready;
} iw_edit_state;

static iw_edit_state edit;

static void edit_show_values(void);
static void edit_on_edits_changed(void);
static void edit_panel_update_buttons(void);
static bool edit_has_changes_now(void);
static void edit_reload(void);
static void edit_invalidate(void);
static void edit_update_info(void);

/* The arena for transient work: it is kept between uses and freed when the view is hidden (edit_release_pictures). */
static iw_arena* edit_scratch(void)
{
	if (!edit.scratch_ready)
	{
		iw_arena_init_growable(&edit.scratch, (size_t)1 << 20);
		edit.scratch_ready = true;
	}
	return &edit.scratch;
}

static void edit_copy_path(iw_wstring path)
{
	if (path.len >= IW_EDIT_PATH_CHARS)
	{
		edit.source_path[0] = L'\0';
		return;
	}
	if (path.len != 0) memcpy(edit.source_path, path.p, path.len * sizeof(wchar_t));
	edit.source_path[path.len] = L'\0';
}

static iw_wstring edit_source_path(void)
{
	return iw_wstring_cstr(edit.source_path);
}

/* The document holds a decoded picture of the file (not the folder's thumbnail that stands in while it loads). */
static bool edit_doc_ready(void)
{
	return app.doc.image.page_count != 0 && !app.doc.placeholder;
}

/* The focused item's path, when the focused item is a picture. */
static bool edit_focused_path(wchar_t* out, size_t capacity)
{
	const int32_t focus = iw_folder_focus(&app.folder);
	iw_item item;

	if (focus < 0 || (iw_folder_item_flags(&app.folder, (size_t)focus) & IW_ITEM_IMAGE) == 0) return false;
	if (!iw_folder_item(&app.folder, (size_t)focus, &item)) return false;
	if (item.path.len == 0 || item.path.len >= capacity) return false;
	memcpy(out, item.path.p, item.path.len * sizeof(wchar_t));
	out[item.path.len] = L'\0';
	return true;
}

/* Reads the picture to edit into the document: the document's own file, or the focused picture when the document holds
   none. The edit then works on the document's picture, as a save writes that picture. False when it cannot be read. */
static bool edit_open_file_into_doc(void)
{
	wchar_t* path = edit.path_buffer;
	iw_wstring file;
	iw_image image;
	iw_file_stamp stamp;
	iw_progress progress;
	iw_error error;

	if (app.doc.path.len != 0 && app.doc.path.len < IW_EDIT_PATH_CHARS)
	{
		memcpy(path, app.doc.path.p, app.doc.path.len * sizeof(wchar_t));
		path[app.doc.path.len] = L'\0';
		file = iw_wstring_make(path, app.doc.path.len);
	}
	else if (edit_focused_path(path, IW_EDIT_PATH_CHARS))
	{
		file = iw_wstring_cstr(path);
	}
	else
	{
		return false;
	}
	if (!iw_path_exists(file)) return false;

	memset(&progress, 0, sizeof progress);
	iw_image_init(&image);
	if (iw_load_file(file, NULL, progress, &image, &error) != IW_OK)
	{
		iw_image_free(&image);
		return false;
	}
	if (iw_file_stamp_take(&stamp, file, true) != IW_OK) memset(&stamp, 0, sizeof stamp);
	if (iw_doc_open(&app.doc, file, &stamp, &image, &error) != IW_OK)
	{
		iw_image_free(&image);
		return false;
	}
	return true;
}

/* The pictures derived from the source: the scaled copy, the original at the comparison's scale and the preview. */
static void edit_clear_preview(void)
{
	iw_image_free(&edit.preview);
	iw_image_init(&edit.preview);
	edit.has_preview = false;
	edit.has_before = false;
}

static void edit_free_derived(void)
{
	edit_clear_preview();
	iw_image_free(&edit.scaled);
	iw_image_init(&edit.scaled);
	edit.scaled_valid = false;
	iw_image_free(&edit.before);
	iw_image_init(&edit.before);
	edit.before_valid = false;
}

static void edit_forget_source(void)
{
	edit.has_source = false;
	edit.source_path[0] = L'\0';
	memset(&edit.source_stamp, 0, sizeof edit.source_stamp);
	edit.source_size.cx = 0;
	edit.source_size.cy = 0;
	iw_edit_values_reset(&edit.edits);
	edit_free_derived();
}

/* The save's and the stack's test of changes, against the source as it was (Reload reads HasChanges before it reloads). */
static bool edit_has_changes_now(void)
{
	return edit.has_source && iw_edit_has_changes(&edit.edits, edit.source_size);
}

/* Takes the document's picture as the source (EditView::Reload). The values start over when the source is new: another file,
   the same file read again while nothing is changed, or a first picture. An edited picture whose file changed keeps its edits. */
static bool edit_prepare(bool fresh)
{
	const bool changes = edit_has_changes_now();
	bool same_path;
	bool stamp_same;

	if (!edit_doc_ready())
	{
		if (!edit_open_file_into_doc())
		{
			edit_forget_source();
			return false;
		}
		fresh = true;
	}

	same_path = edit.has_source && iw_wstring_eq_ci(app.doc.path, edit_source_path());
	stamp_same = edit.has_source && iw_file_stamp_equal(&edit.source_stamp, &app.doc.loaded_stamp);
	if (fresh || !same_path || (!stamp_same && !changes)) iw_edit_values_reset(&edit.edits);

	edit.has_source = true;
	edit_copy_path(app.doc.path);
	edit.source_stamp = app.doc.loaded_stamp;
	edit.source_size = edit_page_size(&app.doc.image);
	edit_free_derived();
	return true;
}

/* Hiding the view frees its pictures and GDI objects; the next activation rebuilds them from the source. */
static void edit_release_pictures(void)
{
	edit_free_derived();
	iw_surface_free(&edit.dim);
	iw_surface_free(&edit.paint);
	if (edit.scratch_ready)
	{
		iw_arena_free(&edit.scratch);
		edit.scratch_ready = false;
	}
	memset(&edit.frame, 0, sizeof edit.frame);
	edit.frame.scale = 1.0;
}

static iw_edit_geometry edit_geometry(void)
{
	iw_edit_geometry g;

	g.frame = edit.frame;
	g.transformed = edit.transformed;
	g.bounds = edit.bounds;
	g.crop = edit.edits.crop;
	g.divider = edit.divider;
	g.compare = edit.compare;
	g.has_preview = edit.has_preview;
	g.has_before = edit.has_before;
	return g;
}

/* Rebuilds the preview from the source and the stack (EditCanvas::Rebuild). The source is scaled to the preview's size first,
   so a slider move costs the preview rather than the full picture; a copy is kept until its size changes. */
static void edit_rebuild(void)
{
	RECT client;
	const iw_image* source = &app.doc.image;
	const iw_size source_size = edit_page_size(source);
	iw_size scaled_size;
	iw_edits flat;
	iw_error error;

	edit_clear_preview();
	memset(&edit.frame, 0, sizeof edit.frame);
	edit.frame.scale = 1.0;
	if (!edit.has_source || edit.canvas == NULL || source->page_count == 0) return;

	GetClientRect(edit.canvas, &client);
	edit.transformed = iw_edit_transformed_size(&edit.edits, source_size);
	edit.bounds = iw_edit_crop_bounds(&edit.edits, source_size);
	edit.frame = iw_edit_frame_layout(client, source_size, edit.transformed, edit.compare);
	if (iw_rect_is_empty(edit.frame.preview)) return;

	scaled_size.cx = edit_clamp((int32_t)((double)source_size.cx * edit.frame.scale + 0.5), 1, INT32_MAX);
	scaled_size.cy = edit_clamp((int32_t)((double)source_size.cy * edit.frame.scale + 0.5), 1, INT32_MAX);
	if (!edit.scaled_valid || !edit_size_equal(edit.scaled_for, scaled_size))
	{
		iw_image_free(&edit.scaled);
		iw_image_init(&edit.scaled);
		edit.scaled_valid = false;
		if (!edit_size_equal(scaled_size, source_size) &&
		    iw_create_preview(source, scaled_size.cx, scaled_size.cy, true, edit_scratch(), &edit.scaled, &error) !=
		        IW_OK)
		{
			edit.frame.preview = (RECT){0, 0, 0, 0};
			return;
		}
		edit.scaled_for = scaled_size;
		edit.scaled_valid = true;
	}
	edit.work = edit_size_equal(edit.scaled_for, source_size) ? source : &edit.scaled;

	/* The stack runs without the crop: the crop is drawn over the preview, not baked into it. */
	flat = edit.edits;
	memset(&flat.crop, 0, sizeof flat.crop);
	if (iw_apply_edits(edit.work, &flat, edit_scratch(), &edit.preview, &error) != IW_OK ||
	    edit.preview.page_count == 0)
	{
		edit_clear_preview();
		edit.frame.preview = (RECT){0, 0, 0, 0};
		return;
	}
	/* Straighten and perspective leave the corners transparent, which are filled with the window colour. */
	if (edit_has_warp(&edit.edits)) edit.preview.pages[0].background = iw_style_colours()->window;
	edit.has_preview = true;

	if (edit.compare == IW_EDIT_COMPARE_OFF || iw_rect_is_empty(edit.frame.before)) return;
	{
		const iw_size before_size = edit_rect_size(edit.frame.before);

		if (!edit.before_valid || !edit_size_equal(edit.before_for, before_size))
		{
			iw_image_free(&edit.before);
			iw_image_init(&edit.before);
			edit.before_valid = false;
			if (!edit_size_equal(before_size, source_size) &&
			    iw_create_preview(source, before_size.cx, before_size.cy, true, edit_scratch(), &edit.before, &error) !=
			        IW_OK)
			{
				edit.frame.before = (RECT){0, 0, 0, 0};
				return;
			}
			edit.before_for = before_size;
			edit.before_valid = true;
		}
		edit.before_source = edit_size_equal(edit.before_for, source_size) ? source : &edit.before;
		edit.has_before = true;
	}
}

/* ---- Painting -------------------------------------------------------------------------------------------------------- */

/* A caption drawn on the canvas, in the small font, with a black box; align names the corner the point is (DT_ flags). */
static void edit_draw_label(HDC dc, POINT pt, UINT align, iw_wstring text)
{
	HGDIOBJ old_font;
	SIZE size = {0, 0};
	RECT rc;
	int old_mode;
	COLORREF old_colour;

	if (text.len == 0) return;
	old_font = SelectObject(dc, iw_style_font(IW_FONT_SMALL));
	GetTextExtentPoint32W(dc, text.p, (int)text.len, &size);
	rc.left = pt.x;
	rc.top = pt.y;
	rc.right = pt.x + size.cx + 8;
	rc.bottom = pt.y + size.cy + 4;
	if (align & DT_RIGHT) OffsetRect(&rc, -(rc.right - rc.left), 0);
	if (align & DT_BOTTOM) OffsetRect(&rc, 0, -(rc.bottom - rc.top));

	FillRect(dc, &rc, iw_style_brush(RGB(0, 0, 0)));
	old_mode = SetBkMode(dc, TRANSPARENT);
	old_colour = SetTextColor(dc, RGB(255, 255, 255));
	DrawTextW(dc, text.p, (int)text.len, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	SetTextColor(dc, old_colour);
	SetBkMode(dc, old_mode);
	SelectObject(dc, old_font);
}

static void edit_draw_string(HDC dc, POINT pt, UINT align, uint32_t id)
{
	wchar_t text[256];

	edit_draw_label(dc, pt, align, edit_string_view(id, text, 256));
}

/* A crop handle: a white square with a black edge (EditCanvas::DrawHandle). */
static void edit_draw_handle(HDC dc, POINT pt)
{
	const int32_t n = IW_EDIT_HANDLE_SIZE / 2;
	const RECT rc = {pt.x - n, pt.y - n, pt.x + n + 1, pt.y + n + 1};

	FillRect(dc, &rc, iw_style_brush(RGB(255, 255, 255)));
	FrameRect(dc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
}

/* The dim is a solid picture the size of the preview, blended over what a crop drops. It is kept until the preview's size
   changes (EditCanvas::PrepareDim). */
static bool edit_ensure_dim(iw_size size)
{
	RECT clip;
	HDC target;
	bool made;

	if (size.cx < 1 || size.cy < 1) return false;
	clip.left = 0;
	clip.top = 0;
	clip.right = size.cx;
	clip.bottom = size.cy;
	if (iw_surface_valid(&edit.dim) && edit_rect_equal(edit.dim.clip, clip)) return true;

	iw_surface_free(&edit.dim);
	target = GetDC(edit.canvas);
	made = target != NULL && iw_surface_create(&edit.dim, target, clip);
	if (target != NULL) ReleaseDC(edit.canvas, target);
	if (!made) return false;
	iw_surface_fill(&edit.dim, RGB(8, 8, 8), clip);
	return true;
}

/* The canvas's back buffer: a surface the size of the client, kept until the client changes size. */
static bool edit_ensure_paint(HDC target, RECT client)
{
	if (iw_surface_valid(&edit.paint) && edit_rect_equal(edit.paint.clip, client)) return true;
	iw_surface_free(&edit.paint);
	return iw_surface_create(&edit.paint, target, client);
}

/* EditCanvas::Draw: the window colour, the pictures, the dim and the crop, the divider, and the captions, in that order. */
static void edit_canvas_draw(HDC dc, RECT client)
{
	const iw_colours* colours = iw_style_colours();
	const iw_edit_geometry g = edit_geometry();
	const RECT preview = edit.frame.preview;
	const RECT before = edit.frame.before;
	const int32_t divider = iw_edit_divider_x(&g);
	RECT crop;
	wchar_t text[64];

	FillRect(dc, &client, iw_style_brush(colours->window));
	if (!edit.has_preview)
	{
		/* An empty canvas with no explanation is the one state a reader must never be left in. */
		const POINT centre = {(client.left + client.right) / 2, (client.top + client.bottom) / 2};

		edit_draw_string(dc, centre, DT_CENTER | DT_BOTTOM, IDS_EDIT_NO_IMAGE);
		return;
	}

	if (g.compare == IW_EDIT_COMPARE_SPLIT && g.has_before)
	{
		const int saved = SaveDC(dc);

		IntersectClipRect(dc, preview.left, preview.top, divider, preview.bottom);
		iw_draw_image(dc, edit.before_source, before);
		RestoreDC(dc, saved);

		{
			const int second = SaveDC(dc);

			IntersectClipRect(dc, divider, preview.top, preview.right, preview.bottom);
			iw_draw_image(dc, &edit.preview, preview);
			RestoreDC(dc, second);
		}
	}
	else
	{
		if (g.compare == IW_EDIT_COMPARE_SIDE && g.has_before) iw_draw_image(dc, edit.before_source, before);
		iw_draw_image(dc, &edit.preview, preview);
	}

	crop = edit_effective_crop(&g);
	if (!iw_rect_is_empty(crop))
	{
		const RECT rc = edit_image_to_client(&g, crop);
		const RECT after = edit_after_region(&g);

		/* Only the edited side is dimmed: the original is shown as it is. */
		if (edit_ensure_dim(edit_rect_size(preview)))
		{
			const RECT outside[4] = {
				{preview.left, preview.top, preview.right, rc.top},
				{preview.left, rc.bottom, preview.right, preview.bottom},
				{preview.left, rc.top, rc.left, rc.bottom},
				{rc.right, rc.top, preview.right, rc.bottom},
			};
			const BLENDFUNCTION blend = {AC_SRC_OVER, 0, IW_EDIT_DIM_ALPHA, 0};
			int i;

			for (i = 0; i < 4; ++i)
			{
				RECT part;

				if (!iw_rect_intersect(&part, after, outside[i])) continue;
				/* Source and destination are the same size: stretching the source left a seam along the crop. */
				AlphaBlend(dc, part.left, part.top, part.right - part.left, part.bottom - part.top, edit.dim.dc,
				           part.left - preview.left, part.top - preview.top, part.right - part.left,
				           part.bottom - part.top, blend);
			}
		}

		FrameRect(dc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));

		/* Thirds and sixths while the crop is moved: useful for placing an edge, clutter the rest of the time. */
		if (edit.grab != IW_EDIT_GRAB_NONE && edit.grab != IW_EDIT_GRAB_DIVIDER)
		{
			const COLORREF guide = RGB(170, 170, 170);
			int div;

			for (div = 6; div >= 3; div /= 2)
			{
				int i;

				for (i = 1; i < div; ++i)
				{
					const int32_t x = rc.left + iw_mul_div(i, rc.right - rc.left, div);
					const int32_t y = rc.top + iw_mul_div(i, rc.bottom - rc.top, div);
					const RECT vertical = {x, rc.top, x + 1, rc.bottom};
					const RECT horizontal = {rc.left, y, rc.right, y + 1};

					if (div == 6 && (i % 2) == 0) continue;
					FillRect(dc, &vertical, iw_style_brush(guide));
					FillRect(dc, &horizontal, iw_style_brush(guide));
				}
			}
		}

		{
			const POINT mid = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
			const POINT handles[8] = {
				{rc.left, rc.top},     {mid.x, rc.top},    {rc.right, rc.top},   {rc.right, mid.y},
				{rc.right, rc.bottom}, {mid.x, rc.bottom}, {rc.left, rc.bottom}, {rc.left, mid.y},
			};
			int i;

			for (i = 0; i < 8; ++i) edit_draw_handle(dc, handles[i]);
		}

		{
			const iw_size size = edit_rect_size(crop);
			const int n = swprintf(text, 64, L"%d x %d", size.cx, size.cy);
			const iw_wstring label = iw_wstring_make(text, n > 0 ? (size_t)n : 0);

			/* Above the crop, unless the crop is against the top edge, which it is when it covers the whole picture. */
			if (rc.top - 2 > client.top + 14)
			{
				const POINT at = {rc.left, rc.top - 2};

				edit_draw_label(dc, at, DT_BOTTOM, label);
			}
			else
			{
				const POINT at = {rc.left + 2, rc.top + 2};

				edit_draw_label(dc, at, 0, label);
			}
		}
	}

	if (g.compare == IW_EDIT_COMPARE_SPLIT && g.has_before)
	{
		const int32_t mid_y = (preview.top + preview.bottom) / 2;
		const RECT line = {divider - 1, preview.top, divider + 1, preview.bottom};
		const RECT grip = {divider - 4, mid_y - IW_EDIT_DIVIDER_GRIP / 2, divider + 5,
		                   mid_y + IW_EDIT_DIVIDER_GRIP / 2};
		const POINT left_at = {preview.left + 4, preview.bottom - 4};
		const POINT right_at = {preview.right - 4, preview.bottom - 4};

		FillRect(dc, &line, iw_style_brush(RGB(255, 255, 255)));
		/* Something to aim at: a bare hairline reads as decoration. */
		FillRect(dc, &grip, iw_style_brush(RGB(255, 255, 255)));
		FrameRect(dc, &grip, (HBRUSH)GetStockObject(BLACK_BRUSH));
		edit_draw_string(dc, left_at, DT_BOTTOM, IDS_EDIT_BEFORE);
		edit_draw_string(dc, right_at, DT_RIGHT | DT_BOTTOM, IDS_EDIT_AFTER);
	}
	else if (g.compare == IW_EDIT_COMPARE_SIDE && g.has_before)
	{
		const POINT before_at = {before.left, before.top - 2};
		const POINT after_at = {preview.left, preview.top - 2};

		edit_draw_string(dc, before_at, DT_BOTTOM, IDS_EDIT_BEFORE);
		edit_draw_string(dc, after_at, DT_BOTTOM, IDS_EDIT_AFTER);
	}
}

static void edit_canvas_paint(HWND canvas)
{
	PAINTSTRUCT ps;
	RECT client;
	HDC dc = BeginPaint(canvas, &ps);

	GetClientRect(canvas, &client);
	if (dc != NULL && !iw_rect_is_empty(client))
	{
		if (edit_ensure_paint(dc, client))
		{
			edit_canvas_draw(edit.paint.dc, client);
			iw_surface_flip(&edit.paint, dc);
		}
		else
		{
			edit_canvas_draw(dc, client);
		}
	}
	EndPaint(canvas, &ps);
}

/* ---- The panel's text and values ------------------------------------------------------------------------------------- */

/* SetTextIfChanged: a control is rewritten only when its text differs, since a rewrite repaints it. */
static void edit_panel_set_text(HWND dialog, int id, iw_wstring text)
{
	HWND item = GetDlgItem(dialog, id);
	wchar_t current[512];

	if (item == NULL) return;
	if (GetWindowTextLengthW(item) == (int)text.len && text.len < 512)
	{
		(void)GetWindowTextW(item, current, 512);
		if (wmemcmp(current, text.p, text.len) == 0) return;
	}
	SetWindowTextW(item, text.p);
}

static void edit_panel_show_compare(int mode)
{
	if (edit.dialog == NULL) return;
	CheckRadioButton(edit.dialog, IDC_EDIT_COMPARE_OFF, IDC_EDIT_COMPARE_SIDE,
	                 mode == 1   ? IDC_EDIT_COMPARE_SPLIT
	                 : mode == 2 ? IDC_EDIT_COMPARE_SIDE
	                             : IDC_EDIT_COMPARE_OFF);
}

/* Save and Discard mean nothing until something has changed, and a live Save would recompress the file for no reason. */
static void edit_panel_update_buttons(void)
{
	const bool changes = edit_has_changes_now();

	if (edit.dialog == NULL) return;
	EnableWindow(GetDlgItem(edit.dialog, ID_EDIT_SAVE), changes);
	EnableWindow(GetDlgItem(edit.dialog, ID_EDIT_CANCEL_EDITS), changes);
	EnableWindow(GetDlgItem(edit.dialog, ID_EDIT_SAVEAS), edit.has_source);
	EnableWindow(GetDlgItem(edit.dialog, IDC_EDIT_CROP), edit.has_source && edit_has_crop(&edit.edits));
}

static void edit_panel_show_values(void)
{
	size_t i;

	if (edit.dialog == NULL) return;
	for (i = 0; i < IW_EDIT_SLIDER_COUNT; ++i)
	{
		wchar_t text[32];
		const size_t n = iw_edit_slider_text((iw_edit_slider)i, iw_edit_slider_value(&edit.edits, (iw_edit_slider)i),
		                                     text, 32);

		edit_panel_set_text(edit.dialog, edit_rows[i].value, iw_wstring_make(text, n));
	}
}

/* ReadFrom: the trackbars take the values, and the readouts and buttons follow. The notifications this causes are ignored. */
static void edit_panel_read_from(void)
{
	size_t i;
	const bool was = edit.setting;

	if (edit.dialog == NULL) return;
	edit.setting = true;
	for (i = 0; i < IW_EDIT_SLIDER_COUNT; ++i)
	{
		HWND slider = GetDlgItem(edit.dialog, edit_rows[i].slider);
		const int32_t value = iw_edit_slider_value(&edit.edits, (iw_edit_slider)i);

		SendMessageW(slider, TBM_SETPOS, TRUE, (LPARAM)value);
	}
	edit_panel_show_values();
	edit_panel_update_buttons();
	edit.setting = was;
}

/* WriteTo: the trackbars' positions become the values. */
static void edit_panel_write_to(void)
{
	size_t i;

	if (edit.dialog == NULL) return;
	for (i = 0; i < IW_EDIT_SLIDER_COUNT; ++i)
	{
		HWND slider = GetDlgItem(edit.dialog, edit_rows[i].slider);
		const LRESULT position = SendMessageW(slider, TBM_GETPOS, 0, 0);

		iw_edit_slider_set(&edit.edits, (iw_edit_slider)i, (int32_t)position);
	}
}

static void edit_panel_set_info(iw_wstring name, iw_wstring info)
{
	if (edit.dialog == NULL) return;
	edit_panel_set_text(edit.dialog, IDC_EDIT_FILENAME, name);
	edit_panel_set_text(edit.dialog, IDC_EDIT_INFO, info);
}

/* ---- The canvas's state changes -------------------------------------------------------------------------------------- */

static void edit_invalidate(void)
{
	if (edit.canvas != NULL) InvalidateRect(edit.canvas, NULL, FALSE);
}

/* The readout: the size Save writes and the percentage the canvas shows. The status bar gets it on one line. */
static void edit_update_info(void)
{
	iw_arena* a = edit_scratch();
	const iw_arena_mark mark = iw_arena_save(a);
	iw_wstring info = edit_empty();
	iw_wstring name = edit_empty();

	if (edit.has_source)
	{
		/* What Save writes: the crop, or with no crop of its own the usable area (the crop bounds). */
		const iw_size shown = edit_rect_size(
			edit_has_crop(&edit.edits) ? edit.edits.crop : iw_edit_crop_bounds(&edit.edits, edit.source_size));

		info = iw_edit_readout(a, shown, edit.frame.scale);
		name = iw_path_file_name(edit_source_path());
	}
	edit_panel_set_info(name, info);

	if (iw_frame_active_view() == &edit.view)
	{
		wchar_t line[256];
		size_t n = 0;
		size_t i;

		for (i = 0; i < info.len && n + 2 < 256; ++i)
		{
			if (info.p[i] == L'\r' && i + 1 < info.len && info.p[i + 1] == L'\n')
			{
				line[n++] = L' ';
				line[n++] = L' ';
				++i;
			}
			else
			{
				line[n++] = info.p[i];
			}
		}
		line[n] = L'\0';
		iw_frame_set_status_text(iw_wstring_make(line, n));
	}
	iw_arena_restore(a, mark);
}

static void edit_on_crop_changed(void)
{
	edit_invalidate();
	edit_panel_update_buttons();
	edit_update_info();
}

/* A crop that is no longer inside the bounds (the straightening shrinks them) is pulled back in, or dropped when it is too
   small (EditView::ClampCrop). */
static void edit_clamp_crop(void)
{
	RECT bounds;
	RECT rc;

	if (!edit.has_source || !edit_has_crop(&edit.edits)) return;
	bounds = iw_edit_crop_bounds(&edit.edits, edit.source_size);
	if (!iw_rect_intersect(&rc, edit.edits.crop, bounds) || rc.right - rc.left < 8 || rc.bottom - rc.top < 8)
		memset(&edit.edits.crop, 0, sizeof edit.edits.crop);
	else edit.edits.crop = rc;
}

static void edit_on_edits_changed(void)
{
	edit_clamp_crop();
	edit_rebuild();
	edit_invalidate();
	edit_panel_update_buttons();
	edit_update_info();
}

static void edit_show_values(void)
{
	edit_panel_read_from();
	edit_on_edits_changed();
}

/* Takes the document's picture again and shows its values (EditView::Reload). */
static void edit_reload(void)
{
	edit_prepare(false);
	edit_show_values();
}

/* ---- The edit commands ----------------------------------------------------------------------------------------------- */

static void edit_discard(void)
{
	iw_edit_values_reset(&edit.edits);
	edit_reload();
}

/* Quarter turns: the crop and the perspective sliders turn with the picture (EditView::Rotate). */
static void edit_rotate(int32_t quarter_turns)
{
	iw_size size;
	int32_t turns;
	int32_t i;

	if (!edit.has_source) return;
	size = iw_edit_transformed_size(&edit.edits, edit.source_size);
	turns = ((quarter_turns % 4) + 4) % 4;
	for (i = 0; i < turns; ++i)
	{
		if (edit_has_crop(&edit.edits))
		{
			const RECT rc = edit.edits.crop;

			edit.edits.crop.left = size.cy - rc.bottom;
			edit.edits.crop.top = rc.left;
			edit.edits.crop.right = size.cy - rc.top;
			edit.edits.crop.bottom = rc.right;
		}
		{
			const int32_t perspective_h = edit.edits.perspective_h;

			edit.edits.perspective_h = -edit.edits.perspective_v;
			edit.edits.perspective_v = perspective_h;
		}
		{
			const int32_t cx = size.cx;

			size.cx = size.cy;
			size.cy = cx;
		}
	}
	edit.edits.rotate = (edit.edits.rotate + turns) % 4;
	edit_panel_read_from();
	edit_on_edits_changed();
}

/* The crop is always on the picture: this puts it back around the whole of it. */
static void edit_reset_crop(void)
{
	memset(&edit.edits.crop, 0, sizeof edit.edits.crop);
	edit_on_crop_changed();
}

static void edit_set_compare(iw_edit_compare compare)
{
	if (edit.compare == compare) return;
	edit.compare = compare;
	edit.divider = IW_EDIT_DIVIDER_START;
	edit_rebuild();
	edit_invalidate();
	edit_update_info();
}

static void edit_toggle_compare(void)
{
	const bool on = edit.compare == IW_EDIT_COMPARE_OFF;

	edit_set_compare(on ? IW_EDIT_COMPARE_SPLIT : IW_EDIT_COMPARE_OFF);
	edit_panel_show_compare(on ? 1 : 0);
}

static void edit_auto_straighten(void)
{
	if (!edit.has_source) return;
	iw_auto_straighten(&app.doc.image, &edit.edits);
	edit_panel_read_from();
	edit_on_edits_changed();
}

static void edit_auto_colour(void)
{
	if (!edit.has_source) return;
	iw_auto_colour(&app.doc.image, &edit.edits);
	edit_panel_read_from();
	edit_on_edits_changed();
}

/* Escape climbs down: the comparison is a way of looking, the crop is a piece of work, and only when neither is up does the
   frame get to leave the mode (EditView::OnEscape). */
static bool edit_escape_rung(void)
{
	if (edit.compare != IW_EDIT_COMPARE_OFF)
	{
		edit_toggle_compare();
		return true;
	}
	if (!edit_has_crop(&edit.edits)) return false;
	edit_reset_crop();
	return true;
}

/* ---- Saving ---------------------------------------------------------------------------------------------------------- */

static int edit_message(HWND owner, iw_wstring text, UINT type)
{
	return iw_ui_message(owner, text, edit_empty(), type);
}

static int edit_message_string(HWND owner, uint32_t id, UINT type)
{
	wchar_t text[1024];

	return edit_message(owner, edit_string_view(id, text, 1024), type);
}

/* The loader a Save writes the document with: the one it was saved or opened as, else the one its name gives (iw_doc.c). */
static const iw_loader* edit_save_loader(void)
{
	const iw_doc_state* doc = &app.doc;
	const iw_loader* loader = doc->saved_key.len != 0 ? iw_loader_find(doc->saved_key) : NULL;

	if (loader == NULL) loader = iw_loader_for_extension(iw_path_extension(doc->path));
	return loader;
}

/* Metadata the target format cannot keep is lost on the save, and the legacy asks first. */
static bool edit_metadata_lost(const iw_image* result, const iw_loader* loader)
{
	const bool has = result->metadata[IW_META_EXIF].len != 0 || result->metadata[IW_META_IPTC].len != 0 ||
	                 result->metadata[IW_META_XMP].len != 0;

	return has && (loader->flags & IW_LOADER_METADATA) == 0;
}

/* The in-place save needs the file the picture was read from, and the stamp of that read (CanSaveOriginal). */
static bool edit_can_save_original(void)
{
	if (!edit.has_source || !edit.source_stamp.valid || edit.source_path[0] == L'\0') return false;
	if (!edit_doc_ready()) return true;
	return iw_wstring_eq_ci(app.doc.path, edit_source_path()) &&
	       iw_file_stamp_equal(&edit.source_stamp, &app.doc.loaded_stamp);
}

/* After a save the file is the new source, so the stack starts over rather than being applied twice (EditView::Save). */
static void edit_after_save(void)
{
	iw_edit_values_reset(&edit.edits);
	edit.source_path[0] = L'\0';
	edit.has_source = false;
	edit_reload();
}

/* Save and Save As (EditView::Save with ImageState::SaveEditedImage): the edits are applied first, a Save As asks for a
   file, and the write goes through iw_edit_write. A failed write shows its own text. */
static bool edit_save_flow(HWND owner, bool save_as, iw_arena* a)
{
	iw_image result;
	iw_error error;
	iw_status status;
	iw_wstring destination = edit_empty();
	const iw_loader* loader;
	HCURSOR wait;

	iw_image_init(&result);
	wait = SetCursor(LoadCursorW(NULL, IDC_WAIT));
	status = iw_edit_result(&app.doc.image, &edit.edits, edit_scratch(), &result, &error);
	SetCursor(wait);
	if (status != IW_OK)
	{
		iw_image_free(&result);
		(void)edit_message_string(owner, IDS_FAILEDTO_SAVE, MB_ICONHAND | MB_OK);
		return false;
	}

	loader = edit_save_loader();
	if (!save_as && loader == NULL)
	{
		if (edit_message_string(owner, IDS_INVALIDSAVEFORMAT, MB_ICONQUESTION | MB_OKCANCEL) != IDOK)
		{
			iw_image_free(&result);
			return false;
		}
		save_as = true;
	}
	if (save_as)
	{
		const iw_wstring key = loader != NULL ? loader->key : edit_empty();

		if (!iw_dlg_save_file(owner, app.doc.path, key, a, &destination, &loader))
		{
			iw_image_free(&result);
			return false;
		}
	}
	if (loader != NULL && edit_metadata_lost(&result, loader) &&
	    edit_message_string(owner, IDS_DOESNOT_SUPPORT_METADATA, MB_ICONQUESTION | MB_OKCANCEL) != IDOK)
	{
		iw_image_free(&result);
		return false;
	}

	edit.saving = true;
	status = iw_edit_write(&app.doc, &result, destination, loader, &app.settings.codec, &error);
	edit.saving = false;
	if (status == IW_OK)
	{
		edit_after_save();
		return true;
	}
	if (status != IW_CANCELLED)
	{
		const iw_wstring text = error.text[0] != '\0' ? iw_utf8_to_wide(a, iw_string_cstr(error.text)) : edit_empty();

		if (text.len != 0) (void)edit_message(owner, text, MB_ICONHAND | MB_OK);
		else
			(void)edit_message(
				owner,
				IW_WSTR("The photo could not be saved. Check the destination or try Save As with a new filename."),
				MB_ICONHAND | MB_OK);
	}
	return false;
}

bool iw_edit_save(bool save_as)
{
	iw_arena a;
	bool saved;

	if (!edit.has_source) return false;
	if (!save_as && !edit_can_save_original())
	{
		(void)edit_message(
			app.ui.main,
			IW_WSTR("The edit source no longer matches the loaded file. Use Save As to keep the original unchanged."),
			MB_ICONHAND | MB_OK);
		return false;
	}
	iw_arena_init_growable(&a, 4096);
	saved = edit_save_flow(app.ui.main, save_as, &a);
	iw_arena_free(&a);
	return saved;
}

/* The Save changes prompt of the picture being edited: Yes saves, No discards, Cancel keeps the mode (QueryLeave). */
static bool edit_query_leave(iw_view* view)
{
	int answer;
	const iw_image* preview;
	bool geometry;
	bool colour;

	(void)view;
	if (!edit.has_source || !edit_has_changes_now()) return true;

	geometry = edit_has_geometry(&edit.edits);
	colour = edit_has_colour(&edit.edits);
	preview = edit.has_preview ? &edit.preview : &app.doc.image;
	answer = iw_dlg_save_changes_edit(app.ui.main, preview, iw_path_file_name(edit_source_path()), geometry, colour);
	if (answer == IDCANCEL) return false;
	if (answer == IDYES) return iw_edit_save(false);
	edit_discard();
	return true;
}

/* ---- The panel's commands and dialog --------------------------------------------------------------------------------- */

static void edit_panel_init(HWND dialog)
{
	size_t i;
	const bool was = edit.setting;

	edit.setting = true;
	for (i = 0; i < IW_EDIT_SLIDER_COUNT; ++i)
	{
		HWND slider = GetDlgItem(dialog, edit_rows[i].slider);
		int32_t min;
		int32_t max;

		iw_edit_slider_range((iw_edit_slider)i, &min, &max);
		SendMessageW(slider, TBM_SETRANGEMIN, FALSE, (LPARAM)min);
		SendMessageW(slider, TBM_SETRANGEMAX, TRUE, (LPARAM)max);
		SendMessageW(slider, TBM_SETPAGESIZE, 0, (LPARAM)((max - min) / 10));
		SendMessageW(slider, TBM_CLEARTICS, FALSE, 0);
		SendMessageW(slider, TBM_SETTIC, 0, 0);
		SendMessageW(slider, TBM_SETPOS, TRUE, 0);
	}
	{
		wchar_t text[256];

		(void)edit_string(IDS_EDIT_COMPARE_OFF, text, 256);
		SetDlgItemTextW(dialog, IDC_EDIT_COMPARE_OFF, text);
		(void)edit_string(IDS_EDIT_COMPARE_SPLIT, text, 256);
		SetDlgItemTextW(dialog, IDC_EDIT_COMPARE_SPLIT, text);
		(void)edit_string(IDS_EDIT_COMPARE_SIDE, text, 256);
		SetDlgItemTextW(dialog, IDC_EDIT_COMPARE_SIDE, text);
	}
	CheckRadioButton(dialog, IDC_EDIT_COMPARE_OFF, IDC_EDIT_COMPARE_SIDE, IDC_EDIT_COMPARE_OFF);
	edit.setting = was;
}

/* The panel's layout: positions every control for the width the pane has, and returns the height it needs. The template only
   says which controls exist, so the sliders keep their own rows at any width (CEditPanelDlg::Layout). */
typedef struct edit_layout
{
	HWND dialog;
	HDWP defer;
	bool apply;
	HDC dc;
	int32_t left;
	int32_t width;
	int32_t y;
	int32_t cx_label;
	int32_t cx_value;
	int32_t cy_text;
	int32_t cy_row;
	int32_t cy_button;
	bool stacked;
} edit_layout;

static int32_t edit_measure(const edit_layout* l, int id)
{
	wchar_t text[256];
	SIZE size = {0, 0};
	const int n = GetDlgItemTextW(l->dialog, id, text, 256);

	GetTextExtentPoint32W(l->dc, text, n, &size);
	return (int32_t)size.cx;
}

static void edit_place(edit_layout* l, int id, int32_t x, int32_t y, int32_t cx, int32_t cy)
{
	HWND item;

	if (!l->apply || l->defer == NULL) return;
	item = GetDlgItem(l->dialog, id);
	if (item != NULL) l->defer = DeferWindowPos(l->defer, item, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void edit_full_row(edit_layout* l, int id, int32_t cy_item)
{
	edit_place(l, id, l->left, l->y, l->width, cy_item);
	l->y += cy_item + IW_EDIT_PAD_Y;
}

/* A title opens a section, so the air belongs above it, not below. */
static void edit_title_row(edit_layout* l, int id)
{
	l->y += IW_EDIT_PAD_SECTION - IW_EDIT_PAD_Y;
	edit_place(l, id, l->left, l->y, l->width, l->cy_text);
	l->y += l->cy_text + IW_EDIT_PAD_Y;
}

/* Buttons share a row while their captions fit; below that they take fewer per row rather than being clipped. */
static void edit_button_row(edit_layout* l, int id1, int id2, int id3)
{
	const int ids[3] = {id1, id2, id3};
	const int n = id3 == 0 ? 2 : 3;
	int32_t caption = 0;
	int per_row;
	int i;

	for (i = 0; i < n; ++i)
	{
		const int32_t measured = edit_measure(l, ids[i]);

		if (measured > caption) caption = measured;
	}
	per_row = n;
	while (per_row > 1 && (l->width - IW_EDIT_PAD * (per_row - 1)) / per_row < caption + 10) per_row--;

	for (i = 0; i < n; i += per_row)
	{
		const int this_row = per_row < n - i ? per_row : n - i;
		const int32_t one = (l->width - IW_EDIT_PAD * (this_row - 1)) / this_row;
		int j;

		for (j = 0; j < this_row; ++j)
		{
			const int32_t x = l->left + (one + IW_EDIT_PAD) * j;
			const int32_t cx = j == this_row - 1 ? l->width - (one + IW_EDIT_PAD) * j : one;

			edit_place(l, ids[i + j], x, l->y, cx, l->cy_button);
		}
		l->y += l->cy_button + IW_EDIT_PAD_Y;
	}
}

static void edit_slider_row(edit_layout* l, size_t row)
{
	const int label = edit_rows[row].label;
	const int slider = edit_rows[row].slider;
	const int value = edit_rows[row].value;

	if (l->stacked)
	{
		edit_place(l, label, l->left, l->y, l->width - l->cx_value - IW_EDIT_PAD, l->cy_text);
		edit_place(l, value, l->left + l->width - l->cx_value, l->y, l->cx_value, l->cy_text);
		l->y += l->cy_text + 3;
		edit_place(l, slider, l->left, l->y, l->width, l->cy_row);
		l->y += l->cy_row + IW_EDIT_PAD_Y;
		return;
	}

	{
		const int32_t cx_slider = l->width - l->cx_label - IW_EDIT_PAD - l->cx_value - IW_EDIT_PAD;
		const int32_t dy = (l->cy_row - l->cy_text) / 2;

		edit_place(l, label, l->left, l->y + dy, l->cx_label, l->cy_text);
		edit_place(l, slider, l->left + l->cx_label + IW_EDIT_PAD, l->y, cx_slider, l->cy_row);
		edit_place(l, value, l->left + l->width - l->cx_value, l->y + dy, l->cx_value, l->cy_text);
		l->y += l->cy_row + IW_EDIT_PAD_Y / 2;
	}
}

static int32_t edit_panel_layout(HWND dialog, int32_t cx, bool apply)
{
	edit_layout l;
	TEXTMETRICW tm;
	SIZE sample = {0, 0};
	HFONT font;
	HGDIOBJ old;
	int32_t cx_label = 0;
	size_t i;

	if (dialog == NULL) return 0;
	memset(&l, 0, sizeof l);
	l.dialog = dialog;
	l.apply = apply;
	l.dc = GetDC(dialog);
	if (l.dc == NULL) return 0;

	font = (HFONT)SendMessageW(dialog, WM_GETFONT, 0, 0);
	old = SelectObject(l.dc, font != NULL ? (HGDIOBJ)font : GetStockObject(DEFAULT_GUI_FONT));
	GetTextMetricsW(l.dc, &tm);
	for (i = 0; i < IW_EDIT_SLIDER_COUNT; ++i)
	{
		const int32_t measured = edit_measure(&l, edit_rows[i].label);

		if (measured > cx_label) cx_label = measured;
	}
	GetTextExtentPoint32W(l.dc, L"-100.0", 6, &sample);

	l.cx_label = cx_label;
	l.cy_text = tm.tmHeight;
	l.cy_row = max(l.cy_text + 10, 24);
	l.cy_button = max(l.cy_text + 14, 28);
	l.left = IW_EDIT_PAD;
	l.width = max(60, cx - IW_EDIT_PAD * 2);
	l.cx_value = min((int32_t)sample.cx + 4, l.width / 4);
	/* Below this the label, the slider and the value cannot share a line, so the slider moves to its own row. */
	l.stacked = l.width < cx_label + l.cx_value + 90;
	l.defer = apply ? BeginDeferWindowPos(64) : NULL;
	l.y = IW_EDIT_PAD;

	edit_full_row(&l, IDC_EDIT_FILENAME, l.cy_text);
	edit_button_row(&l, ID_EDIT_SAVE, ID_EDIT_SAVEAS, ID_EDIT_CANCEL_EDITS);
	edit_full_row(&l, IDC_EDIT_INFO, l.cy_text * 2 + 2);

	edit_title_row(&l, IDC_EDIT_TITLE_COMPARE);
	edit_button_row(&l, IDC_EDIT_COMPARE_OFF, IDC_EDIT_COMPARE_SPLIT, IDC_EDIT_COMPARE_SIDE);

	edit_title_row(&l, IDC_EDIT_TITLE_GEOMETRY);
	edit_button_row(&l, IDC_EDIT_CROP, IDC_EDIT_ROTATE_LEFT, IDC_EDIT_ROTATE_RIGHT);
	for (i = 0; i < 3; ++i) edit_slider_row(&l, i);

	l.y += IW_EDIT_PAD_Y / 2;
	edit_button_row(&l, IDC_EDIT_AUTO_STRAIGHTEN, IDC_EDIT_RESET_GEOMETRY, 0);

	edit_title_row(&l, IDC_EDIT_TITLE_COLOR);
	for (i = 3; i < IW_EDIT_SLIDER_COUNT; ++i) edit_slider_row(&l, i);

	l.y += IW_EDIT_PAD_Y / 2;
	edit_button_row(&l, IDC_EDIT_AUTO_COLOR, IDC_EDIT_RESET_COLOR, 0);

	/* Only now: the buttons were measured in the panel's font, which is still selected. */
	SelectObject(l.dc, old);
	if (l.defer != NULL) EndDeferWindowPos(l.defer);
	ReleaseDC(dialog, l.dc);
	if (apply) InvalidateRect(dialog, NULL, FALSE);
	return l.y + IW_EDIT_PAD_Y;
}

/* The panel's height changed: the scroller lays the dialog out at the new height (EditView::PanelHeightChanged). */
static void edit_panel_do_size(void);

static void edit_panel_height_changed(int32_t height)
{
	if (edit.panel == NULL || edit.panel_height == height) return;
	edit.panel_height = height;
	edit_panel_do_size();
}

/* The scroller's offset: the dialog moves up by it, and is kept inside the content (CDialogScroll::SetScrollOffset). */
static void edit_panel_scroll_to(int32_t offset)
{
	RECT rc;
	int32_t cy;
	int32_t content;

	if (edit.panel == NULL || edit.dialog == NULL) return;
	GetClientRect(edit.panel, &rc);
	cy = rc.bottom - rc.top;
	content = edit.panel_height > cy ? edit.panel_height : cy;
	offset = edit_clamp(offset, 0, content - cy);
	if (offset == edit.panel_offset) return;
	edit.panel_offset = offset;
	SetScrollPos(edit.panel, SB_VERT, offset, TRUE);
	SetWindowPos(edit.dialog, NULL, 0, -offset, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The scroll bar shows when the content is taller than the viewport, and the dialog takes the width the bar leaves
   (CDialogScroll::DoSize). */
static void edit_panel_do_size(void)
{
	RECT rc;
	SCROLLINFO info;
	int32_t cy;
	int32_t content;

	if (edit.panel == NULL || edit.dialog == NULL) return;
	GetClientRect(edit.panel, &rc);
	cy = rc.bottom - rc.top;
	if (cy <= 0) return;

	content = edit.panel_height;
	if (content < cy)
	{
		content = cy;
		edit.panel_offset = 0;
	}
	else if (content - edit.panel_offset < cy)
	{
		edit.panel_offset = content - cy;
	}

	ShowScrollBar(edit.panel, SB_VERT, content > cy ? TRUE : FALSE);
	GetClientRect(edit.panel, &rc);
	memset(&info, 0, sizeof info);
	info.cbSize = sizeof info;
	info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
	info.nMin = 0;
	info.nMax = content - 1;
	info.nPage = (UINT)cy;
	info.nPos = edit.panel_offset;
	SetScrollInfo(edit.panel, SB_VERT, &info, TRUE);
	SetWindowPos(edit.dialog, NULL, 0, -edit.panel_offset, rc.right - rc.left, content, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void edit_panel_vscroll(WPARAM wparam)
{
	RECT rc;
	SCROLLINFO info;
	int32_t position = edit.panel_offset;
	int32_t cy;

	GetClientRect(edit.panel, &rc);
	cy = rc.bottom - rc.top;
	switch (LOWORD(wparam))
	{
	case SB_LINEUP: position -= IW_EDIT_LINE_STEP; break;
	case SB_LINEDOWN: position += IW_EDIT_LINE_STEP; break;
	case SB_PAGEUP: position -= cy; break;
	case SB_PAGEDOWN: position += cy; break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION:
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.fMask = SIF_TRACKPOS;
		GetScrollInfo(edit.panel, SB_VERT, &info);
		position = info.nTrackPos;
		break;
	case SB_TOP: position = 0; break;
	case SB_BOTTOM: position = edit.panel_height; break;
	default: return;
	}
	edit_panel_scroll_to(position);
}

static void edit_panel_wheel(WPARAM wparam)
{
	const int32_t delta = GET_WHEEL_DELTA_WPARAM(wparam);

	edit_panel_scroll_to(edit.panel_offset - delta * IW_EDIT_LINE_STEP * IW_EDIT_WHEEL_LINES / WHEEL_DELTA);
}

/* Keeps the control with the focus in view, for the keys that move it (CDialogScroll::MakeItemVisible). */
static void edit_panel_show_focus(void)
{
	const HWND focus = GetFocus();
	RECT item;
	RECT client;
	int32_t y = 0;

	if (focus == NULL || edit.panel == NULL || !IsChild(edit.dialog, focus)) return;
	GetWindowRect(focus, &item);
	MapWindowPoints(NULL, edit.panel, (POINT*)&item, 2);
	GetClientRect(edit.panel, &client);
	if (item.top < 0 || item.bottom - item.top >= client.bottom - client.top) y = item.top;
	else if (item.bottom > client.bottom) y = item.bottom - client.bottom;
	if (y != 0) edit_panel_scroll_to(edit.panel_offset + y);
}

/* A slider moved: the values follow, unless the panel itself is writing its controls. */
static void edit_panel_slider_moved(void)
{
	if (edit.setting || edit.dialog == NULL) return;
	edit_panel_write_to();
	edit_panel_show_values();
	edit_on_edits_changed();
}

static void edit_panel_compare(int id)
{
	if (edit.setting) return;
	edit_set_compare(id == IDC_EDIT_COMPARE_SPLIT  ? IW_EDIT_COMPARE_SPLIT
	                 : id == IDC_EDIT_COMPARE_SIDE ? IW_EDIT_COMPARE_SIDE
	                                               : IW_EDIT_COMPARE_OFF);
}

/* The panel's buttons and compare radio buttons. False for any other control. */
static bool edit_panel_command(int id)
{
	switch (id)
	{
	case IDC_EDIT_COMPARE_OFF:
	case IDC_EDIT_COMPARE_SPLIT:
	case IDC_EDIT_COMPARE_SIDE: edit_panel_compare(id); return true;
	case IDC_EDIT_ROTATE_LEFT: edit_rotate(-1); return true;
	case IDC_EDIT_ROTATE_RIGHT: edit_rotate(1); return true;
	case IDC_EDIT_AUTO_STRAIGHTEN: edit_auto_straighten(); return true;
	case IDC_EDIT_AUTO_COLOR: edit_auto_colour(); return true;
	case IDC_EDIT_CROP: edit_reset_crop(); return true;
	case ID_EDIT_SAVE: (void)iw_edit_save(false); return true;
	case ID_EDIT_SAVEAS: (void)iw_edit_save(true); return true;
	case ID_EDIT_CANCEL_EDITS: edit_discard(); return true;
	case IDC_EDIT_RESET_GEOMETRY:
		edit_reset_geometry(&edit.edits);
		edit_panel_read_from();
		edit_on_edits_changed();
		return true;
	case IDC_EDIT_RESET_COLOR:
		edit_reset_colour(&edit.edits);
		edit_panel_read_from();
		edit_on_edits_changed();
		return true;
	default: return false;
	}
}

static INT_PTR CALLBACK edit_dialog_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_INITDIALOG: edit_panel_init(dialog); return FALSE;
	case WM_SIZE: edit_panel_height_changed(edit_panel_layout(dialog, (int32_t)LOWORD(lparam), true)); return FALSE;
	case WM_HSCROLL: edit_panel_slider_moved(); return TRUE;
	case WM_COMMAND:
		if (HIWORD(wparam) == BN_CLICKED && edit_panel_command((int)LOWORD(wparam))) return TRUE;
		return FALSE;
	default: return FALSE;
	}
}

static LRESULT CALLBACK edit_panel_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE:
		edit.panel = hwnd;
		edit.dialog = CreateDialogParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_EDIT_PANEL), hwnd,
		                                 edit_dialog_proc, 0);
		if (edit.dialog == NULL)
		{
			edit.panel = NULL;
			return -1;
		}
		ShowWindow(edit.dialog, SW_SHOW);
		return 0;
	case WM_SIZE: edit_panel_do_size(); return 0;
	case WM_VSCROLL: edit_panel_vscroll(wparam); return 0;
	case WM_MOUSEWHEEL: edit_panel_wheel(wparam); return 0;
	case WM_ERASEBKGND: return 1;
	default: break;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

/* ---- The canvas's input ---------------------------------------------------------------------------------------------- */

static void edit_canvas_button_down(HWND canvas, LPARAM lparam)
{
	const POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
	iw_edit_geometry g;

	if (!edit.has_preview) return;
	SetFocus(canvas);
	g = edit_geometry();
	edit.grab = iw_edit_hit_test(&g, pt);
	if (edit.grab == IW_EDIT_GRAB_NONE) return;

	edit.dragging = false;
	edit.grab_client = pt;
	edit.grab_start = edit_effective_crop(&g);
	SetCapture(canvas);
}

static void edit_canvas_mouse_move(HWND canvas, WPARAM wparam, LPARAM lparam)
{
	const POINT now = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
	const iw_edit_geometry g = edit_geometry();
	RECT crop;
	bool first;

	if (edit.grab == IW_EDIT_GRAB_NONE || GetCapture() != canvas) return;
	if ((wparam & MK_LBUTTON) == 0)
	{
		ReleaseCapture();
		return;
	}
	if (!edit.dragging && !iw_edit_drag_begins(edit.grab_client, now)) return;

	first = !edit.dragging;
	edit.dragging = true;
	if (edit.grab == IW_EDIT_GRAB_DIVIDER)
	{
		const int32_t width = edit_rect_size(edit.frame.preview).cx;

		if (width > 0)
		{
			edit.divider = edit_clamp(iw_mul_div(now.x - edit.frame.preview.left, 100, width), 0, 100);
			edit_invalidate();
		}
		return;
	}
	if (!iw_edit_drag_crop(&g, edit.grab, edit.grab_start, edit.grab_client, now, &crop)) return;

	edit.edits.crop = crop;
	edit_on_crop_changed();
	if (first) edit_invalidate();
}

static void edit_canvas_button_up(HWND canvas)
{
	if (edit.grab == IW_EDIT_GRAB_NONE) return;

	edit.grab = IW_EDIT_GRAB_NONE;
	edit.dragging = false;
	if (GetCapture() == canvas) ReleaseCapture();
	/* The guides are only drawn while a drag is in progress. */
	InvalidateRect(canvas, NULL, FALSE);
}

static bool edit_canvas_key(WPARAM key)
{
	const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
	const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
	RECT crop;
	iw_edit_geometry g;

	if (!edit.has_preview) return false;
	g = edit_geometry();
	crop = edit_effective_crop(&g);
	if (!iw_edit_key_crop(&crop, edit.bounds, key, shift, ctrl)) return false;
	edit.edits.crop = crop;
	edit_on_crop_changed();
	return true;
}

static bool edit_canvas_cursor(HWND canvas)
{
	POINT pt;
	const iw_edit_geometry g = edit_geometry();
	iw_edit_grab grab;
	LPCWSTR cursor;

	GetCursorPos(&pt);
	ScreenToClient(canvas, &pt);
	grab = edit.grab != IW_EDIT_GRAB_NONE ? edit.grab : iw_edit_hit_test(&g, pt);
	switch (grab)
	{
	case IW_EDIT_GRAB_TOP_LEFT:
	case IW_EDIT_GRAB_BOTTOM_RIGHT: cursor = IDC_SIZENWSE; break;
	case IW_EDIT_GRAB_TOP_RIGHT:
	case IW_EDIT_GRAB_BOTTOM_LEFT: cursor = IDC_SIZENESW; break;
	case IW_EDIT_GRAB_TOP:
	case IW_EDIT_GRAB_BOTTOM: cursor = IDC_SIZENS; break;
	case IW_EDIT_GRAB_LEFT:
	case IW_EDIT_GRAB_RIGHT:
	case IW_EDIT_GRAB_DIVIDER: cursor = IDC_SIZEWE; break;
	case IW_EDIT_GRAB_MOVE: cursor = IDC_SIZEALL; break;
	default: cursor = IDC_ARROW; break;
	}
	SetCursor(LoadCursorW(NULL, cursor));
	return true;
}

static LRESULT CALLBACK edit_canvas_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_ERASEBKGND: return 1;
	case WM_PAINT: edit_canvas_paint(hwnd); return 0;
	case WM_SIZE:
		edit_rebuild();
		edit_update_info();
		return 0;
	case WM_LBUTTONDOWN: edit_canvas_button_down(hwnd, lparam); return 0;
	case WM_LBUTTONUP: edit_canvas_button_up(hwnd); return 0;
	case WM_MOUSEMOVE: edit_canvas_mouse_move(hwnd, wparam, lparam); return 0;
	case WM_CAPTURECHANGED:
		edit.grab = IW_EDIT_GRAB_NONE;
		edit.dragging = false;
		return 0;
	case WM_KEYDOWN:
		if (edit_canvas_key(wparam)) return 0;
		break;
	case WM_SETCURSOR:
		if ((HWND)wparam == hwnd && LOWORD(lparam) == HTCLIENT && edit_canvas_cursor(hwnd)) return 1;
		break;
	default: break;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

/* ---- The view's windows ---------------------------------------------------------------------------------------------- */

/* Positions the canvas, the splitter bar and the panel: the canvas takes the split's share of the width, less the bar. */
static void edit_arrange(HWND root)
{
	RECT rc;
	const int32_t bar = iw_splitter_bar_size(true);
	int32_t width;
	int32_t height;
	int32_t left;
	int32_t right;

	GetClientRect(root, &rc);
	width = rc.right - rc.left;
	height = rc.bottom - rc.top;
	left = iw_splitter_bar_position(edit.split, width, bar);
	right = width - left - bar;
	if (right < 0) right = 0;

	if (edit.canvas != NULL) SetWindowPos(edit.canvas, NULL, 0, 0, left, height, SWP_NOZORDER | SWP_NOACTIVATE);
	if (edit.splitter != NULL) SetWindowPos(edit.splitter, NULL, left, 0, bar, height, SWP_NOZORDER | SWP_NOACTIVATE);
	if (edit.panel != NULL) SetWindowPos(edit.panel, NULL, left + bar, 0, right, height, SWP_NOZORDER | SWP_NOACTIVATE);
}

static bool edit_create_children(HWND root)
{
	const bool framed = app.rel != NULL && app.rel->pane_style == IW_PANE_STYLE_FRAMED;
	const DWORD edge = framed ? WS_EX_CLIENTEDGE : 0;
	HINSTANCE instance = GetModuleHandleW(NULL);

	edit.canvas = CreateWindowExW(edge, IW_EDIT_CANVAS_CLASS, L"",
	                              WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0, root, NULL,
	                              instance, NULL);
	if (edit.canvas == NULL) return false;

	edit.panel = CreateWindowExW(edge | WS_EX_CONTROLPARENT, IW_EDIT_PANEL_CLASS, L"",
	                             WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_VSCROLL, 0, 0, 0, 0,
	                             root, NULL, instance, NULL);
	if (edit.panel == NULL) return false;

	edit.panel_height = edit_panel_layout(edit.dialog, IW_EDIT_PANEL_WIDTH, false);
	edit.split = edit_clamp(app.settings.edit_splitter_pos, 0, IW_SPLITTER_MAX);
	/* The splitter is the one window the view can work without: a view with no bar still shows both panes. */
	edit.splitter = iw_splitter_create(root);
	return true;
}

static void edit_forget_children(void)
{
	edit.canvas = NULL;
	edit.panel = NULL;
	edit.dialog = NULL;
	edit.splitter = NULL;
}

static LRESULT CALLBACK edit_root_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE:
		if (edit_create_children(hwnd)) return 0;
		edit_forget_children();
		return -1;
	case WM_ERASEBKGND: return 1;
	case WM_SIZE:
		if (wparam != SIZE_MINIMIZED) edit_arrange(hwnd);
		return 0;
	case IW_WM_SPLIT_DRAG:
		/* The splitter reports the canvas's share of the width, which the layout keeps. */
		edit.split = edit_clamp((int32_t)wparam, 0, IW_SPLITTER_MAX);
		edit_arrange(hwnd);
		return 0;
	default: break;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

static bool edit_register(const wchar_t* name, WNDPROC proc, UINT style)
{
	WNDCLASSEXW wc;

	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = style;
	wc.lpfnWndProc = proc;
	wc.hInstance = GetModuleHandleW(NULL);
	wc.lpszClassName = name;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
	return true;
}

static bool edit_register_classes(void)
{
	return edit_register(IW_EDIT_VIEW_CLASS, edit_root_proc, CS_HREDRAW | CS_VREDRAW) &&
	       edit_register(IW_EDIT_CANVAS_CLASS, edit_canvas_proc, CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS) &&
	       edit_register(IW_EDIT_PANEL_CLASS, edit_panel_proc, CS_HREDRAW);
}

/* ---- The view interface --------------------------------------------------------------------------------------------- */

static HWND edit_activate(iw_view* view, HWND parent)
{
	(void)view;
	if (edit.root == NULL)
	{
		edit.root = CreateWindowExW(0, IW_EDIT_VIEW_CLASS, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0,
		                            0, parent, NULL, GetModuleHandleW(NULL), NULL);
		if (edit.root == NULL)
		{
			iw_log_error(&app.log, IW_WSTR("The photo edit view could not be created."));
			return NULL;
		}
	}
	edit_reload();
	ShowWindow(edit.root, SW_SHOW);
	if (edit.canvas != NULL) SetFocus(edit.canvas);
	return edit.root;
}

static void edit_deactivate(iw_view* view)
{
	(void)view;
	if (edit.root != NULL) ShowWindow(edit.root, SW_HIDE);
	edit_release_pictures();
}

static bool edit_can_show_toolbar(const iw_view* view, iw_chrome_item item)
{
	(void)view;
	return item == IW_CHROME_TOOLBAR_EDIT || item == IW_CHROME_COMMAND_BAR || item == IW_CHROME_LOGO;
}

static bool edit_can_edit_images(const iw_view* view)
{
	(void)view;
	return true;
}

static bool edit_escape(iw_view* view)
{
	(void)view;
	return edit_escape_rung();
}

static void edit_on_timer(iw_view* view)
{
	(void)view;
}

static bool edit_pre_translate(iw_view* view, MSG* msg)
{
	(void)view;
	if (edit.dialog == NULL || !IsWindowVisible(edit.dialog)) return false;
	if (GetFocus() != edit.dialog && !IsChild(edit.dialog, GetFocus())) return false;
	if (!IsDialogMessageW(edit.dialog, msg)) return false;
	if (msg->message == WM_KEYDOWN) edit_panel_show_focus();
	return true;
}

static bool edit_invoke(iw_view* view, uint32_t id)
{
	(void)view;
	switch (id)
	{
	case ID_EDIT_SAVE: (void)iw_edit_save(false); return true;
	case ID_EDIT_SAVEAS: (void)iw_edit_save(true); return true;
	case ID_EDIT_CANCEL_EDITS: edit_discard(); return true;
	case ID_EDIT_ROTATELEFT: edit_rotate(-1); return true;
	case ID_EDIT_ROTATERIGHT: edit_rotate(1); return true;
	case ID_EDIT_CROP: edit_reset_crop(); return true;
	case ID_EDIT_COMPARE: edit_toggle_compare(); return true;
	default: return false;
	}
}

static bool edit_command_state(iw_view* view, uint32_t id, bool* enabled, bool* checked)
{
	(void)view;
	switch (id)
	{
	case ID_EDIT_SAVE: *enabled = edit.has_source && edit_has_changes_now(); return true;
	case ID_EDIT_SAVEAS:
	case ID_EDIT_ROTATELEFT:
	case ID_EDIT_ROTATERIGHT: *enabled = edit.has_source; return true;
	case ID_EDIT_CROP: *enabled = edit.has_source && edit_has_crop(&edit.edits); return true;
	case ID_EDIT_COMPARE:
		*enabled = edit.has_source;
		*checked = edit.compare != IW_EDIT_COMPARE_OFF;
		return true;
	case ID_EDIT_CANCEL_EDITS: *enabled = edit_has_changes_now(); return true;
	default: return false;
	}
}

static void edit_on_options_changed(iw_view* view)
{
	(void)view;
}

static void edit_on_new_image(iw_view* view, bool scroll_to_centre)
{
	(void)view;
	(void)scroll_to_centre;
	if (!edit.saving && edit.root != NULL && IsWindowVisible(edit.root)) edit_reload();
}

static HWND edit_image_window(const iw_view* view)
{
	(void)view;
	return edit.canvas;
}

static void edit_after_copy(iw_view* view, bool move)
{
	(void)view;
	(void)move;
}

static iw_status edit_selected_paths(iw_view* view, iw_arena* a, iw_wstring* out)
{
	(void)view;
	(void)a;
	*out = edit_empty();
	return IW_OK;
}

static void edit_load_settings(iw_view* view)
{
	(void)view;
	edit.split = edit_clamp(app.settings.edit_splitter_pos, 0, IW_SPLITTER_MAX);
}

/* SaveDefaultSettings: the canvas's share of the width, as the legacy's proportional position. */
static void edit_save_settings(iw_view* view)
{
	(void)view;
	if (edit.root != NULL)
	{
		RECT rc;
		const int32_t bar = iw_splitter_bar_size(true);
		int32_t width;
		int32_t left;

		GetClientRect(edit.root, &rc);
		width = rc.right - rc.left;
		left = iw_splitter_bar_position(edit.split, width, bar);
		app.settings.edit_splitter_pos = iw_splitter_proportion(left, width, bar);
	}
	else
	{
		app.settings.edit_splitter_pos = edit.split;
	}
}

static void edit_full_screen_changed(iw_view* view, bool full_screen)
{
	(void)view;
	(void)full_screen;
}

static void edit_thumbnails_changed(iw_view* view)
{
	(void)view;
}

static void edit_thumbnail_size_changed(iw_view* view)
{
	(void)view;
}

static void edit_start_searching(iw_view* view)
{
	(void)view;
}

static void edit_begin_fade(iw_view* view, int32_t steps)
{
	(void)view;
	(void)steps;
}

static bool edit_save_new_image(iw_view* view, const iw_image* image)
{
	(void)view;
	(void)image;
	return false;
}

static void edit_image_loaded(iw_view* view, iw_load_request* request)
{
	(void)view;
	(void)request;
}

static bool edit_thumbnail_mode(const iw_view* view)
{
	(void)view;
	return false;
}

static void edit_control_key(iw_view* view)
{
	(void)view;
}

static void edit_open_focus_item(iw_view* view)
{
	(void)view;
}

static const iw_view_ops edit_ops = {
	.activate = edit_activate,
	.deactivate = edit_deactivate,
	.can_show_toolbar = edit_can_show_toolbar,
	.can_edit_images = edit_can_edit_images,
	.query_leave = edit_query_leave,
	.escape = edit_escape,
	.on_timer = edit_on_timer,
	.pre_translate = edit_pre_translate,
	.invoke = edit_invoke,
	.command_state = edit_command_state,
	.on_options_changed = edit_on_options_changed,
	.on_new_image = edit_on_new_image,
	.image_window = edit_image_window,
	.after_copy = edit_after_copy,
	.selected_paths = edit_selected_paths,
	.load_settings = edit_load_settings,
	.save_settings = edit_save_settings,
	.full_screen_changed = edit_full_screen_changed,
	.thumbnails_changed = edit_thumbnails_changed,
	.thumbnail_size_changed = edit_thumbnail_size_changed,
	.start_searching = edit_start_searching,
	.begin_fade = edit_begin_fade,
	.save_new_image = edit_save_new_image,
	.image_loaded = edit_image_loaded,
	.thumbnail_mode = edit_thumbnail_mode,
	.control_key = edit_control_key,
	.open_focus_item = edit_open_focus_item,
};

/* ---- Entry points ---------------------------------------------------------------------------------------------------- */

iw_status iw_edit_view_attach(HWND frame)
{
	(void)frame;
	if (!edit.attached)
	{
		if (!edit_register_classes()) return IW_FAILED;
		iw_image_init(&edit.preview);
		iw_image_init(&edit.scaled);
		iw_image_init(&edit.before);
		edit.view.ops = &edit_ops;
		edit.attached = true;
	}
	iw_ui_register_view(IW_VIEW_EDIT, &edit.view);
	return IW_OK;
}

bool iw_edit_open(void)
{
	if (!edit_prepare(true)) return false;
	edit_show_values();
	return true;
}
