/* ImageWalker 2.0, 2.2 and 2.3 in C: the photo edit view (WP9). Edit mode replaces the normal view: a canvas shows the picture
   being edited, with its crop, its rotation and the comparison with the original, and a panel holds the values (the sliders of
   iw_edits), the buttons, and the file name and the change list. Save writes the edited picture over its file (when the file
   can be replaced) or to a new file; leaving the mode with changes asks what to do first.

   The edit view is the release's edit_view entry (iw_release_ops.h). Its state is one static struct in iw_edit_view.c, and it
   edits a copy: the document's picture is the source and is never changed until a save. The save and the leaving prompt are
   the dialogs package's (iw_dlg.h), called from here. */

#ifndef IW_EDIT_VIEW_H
#define IW_EDIT_VIEW_H

#include "iw_base.h"
#include "iw_codec.h"
#include "iw_doc.h"
#include "iw_image.h"
#include "iw_settings.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The release's edit_view entry: registers the view as IW_VIEW_EDIT. Its windows are made when the mode is entered
   (the view's activate), so the entry creates nothing else. */
iw_status iw_edit_view_attach(HWND frame);

/* Starts editing the picture the document shows: the document's picture is copied as the source, the values go to their
   defaults, and the canvas shows the source. False when there is no picture to edit. The frame checks iw_frame_can_enter_edit
   first. */
bool iw_edit_open(void);

/* Saves the edited picture (the Save and Save As commands in edit mode). Save writes over the source file when the file can be
   verified and replaced; Save As asks for a file through iw_dlg_save_file and writes it with iw_doc_save_as. True when a file was
   written. The source is then the new picture, with no changes. */
bool iw_edit_save(bool save_as);

/* ---- Rules the in-app tests check (wp9_edit_tests.c). These are the view's own rules, exposed so they can be tested
   without a window or a dialog. The functions are pure except where they say otherwise: iw_edit_readout and
   iw_edit_slider_text read the release's string table, and iw_edit_write acts on the document it is given. */

/* The panel's sliders in the order the panel lists them: the three geometry rows, then the colour rows. */
typedef enum iw_edit_slider
{
	IW_EDIT_SLIDER_STRAIGHTEN,
	IW_EDIT_SLIDER_PERSPECTIVE_H,
	IW_EDIT_SLIDER_PERSPECTIVE_V,
	IW_EDIT_SLIDER_VIBRANCE,
	IW_EDIT_SLIDER_DARKS,
	IW_EDIT_SLIDER_MIDTONES,
	IW_EDIT_SLIDER_LIGHTS,
	IW_EDIT_SLIDER_CONTRAST,
	IW_EDIT_SLIDER_BRIGHTNESS,
	IW_EDIT_SLIDER_SATURATION,
	IW_EDIT_SLIDER_TEMPERATURE,
	IW_EDIT_SLIDER_TINT,
	IW_EDIT_SLIDER_COUNT
} iw_edit_slider;

/* The slider's range: straighten in tenths of a degree, the others as ImageEdits gives them. */
void iw_edit_slider_range(iw_edit_slider slider, int32_t* min, int32_t* max);
int32_t iw_edit_slider_value(const iw_edits* edits, iw_edit_slider slider);
void iw_edit_slider_set(iw_edits* edits, iw_edit_slider slider, int32_t value);
/* The readout of a value: "0" at zero, "%+.1f" degrees with the degree sign for straighten, "%+d" otherwise. Written to out,
   NUL-terminated; the length without the NUL is returned, or 0 when it does not fit. */
size_t iw_edit_slider_text(iw_edit_slider slider, int32_t value, wchar_t* out, size_t capacity);
/* The values a new edit starts with: no rotation, straighten, perspective, crop or colour (ImageEdits::Reset). */
void iw_edit_values_reset(iw_edits* edits);
/* Whether the edits change the picture. A crop that covers exactly the crop bounds is not a change. */
bool iw_edit_has_changes(const iw_edits* edits, iw_size source);

/* Where Compare shows the original: off, split at the divider, or side by side (EditCanvas::Compare). */
typedef enum iw_edit_compare
{
	IW_EDIT_COMPARE_OFF,
	IW_EDIT_COMPARE_SPLIT,
	IW_EDIT_COMPARE_SIDE
} iw_edit_compare;

/* What the mouse took hold of on the canvas (EditCanvas::Grab). */
typedef enum iw_edit_grab
{
	IW_EDIT_GRAB_NONE,
	IW_EDIT_GRAB_TOP_LEFT,
	IW_EDIT_GRAB_TOP,
	IW_EDIT_GRAB_TOP_RIGHT,
	IW_EDIT_GRAB_RIGHT,
	IW_EDIT_GRAB_BOTTOM_RIGHT,
	IW_EDIT_GRAB_BOTTOM,
	IW_EDIT_GRAB_BOTTOM_LEFT,
	IW_EDIT_GRAB_LEFT,
	IW_EDIT_GRAB_MOVE,
	IW_EDIT_GRAB_DIVIDER
} iw_edit_grab;

/* Where the canvas puts the pictures in a client rectangle (EditCanvas::Rebuild). An empty preview means no picture. */
typedef struct iw_edit_frame
{
	RECT preview; /* the edited picture, in client coordinates */
	RECT before;  /* the original, in client coordinates, when a comparison is on */
	double scale; /* the preview's scale: at most 1, so a picture is never shown above 100 percent */
} iw_edit_frame;

iw_edit_frame iw_edit_frame_layout(RECT client, iw_size source, iw_size transformed, iw_edit_compare compare);

/* The canvas's geometry for its hit tests, drags and keys. crop is the stored crop: an empty one means the whole bounds. */
typedef struct iw_edit_geometry
{
	iw_edit_frame frame;
	iw_size transformed; /* the size the crop is measured in */
	RECT bounds;         /* where a crop may lie (CropBounds) */
	RECT crop;
	int32_t divider; /* percent of the preview's width, 0 to 100 */
	iw_edit_compare compare;
	bool has_preview; /* the edited picture exists */
	bool has_before;  /* the original exists */
} iw_edit_geometry;

/* The grab at a client point: the divider, a handle, an edge, the crop's middle, or none (EditCanvas::HitTest). */
iw_edit_grab iw_edit_hit_test(const iw_edit_geometry* g, POINT pt);
int32_t iw_edit_divider_x(const iw_edit_geometry* g);
/* A press becomes a drag once the pointer has moved 3 pixels on either axis (EditCanvas::DragSlop). */
bool iw_edit_drag_begins(POINT press, POINT now);
/* The crop a drag gives. start is the crop when the press began. False when the drag is refused: a side under 8 pixels. */
bool iw_edit_drag_crop(const iw_edit_geometry* g, iw_edit_grab grab, RECT start, POINT press, POINT now, RECT* crop);
/* An arrow key moves crop by 1 pixel, or by 10 with Ctrl; Shift moves the right and bottom edges instead. True for the arrow
   keys, which the canvas uses whether or not the crop changes. */
bool iw_edit_key_crop(RECT* crop, RECT bounds, WPARAM key, bool shift, bool ctrl);
/* The readout "W x H" and "Showing at NN%", with the percentage rounded from scale, copied into a. */
iw_wstring iw_edit_readout(iw_arena* a, iw_size size, double scale);

/* The picture Save writes: the edits applied to source, with a crop that is not set taken as the crop bounds. out is
   initialised by the caller; scratch is restored before return. */
iw_status iw_edit_result(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_image* out,
                         iw_error* error);
/* The write Save and Save As share, with no dialog and no message. result becomes the document's picture as an edit, with an
   undo snapshot, and is written over the document's file (an empty destination) or as a new file (destination and loader).
   A failed write takes the edit back, so the picture and its dirty flag are as they were. result is consumed in every case. */
iw_status iw_edit_write(iw_doc_state* doc, iw_image* result, iw_wstring destination, const iw_loader* loader,
                        const iw_codec_settings* settings, iw_error* error);

#ifdef __cplusplus
}
#endif

#endif
