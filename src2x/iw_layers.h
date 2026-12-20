/* ImageWalker 2.0, 2.2 and 2.3 in C: the overlay framework of the image pane (WP9).

   A layer is a rectangle the image pane draws over its picture: the 2.3 info panel, the chip, the controls strip, the navigator,
   the walker. The legacy ViewLayout.h is a tree of Frame objects with virtual SetPosition, Render, Erase, Timer and the mouse
   methods, visited by a visitor that draws every visible frame in two passes: an erase pass, then a render pass. A layered
   frame paints its children itself into a surface of its own and blends that surface in with an opacity and a size, so its
   children are not visited by the outer passes.

   Here a layer is a struct whose first member is its iw_layer, with an operations table of the functions its kind needs
   (any of them may be null). The tree functions below do the legacy's passes: the layout of the visible frames against one
   rectangle, the erase and render passes, the timer, the mouse moves, the presses and the releases. The layer kinds that are
   common to the panels are defined here: text (with a link form that changes font on hover and runs a command), the link bar,
   the array, the image button, the check box and the slider. The groups, the histogram, the chip, the controls strip and the
   navigator are in iw_frames.h.

   Memory. A layer is a static object of its module, or a member of one; children are arrays the owner declares. Text is
   arena text owned by the module that sets it. Nothing here allocates. */

#ifndef IW_LAYERS_H
#define IW_LAYERS_H

#include "iw_base.h"
#include "iw_render_surface.h"
#include "iw_style.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The layers' padding, from ViewLayout.h's Frame: 2 between frames in an array, 4 for a group's edge and its links. */
#define IW_LAYER_PADDING 2
#define IW_LAYER_PADDING_LARGE 4
#define IW_LAYER_BORDER_GAP 4

typedef struct iw_layer iw_layer;

typedef struct iw_layer_ops
{
	/* Sets the layer's rectangle inside in and lays out its children (the legacy SetPosition). */
	void (*layout)(iw_layer* layer, RECT in);
	/* The erase pass: the layer's own background, before any text is drawn (the legacy Erase). */
	void (*erase)(iw_layer* layer, const iw_surface* surface);
	/* The render pass: the layer's content (the legacy Render). */
	void (*render)(iw_layer* layer, const iw_surface* surface);
	/* The 50 ms tick (the legacy Timer). */
	void (*timer)(iw_layer* layer);
	/* The pointer entered or left a hoverable layer (the legacy HoverChanged). */
	void (*hover_changed)(iw_layer* layer, bool hover);
	/* A pointer move over a layer that is tracking or hoverable (the legacy MouseMove). */
	void (*mouse_move)(iw_layer* layer, POINT point);
	/* A press inside the layer; the layer takes it by returning true (the legacy MouseLeftButtonDown). Null: a press inside the
	   rectangle is taken. */
	bool (*button_down)(iw_layer* layer, POINT point);
	/* A release (the legacy MouseLeftButtonUp). */
	void (*button_up)(iw_layer* layer, POINT point);
	/* The pointer left the window (the legacy MouseLeave). */
	void (*mouse_leave)(iw_layer* layer);
} iw_layer_ops;

struct iw_layer
{
	const iw_layer_ops* ops;
	RECT rect;
	bool visible;
	bool layered;   /* paints its children into a surface of its own, so the outer passes do not visit them */
	bool hoverable; /* follows the pointer: hover is the rectangle's contains test, and the cursor follows (FrameHover) */
	bool hover;
	bool tracking;  /* a press that began here holds the mouse until its release (FrameTracking) */
	iw_layer** children;
	uint32_t child_count;
};

/* The window the layers invalidate and capture the mouse for: the image pane's window. Set once when the pane is created. */
void iw_layers_bind(HWND window);

void iw_layer_init(iw_layer* layer, const iw_layer_ops* ops, bool layered, bool hoverable);
void iw_layer_set_children(iw_layer* layer, iw_layer** children, uint32_t count);
/* Shows or hides a layer and repaints its area. Showing it needs a layout from the owner, which the caller runs. */
void iw_layer_set_visible(iw_layer* layer, bool visible);
void iw_layer_invalidate(const iw_layer* layer);
/* Sets the tracking state and takes or gives back the mouse (the legacy SetTracking). */
void iw_layer_set_tracking(iw_layer* layer, bool tracking);

/* The tree passes, over a layer and its children. Invisible layers are skipped, as the legacy's visible stack skips them. The
   erase pass runs over every root before the render pass runs over any, as the legacy's two visitors do. */
void iw_layer_layout(iw_layer* layer, RECT in);
void iw_layer_erase(iw_layer* layer, const iw_surface* surface);
void iw_layer_render(iw_layer* layer, const iw_surface* surface);
void iw_layer_timer(iw_layer* layer);
void iw_layer_mouse_move(iw_layer* layer, POINT point);
void iw_layer_mouse_leave(iw_layer* layer);
bool iw_layer_button_down(iw_layer* layer, POINT point);
void iw_layer_button_up(iw_layer* layer, POINT point);
/* True when the layer is visible and its rectangle contains the point (the legacy's PointOnFrame tests the roots this way). */
bool iw_layer_contains(const iw_layer* layer, POINT point);

/* ---- Animation (the legacy ScalarAnimation) ----------------------------------------------------------------------------- */

typedef struct iw_scalar
{
	int32_t min;
	int32_t max;
	int32_t speed;
	int32_t step;
	int32_t pos;
} iw_scalar;

void iw_scalar_init(iw_scalar* scalar, int32_t min, int32_t max, int32_t speed);
/* One step towards the end of the direction. True when the position moved. */
bool iw_scalar_animate(iw_scalar* scalar);
/* Starts the animation towards max (true, at twice the speed) or min (false), and takes one step at once. */
void iw_scalar_set_direction(iw_scalar* scalar, bool towards_max);
int32_t iw_scalar_pos(const iw_scalar* scalar);

/* ---- Text and links -------------------------------------------------------------------------------------------------- */

/* A string in a font. A link (command != 0) is drawn in the link font and changes to the hover link font while the pointer is
   over it, and a release over it runs the command. Its size is its measured text. */
typedef struct iw_text_layer
{
	iw_layer base;
	iw_wstring text;
	iw_font font;
	iw_font hover_font;
	iw_text_style style;
	uint32_t command;
} iw_text_layer;

void iw_text_layer_init(iw_text_layer* text, iw_wstring value, iw_font font, iw_text_style style, uint32_t command);

/* The link bar: its links, from the right, with 4 pixels between them and a line before each one after the first (the legacy
   FrameLinkBar). */
typedef struct iw_link_bar
{
	iw_layer base;
} iw_link_bar;

void iw_link_bar_init(iw_link_bar* bar);

/* The array: its visible children one under the other, 2 pixels apart (the legacy FrameArray). */
typedef struct iw_array
{
	iw_layer base;
} iw_array;

void iw_array_init(iw_array* array);

/* A 16 by 16 glyph from the toolbar's list in a 24 pixel box, drawn with a highlight when hovered or pressed (the legacy
   FrameButtonBar::FrameButton). */
typedef struct iw_glyph_button
{
	iw_layer base;
	int32_t glyph;
	uint32_t command;
} iw_glyph_button;

void iw_glyph_button_init(iw_glyph_button* button, int32_t glyph, uint32_t command);

/* A button row: its buttons from the right with no gap, aligned to the rectangle's bottom (the legacy FrameButtonBar). */
typedef struct iw_glyph_row
{
	iw_layer base;
} iw_glyph_row;

void iw_glyph_row_init(iw_glyph_row* row);

/* A check box of 14 pixels and its caption. The owner's flag is toggled on a release inside the box. */
typedef struct iw_check_box
{
	iw_layer base;
	iw_wstring caption;
	bool* value;
	void (*changed)(void* ctx);
	void* ctx;
} iw_check_box;

void iw_check_box_init(iw_check_box* box, iw_wstring caption, bool* value, void (*changed)(void* ctx), void* ctx);

/* A slider on a range with a handle (the legacy FrameSlider). The owner gets its position when it changes, through its callback. */
typedef struct iw_slider
{
	iw_layer base;
	int32_t min;
	int32_t max;
	int32_t pos;
	RECT handle;
	RECT track;
	void (*changed)(void* ctx, int32_t pos);
	void* ctx;
} iw_slider;

void iw_slider_init(iw_slider* slider, int32_t min, int32_t max, int32_t pos, void (*changed)(void* ctx, int32_t pos),
                    void* ctx);
void iw_slider_set_pos(iw_slider* slider, int32_t pos, bool redraw);

#ifdef __cplusplus
}
#endif

#endif
