/* ImageWalker 2.0, 2.2 and 2.3 in C: the overlay frames of the image pane (WP9): the groups that hold the info panel, the walker's
   help, mood and tip, the histogram, the chip that reopens the info panel, the navigator frame, and the 2.3 controls strip
   (iw_image_controls.c). The info panel is iw_frames_info.c, the mood frame iw_frames_walker.c, and the navigator popup
   iw_navigator.c.

   A group is the legacy's FrameGroup: a rectangle with a title, a link bar and a list of frames, drawn into a buffer of its own
   and blended in with an opacity that rises from 0x80 to 0xF0 and a size that grows from half to full, both on hover. The
   walker's groups grow about their centre; the info panel grows from its top left corner, as the legacy does. The buffers are
   surfaces made when a layer first paints and again only when its size changes; they are freed with the pane. */

#ifndef IW_FRAMES_H
#define IW_FRAMES_H

#include "iw_base.h"
#include "iw_image.h"
#include "iw_layers.h"
#include "iw_render_surface.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>
#include <commctrl.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The picture a navigator needs: its thumbnail, the canvas the zoom makes, the viewport and the scroll, and the pane's scroll.
   The pane fills it before each layout and paint. */
typedef struct iw_nav_source
{
	const iw_image* thumb; /* the navigation thumbnail, or null when there is no picture */
	iw_size canvas;        /* the scrollable canvas, the legacy's GetCanvasSize */
	iw_size client;        /* the viewport, the legacy's GetClientSize */
	POINT scroll;          /* the scroll offset, the legacy's GetScrollOffset */
	RECT drawn;            /* the drawn picture on the canvas, the legacy's GetDrawnImageRect offset by the scroll */
	void (*scroll_to)(POINT point);
} iw_nav_source;

/* The buffer of a layered layer: a surface over rect, made again only when its size changes. False when it cannot be made. */
bool iw_frames_buffer(iw_surface* buffer, HDC target, RECT rect);
void iw_frames_buffer_free(iw_surface* buffer);

/* The legacy ClampRect (moves rect inside bounds) and MulDivRect (each edge over den) for the navigator and its popup. */
RECT iw_frames_clamp_rect(RECT rect, RECT bounds);
RECT iw_frames_mul_div_rect(RECT rect, iw_size num, iw_size den);

/* ---- Groups (the legacy FrameGroup) ------------------------------------------------------------------------------------- */

typedef struct iw_group
{
	iw_layer base;
	iw_text_layer title;
	iw_link_bar links;
	iw_array frames;
	iw_scalar fade;
	iw_scalar grow;
	bool centred; /* the walker's groups grow about their centre; the others from their top left corner */
	iw_surface buffer;
	iw_layer* children[3];
} iw_group;

/* A group with its title. Its links and frames are added by the owner, through the link bar's and array's children. */
void iw_group_init(iw_group* group, iw_wstring title, bool centred);
void iw_group_set_title(iw_group* group, iw_wstring title);
void iw_group_free(iw_group* group);

/* ---- Histogram (the legacy FrameHistogram) ----------------------------------------------------------------------------- */

typedef struct iw_histogram_frame
{
	iw_layer base;
	iw_arena arena;
	iw_page page;
	bool has_page;
} iw_histogram_frame;

void iw_histogram_frame_init(iw_histogram_frame* frame);
/* Draws the three channels' bars from the histogram, as RenderBitmap does: the bars rise to the square root of their count
   scaled to the tallest bar, and each channel's bar is lit where its column reaches the row. */
void iw_histogram_frame_set(iw_histogram_frame* frame, const iw_histogram* histogram);
void iw_histogram_frame_free(iw_histogram_frame* frame);
/* The legacy's fastSqrt: the square root by the inverse-root bit trick and two Newton steps. */
float iw_fast_sqrt(float value);

/* ---- The 2.3 info panel (the legacy FrameImageInfo) ---------------------------------------------------------------------- */

/* A group with the picture's title, its histogram and camera values (from detail level 1), its description (a link that opens
   the description dialog) and its metadata (from detail level 2), with the Close, Less and More links of its title row. */
typedef struct iw_info_panel
{
	iw_group group;
	iw_histogram_frame histogram;
	iw_text_layer camera;
	iw_text_layer description;
	iw_text_layer metadata;
	iw_wstring metadata_text;
	int32_t fit_height;
	iw_text_layer close_link;
	iw_text_layer less_link;
	iw_text_layer more_link;
	iw_layer* items[4];
	iw_layer* links[3];
	uint32_t link_count;
	iw_arena text;
	int32_t detail_level;
} iw_info_panel;

void iw_info_panel_init(iw_info_panel* panel);
void iw_info_panel_free(iw_info_panel* panel);
/* FrameImageInfo::Refresh: the title, the histogram and the values of the picture, and the links of the detail level. */
void iw_info_panel_refresh(iw_info_panel* panel, const iw_image* image, iw_wstring file_name, int32_t detail_level);
/* SetPosition: the panel takes 220 pixels from the left of in, and its metadata is cut to fit the height left below it. */
void iw_info_panel_layout(iw_info_panel* panel, RECT in);
iw_layer* iw_info_panel_layer(iw_info_panel* panel);

/* ---- The "+" chip that opens the 100% navigator ----------------------------------------------------------------------- */

typedef struct iw_chip
{
	iw_layer base;
} iw_chip;

void iw_chip_init(iw_chip* chip);

/* ---- The walker (2.3, the legacy FrameImageWalker): the start text and the help bullet, the Mood group with its slider and
   black options, and the tip. One static state (iw_frames_walker.c), shown when no picture is. */

void iw_walker_init(void);
void iw_walker_free(void);
iw_layer* iw_walker_layer(void);

/* ---- The navigator frame (2.3, the legacy FrameImageNavigate) ---------------------------------------------------------- */

typedef struct iw_nav_frame
{
	iw_layer base;
	iw_scalar fade;
	iw_surface buffer;
	const iw_nav_source* source;
} iw_nav_frame;

void iw_nav_frame_init(iw_nav_frame* nav, const iw_nav_source* source);
void iw_nav_frame_free(iw_nav_frame* nav);
/* The navigation rectangle, the part of the thumbnail the viewport shows, in the frame's coordinates (the legacy
   GetNavigationRect). frame is the frame's rectangle; the thumbnail sits at its top left, inset one pixel. */
RECT iw_nav_window_rect(const iw_nav_source* source, RECT frame);

/* ---- The navigator popup (every release, the Navigate drop-down of the gutter) ----------------------------------------- */

/* Opens the popup over the screen rectangle of the button that asked for it, and runs its loop until it closes. */
void iw_navigator_track(const iw_nav_source* source, RECT screen_rect);

/* ---- The 2.3 controls strip (iw_image_controls.c) ------------------------------------------------------------------- */

iw_status iw_image_controls_attach(HWND frame);
void iw_controls_init(void);
void iw_controls_free(void);
iw_layer* iw_controls_layer(void);
/* The readout's text, from the zoom (OnScaleChange). The owner lays out the strip again after it changes. */
void iw_controls_set_scale_text(iw_wstring text);
void iw_controls_set_scale_visible(bool visible);

/* The zoom the frames' slider and the pane's commands set: percent 1 to 1000, Normal (iw_image_pane.c). */
void iw_image_pane_set_percent(int32_t percent);

/* ---- The 2.0 and 2.2 gutter (iw_image_gutter.c) ----------------------------------------------------------------------- */

iw_status iw_image_gutter_attach(HWND frame);
int32_t iw_image_gutter_height(void);
void iw_image_gutter_arrange(RECT client, bool show_row, bool show_horizontal, int32_t cx_scroll, bool show_film_strip);
void iw_image_gutter_set_range(bool vertical, int32_t canvas, int32_t viewport, int32_t position);
void iw_image_gutter_set_readout(const wchar_t* text);
bool iw_image_gutter_typed_text(wchar_t* text, size_t capacity);
void iw_image_gutter_set_navigate(bool enabled);
HWND iw_image_gutter_mode_button(void);
HWND iw_image_gutter_bar(void);
HWND iw_image_gutter_scroll(bool vertical);
HIMAGELIST iw_image_gutter_mode_images(void);
void iw_image_gutter_free(void);

#ifdef __cplusplus
}
#endif

#endif
