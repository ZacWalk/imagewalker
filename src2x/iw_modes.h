/* ImageWalker 2.0, 2.2 and 2.3 in C: the mode selectors' shared hooks (iw_modes.c).

   The mode selector is the release's choice (iw_release_ops.h's mode_selector): 2.0's tab strip across the top, 2.2's bar down
   the left, or none, where 2.3's mode buttons are the toolbars' own toggles (iw_commands.c). A selector module (iw_modes_tabs.c or
   iw_modes_bar.c) registers its hooks from its attach entry, so the shared code calls the chosen selector through this table and
   links only the selector the release uses. The frame calls iw_modes_layout once the chrome rows have taken their height and
   before the content host is placed; the command table calls iw_modes_apply_state with each command's state. */

#ifndef IW_MODES_H
#define IW_MODES_H

#include "iw_sys.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw_modes_hooks
{
	/* Takes the selector's share of client (the rectangle below the chrome rows and above the status bar) and places its window
	   in what it takes; client shrinks to what is left. Not called in full screen. */
	void (*layout)(RECT* client);
	/* The state of a command the selector shows: checked marks the active mode and enabled greys a mode out. */
	void (*apply_state)(uint32_t id, bool enabled, bool checked);
	/* The favourites changed: a bar that lists them makes its buttons again. */
	void (*favourites_changed)(void);
} iw_modes_hooks;

/* Registers the hooks of the selector the release uses. Called from the selector's attach entry; a null field is not called. */
void iw_modes_register(const iw_modes_hooks* hooks);
/* The frame's call before the content host is placed: the registered selector takes its share of client. */
void iw_modes_layout(RECT* client);
/* The command table's call for each command it updates (the same rows that feed the toolbars and the menus). */
void iw_modes_apply_state(uint32_t id, bool enabled, bool checked);
/* The favourites changed (the navigation package and the options call it). */
void iw_modes_favourites_changed(void);

/* The release's entries (iw_release_ops.h): 2.0's tab strip (mode_selector), 2.2's column (mode_selector) and its favourites
   (favourites_bar). Each is defined in its selector's module. */
iw_status iw_modes_tabs_attach(HWND frame);
iw_status iw_modes_bar_attach(HWND frame);
iw_status iw_modes_favourites_attach(HWND frame);

#ifdef __cplusplus
}
#endif

#endif
