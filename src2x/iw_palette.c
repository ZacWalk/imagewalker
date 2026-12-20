/* ImageWalker 2.0, 2.2 and 2.3 in C: realising the palette. The contract is iw_palette.h; the rules are the legacy
   CPaletteImpl of palettewindow.h: the query and the change messages realise the halftone palette on the window's own
   device context, and a paint selects and realises it around BeginPaint. */

#include "iw_palette.h"

#include <stddef.h>

HPALETTE iw_palette_halftone(void)
{
	static HPALETTE halftone = NULL;
	static bool made = false;
	if (!made)
	{
		made = true;
		HDC screen = GetDC(NULL);
		if (screen != NULL)
		{
			halftone = CreateHalftonePalette(screen);
			ReleaseDC(NULL, screen);
		}
	}
	return halftone;
}

/* Selects and realises the halftone palette on the window's device context. Returns the number of colours realised, or
   zero when there is no palette or no device context. The window repaints when the realise changed its colours. */
static UINT realise_on_window(HWND window)
{
	HPALETTE halftone = iw_palette_halftone();
	if (halftone == NULL) return 0;
	HDC dc = GetWindowDC(window);
	if (dc == NULL) return 0;
	HPALETTE previous = SelectPalette(dc, halftone, FALSE);
	const UINT colours = RealizePalette(dc);
	if (colours != 0) InvalidateRect(window, NULL, TRUE);
	if (previous != NULL) SelectPalette(dc, previous, FALSE);
	ReleaseDC(window, dc);
	return colours;
}

bool iw_palette_on_message(HWND window, UINT message, WPARAM wparam, LPARAM lparam, LRESULT* result)
{
	(void)lparam;
	if (message == WM_QUERYNEWPALETTE)
	{
		*result = (LRESULT)realise_on_window(window);
		return true;
	}
	if (message == WM_PALETTECHANGED)
	{
		/* The window that changed the palette needs no realising of its own. */
		if ((HWND)wparam != window) realise_on_window(window);
		*result = 0;
		return true;
	}
	return false;
}

HDC iw_palette_begin_paint(HWND window, iw_palette_paint* paint)
{
	paint->window = window;
	paint->previous = NULL;
	const HDC dc = BeginPaint(window, &paint->ps);
	HPALETTE halftone = iw_palette_halftone();
	if (dc != NULL && halftone != NULL)
	{
		paint->previous = SelectPalette(dc, halftone, FALSE);
		RealizePalette(dc);
	}
	return dc;
}

void iw_palette_end_paint(iw_palette_paint* paint)
{
	if (paint->previous != NULL) SelectPalette(paint->ps.hdc, paint->previous, FALSE);
	EndPaint(paint->window, &paint->ps);
}
