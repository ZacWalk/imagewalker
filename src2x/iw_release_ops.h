/* ImageWalker 2.0, 2.2 and 2.3 in C: the operations a release composes, as a table.

   Each release-only choice (the fields of iw_release that differ by release) has one entry here. The frame calls an
   entry once, with its own window, when it creates its windows: the entry creates what the choice needs. A release that
   does not have the choice points the entry at iw_op_none, and so does a release whose panes build the choice from its
   data's fields. The module defines the function, and the release's data file names it. Shared code calls through
   this table and never links a release-only module the release does not use. */

#ifndef IW_RELEASE_OPS_H
#define IW_RELEASE_OPS_H

#include "iw_sys.h"

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* Creates a choice's windows under the frame. Returns IW_OK when the choice is in place, or when it is not wanted;
   IW_FAILED when it could not be created, and the frame then reports the start-up failure. */
typedef iw_status (*iw_attach_fn)(HWND frame);

/* The entry of a choice that is off in the release, or that the panes build from the release's data. */
static inline iw_status iw_op_none(HWND frame)
{
	(void)frame;
	return IW_OK;
}

/* The entries are called by the frame (iw_frame.c) in this order, once its own windows exist: chrome, status_bar,
   address_bar, splitter, side_folders, side_search, normal_view, edit_view, print_view, mode_selector, favourites_bar,
   image_controls, info_panel, mood_controls. The windows an entry creates are
   described in iw_ui.h. */
typedef struct iw_release_ops
{
	iw_attach_fn status_bar;       /* the status bar, its folder bar and thumbnail slider (WP8) */
	iw_attach_fn address_bar;      /* the address combo (WP8) */
	iw_attach_fn splitter;         /* the flat splitter between the left pane and the view (WP8) */
	iw_attach_fn side_folders;     /* the folder tree, the items modes' left pane (WP8) */
	iw_attach_fn side_search;      /* the search panel, the search mode's left pane (WP10) */
	iw_attach_fn normal_view;      /* the items view and the image pane: registers IW_VIEW_NORMAL (WP8 and WP9) */
	iw_attach_fn edit_view;        /* the photo edit view: registers IW_VIEW_EDIT (WP9) */
	iw_attach_fn print_view;       /* the print view: registers IW_VIEW_PRINT (WP10) */
	iw_attach_fn mode_selector;    /* 2.0: tab strip; 2.2: bar at the left; 2.3: toggles in each toolbar (WP8) */
	iw_attach_fn favourites_bar;   /* 2.2: one button per favourite under the mode bar (WP8) */
	iw_attach_fn image_controls;   /* 2.0 and 2.2: the gutter and its scroll bars; 2.3: the controls strip (WP9) */
	iw_attach_fn info_panel;       /* 2.3: the info panel, its chip and its histogram (WP9) */
	iw_attach_fn chrome;           /* 2.3: the skinned caption and borders (WP8) */
	iw_attach_fn mood_controls;    /* 2.3: the Mood slider and the black options (WP9) */
} iw_release_ops;

#ifdef __cplusplus
}
#endif

#endif
