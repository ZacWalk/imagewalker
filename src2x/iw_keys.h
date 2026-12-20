/* ImageWalker 2.0, 2.2 and 2.3 in C: the key ladder, which every message passes before it is translated and dispatched
   (iw_ui.h, iw_main.c). The order is the legacy's PreTranslateMessage (AppMainFrame.cpp): the address bar; Ctrl+F4 with no
   menu active, which runs the Escape ladder or else closes the window; a focused edit control takes every key but Escape;
   with no menu and no keyboard cues, the search panel, the view, Alt+Enter in edit mode, Enter in the items modes and full
   screen, and Z and E over the image pane; then the Control key's state, Escape, the menu bar's keys, and the frame's
   accelerator table. */

#ifndef IW_KEYS_H
#define IW_KEYS_H

#include "iw_ui.h"

#include <stdbool.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* Returns true when the message was used and must not be dispatched (see iw_ui.h). */
bool iw_keys_pre_translate(MSG* msg);

#ifdef __cplusplus
}
#endif

#endif
