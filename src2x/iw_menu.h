/* ImageWalker 2.0, 2.2 and 2.3 in C: the menu bar, its popups and their labels (iw_menu.c).

   The frame's menu is IDR_MAINFRAME. It is loaded once and its labels are rewritten as the legacy's UpdateMenuStrings
   rewrote them: the first character of each item that no earlier item of its menu tree has used gets an ampersand (case
   sensitive, spaces skipped), and the text after a tab is replaced by the accelerators of the command, joined with the
   "or" string and the modifier words. The menu is not set on the frame: the command bar window shows it across the
   frame's first chrome row, as the legacy's CCommandBarCtrl did, and tracks its popups with the flat look and the
   icons of the command bitmap. */

#ifndef IW_MENU_H
#define IW_MENU_H

#include "iw_ui.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* Loads the frame's menu and accelerator table, writes the labels, and creates the command bar under frame. The menu is
   kept by the bar, not set on the frame. False when the menu cannot be made. */
bool iw_menu_create(HWND frame, HWND* bar_out);
/* Destroys the menu and frees the accelerator table, after the bar has gone. */
void iw_menu_free(void);
/* The frame's accelerator table, translated by the key ladder after the keys of the views. */
HACCEL iw_menu_accelerators(void);
/* The menu the bar shows, as loaded: the tests dump it. Null before iw_menu_create and after iw_menu_free. */
HMENU iw_menu_handle(void);
/* Applies a command's enabled and checked state to its menu items in every menu of the bar, for the bars its update
   flags name (the legacy's UPDUI_MENUBAR and UPDUI_MENUPOPUP). */
void iw_menu_apply_state(uint32_t id, uint32_t update, bool enabled, bool checked);
/* Tracks a popup at a screen point, owned by owner, with the flat look and the icons of the command bitmap. Returns the
   result of TrackPopupMenuEx. */
bool iw_menu_track(HWND owner, HMENU menu, UINT flags, int x, int y);
/* A popup of the command bar is open (the legacy's m_bMenuActive), and the keyboard cues are shown (m_bShowKeyboardCues). */
bool iw_menu_active(void);
bool iw_menu_cues(void);
/* Owner-drawn items: measure and draw, for the frame's WM_MEASUREITEM and WM_DRAWITEM. True when handled. */
bool iw_menu_measure(MEASUREITEMSTRUCT* measure);
bool iw_menu_draw(DRAWITEMSTRUCT* draw);
/* The frame's WM_NEXTMENU while a popup is tracked: Left and Right move to the neighbouring menu of the bar. True when the
   message was answered. */
bool iw_menu_next(WPARAM key, MDINEXTMENU* next);
/* The frame's WM_INITMENUPOPUP, WM_UNINITMENUPOPUP and WM_MENUSELECT: a submenu opened inside a tracked popup takes the
   same owner-drawn look, and the bar tracks submenu nesting for Left and Right arrow switching. */
void iw_menu_popup_opened(HMENU menu);
void iw_menu_popup_closed(HMENU menu);
void iw_menu_selected(UINT flags);
/* The command bar's Alt-letter and F10 keys: a letter opens the menu whose mnemonic it is. True when the key was used. */
bool iw_menu_key(UINT message, WPARAM key);

#ifdef __cplusplus
}
#endif

#endif
