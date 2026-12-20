/* ImageWalker 2.0, 2.2 and 2.3 in C: the three toolbars of the chrome (iw_toolbar.c).

   The main toolbar holds the items modes' commands, the edit toolbar the edit mode's and the print toolbar the print
   mode's. Each is a TOOLBARCLASSNAME window made from its layout table: a zero entry is a separator, an entry without a
   command row is dropped, a caption is the text before the first line feed of the command's string, and its tool tip the
   text after it. 2.3 puts the four mode buttons first in every toolbar. The frame shows the toolbar the view asks for, and
   a command's enabled and checked states reach every toolbar that holds its button. */

#ifndef IW_TOOLBAR_H
#define IW_TOOLBAR_H

#include "iw_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum iw_toolbar_kind
{
	IW_TOOLBAR_MAIN,
	IW_TOOLBAR_EDIT,
	IW_TOOLBAR_PRINT,
	IW_TOOLBAR_COUNT
} iw_toolbar_kind;

/* The control IDs the legacy gave the toolbars. The main toolbar is IDR_MAINFRAME (100). */
#define IW_TOOLBAR_ID_EDIT 30011u
#define IW_TOOLBAR_ID_PRINT 30006u

/* Creates the three toolbars under parent and writes their handles to out, in the order of iw_toolbar_kind. They start
   hidden: the chrome layout shows the one the view asks for. False when one could not be made. */
bool iw_toolbar_create(HWND parent, HWND out[IW_TOOLBAR_COUNT]);
/* The glyph list every toolbar and the command bar share: the command bitmap's 16 by 16 pictures with their alpha. Created
   on first use, and destroyed by iw_toolbar_free. */
HIMAGELIST iw_toolbar_glyphs(void);
/* Frees the glyph list the toolbars share. Called at exit, after the windows have gone. */
void iw_toolbar_free(void);
void iw_toolbar_set_dpi(void);
/* The buttons a toolbar holds for the running release, separators included. */
size_t iw_toolbar_button_count(iw_toolbar_kind kind);
/* Sets a command's enabled and checked state on the button of every toolbar that holds it. */
void iw_toolbar_apply_state(uint32_t id, bool enabled, bool checked);
/* Answers a toolbar's TBN_GETINFOTIPW for its frame: the tool tip of the button in the notification. True when handled. */
bool iw_toolbar_notify(const NMHDR* header);

#ifdef __cplusplus
}
#endif

#endif
