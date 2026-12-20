/* ImageWalker 2.0, 2.2 and 2.3 in C: the surfaces the image side paints into, and the cross-fade between two pictures.

   A surface is the legacy's RenderSurface: a memory DC with a top-down 32-bit DIB section covering a clip rectangle, drawn
   in window coordinates (the DC's origin is the clip's top left), and copied to the window with Flip. Its masks are
   0x00FF0000, 0x0000FF00 and 0x000000FF, and its stride is the clip width times four. A surface owns GDI objects only, so the
   pane keeps one and makes another only when a paint needs a different clip.

   The fade is the legacy's FadeOverlay: a device-depth back buffer holds what the window showed when the change began, and
   every paint composites it over the new content at a falling constant alpha. A timer tick lowers the alpha by a step of
   max(1, 255 / steps). A picture replaced part way through a fade captures the blended frame, so the fade continues from what
   the user sees. */

#ifndef IW_RENDER_SURFACE_H
#define IW_RENDER_SURFACE_H

#include "iw_base.h"
#include "iw_image.h"
#include "iw_style.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Surfaces ----------------------------------------------------------------------------------------------------------- */

typedef struct iw_surface
{
	HDC dc;           /* the memory DC the drawing goes into; null when the surface is not made */
	HBITMAP bitmap;   /* the top-down DIB section */
	HBITMAP previous; /* the DC's bitmap before this one, restored when the surface is freed */
	uint8_t* bits;    /* the DIB's pixels, stride bytes a row, row 0 at the top */
	uint32_t stride;  /* width times four */
	RECT clip;        /* the rectangle the surface covers, in the window's client coordinates */
} iw_surface;

/* Makes a surface for clip, compatible with target. An empty clip makes a 1 by 1 surface at the origin, as the legacy does.
   False when the DC or the DIB cannot be made; the surface is then freed and null. */
bool iw_surface_create(iw_surface* surface, HDC target, RECT clip);
/* Frees the DC and the DIB, leaving the surface empty and reusable. */
void iw_surface_free(iw_surface* surface);
/* Copies the clip rectangle to target at the same place (the legacy's Flip). */
void iw_surface_flip(const iw_surface* surface, HDC target);
/* Copies the clip rectangle to out in target, stretched, with a constant alpha clamped to 0 to 255 (the legacy's Flip with
   an opacity, which is AlphaBlend). */
void iw_surface_flip_alpha(const iw_surface* surface, HDC target, RECT out, int32_t opacity);
/* Whether the surface holds a DIB and a DC. */
bool iw_surface_valid(const iw_surface* surface);

/* Drawing into a surface, in window coordinates. The colour arguments are COLORREFs. */
void iw_surface_fill(const iw_surface* surface, COLORREF colour, RECT rect);
/* Fills rect with fill and outlines it with a 1 pixel border of border (the legacy's DrawRect with a fill). */
void iw_surface_rect(const iw_surface* surface, RECT rect, COLORREF border, COLORREF fill);
/* Outlines rect with a 1 pixel pen (the legacy's DrawRect(rect, clr)). */
void iw_surface_outline(const iw_surface* surface, RECT rect, COLORREF colour);
/* Blends colour over rect as the legacy's BlendColor32: each byte of a pixel becomes half its value plus half of the
   colour's byte. */
void iw_surface_blend(const iw_surface* surface, COLORREF colour, RECT rect);
void iw_surface_line(const iw_surface* surface, int32_t x1, int32_t y1, int32_t x2, int32_t y2, COLORREF colour,
                     int32_t width);
/* Text in rect, in the font and layout of the style, in colour (the legacy's DrawString). */
void iw_surface_text(const iw_surface* surface, iw_wstring text, RECT rect, iw_font font, iw_text_style style,
                     COLORREF colour);
/* A page of the picture, drawn into rect (the legacy's CRender::DrawImage with a destination). */
void iw_surface_page(const iw_surface* surface, const iw_page* page, RECT rect);
/* The dotted focus rectangle, XOR-drawn on the surface (the legacy's DrawFocusRect). */
void iw_surface_focus(const iw_surface* surface, RECT rect);

/* ---- Cross-fade ---------------------------------------------------------------------------------------------------------- */

typedef struct iw_fade
{
	HDC dc;           /* the back buffer: device-depth, holding the captured frame; null when none is held */
	HBITMAP bitmap;   /* the back buffer's bitmap */
	HBITMAP previous; /* the back buffer DC's bitmap before ours */
	RECT rect;        /* the client rectangle the frame was captured for */
	int32_t alpha;    /* 0 when the fade is over; else the constant alpha of the frame, 1 to 255 */
	int32_t step;     /* the amount alpha falls per tick */
} iw_fade;

/* The step a fade of steps ticks takes: max(1, 255 / max(1, steps)). The legacy's defaultSteps is 5 and quickSteps 2. */
int32_t iw_fade_step_for(int32_t steps);
/* Captures window's client area as the frame to fade out, and starts the fade at alpha 255. Nothing happens when the window is
   not visible or its client is empty. A capture during a fade of the same size reads the screen, so the blended frame is kept. */
void iw_fade_capture(iw_fade* fade, HWND window, int32_t steps);
/* Composites the captured frame into dc (the surface of a paint) at the current alpha. A window that has changed size since
   the capture ends the fade. */
void iw_fade_draw(iw_fade* fade, HWND window, HDC dc);
/* One tick of the frame timer: lowers the alpha by the step and frees the back buffer when it reaches zero. True when the
   window needs repainting. */
bool iw_fade_animate(iw_fade* fade);
/* True while the fade has an alpha above zero. */
bool iw_fade_active(const iw_fade* fade);
/* Ends the fade at once and frees the back buffer. */
void iw_fade_clear(iw_fade* fade);

#ifdef __cplusplus
}
#endif

#endif
