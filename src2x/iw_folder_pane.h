/* ImageWalker 2.0, 2.2 and 2.3 in C: the items pane, its cell geometry, the folder tree, the address combo and the normal
   view that holds the items pane and the image pane side by side.

   The legacy CFolderCtrl (ViewFolderCtrl.h, with ViewFolderWindow.h, ViewFolderDrop.h and ViewToolTip.h), the FolderLayout
   templates of ViewFolderLayout.h, the NormalView of ViewNormal.h, the shell tree of shelltree.h and the address bar of
   addressbar.h are ported here. The geometry is pure: iw_folder_layouts.c computes every cell from the layout input, so the
   same numbers drive the paint, the hit tests, the scroll sizes and the test golden, which the legacy FolderLayout classes
   produced at git HEAD.

   Memory. A layout's arrays (the strip's slots and the detail rows) live in an arena the caller gives iw_layout_build, which
   is restored when the layout is rebuilt; nothing is allocated per item or per paint. The pane, the tree, the address combo
   and the normal view are one static state each, in their modules. */

#ifndef IW_FOLDER_PANE_H
#define IW_FOLDER_PANE_H

#include "iw_base.h"
#include "iw_folder.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The items pane's view modes. The values are the legacy's FolderDisplayMode, which the ini stores as FolderView. */
typedef enum iw_folder_view
{
	IW_FOLDER_VIEW_NORMAL = 0, /* the thumbnails: a grid of cells with the annotations under each picture */
	IW_FOLDER_VIEW_DETAIL = 1, /* one row per item: the thumbnail, then the values (and a description, in 2.2) */
	IW_FOLDER_VIEW_MATRIX = 2  /* the whole folder on one screen: cells sized to fit */
} iw_folder_view;

/* The window class of the folder tree's pane (the wrapper that holds the shell tree and forwards its notifications). */
#define IW_CLASS_FOLDER_TREE_PANE L"ImageWalkerFolderTreePane"
/* The items pane's gutter: the view strip's own window classes are the system's; the names are the legacy's control IDs. */
#define IW_FOLDER_ID_SCROLL 0x8061u  /* ID_FOLDER_SCROLL, the gutter's scroll bar (2.0 and 2.2) */
#define IW_FOLDER_ID_VIEWBAR 0x8062u /* ID_FOLDER_VIEWBAR, the gutter's view strip (2.0 and 2.2) */

/* ---- Layout cells (iw_folder_layouts.c) ---------------------------------------------------------------------------------- */

/* The padding a cell gives its picture, at 96 dpi as the legacy: THUMB_PADDING. The cell is the picture box plus four
   paddings in each direction (two each side), then the text lines. */
#define IW_THUMB_PADDING 2

/* What a layout is built from: the view, the film strip, the picture box and the window's measures. */
typedef struct iw_layout_input
{
	iw_folder_view view;
	bool strip; /* the full screen film strip: the Normal cell, one row, pictures only */
	SIZE box;   /* GetThumbnailSize(): the picture box */
	UINT dpi;
	int32_t annotations;    /* the annotation lines under a picture: the count of ViewAnnotations */
	int32_t text_extent;    /* App.m_nTextExtent: the height of "X" in the thumbnail text style */
	SIZE client;            /* the client size the cells are measured against */
	POINT offset;           /* the scroll offset, which a build keeps unless it centres the cells */
	int32_t origin_y;       /* the screen origin: the detail header's height in 2.2, else 0 */
	size_t count;           /* the items */
	const uint8_t* picture; /* strip: per item, nonzero for a picture; null when every item is one */
	const int32_t*
		row_text; /* detail: per item, the height its text needs, text extent included; null for uniform rows */
} iw_layout_input;

/* The layout a build computes. The arrays point into the arena the build was given. */
typedef struct iw_layout
{
	iw_folder_view view;
	bool strip;
	SIZE cell;    /* the cell: the picture box plus its padding and the text lines; a detail row's base height */
	SIZE picture; /* the picture box inside a cell */
	int32_t padding;
	SIZE centre;         /* the centre of the picture inside a cell */
	int32_t text_height; /* the text lines under the picture (Normal and strip) */
	int32_t text_extent; /* as in the input */
	POINT origin;        /* the screen origin (x is always 0) */
	SIZE client;         /* as in the input */
	int32_t columns;     /* cells per row: the legacy's _nThumbsX */
	int32_t rows;        /* rows of cells: the legacy's _nThumbsY */
	size_t count;        /* the items */
	const int32_t*
		row_top; /* detail: count + 1 prefix sums of the row heights, or null when every row is the cell's height */
	const int32_t* slot_of; /* strip: per item, its slot, or -1 for none */
	const int32_t* item_of; /* strip: per slot, its item */
	size_t slots;           /* strip: the pictures */
	SIZE scroll_all;        /* the scroll extent: the legacy's m_sizeAll */
	SIZE scroll_line;       /* the arrow step */
	SIZE scroll_page;       /* the page step */
	POINT offset;           /* the scroll offset the layout asks for (centred in Normal and Matrix) */
} iw_layout;

/* Builds the layout for in. Arrays go into arena, which the caller restores or frees before the next build. Returns
   IW_RESOURCE_LIMIT when the arena refuses them. */
iw_status iw_layout_build(iw_layout* layout, const iw_layout_input* in, iw_arena* arena);

/* The cell of an item in the layout's own coordinates (the legacy GetThumbPoint and GetThumbSize). Item must be valid. */
POINT iw_layout_point(const iw_layout* layout, size_t item);
SIZE iw_layout_item_size(const iw_layout* layout, size_t item);
/* The cached thumbnail's destination and visible crop in layout coordinates. Matrix hover grows to the cached pixels,
   never to the original photo's dimensions; zoom is 0 to 100. Other layouts fit without enlarging. */
RECT iw_layout_thumbnail_rect(const iw_layout* layout, size_t item, SIZE thumbnail, int32_t zoom, RECT* crop);
/* The item's rectangle, as GetThumbRect: its cell, with the text of the focus item united in (Normal and strip).
   text is the measured size of the item's text, which the caller measures with the thumbnail text style. */
RECT iw_layout_item_rect(const iw_layout* layout, size_t item, bool focus, SIZE text);
/* The width the focus item's text is measured in (the legacy's GetTextRect: the cell less its padding). */
int32_t iw_layout_text_width(const iw_layout* layout);

/* ThumbFromPoint: the item under a point in the layout's coordinates (the point with the scroll offset added), or -1. */
int32_t iw_layout_item_at(const iw_layout* layout, int32_t x, int32_t y);
/* ClosestThumbFromPoint: the item nearest a point, clamped to the items; 0 when there are none. */
int32_t iw_layout_closest(const iw_layout* layout, int32_t x, int32_t y);
/* NearestItem: the item a step from item lands on in this layout (the strip skips the non-pictures). */
int32_t iw_layout_nearest(const iw_layout* layout, int32_t item);
/* StepItem: the item step places away from item (step is -1 or +1 in the layout's order). */
int32_t iw_layout_step(const iw_layout* layout, int32_t item, int32_t step);
/* IsSingleRow: true for the film strip, which steps Up and Down along its one row. */
bool iw_layout_single_row(const iw_layout* layout);
/* The item's right-hand edge in the scroll extent: the strip's and detail's rows are as wide as the scroll extent. */
int32_t iw_layout_row_width(const iw_layout* layout);

/* ---- The items pane (iw_folder_pane.c) ----------------------------------------------------------------------------------- */

/* Registers the pane's window class. Idempotent per process. False when the class cannot be registered. */
bool iw_folder_pane_register(void);
/* Creates the items pane under parent. Returns null on failure. The pane is hidden until its normal view shows it. */
HWND iw_folder_pane_create(HWND parent);
/* The pane's window, or null when it has not been created. */
HWND iw_folder_pane_window(void);
/* The view modes and the film strip (full screen): the legacy SetViewMode and SetFilmStrip. */
void iw_folder_pane_set_view(iw_folder_view view);
iw_folder_view iw_folder_pane_view(void);
void iw_folder_pane_set_film_strip(bool film_strip);
bool iw_folder_pane_film_strip(void);
/* The thumbnail box: the legacy's GetThumbnailSize, from the slider's size and the maximum box (ThumbCX and ThumbCY). */
SIZE iw_folder_pane_thumbnail_box(void);
/* FileSize::ToString: a size in kb, or in mb above one megabyte, with two decimals grouped by the user's locale. out is
   NUL-terminated; returns the length without the NUL. */
size_t iw_folder_pane_size_text(uint64_t bytes, wchar_t* out, size_t capacity);
/* Called when the thumbnails, the folder or the selection change (the legacy OnThumbsLoaded, OnFolderChanged, OnSelectionChanged,
   OnFocusChanged and the refresh path). */
/* The height of a cell in the current layout (the film strip's height is one row of them). */
int32_t iw_folder_pane_preferred_strip_height(void);
void iw_folder_pane_set_strip_resizing(bool resizing);
void iw_folder_pane_on_folder_changed(void);
void iw_folder_pane_on_folder_refreshed(void);
void iw_folder_pane_on_thumbnails_changed(void);
void iw_folder_pane_on_selection_changed(void);
void iw_folder_pane_on_thumbnail_size_changed(bool tracking);
void iw_folder_pane_set_dpi(void);
void iw_folder_pane_on_options_changed(void);
/* The pane's timer (the frame's 50 ms timer, through the normal view): the hover zoom animates, and a due refresh runs. */
void iw_folder_pane_on_timer(void);
/* Opens the focused item: a picture goes full screen when the setting asks (or always_full), anything else opens with its
   default verb (the legacy OpenFocusItem). */
void iw_folder_pane_open_focus(bool can_full_screen, bool always_full_screen);
/* The pane's keys and mouse, for the scripts of the tests: a key as WM_KEYDOWN would take it (VK_* or a letter or digit). */
void iw_folder_pane_key(uint32_t key);
/* Copy, cut and paste of the selection (the legacy Copy, Cut and Paste of CFolderCtrl): the clipboard of the items. */
void iw_folder_pane_copy(bool move);
void iw_folder_pane_paste(void);
/* New Folder in the open folder, and New Image written from the clipboard (the legacy CreateFolder and SaveNewImage). */
bool iw_folder_pane_create_folder(void);
bool iw_folder_pane_save_new_image(const iw_image* image);
/* The commands of the pane: its selection, clipboard, sort, view mode, folder and shell verbs. False when the pane does not own
   the ID (rename, tags, the sort dialog and the tools belong to WP10's dialogs, which run them). */
bool iw_folder_pane_invoke(uint32_t id);
bool iw_folder_pane_command_state(uint32_t id, bool* enabled, bool* checked);
/* The selection and focus moves the menus and keys make, for the commands of the normal view. */
void iw_folder_pane_select(int32_t item, uint32_t modifiers);
void iw_folder_pane_home(void);
void iw_folder_pane_end(void);
void iw_folder_pane_left(void);
void iw_folder_pane_right(void);
/* The hover zoom and the typed letters: the item the mouse is over, or -1 (the legacy _nHoverItem). */
int32_t iw_folder_pane_hover_item(void);
/* Calls the item's tool tip text into out (the legacy GetToolTip): the picture's values as "Title: value" lines, or the shell's
   info tip for a file that is not a picture. out's text is in a. */
bool iw_folder_pane_tooltip_text(iw_arena* a, size_t item, iw_wstring* out);
/* The item text the annotations show, joined by CRLF (the legacy GetItemFormatText). */
bool iw_folder_pane_item_text(iw_arena* a, size_t item, iw_wstring* out);

/* ---- The folder tree (iw_folder_tree.c) ---------------------------------------------------------------------------------- */

/* Registers the tree pane's class. */
bool iw_folder_tree_register(void);
/* The attach entry (iw_release_ops.h): creates the folder tree pane under the content host and stores it in app.ui. */
iw_status iw_folder_tree_attach(HWND frame);
/* Selects the open folder in the tree, expanding its path (the legacy SetSelectedFolder). */
void iw_folder_tree_select_open(void);
/* Refreshes the tree after the open folder changed (the frame's folder change). */
void iw_folder_tree_folder_changed(void);
/* The tree pane's own window: its handle, or null. */
HWND iw_folder_tree_window(void);

/* ---- The address combo (iw_address.c) ------------------------------------------------------------------------------------ */

/* The attach entry: creates the address combo as a child of the frame, a chrome row of its own (app.ui.address_bar). */
iw_status iw_address_attach(HWND frame);
/* Shows the open folder in the combo's edit box (the legacy OnFolderChanged of the address bar). */
void iw_address_folder_changed(void);
/* The address combo's window, or null. */
HWND iw_address_window(void);

/* ---- The normal view (iw_normal_view.c) ----------------------------------------------------------------------------------- */

/* The attach entry (iw_release_ops.h, normal_view): creates the normal view's root window with the items pane, the splitter
   and the image pane (WP9's iw_image_pane_create), and registers IW_VIEW_NORMAL. */
iw_status iw_normal_view_attach(HWND frame);
/* The normal view's root window, or null. */
HWND iw_normal_view_window(void);
/* The items pane's selection or focus changed: the normal view shows the focus item (or the selection's collage and compare,
   in WP9's pane) and the commands follow. focus_changed is true when the focus item moved. */
void iw_normal_view_items_changed(bool focus_changed);

#ifdef __cplusplus
}
#endif

#endif
