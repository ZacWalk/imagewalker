/* ImageWalker 2.0, 2.2 and 2.3 in C: the image pane, the window that shows one picture, or a collage or a comparison of
   the selection.

   The pane is the image side of the normal view (iw_normal_view.c, WP8). The normal view creates the pane under its root,
   sizes and places it, and forwards the view interface's image calls to the entries below. The pane owns its paint, its
   zoom and scroll (the legacy's CImageWindowImpl), the mouse tools, the keys that step and zoom, the collage and the
   comparison, the text shown when the focused item is not a picture, and the release's controls: the gutter of 2.0 and 2.2
   (iw_image_gutter.c), or the controls strip, navigator and info panel of 2.3 (iw_image_controls.c, iw_frames*.c).

   The zoom is iw_zoom (iw_image.h, WP4). The pane keeps the readout, the parse of a typed scale and the wheel's steps.
   The image commands are the pane's: ID_SCALE_*, copy, the description's detail levels, save, save as and undo of the
   shown picture. The file commands (copy to, move to, delete, rotate) are the folder's (WP8), and so is save_new_image
   (the paste of a clipboard picture as a new file).

   Memory. The pane is one static struct, defined once in iw_image_pane.c; nothing in it is allocated by itself. Its
   strings are in the pane's own arena, replaced whole when the text changes. The collage cells hold a copy of each
   selected item's thumbnail, made when the selection changes and freed when it changes again. The comparison's two
   decoded pictures are freed when the selection leaves two pictures. The render surface is one DIB section, made again
   only when a paint needs a larger or differently shaped clip. */

#ifndef IW_IMAGE_PANE_H
#define IW_IMAGE_PANE_H

#include "iw_base.h"
#include "iw_folder.h"
#include "iw_image.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

/* The collage holds at most this many items: the legacy's selection limit for the image pane. */
#define IW_PANE_MAX_CELLS 24

#ifdef __cplusplus
extern "C"
{
#endif

/* Registers the pane's class on first use and creates its window under parent (WS_CHILD, visible, clipping its children).
   The release's controls are created as its children. Returns null when the window or its controls could not be made. The
   caller sizes and places the window. */
HWND iw_image_pane_create(HWND parent);
/* The pane's window, or null before it is created and after it is destroyed. */
HWND iw_image_pane_window(void);
iw_size iw_image_pane_preview_target(bool* allow_reduced);
bool iw_image_pane_require_full(void);

/* The picture on show has changed (the legacy OnNewImage): its zoom is applied again, and the scroll position is centred
   when scroll_to_centre is set. The pane's frames are reset. */
void iw_image_pane_on_new_image(bool scroll_to_centre);
void iw_image_pane_live_resize(bool active);
/* The normal view is shown again (OnActivate) or hidden (OnDeactivate). The pane keeps its state either way. */
void iw_image_pane_on_activate(void);
void iw_image_pane_on_deactivate(void);
/* The frame's 50 ms timer, while the frame is visible: the animation's frames, the cursor's auto-hide, the fade and the
   comparison's settling. */
void iw_image_pane_on_timer(void);
/* The description and detail options changed (the legacy OnOptionsChanged): the pane repaints and its frames are reset. */
void iw_image_pane_on_options_changed(void);
/* The folder's selection changed (the legacy UpdateSelection): the pane shows the one picture, a collage of the selection,
   or a comparison of two pictures. */
void iw_image_pane_on_selection_changed(void);
/* The folder's thumbnails moved on (the legacy OnThumbsLoaded): the collage cells that had none take their thumbnails. */
void iw_image_pane_on_thumbnails_changed(void);
/* The viewer's completion, already checked against its generation. The pane moves request->image into the document (through
   iw_doc_open), shows it, and reports a failure. The caller owns request and frees it after this call. */
void iw_image_pane_on_image_loaded(iw_load_request* request);
/* Captures what is on screen so the picture about to be replaced fades out over the new one, in steps ticks (5 by default,
   2 for a picture that replaces its placeholder). Nothing is captured when the release's UseEffects setting is off. */
void iw_image_pane_begin_fade(int32_t steps);
/* The text shown instead of a picture when the focused item is not one (the legacy SetNoPreview). An empty title clears it. */
void iw_image_pane_set_no_preview(iw_wstring title, iw_wstring detail);
/* Full screen was entered or left: the pane's frames and cursor follow it (the legacy OnFullScreenChanged). */
void iw_image_pane_full_screen_changed(bool full_screen);
/* The Ctrl key went down or up: the frames restart their animation (the legacy ResetFrames). */
void iw_image_pane_control_key(void);

/* The key ladder's message filter for the pane: true when the pane used the message (the legacy PreTranslateMessage). */
bool iw_image_pane_pre_translate(MSG* msg);
/* One rung of the Escape ladder: true when the pane ended a comparison split. */
bool iw_image_pane_escape(void);
/* A command the pane owns: true when carried out (the legacy InvokeImageCommand). The image commands that open a dialog of
   another package are not claimed here (the Metadata mode is a frame command). */
bool iw_image_pane_invoke(uint32_t id);
void iw_image_pane_refresh_metadata(void);
void iw_image_pane_set_dpi(void);
/* The state of a command the pane owns: true when it answers, with enabled and checked (GetImageCommandState). */
bool iw_image_pane_command_state(uint32_t id, bool* enabled, bool* checked);

/* The zoom from the settings: Settings\Normal Scale, read as the readout parses it, and written back as its text. */
void iw_image_pane_load_settings(void);
void iw_image_pane_save_settings(void);
/* The readout text of the zoom: "Fit", "Fill", "Up", "Down" or "n%" (GetScaleText). The text is in the pane's own buffer and is
   valid until the next call. */
iw_wstring iw_image_pane_scale_text(void);
/* Sets the zoom from a typed or stored text (Scale::Parse): "Fill", "Fit", "Up", "Down" by case-insensitive substring, then
   "n:m", then a leading integer, clamped to 1 to 1000 percent. Returns true when the zoom changed. */
bool iw_image_pane_parse_scale(iw_wstring text);

/* The pure parts of the pane, which the tests check without a window (the legacy's Scale::Parse and SetScrollSizes arithmetic).
   fill, fit, up and down are the words the parse looks for: the string table's IDS_FILL, IDS_FIT, IDS_UP and IDS_DOWN. */
bool iw_zoom_parse_text(iw_zoom* zoom, iw_wstring text, iw_wstring fill, iw_wstring fit, iw_wstring up, iw_wstring down);

/* The drawn size, the origin and the scroll of a picture of image in display (the image rectangle), with the zoom and the window's
   size. center centres the picture when it is smaller than the display; otherwise the previous scroll is kept, clamped. */
typedef struct iw_pane_geometry
{
	iw_size drawn;   /* the picture's size on screen */
	POINT origin;    /* where the picture's canvas starts, the legacy's _pointOffset */
	POINT scroll;    /* the scroll offset, the legacy's _pointScroll */
	iw_size canvas;  /* the canvas: the origin plus the drawn size, the legacy's _sizeAll */
} iw_pane_geometry;

void iw_pane_geometry_compute(const iw_zoom* zoom, iw_size image, RECT display, iw_size client, iw_size window, bool center,
                              POINT previous_scroll, iw_pane_geometry* out);
/* ScrollTo's clamp: each axis within [0, canvas - client], and 0 when the canvas is not larger than the viewport. */
POINT iw_pane_clamp_scroll(POINT point, iw_size canvas, iw_size client);
/* The value held between low and high (the legacy's Clamp for integers). */
int32_t iw_pane_clamp(int32_t value, int32_t low, int32_t high);
/* The comparison's rule (CompareAspectsMatch): two pictures take the split when their shapes match within 6 percent. Both sides
   of both sizes must be at least 1. */
bool iw_pane_aspects_match(iw_size a, iw_size b);
/* The collage's cell rectangles for dims in view, from iw_layout_collage (the legacy's LayoutCollage). An item with no size is laid
   out as 4 by 3. Returns the number of cells, which is count up to 24. */
size_t iw_pane_layout_cells(const iw_size* dims, size_t count, RECT view, RECT* cells);


#ifdef __cplusplus
}
#endif

#endif
