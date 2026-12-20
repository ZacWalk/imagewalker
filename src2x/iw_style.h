/* ImageWalker 2.0, 2.2 and 2.3 in C: colours, fonts, cursors, icons, pens and brushes, and text measurement.

   The legacy IW::Style holds them as statics: eight fonts built on first use from NONCLIENTMETRICS.lfMessageFont, the cursors
   and icons loaded from the resource file, and the cached pens and brushes. The colours are the release's palette
   (iw_release.palette): the system colours in 2.0 and 2.2, and the Mood ramp with the dark scheme and orange selection in
   2.3. Fonts, cursors, icons and pens are never freed before exit, as the legacy never freed them. These functions are
   called on the UI thread. Implementations are in iw_style.c. */

#ifndef IW_STYLE_H
#define IW_STYLE_H

#include "iw_base.h"
#include "iw_release.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The fonts, by role (ViewRender.cpp:93-130). Small is the message font plus 4 pixels; Heading is -4 and bold; Big is -8
   and bold; BigHover is -8, extra bold and underlined; LinkHover underlined; Huge is -72, heavy and at 33 degrees. Link is
   the same as Standard. */
typedef enum iw_font
{
	IW_FONT_STANDARD,
	IW_FONT_SMALL,
	IW_FONT_HEADING,
	IW_FONT_BIG,
	IW_FONT_BIG_HOVER,
	IW_FONT_LINK,
	IW_FONT_LINK_HOVER,
	IW_FONT_HUGE,
	IW_FONT_COUNT
} iw_font;

/* How a string is laid out: the DrawText flags of the legacy's TextStyleToDrawFormat. */
typedef enum iw_text_style
{
	IW_TEXT_THUMBNAIL,
	IW_TEXT_SELECTED_THUMBNAIL,
	IW_TEXT_TITLE,
	IW_TEXT_ELLIPSIS,
	IW_TEXT_ELLIPSIS_RIGHT,
	IW_TEXT_NORMAL,
	IW_TEXT_NORMAL_CENTRE,
	IW_TEXT_NORMAL_RIGHT,
	IW_TEXT_SINGLE_LINE,
	IW_TEXT_SINGLE_LINE_RIGHT,
	IW_TEXT_CENTER_IN_RECT,
	IW_TEXT_PROPERTY
} iw_text_style;

/* The DrawText flags for a text style. */
DWORD iw_style_text_flags(iw_text_style style);

/* The colours of the release's palette. Every field is a COLORREF. */
typedef struct iw_colours
{
	COLORREF window; /* the system Window (2.0, 2.2); 0x081018 with the black background (2.3) */
	COLORREF window_text;
	COLORREF highlight; /* the system Highlight; 0x1166CC (RGB 204,102,17), the orange selection, in 2.3 */
	COLORREF highlight_text;
	COLORREF face;
	COLORREF shadow;
	COLORREF light;
	COLORREF task_text;       /* 0x00FFFFFF in 2.3 */
	COLORREF task_text_bold;  /* 0x00E0E0E0 in 2.3 */
	COLORREF task_frame;      /* 0x00A0A0A0 in 2.3 */
	COLORREF task_background; /* the Mood palette's colour at the chosen mood, 0x303030 at 0 */
	COLORREF menu_background; /* Average(window, 0x808080) in 2.3 */
} iw_colours;

/* Builds the palette for the release, and the mood and black-background settings. Called at start-up and again when the
   system colours change or the Mood slider moves. */
void iw_style_set_palette(const iw_release* release, int32_t mood, bool black_background);
const iw_colours* iw_style_colours(void);
/* App.m_nTextExtent: the height of "X" in the thumbnail text style, measured on first use. */
int32_t iw_style_text_extent(void);
void iw_style_set_dpi(HWND frame, UINT dpi);

HFONT iw_style_font(iw_font font);
/* Measures text with DT_CALCRECT on one shared screen DC; returns the input when that DC cannot be made (the legacy's
   MeasureString). text is not NUL terminated. */
RECT iw_style_measure(iw_font font, iw_text_style style, iw_wstring text, RECT in);

/* The cursors and icons the resource file provides: IDC_LINK, IDC_MOVE, IDC_SELECT, IDC_HAND_UP, IDC_HAND_DOWN, IDC_INSERT,
   the system arrow and left-right arrow, and the application's icons. Loaded once. */
typedef enum iw_cursor_kind
{
	IW_CURSOR_NORMAL,
	IW_CURSOR_LINK,
	IW_CURSOR_SELECT,
	IW_CURSOR_MOVE,
	IW_CURSOR_LEFT_RIGHT,
	IW_CURSOR_HAND_UP,
	IW_CURSOR_HAND_DOWN,
	IW_CURSOR_INSERT,
	IW_CURSOR_COUNT
} iw_cursor_kind;

typedef enum iw_icon_kind
{
	IW_ICON_IMAGEWALKER,
	IW_ICON_FOLDER,
	IW_ICON_DEFAULT_FILE,
	IW_ICON_COUNT
} iw_icon_kind;

HCURSOR iw_style_cursor(iw_cursor_kind kind);
HICON iw_style_icon(iw_icon_kind kind);

/* Pens and brushes, cached by colour (and width for pens), for the render surfaces. Never freed before exit. */
HPEN iw_style_pen(COLORREF colour, int width);
HBRUSH iw_style_brush(COLORREF colour);

/* Emphasize(c, n) and Average(a, b) of the legacy Imaging.h: each channel of a colour brighter than 384 in total is darkened
   by amount, the others lightened, and the two colours average channel by channel. The legacy's default amount is 32. */
COLORREF iw_style_emphasize(COLORREF colour, int amount);
COLORREF iw_style_average(COLORREF a, COLORREF b);

#ifdef __cplusplus
}
#endif

#endif
