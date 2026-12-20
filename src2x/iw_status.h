/* ImageWalker 2.0, 2.2 and 2.3 in C: the status bar (iw_status.c).

   The legacy status bar (ViewStatusBar.h, and the frame's layout in AppMainFrame.cpp): in 2.2 the system's status control
   with its first part owner-drawn, under which the thumbnail progress runs; in 2.3 the whole bar painted in the skin, with
   a folder bar of four view buttons at its right end. The thumbnail slider sits in the bar in both releases.

   The status bar is a window of the class IW_CLASS_STATUS. In 2.2 it holds the system's status control, so the look is the
   system's, and the slider, the folder bar and the owner-drawn part are its own. The frame sends it WM_SIZE and reads its
   height, and it places itself at the bottom of the frame. */

#ifndef IW_STATUS_H
#define IW_STATUS_H

#include "iw_base.h"
#include "iw_sys.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The folder part of the bar is 340 pixels, and the thumbnail slider is 140 with an 8 pixel gap (AppMainFrame.cpp:715-720). */
#define IW_STATUS_FOLDER_WIDTH 340
#define IW_STATUS_SLIDER_WIDTH 140
#define IW_STATUS_SLIDER_GAP 8

/* The attach entry (iw_release_ops.h, status_bar): creates the status bar under the frame and stores it in app.ui. */
iw_status iw_status_attach(HWND frame);
/* The status bar's window, or null when it has not been created. */
HWND iw_status_window(void);
void iw_status_set_dpi(void);
/* The folder part of the bar (the legacy UpdateSelectStatus): the selection, the folder's counts or the thumbnail progress,
   built from the folder under its lock. Called after the folder, the selection, the sort or the thumbnails change. */
void iw_status_update_folder(void);
typedef struct iw_status_counts
{
	int32_t files;
	int32_t images;
	int32_t selected;
	int32_t selected_images;
	uint64_t selected_bytes;
	int32_t taken;     /* deciseconds */
	int32_t remaining; /* deciseconds */
	uint32_t sort_key;
	bool searching;
	bool thumbnailing;
} iw_status_counts;

/* Formats the folder part from the counts and the release's resources, returning the text in storage. */
iw_wstring iw_status_format_folder(const iw_status_counts* counts, iw_wslice storage);
/* The options changed: the slider's range follows the thumbnail box, and a box that changed reaches the items pane. */
void iw_status_options_changed(void);
/* The slider and the folder bar show in the items modes while the status bar shows, and the slider only in Normal thumbnails
   (AppMainFrame.cpp, UpdateToolbarsShown). Called after the mode or the view changes. */
void iw_status_update_visibility(void);

#ifdef __cplusplus
}
#endif

#endif
