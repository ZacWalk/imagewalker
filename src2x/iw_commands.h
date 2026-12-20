/* ImageWalker 2.0, 2.2 and 2.3 in C: the command table, the command state and the routing of commands (iw_commands.c).

   The table is the legacy's s_commands (AppCommands.cpp lines 14 to 261): one row per command with its glyph, its IDs and
   its toolbar style. A row that only one release has carries the releases it belongs to, so one table serves all three:
   the 2.3 Edit Description row and the 2.0 and 2.2 Film Strip row sit at their own places in it. Commands are routed as
   the legacy did (CommandFrameBase::OnCommand): the active view first, unless the ID is a favourite or history range,
   then the frame's own commands and the handlers the modules registered. Their state comes the same way, and an ID that
   nothing claims is disabled and unchecked. */

#ifndef IW_COMMANDS_H
#define IW_COMMANDS_H

#include "iw_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The update flags of the legacy's CUpdateUIBase: the bars a command's state reaches. */
#define IW_UPD_MENUPOPUP 0x0001u /* its item in a popup menu */
#define IW_UPD_MENUBAR 0x0002u   /* its item in the menu bar's own list */
#define IW_UPD_TOOLBAR 0x0008u   /* its button in a toolbar */

/* The releases a table row or a toolbar entry belongs to: the 2.0 and 2.2 releases share the film strip and the tabs;
   2.3 has the Image menu's Metadata shortcut and the mode buttons in its toolbars. */
#define IW_RELEASES_2X 0x1u
#define IW_RELEASES_23 0x2u
#define IW_RELEASES_ALL (IW_RELEASES_2X | IW_RELEASES_23)

/* The image overlay's own chip and Close link toggle it, not the Metadata command. */
#define IW_COMMAND_IMAGE_INFO 40550u

/* The bit of the running release, from its mode-selector data. */
uint8_t iw_releases_current(void);

/* The glyph of a command in the command bitmap: the legacy's ImageIndex (ViewIcons.h). -1 for none. */
typedef enum iw_image_index
{
	IW_IMAGE_NONE = -1,
	IW_IMAGE_ACTUAL_SIZE = 1,
	IW_IMAGE_ARRANGE_ICONS_NAME = 2,
	IW_IMAGE_ARRANGE_ICONS_SIZE = 3,
	IW_IMAGE_ARRANGE_ICONS_TYPE = 4,
	IW_IMAGE_ARRANGE_ICONS_MODIFIED = 5,
	IW_IMAGE_BACK = 6,
	IW_IMAGE_COPY = 7,
	IW_IMAGE_COPY_TO = 8,
	IW_IMAGE_COPY_TO_NEW_LOCATION = 9,
	IW_IMAGE_CUT = 10,
	IW_IMAGE_DELETE = 11,
	IW_IMAGE_METADATA = 12,
	IW_IMAGE_TAG = 13,
	IW_IMAGE_METADATA_OPEN = 14,
	IW_IMAGE_DOWN = 15,
	IW_IMAGE_FIT = 20,
	IW_IMAGE_FOLDERS = 21,
	IW_IMAGE_GO_TO = 23,
	IW_IMAGE_GOTO_NEW_LOCATION = 24,
	IW_IMAGE_HELP = 25,
	IW_IMAGE_IMAGE_BACK = 26,
	IW_IMAGE_IMAGE_NEXT = 27,
	IW_IMAGE_MOVE_TO = 28,
	IW_IMAGE_MOVE_TO_NEW_LOCATION = 29,
	IW_IMAGE_NEW_FOLDER = 30,
	IW_IMAGE_NEXT = 31,
	IW_IMAGE_NORMAL = 32,
	IW_IMAGE_OK = 33,
	IW_IMAGE_OPTIONS = 34,
	IW_IMAGE_PAGE_SETUP = 35,
	IW_IMAGE_PARENT = 37,
	IW_IMAGE_PASTE = 38,
	IW_IMAGE_PROPERTIES = 39,
	IW_IMAGE_REFRESH = 40,
	IW_IMAGE_RENAME = 42,
	IW_IMAGE_SAVE = 43,
	IW_IMAGE_SEARCH_STOP = 45,
	IW_IMAGE_SEARCH_HERE = 46,
	IW_IMAGE_SEARCH_MY_PICTURES = 49,
	IW_IMAGE_SEARCH_ADVANCED = 50,
	IW_IMAGE_SHOW_FULL_SCREEN = 51,
	IW_IMAGE_THUMBNAIL_VIEW = 56,
	IW_IMAGE_THUMBNAIL_NORMAL = 57,
	IW_IMAGE_THUMBNAIL_DETAIL = 58,
	IW_IMAGE_THUMBNAIL_MATRIX = 59,
	IW_IMAGE_UNDO = 60,
	IW_IMAGE_UP = 61,
	IW_IMAGE_SAVE_AS = 71,
	IW_IMAGE_SAVE_CONTACT_SHEET = 75,
	IW_IMAGE_TOOL_JPEG = 76,
	IW_IMAGE_TOOL_CONVERT = 77,
	IW_IMAGE_ROTATE_FILES_LEFT = 86,
	IW_IMAGE_ROTATE_FILES_RIGHT = 87,
	IW_IMAGE_FILTER_CROP = 88,
	IW_IMAGE_FILTER_MULTIPLE = 19,
	IW_IMAGE_FILTER_COLOR = 91,
	IW_IMAGE_PRINT = 99,
	IW_IMAGE_PRINT_PREVIEW = 101,
	IW_IMAGE_COPY_IMAGE = 102,
	IW_IMAGE_HOME = 104,
	IW_IMAGE_OPEN = 105,
	IW_IMAGE_OPEN_CONTAINING = 109,
	IW_IMAGE_ABOUT = 96
} iw_image_index;

/* One command of the table. style is the toolbar button's BTNS_* style; string_id is the caption's string (its text before
   the first line feed is the caption, the text after it the tool tip), or -1 for none. */
typedef struct iw_command
{
	int32_t image;
	uint32_t id;
	uint32_t update; /* IW_UPD_* */
	uint8_t style;
	int32_t string_id;
	uint8_t releases; /* IW_RELEASES_* of the releases that have the row */
} iw_command;

/* The rows of the running release, in the legacy's order. */
size_t iw_command_count(void);
const iw_command* iw_command_at(size_t index);
/* The row of a command ID for the running release, or null when the table has no such row. */
const iw_command* iw_command_find(uint32_t id);

/* Routes a command the way the legacy's OnCommand does: the active view, then the frame's own commands, then the handlers
   the modules registered. The favourite and history ranges skip the view. True when the command was carried out. */
bool iw_command_invoke(uint32_t id);
/* The state of a command: its enabled and checked flags, asked of the active view, then the frame, then the handlers. A
   command that nothing claims is disabled and unchecked. */
void iw_command_state(uint32_t id, bool* enabled, bool* checked);
/* Applies every command's state to the menu bar and the toolbars (the legacy's EnableMenuItems). */
void iw_command_update_all(void);

/* The favourite and history ranges of ViewModelState.h: the menus of the copy-to, move-to, go-to and history lists. */
#define IW_HISTORY_BACK_FIRST 5000u
#define IW_HISTORY_BACK_LAST 5099u
#define IW_HISTORY_FORWARD_FIRST 5100u
#define IW_HISTORY_FORWARD_LAST 5199u
#define IW_COPYTO_FIRST 5200u
#define IW_COPYTO_LAST 5299u
#define IW_MOVETO_FIRST 5300u
#define IW_MOVETO_LAST 5399u
#define IW_GOTO_FIRST 5400u
#define IW_GOTO_LAST 5499u

#ifdef __cplusplus
}
#endif

#endif
