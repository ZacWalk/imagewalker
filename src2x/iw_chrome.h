/* ImageWalker 2.0, 2.2 and 2.3 in C: the chrome rows of the frame and the logo (iw_chrome.c).

   The chrome is an ordered list of rows, as the legacy's CChromeLayout laid out the frame's bars: items lay out left to
   right, right to left, or take what is left over. When a row runs out of width, the item of lowest priority that may go
   is dropped; a stretch item is never dropped, only squeezed. Sizes are asked of the controls: a toolbar by its button
   size and its maximum size, a combo by its item height. Padding is given at 96 dpi and scaled. The list is rebuilt on
   every layout pass, because a window can be missing when the first pass runs.

   The logo is the animated plasma of the legacy's logowindow.h, drawn in an 8 bit palette DIB with the frame's overlay icon
   in its centre. It brightens while a background task runs and when the pointer is over it. */

#ifndef IW_CHROME_H
#define IW_CHROME_H

#include "iw_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* How an item's width and height are measured. */
typedef enum iw_chrome_kind
{
	IW_CHROME_TOOLBAR, /* by TB_GETBUTTONSIZE and TB_GETMAXSIZE */
	IW_CHROME_COMBO,   /* by CB_GETITEMHEIGHT: the dropped height given at creation says nothing about the closed one */
	IW_CHROME_CUSTOM   /* by the window's own height, and a width the caller gives or four rows' worth */
} iw_chrome_kind;

/* Where an item sits in its row. */
typedef enum iw_chrome_align
{
	IW_CHROME_LEFT,
	IW_CHROME_RIGHT,
	IW_CHROME_STRETCH /* takes what the row has left; never dropped */
} iw_chrome_align;

#define IW_CHROME_ITEMS 8u

typedef struct iw_row_item
{
	int32_t row;
	HWND window;
	iw_chrome_kind kind;
	iw_chrome_align align;
	int32_t priority; /* the lowest is dropped first when a row runs out of width */
	bool wanted;      /* the view asks for the item; an unwanted item is hidden */
	int32_t width;    /* the width of a custom item; zero for its default */
} iw_row_item;

typedef struct iw_chrome_rows
{
	iw_row_item items[IW_CHROME_ITEMS];
	size_t count;
} iw_chrome_rows;

/* Drops the items: the list is rebuilt for every layout pass. */
void iw_chrome_clear(iw_chrome_rows* chrome);
/* Adds an item to a row. An item whose window is null or gone is ignored. */
void iw_chrome_add(iw_chrome_rows* chrome, int32_t row, HWND window, iw_chrome_kind kind, iw_chrome_align align,
                   int32_t priority, bool wanted, int32_t width);
/* Lays the rows out from the top of rect and shrinks rect to what is left below them (the legacy's Layout). */
void iw_chrome_layout(const iw_chrome_rows* chrome, RECT* rect);

/* The logo: created under the frame, ticked by the frame's timer while it is visible, and told when a task runs. */
bool iw_logo_create(HWND parent, HWND* out);
void iw_logo_free(void);
void iw_logo_set_dpi(void);
void iw_logo_tick(void);
void iw_logo_set_working(bool working);

#ifdef __cplusplus
}
#endif

#endif
