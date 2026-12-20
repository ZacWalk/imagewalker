/* ImageWalker 2.0, 2.2 and 2.3 in C: the command table, the command state and the routing of commands (iw_commands.h).

   The rows are the legacy's s_commands (AppCommands.cpp, 2.3), with the 2.0 and 2.2 Film Strip row in place of the 2.3
   Edit Description row. A row's releases decide whether the running release has it (iw_releases_current). */

#include "iw_commands.h"

#include "iw_app.h"
#include "iw_menu.h"
#include "iw_modes.h"
#include "iw_nav.h"
#include "iw_shell.h"
#include "iw_toolbar.h"

#include "resource.h"

#include <commctrl.h>
#include <windows.h>

#define IW_HELP_MAINFRAME 131181 /* helpids.h: the main window's topic */
#define IW_COMMAND_HANDLERS_MAX 32u

#define IW_ROW(image, id, update, style, string_id, releases)                                                          \
	{(image), (id), (update), (style), (string_id), (releases)}
#define IW_MENU_POPUP (IW_UPD_MENUPOPUP)
#define IW_MENU_TOOLBAR (IW_UPD_MENUPOPUP | IW_UPD_TOOLBAR)
#define IW_BAR_MENU_TOOLBAR (IW_UPD_MENUBAR | IW_UPD_TOOLBAR)

/* The table: 96 rows, of which the running release shows 95. The 2.3 Edit Description row is the 40th of 2.3's list and
   the film strip row the 69th of 2.0's; both lists are the rest in the same order. */
static const iw_command iw_command_rows[] = {
	IW_ROW(IW_IMAGE_ABOUT, ID_APP_ABOUT, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_APP_EXIT, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_BACK, ID_BROWSE_BACK, IW_MENU_TOOLBAR, BTNS_DROPDOWN, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NEXT, ID_BROWSE_FORWARD, IW_MENU_TOOLBAR, BTNS_DROPDOWN, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NEW_FOLDER, ID_BROWSE_NEWFOLDER, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_PARENT, ID_BROWSE_PARENT, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_RENAME, ID_BROWSE_RENAME, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_COPY_TO_NEW_LOCATION, ID_COPYTO_NEWLOCATION, IW_UPD_MENUPOPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_COPY, ID_EDIT_COPY, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_CUT, ID_EDIT_CUT, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_DELETE, ID_EDIT_DELETE, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_EDIT_INVERTSELECTION, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_COPY, ID_EDIT_COPY_PATHS, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_PASTE, ID_EDIT_PASTE, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_SAVE, ID_EDIT_SAVE, IW_MENU_TOOLBAR, 0, ID_EDIT_SAVE, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_EDIT_SAVE_MOVENEXT, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_SAVE_AS, ID_EDIT_SAVEAS, IW_MENU_TOOLBAR, 0, ID_EDIT_SAVEAS, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_EDIT_SELECT_ALL, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_EDIT_SELECTALLIMAGES, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_UNDO, ID_EDIT_UNDO_IMAGE, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_COPY_TO, ID_FILE_COPYTO, IW_BAR_MENU_TOOLBAR, BTNS_WHOLEDROPDOWN, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_GO_TO, ID_FILE_GOTO, IW_BAR_MENU_TOOLBAR, BTNS_WHOLEDROPDOWN, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_MOVE_TO, ID_FILE_MOVETO, IW_BAR_MENU_TOOLBAR, BTNS_WHOLEDROPDOWN, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_COPY_TO, ID_FILE_COPYTO_POPUP, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_MOVE_TO, ID_FILE_MOVETO_POPUP, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_OPEN, ID_FILE_OPEN, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_FILE_OPEN_WITH, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_OPEN_CONTAINING, ID_FILE_OPENCONTAINING, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_OPEN_CONTAINING, ID_FILE_EXPLORE, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_PAGE_SETUP, ID_FILE_PAGE_SETUP, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_PRINT, ID_FILE_PRINT, IW_MENU_TOOLBAR, 0, IDS_PRINT_NOW, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_PRINT_PREVIEW, ID_VIEW_PRINT, IW_MENU_TOOLBAR, BTNS_CHECK, IDS_PRINT, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_PROPERTIES, ID_FILE_PROPERTIES, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_FILTER, IW_UPD_MENUBAR, BTNS_WHOLEDROPDOWN, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_GOTO_ADDCURRENT, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_GOTO_NEW_LOCATION, ID_GOTO_NEWLOCATION, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_HELP, ID_HELP_FINDER, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_HOME, ID_HELP_IMAGEWALKERHOMEPAGE, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_COPY_IMAGE, ID_IMAGE_COPY, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_METADATA_OPEN, ID_IMAGE_SHOWMETADATA, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_23),
	IW_ROW(IW_IMAGE_NONE, ID_MOVECOPY_CLEARLOCATIONS, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_MOVE_TO_NEW_LOCATION, ID_MOVETO_NEWLOCATION, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_SAVE_CONTACT_SHEET, ID_FILE_PRINTING_SAVECONTACTSHEET, IW_MENU_TOOLBAR, 0,
           ID_FILE_PRINTING_SAVECONTACTSHEET, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_UP, ID_PP_BACK, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_DOWN, ID_PP_FORWARD, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_FIT, ID_SCALE_FIT, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_SCALE_FILL, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_ACTUAL_SIZE, ID_SCALE_100, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_SCALE_200, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_SCALE_50, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_SCALE_UP, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_SCALE_DOWN, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_SCALE_TOGGLE, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_IMAGE_NEXT, ID_IMAGE_NEXT, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_IMAGE_BACK, ID_IMAGE_PREVIOUS, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_OPTIONS, ID_TOOLS_OPTIONS, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_REFRESH, ID_VIEW_REFRESHX, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NORMAL, ID_VIEW_NORMAL, IW_MENU_TOOLBAR, 0, ID_VIEW_NORMAL, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_FILTER_COLOR, ID_VIEW_EDIT, IW_MENU_TOOLBAR, BTNS_CHECK, ID_VIEW_EDIT, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_UNDO, ID_EDIT_CANCEL_EDITS, IW_MENU_TOOLBAR, 0, ID_EDIT_CANCEL_EDITS, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_FILTER_CROP, ID_EDIT_CROP, IW_MENU_TOOLBAR, 0, ID_EDIT_CROP, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_FILTER_MULTIPLE, ID_EDIT_COMPARE, IW_MENU_TOOLBAR, BTNS_CHECK, ID_EDIT_COMPARE, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_ARRANGE_ICONS_NAME, ID_ARRANGEICONS_NAME, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_ARRANGE_ICONS_SIZE, ID_ARRANGEICONS_SIZE, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_ARRANGE_ICONS_TYPE, ID_ARRANGEICONS_TYPE, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_ARRANGE_ICONS_MODIFIED, ID_ARRANGEICONS_MODIFIED, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_ARRANGE_ICONS_MODIFIED, ID_ARRANGEICONS_DATETAKEN, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_ARRANGEICONS_MORE, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_SHOW_FULL_SCREEN, ID_VIEW_IMAGEFULLSCREEN, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	/* The 2.0 and 2.2 film strip row, between the full screen command and the arrange command (2.0 and 2.2 only). */
	IW_ROW(IW_IMAGE_THUMBNAIL_NORMAL, ID_VIEW_FILMSTRIP, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_2X),
	IW_ROW(IW_IMAGE_ARRANGE_ICONS_NAME, ID_VIEW_ARRANGEICONS, IW_MENU_TOOLBAR, BTNS_WHOLEDROPDOWN, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_THUMBNAIL_VIEW, ID_THUMBNAILS, IW_MENU_TOOLBAR, BTNS_WHOLEDROPDOWN, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_THUMBNAIL_NORMAL, ID_THUMBNAILS_THUMBNAIL, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_THUMBNAIL_DETAIL, ID_THUMBNAILS_DETAIL, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_THUMBNAIL_MATRIX, ID_THUMBNAILS_MATRIX, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_FOLDERS, ID_VIEW_FOLDERS, IW_MENU_TOOLBAR, BTNS_CHECK, IDS_FOLDERS, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_METADATA, ID_VIEW_DESCRIPTION, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_VIEW_ADVANCEDIMAGE, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_OPTIONS_SHOWDESCRIPTIONSINDETAIL, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_OPTIONS_SHOWHIDDENFILES, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_OPTIONS_SHOWMETADATAMARKERS, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_OPTIONS_SHOWTHUMBNAILTOOLTIPS, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_OPTIONS_USESHORTDATES, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_OPTIONS_ZOOMTHUMBNAILSINMATRIXVIEW, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_SEARCH_ADVANCED, ID_VIEW_SEARCHADVANCED, IW_MENU_TOOLBAR, BTNS_CHECK, IDS_SEARCH, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_TOOL_CONVERT, ID_TOOLS_CONVERTIMAGES, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_TOOL_JPEG, ID_TOOLS_LOSSLESS, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_TOOLS_RESIZE, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_OK, ID_OK, IW_MENU_TOOLBAR, 0, ID_OK, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_SEARCH_HERE, ID_SEARCH_CURRENT, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_SEARCH_MY_PICTURES, ID_SEARCH_MYPICTURES, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_SEARCH_STOP, ID_SEARCH_STOP, IW_MENU_TOOLBAR, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_SEARCH_IMAGESINSUBFOLDERS, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_NONE, ID_TAG_SELECT, IW_MENU_POPUP, 0, -1, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_ROTATE_FILES_LEFT, ID_EDIT_ROTATELEFT, IW_MENU_TOOLBAR, 0, ID_EDIT_ROTATELEFT, IW_RELEASES_ALL),
	IW_ROW(IW_IMAGE_ROTATE_FILES_RIGHT, ID_EDIT_ROTATERIGHT, IW_MENU_TOOLBAR, 0, ID_EDIT_ROTATERIGHT, IW_RELEASES_ALL),
};

#define IW_COMMAND_ROWS (sizeof iw_command_rows / sizeof iw_command_rows[0])

static const iw_command_handler* iw_command_handlers[IW_COMMAND_HANDLERS_MAX];
static size_t iw_command_handler_count;

uint8_t iw_releases_current(void)
{
	return app.rel->mode_buttons_in_toolbars ? IW_RELEASES_23 : IW_RELEASES_2X;
}

size_t iw_command_count(void)
{
	const uint8_t current = iw_releases_current();
	size_t count = 0;
	for (size_t i = 0; i < IW_COMMAND_ROWS; ++i)
	{
		if ((iw_command_rows[i].releases & current) != 0) ++count;
	}
	return count;
}

const iw_command* iw_command_at(size_t index)
{
	const uint8_t current = iw_releases_current();
	for (size_t i = 0; i < IW_COMMAND_ROWS; ++i)
	{
		if ((iw_command_rows[i].releases & current) == 0) continue;
		if (index == 0) return &iw_command_rows[i];
		--index;
	}
	return NULL;
}

const iw_command* iw_command_find(uint32_t id)
{
	const uint8_t current = iw_releases_current();
	for (size_t i = 0; i < IW_COMMAND_ROWS; ++i)
	{
		if (iw_command_rows[i].id == id && (iw_command_rows[i].releases & current) != 0) return &iw_command_rows[i];
	}
	return NULL;
}

/* A handler is registered once: a start-up that runs again, as each test frame does, finds its handler in the table. */
bool iw_ui_register_command(const iw_command_handler* handler)
{
	if (handler == NULL) return false;
	for (size_t i = 0; i < iw_command_handler_count; ++i)
	{
		if (iw_command_handlers[i] == handler) return true;
	}
	if (iw_command_handler_count >= IW_COMMAND_HANDLERS_MAX) return false;
	iw_command_handlers[iw_command_handler_count++] = handler;
	return true;
}

static const iw_command_handler* iw_command_handler_for(uint32_t id)
{
	for (size_t i = 0; i < iw_command_handler_count; ++i)
	{
		const iw_command_handler* h = iw_command_handlers[i];
		if (id >= h->first && id <= h->last) return h;
	}
	return NULL;
}

static bool iw_command_is_range(uint32_t id)
{
	return (id >= IW_HISTORY_BACK_FIRST && id <= IW_HISTORY_BACK_LAST) ||
	       (id >= IW_HISTORY_FORWARD_FIRST && id <= IW_HISTORY_FORWARD_LAST) ||
	       (id >= IW_COPYTO_FIRST && id <= IW_COPYTO_LAST) || (id >= IW_MOVETO_FIRST && id <= IW_MOVETO_LAST) ||
	       (id >= IW_GOTO_FIRST && id <= IW_GOTO_LAST);
}

/* Copies or moves the view's selection into the favourite folder the range names (the legacy's Favourite.OnCopyTo and
   OnMoveTo). The favourite moves to the front of the list as a use does. */
static bool iw_command_favourite_transfer(uint32_t id, iw_view* view)
{
	const bool move = id >= IW_MOVETO_FIRST && id <= IW_MOVETO_LAST;
	const size_t index = move ? id - IW_MOVETO_FIRST : id - IW_COPYTO_FIRST;
	iw_wstring destination = {NULL, 0};
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	bool done = false;
	if (view != NULL && view->ops->selected_paths != NULL && iw_nav_favourite_use(&app.settings, index, &destination))
	{
		iw_wstring selection = {NULL, 0};
		if (view->ops->selected_paths(view, &scratch, &selection) == IW_OK && selection.len > 0)
		{
			iw_wstring sources[1] = {selection};
			done = iw_shell_transfer(app.ui.main, &scratch, sources, 1, destination, move) == IW_OK;
		}
	}
	iw_arena_free(&scratch);
	return done;
}

static bool iw_command_frame_invoke(uint32_t id)
{
	switch (id)
	{
	case ID_APP_EXIT: PostMessageW(app.ui.main, WM_CLOSE, 0, 0); return true;

	case ID_HELP_FINDER: iw_help_open(app.ui.main, IW_HELP_MAINFRAME); return true;

	case ID_HELP_IMAGEWALKERHOMEPAGE:
	{
		iw_arena scratch;
		iw_arena_init_growable(&scratch, 0);
		iw_shell_open_url(app.ui.main, &scratch, IW_WSTR("http://www.ImageWalker.com"));
		iw_arena_free(&scratch);
		return true;
	}

	case ID_VIEW_SEARCHADVANCED:
		iw_frame_set_mode(iw_frame_mode() == IW_MODE_SEARCH ? IW_MODE_NORMAL : IW_MODE_SEARCH);
		return true;

	case ID_VIEW_FOLDERS:
		iw_frame_set_mode(iw_frame_mode() == IW_MODE_FOLDERS ? IW_MODE_NORMAL : IW_MODE_FOLDERS);
		return true;

	case ID_VIEW_DESCRIPTION:
		iw_frame_set_mode(iw_frame_mode() == IW_MODE_METADATA ? IW_MODE_NORMAL : IW_MODE_METADATA);
		return true;

	case ID_IMAGE_SHOWMETADATA:
		if (!app.rel->mode_buttons_in_toolbars) return false;
		iw_frame_set_mode(IW_MODE_METADATA);
		return true;

	case ID_VIEW_NORMAL: iw_frame_set_mode(IW_MODE_NORMAL); return true;

	/* Every mode button toggles: pressing the one that is already down is the way back to the plain items view. */
	case ID_VIEW_EDIT: iw_frame_set_mode(iw_frame_mode() == IW_MODE_EDIT ? IW_MODE_NORMAL : IW_MODE_EDIT); return true;

	case ID_VIEW_PRINT:
		iw_frame_set_mode(iw_frame_mode() == IW_MODE_PRINT ? IW_MODE_NORMAL : IW_MODE_PRINT);
		return true;

	/* Ctrl+P outside print mode. Nobody else claims it there. */
	case ID_FILE_PRINT:
		if (iw_frame_mode() == IW_MODE_PRINT) return false;
		iw_frame_set_mode(IW_MODE_PRINT);
		return true;

	case ID_VIEW_IMAGEFULLSCREEN: iw_frame_show_image_full_screen(); return true;

	/* Stepping the picture is the same gesture whatever the mode, so the items view takes it. */
	case ID_IMAGE_NEXT:
	case ID_IMAGE_PREVIOUS:
	{
		iw_view* normal = iw_frame_view(IW_VIEW_NORMAL);
		return normal != NULL && normal->ops->invoke != NULL && normal->ops->invoke(normal, id);
	}

	/* Both of these only open their own drop-down. */
	case ID_THUMBNAILS:
	case ID_VIEW_ARRANGEICONS: return true;
	}
	return false;
}

static bool iw_command_frame_state(uint32_t id, bool* enabled, bool* checked)
{
	switch (id)
	{
	case ID_VIEW_IMAGEFULLSCREEN: *checked = iw_frame_full_screen(); return true;

	/* Print mode steps pages instead, on ID_PP_BACK and ID_PP_FORWARD. */
	case ID_IMAGE_NEXT:
	case ID_IMAGE_PREVIOUS: *enabled = iw_frame_mode() != IW_MODE_PRINT && iw_frame_has_images(); return true;

	/* About and Options are the dialogs' (iw_dlg.h): their state is the handler's, so the frame does not answer for them. */
	case ID_HELP_FINDER:
	case ID_HELP_IMAGEWALKERHOMEPAGE:
	case ID_THUMBNAILS:
	case ID_VIEW_ARRANGEICONS:
	case ID_APP_EXIT: return true;

	case ID_VIEW_NORMAL: *checked = iw_frame_mode() == IW_MODE_NORMAL; return true;

	case ID_VIEW_EDIT:
		*checked = iw_frame_mode() == IW_MODE_EDIT;
		*enabled = iw_frame_can_enter_edit();
		return true;

	case ID_VIEW_PRINT: *checked = iw_frame_mode() == IW_MODE_PRINT; return true;

	/* Claimed here only outside print mode, where the print view answers for it. */
	case ID_FILE_PRINT: return iw_frame_mode() != IW_MODE_PRINT;

	/* All five modes are one list on one variable, so every mode button is live from every mode. */
	case ID_VIEW_FOLDERS: *checked = iw_frame_mode() == IW_MODE_FOLDERS; return true;

	case ID_VIEW_SEARCHADVANCED: *checked = iw_frame_mode() == IW_MODE_SEARCH; return true;

	case ID_VIEW_DESCRIPTION:
		*checked = iw_frame_mode() == IW_MODE_METADATA;
		return true;

	case ID_IMAGE_SHOWMETADATA: return app.rel->mode_buttons_in_toolbars;
	}
	return false;
}

/* The commands that add, use or transfer a favourite change the favourites the mode selectors show. */
static bool iw_command_changes_favourites(uint32_t id)
{
	return id == ID_GOTO_ADDCURRENT || (id >= IW_COPYTO_FIRST && id <= IW_MOVETO_LAST) ||
	       (id >= IW_GOTO_FIRST && id <= IW_GOTO_LAST);
}

static bool iw_command_route(uint32_t id)
{
	const bool ranged = iw_command_is_range(id);
	iw_view* view = iw_frame_active_view();

	if (ranged)
	{
		if (id >= IW_COPYTO_FIRST && id <= IW_MOVETO_LAST) return iw_command_favourite_transfer(id, view);
		iw_view* normal = iw_frame_view(IW_VIEW_NORMAL);
		return normal != NULL && normal->ops->invoke != NULL && normal->ops->invoke(normal, id);
	}

	if (view != NULL && view->ops->invoke != NULL && view->ops->invoke(view, id)) return true;
	if (iw_command_frame_invoke(id)) return true;

	const iw_command_handler* handler = iw_command_handler_for(id);
	return handler != NULL && handler->invoke != NULL && handler->invoke(handler->ctx, id);
}

bool iw_command_invoke(uint32_t id)
{
	const bool done = iw_command_route(id);
	if (done && iw_command_changes_favourites(id)) iw_modes_favourites_changed();
	return done;
}

void iw_command_state(uint32_t id, bool* enabled, bool* checked)
{
	/* The legacy's rule: enabled and unchecked by default; the view is asked first, then the frame, then the handlers.
	   An ID that none of them answers is disabled and unchecked. */
	bool e = true;
	bool c = false;
	iw_view* view = iw_frame_active_view();
	bool answered = view != NULL && view->ops->command_state != NULL && view->ops->command_state(view, id, &e, &c);
	if (!answered) answered = iw_command_frame_state(id, &e, &c);
	if (!answered)
	{
		const iw_command_handler* handler = iw_command_handler_for(id);
		if (handler != NULL)
		{
			answered = true;
			if (handler->state != NULL) answered = handler->state(handler->ctx, id, &e, &c);
		}
	}
	if (!answered)
	{
		e = false;
		c = false;
	}
	*enabled = e;
	*checked = c;
}

void iw_command_update_all(void)
{
	const uint8_t current = iw_releases_current();
	for (size_t i = 0; i < IW_COMMAND_ROWS; ++i)
	{
		const iw_command* row = &iw_command_rows[i];
		if ((row->releases & current) == 0) continue;
		bool enabled = true;
		bool checked = false;
		iw_command_state(row->id, &enabled, &checked);
		iw_menu_apply_state(row->id, row->update, enabled, checked);
		iw_toolbar_apply_state(row->id, enabled, checked);
		iw_modes_apply_state(row->id, enabled, checked);
	}
}
