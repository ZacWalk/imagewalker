/* ImageWalker 2.0, 2.2 and 2.3 in C: what differs between the releases, as data.

   Every choice that differs by release is a field of one const struct. Each target compiles exactly one data file -
   release_20.c, release_22.c or release_23.c, under src2x\release - which defines the struct, so shared code branches
   on a field, never on a release number. Code that exists in one release only (the 2.3 skin, the 2.0 tab strip, the 2.2
   mode bar) lives in its own module, which the release's table names (iw_release_ops.h).

   The values are the ones each release shipped with. tests\iw2x\release_check.c compares each
   release's data with them. */

#ifndef IW_RELEASE_H
#define IW_RELEASE_H

#include "iw_base.h"
#include "iw_release_ops.h"
#include "iw_sys.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* How the image pane's mode is chosen: a tab strip above the panes (2.0), a column of buttons at the left (2.2), or
   toggle buttons in each toolbar (2.3). */
typedef enum iw_mode_selector
{
	IW_MODE_SELECTOR_TABS,
	IW_MODE_SELECTOR_BAR,
	IW_MODE_SELECTOR_BUTTONS
} iw_mode_selector;

/* Split panes: framed with a client edge (2.0 and 2.2), or flat (2.3). */
typedef enum iw_pane_style
{
	IW_PANE_STYLE_FRAMED,
	IW_PANE_STYLE_BORDERLESS
} iw_pane_style;

/* The window's chrome: system colours and the system caption (2.0 and 2.2), or the skinned black caption and borders
   that 2.3 paints in its non-client area. */
typedef enum iw_chrome
{
	IW_CHROME_SYSTEM,
	IW_CHROME_BLACK_SKIN
} iw_chrome;

/* The palette: GetSysColor colours (2.0 and 2.2), or the Mood ramp with the dark scheme and orange selection (2.3). */
typedef enum iw_palette
{
	IW_PALETTE_SYSTEM,
	IW_PALETTE_MOOD
} iw_palette;

/* The image pane's controls: a gutter toolbar at its edge with scroll bars that show only when the picture overflows
   (2.0 and 2.2), or a strip of controls, a thumbnail navigator and an info panel (2.3). */
typedef enum iw_image_controls
{
	IW_IMAGE_CONTROLS_GUTTER,
	IW_IMAGE_CONTROLS_STRIP
} iw_image_controls;

/* The status bar: two parts, the first owner-drawn (2.0 and 2.2), or three parts on the skinned bar (2.3). */
typedef enum iw_status_style
{
	IW_STATUS_TWO_PARTS,
	IW_STATUS_SKINNED_THREE_PARTS
} iw_status_style;

typedef struct iw_release
{
	uint32_t number; /* 20, 22 or 23: the release's number, and the first two digits of its executable's name */
	uint32_t major;  /* 2 */
	uint32_t minor;  /* 0, 2 or 3 */
	uint32_t year;   /* the About box's "released" year: 2001, 2003 or 2006 */

	iw_wstring name;       /* "ImageWalker 2.0": APP_VERSION_NAME. The log banner, test banner and About title use it */
	iw_wstring crash_name; /* "imagewalker20": the name legacy's Crash::Install gave: crash files and their caption */
	iw_wstring about_details; /* the About box's first sentence, which is release-specific */
	iw_wstring about_song;    /* "\"It Wasn't Me\" by Shaggy": the theme song's label */
	iw_wstring about_link;    /* the theme song's video address */

	iw_mode_selector mode_selector;
	iw_pane_style pane_style;
	iw_chrome chrome;
	iw_palette palette;
	iw_image_controls image_controls;
	iw_status_style status_style;

	bool favourites_bar;           /* 2.2 only: one button per favourite under the mode bar */
	bool mode_buttons_in_toolbars; /* 2.3 only: Folders, Search, Edit and Print are toggles in every toolbar */
	bool film_strip;               /* 2.0 and 2.2 only: ID_VIEW_FILMSTRIP, shown in full screen */
	bool info_panel;               /* 2.3 only: the compact info panel and histogram */
	bool mood_controls;            /* 2.3 only: the Mood slider and the Black background and Black skin checkboxes */
	bool full_screen_mode;         /* 2.0 and 2.2: full screen is a mode of the frame; 2.3 keeps a flag instead */

	iw_release_ops ops; /* the release's choices, each an entry the frame calls (iw_release_ops.h) */
} iw_release;

/* The one data file of this target defines the release. Shared code calls this once, at start-up, and keeps the pointer
   in app.rel. */
const iw_release* iw_release_get(void);

#ifdef __cplusplus
}
#endif

#endif
