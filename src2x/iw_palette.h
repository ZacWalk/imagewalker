/* ImageWalker 2.0, 2.2 and 2.3 in C: realising the palette.

   On a palette device a window must select and realise the halftone palette whenever it is asked to, or the picture takes
   the wrong colours. The legacy CPaletteImpl did that for the image pane: WM_QUERYNEWPALETTE and WM_PALETTECHANGED, and a
   paint that selects and realises the palette around BeginPaint. Implementations are in iw_palette.c. */

#ifndef IW_PALETTE_H
#define IW_PALETTE_H

#include <stdbool.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The halftone palette every window realises, made on first use from the screen. Null when the screen gives none. */
HPALETTE iw_palette_halftone(void);

/* Handles WM_QUERYNEWPALETTE and WM_PALETTECHANGED for a window, as the legacy's CPaletteImpl did. Returns true when the
   message was one of these, with the message's result in *result; false for any other message. */
bool iw_palette_on_message(HWND window, UINT message, WPARAM wparam, LPARAM lparam, LRESULT* result);

/* A paint with the halftone palette selected and realised: iw_palette_begin_paint is BeginPaint, and iw_palette_end_paint
   restores the palette the window had and calls EndPaint. The device context is paint.ps.hdc. */
typedef struct iw_palette_paint
{
	HWND window;
	PAINTSTRUCT ps;
	HPALETTE previous;
} iw_palette_paint;

HDC iw_palette_begin_paint(HWND window, iw_palette_paint* paint);
void iw_palette_end_paint(iw_palette_paint* paint);

#ifdef __cplusplus
}
#endif

#endif
