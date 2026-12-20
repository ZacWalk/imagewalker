/* ImageWalker 2.0, 2.2 and 2.3 in C: the flat splitter bar (iw_splitter.c).

   The legacy CSplitter2Impl (ViewSplitter.h) over WTL's CSplitterImpl: a bar of the system's frame size, drawn flat and hot
   tracked, with no minimum pane size. The bar is a window of its own. Its parent places and sizes the bar and the two
   panes it separates, as the frame does for the side pane and the view, so one splitter serves the content host, the
   normal view's image column and the edit view. While the bar is dragged it reports to its parent with IW_WM_SPLIT_DRAG:
   wParam is the bar's position on the 0 to 10000 scale of the parent's extent less the bar (the legacy's proportional
   position, GetProportionalPos), and lParam is 0 while the drag moves and 1 when it ends. A full window drag reports each
   move; otherwise a ghost bar is drawn on the parent and the position is reported once, at the end.

   Keys while the bar has capture: Return ends the drag where it is, Escape ends it where it began, and the arrow keys move
   the pointer 10 pixels along the bar's axis (the legacy's m_cxyStep). */

#ifndef IW_SPLITTER_H
#define IW_SPLITTER_H

#include "iw_base.h"
#include "iw_sys.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The scale positions are stored on (the ini's SplitterPos). */
#define IW_SPLITTER_MAX 10000

/* Creates the bar as a child of parent, vertical (side by side) until iw_splitter_set_vertical says otherwise. The parent
   places it. Returns null when the window cannot be made. */
HWND iw_splitter_create(HWND parent);
void iw_splitter_set_vertical(HWND splitter, bool vertical);
bool iw_splitter_is_vertical(HWND splitter);
/* The bar's width along its axis: SM_CXSIZEFRAME when vertical, SM_CYSIZEFRAME when horizontal. */
int iw_splitter_bar_size(bool vertical);
/* The proportional position of a bar at bar_position in a parent whose extent along the axis is extent, as the legacy
   GetProportionalPos computes it: MulDiv(bar_position, 10000, extent - bar). Zero when the extent leaves no room. */
int32_t iw_splitter_proportion(int32_t bar_position, int32_t extent, int32_t bar);
/* The bar's position for a proportional position (the legacy SetProportionalPos): MulDiv(position, extent - bar, 10000). */
int32_t iw_splitter_bar_position(int32_t proportion, int32_t extent, int32_t bar);
/* The attach entry (iw_release_ops.h, splitter): creates the content host's bar and stores it in app.ui.splitter. */
iw_status iw_splitter_attach(HWND frame);
/* The bar of the window class is registered once, from the splitter's create call. False when the class cannot be made. */
bool iw_splitter_register(void);

#ifdef __cplusplus
}
#endif

#endif
