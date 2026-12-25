/* ImageWalker 2.0, 2.2 and 2.3 in C: what the windows share.

   The main window (WP7) is the frame every pane lives in. This header is the contract the panes and views code
   against: the window classes, the messages the workers post, the frame's state and its handles, the view interface
   the frame drives, the commands a module claims outside the views, and the entry points one package calls in another.

   Ownership of the windows. The frame creates the chrome: the frame window, the command bar (the menu bar, iw_menu.c),
   the three toolbars (iw_toolbar.c), the logo (iw_chrome.c) and the content host, the window that holds the side pane,
   the splitter and the active view. Every other window is created by an attach entry of the release's table
   (iw_release_ops.h): the status bar, the address bar, the folder tree, the search panel, the splitter and the views.
   An attach entry is an iw_attach_fn: it creates its windows, stores their handles in app.ui, registers its view or
   handlers, and returns IW_OK, or IW_FAILED when a window could not be made. The frame calls the entries in a fixed order
   after its own windows exist, so an attach entry may rely on app.ui.frame, app.ui.content and the chrome handles.

   Until a package lands, its entries are iw_op_none, so the frame runs without that package's windows and every
   handle it does not own stays null. Every caller checks a handle or a view for null.

   Layout. The frame lays out the chrome rows (iw_chrome.c) and sizes the content host to the area left between them and
   the status bar. The content host places, when the mode shows one and full screen is off, the side pane at the left, the
   splitter bar (IW_CLASS_SPLITTER, which sends IW_WM_SPLIT_DRAG while it is dragged) and the root of the active view at
   the right, at split_position of its width. Otherwise the view's root fills the host. A view lays out its own children
   when its root is sized. The status bar (WP8) lays out its own parts, slider and folder bar on WM_SIZE, which the frame
   sends on each layout, from its own width, the items modes (iw_frame_items_mode), full screen (iw_frame_full_screen)
   and the normal view's thumbnail mode. Its folder bar and slider are its own children; the frame does not place them.

   A window's own state is a static struct in its module, defined once and never allocated; the frame reaches the other
   windows through the handles here and through the view interface. A worker reaches the UI thread only through
   iw_post_to_ui (iw_work.h), and the frame handles each worker message by its generation (see the messages below). */

#ifndef IW_UI_H
#define IW_UI_H

#include "iw_base.h"
#include "iw_doc.h"
#include "iw_folder.h"
#include "iw_image.h"
#include "iw_sys.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Window classes ---------------------------------------------------------------------------------------------- */

/* The legacy image pane's class is IWImageCtrl; the others are new names, which no user sees. */
#define IW_CLASS_FRAME L"ImageWalkerFrame"
#define IW_CLASS_COMMAND_BAR L"ImageWalkerCommandBar"
#define IW_CLASS_CONTENT L"ImageWalkerContent"
#define IW_CLASS_IMAGE_PANE L"IWImageCtrl"
#define IW_CLASS_FOLDER_PANE L"ImageWalkerFolderPane"
#define IW_CLASS_LOGO L"ImageWalkerLogo"
#define IW_CLASS_STATUS L"ImageWalkerStatus"
#define IW_CLASS_SPLITTER L"ImageWalkerSplitter"
#define IW_CLASS_NAVIGATOR L"ImageWalkerNavigator"

/* ---- Messages posted by the workers (the legacy's WM_USER numbers, UtilCore.h) ------------------------------------------
   A message carries words only (the publication rules in iw_app.h). The legacy's WM_ADJUST_HEADER (215), WM_GETFILENAME
   (401) and WM_SCALECOMPLETE (403) were never posted, so they are not defined here.

   The frame handles each message by its generation: a message whose generation has moved on is dropped, and the next
   request is arranged all the same (the rule "completion handlers always arrange the next request"). */

/* lParam: a call the state that posts it owns, valid until the UI thread has run it. The legacy's WM_CONTEXTSWITCH. */
#define IW_WM_CONTEXT_SWITCH (WM_USER + 209)
#define IW_WM_THUMBNAILING (WM_USER + 210)          /* wParam: generation; posted at most once every 500 ms */
#define IW_WM_THUMBNAILING_COMPLETE (WM_USER + 211) /* wParam: generation */
#define IW_WM_SEARCHING (WM_USER + 212)             /* wParam: generation; lParam: matches in the search arena so far */
#define IW_WM_SEARCHING_COMPLETE (WM_USER + 213)    /* wParam: generation; lParam: matches in all */
#define IW_WM_SEARCHING_FOLDER (WM_USER + 214)      /* wParam: generation; the text is read under app.folder.lock */
/* Sent by the splitter (iw_splitter.c) to the content host it sits in: wParam is the position, 0 to 10000 of the width
   the left pane takes (the legacy's proportional position); lParam is 1 when the drag has ended and 0 while it moves. */
#define IW_WM_SPLIT_DRAG (WM_USER + 220)
#define IW_WM_START (WM_USER + 301) /* no payload: a tool dialog's deferred start */
/* Broadcast by the frame to every window below it when the open folder changes (wParam 0), so the address bar, the status
   bar and the folder pane refresh from the folder. Added after the contract was final. */
#define IW_WM_FOLDER_CHANGED (WM_USER + 221)
/* wParam: generation; lParam: the decoded document, now owned by the receiver (the poster frees it when the post
   fails) */
#define IW_WM_LOAD_COMPLETE (WM_USER + 402)

/* A call to run on the UI thread, as the legacy Delegate::List0 was: a function and its context. */
typedef struct iw_ui_call
{
	void (*run)(void* ctx);
	void* ctx;
} iw_ui_call;

/* ---- Modes -------------------------------------------------------------------------------------------------------------- */

/* What the frame is for at any moment. Normal, Folders, Search and Metadata share the items view with a different
   occupant of the left pane. Full screen is a mode in 2.0 and 2.2 and a flag in 2.3 (release data says which). */
typedef enum iw_mode
{
	IW_MODE_NORMAL,
	IW_MODE_FOLDERS,
	IW_MODE_SEARCH,
	IW_MODE_EDIT,
	IW_MODE_PRINT,
	IW_MODE_FULL_SCREEN, /* 2.0 and 2.2 only */
	IW_MODE_METADATA     /* read-only metadata below the image */
} iw_mode;

/* The panel in the left pane of the content host, which the mode chooses. */
typedef enum iw_side
{
	IW_SIDE_NONE,
	IW_SIDE_FOLDERS,
	IW_SIDE_SEARCH
} iw_side;

/* ---- Views -------------------------------------------------------------------------------------------------------------- */

/* The three views a mode shows. The normal view serves the items modes and the image; the edit and print views replace it
   in their modes. An attach entry registers each view it creates in app.ui.views. */
typedef enum iw_view_kind
{
	IW_VIEW_NORMAL,
	IW_VIEW_EDIT,
	IW_VIEW_PRINT,
	IW_VIEW_COUNT
} iw_view_kind;

/* The chrome rows' items a view may show. The view answers can_show_toolbar for each, as the legacy's CanShowToolbar. */
typedef enum iw_chrome_item
{
	IW_CHROME_COMMAND_BAR,
	IW_CHROME_LOGO,
	IW_CHROME_TOOLBAR_MAIN,
	IW_CHROME_TOOLBAR_EDIT,
	IW_CHROME_TOOLBAR_PRINT,
	IW_CHROME_ADDRESS
} iw_chrome_item;

typedef struct iw_view iw_view;
typedef struct iw_view_ops iw_view_ops;

/* A view is a struct whose first member is its iw_view; the ops receive the iw_view and cast it back to their own state,
   which the view's module defines once and keeps static. The frame calls an op only when the view is registered. */
struct iw_view
{
	const iw_view_ops* ops;
};

/* The interface the frame drives, which is the legacy's ViewBase, plus the items view's calls the frame makes. An op
   that a view does not need is set to the no-op of its kind. */
struct iw_view_ops
{
	/* Creates the view's windows under parent (app.ui.content) and returns the root window the frame places in the content
	   area, or null when they could not be made. The frame sizes the root; the view lays out its own children. */
	HWND (*activate)(iw_view* view, HWND parent);
	/* Hides or destroys the view's windows. The view keeps its state, so a later activate shows it again. */
	void (*deactivate)(iw_view* view);
	/* The chrome rows the view shows (the legacy CanShowToolbar). */
	bool (*can_show_toolbar)(const iw_view* view, iw_chrome_item item);
	bool (*can_edit_images)(const iw_view* view);
	/* False refuses the departure: the frame does not leave the view (the legacy QueryLeave). */
	bool (*query_leave)(iw_view* view);
	/* One rung of the Escape ladder: true when the view undid something it owns (the legacy OnEscape). */
	bool (*escape)(iw_view* view);
	/* The frame's 50 ms timer, while the frame is visible (the legacy OnTimer). */
	void (*on_timer)(iw_view* view);
	/* A message the key ladder passes to the view before its own keys (the legacy PreTranslateMessage). True: used. */
	bool (*pre_translate)(iw_view* view, MSG* msg);
	/* A command the view owns: true when carried out (the legacy InvokeCommand). */
	bool (*invoke)(iw_view* view, uint32_t id);
	/* The state of a command the view owns: true when the view answers, setting enabled and checked (the legacy
	   GetCommandState). Commands it does not answer fall through to the frame. */
	bool (*command_state)(iw_view* view, uint32_t id, bool* enabled, bool* checked);
	void (*on_options_changed)(iw_view* view);
	void (*on_new_image)(iw_view* view, bool scroll_to_centre);
	/* The window that shows the picture: the image pane's window, or null (the legacy GetImageWindow). */
	HWND (*image_window)(const iw_view* view);
	void (*after_copy)(iw_view* view, bool move);
	/* The paths of the view's selection, one per line in a, for the copy-to and move-to favourites. */
	iw_status (*selected_paths)(iw_view* view, iw_arena* a, iw_wstring* out);
	/* Reads and writes the view's own settings, at start-up and at exit (the legacy Load and SaveDefaultSettings). */
	void (*load_settings)(iw_view* view);
	void (*save_settings)(iw_view* view);
	void (*full_screen_changed)(iw_view* view, bool full_screen);
	/* The folder's thumbnails or a search moved on: the items repaint (the legacy OnThumbsLoaded). */
	void (*thumbnails_changed)(iw_view* view);
	void (*thumbnail_size_changed)(iw_view* view);
	void (*start_searching)(iw_view* view);
	void (*begin_fade)(iw_view* view, int32_t steps);
	bool (*save_new_image)(iw_view* view, const iw_image* image);
	/* The viewer's completion, already checked against its generation: the view shows the picture (or its failure). */
	void (*image_loaded)(iw_view* view, iw_load_request* request);
	/* True while the items show thumbnails (the status bar's slider and the folder bar follow it). */
	bool (*thumbnail_mode)(const iw_view* view);
	/* The Ctrl key went down or up: the frames restart their animation (the legacy ResetFrames). */
	void (*control_key)(iw_view* view);
	/* Enter with the image pane focused: opens the focused item of the list (the legacy OpenFocusItem(true, true)). Added
	   after the contract was final, so it is the last entry. */
	void (*open_focus_item)(iw_view* view);
};

/* A message filter a pane owns: the address bar's keys and the search panel's keys, which the key ladder asks before
   its own (the legacy's PreTranslateMessage of each). Null fn: the pane has none. */
typedef bool (*iw_translate_fn)(void* ctx, MSG* msg);
typedef struct iw_translate_filter
{
	iw_translate_fn fn;
	void* ctx;
} iw_translate_filter;

/* ---- Commands a module claims outside the views ------------------------------------------------------------------------ */

/* A module claims a range of command IDs outside its view: the dialogs claim About, Options and the tools; the description
   claims the Image menu's Metadata command. The frame asks the active view first, then the frame's own commands, then the
   registered handlers. A handler is a static object its module defines, and it is registered by the module's attach entry
   (iw_ui_register_command). */
typedef struct iw_command_handler
{
	uint32_t first; /* the first ID claimed, inclusive */
	uint32_t last;  /* the last ID claimed, inclusive */
	bool (*invoke)(void* ctx, uint32_t id);
	/* Answers the state of an ID in the range: true when it answers, with enabled and checked. Null: the range is always
	   enabled and unchecked. */
	bool (*state)(void* ctx, uint32_t id, bool* enabled, bool* checked);
	void* ctx;
} iw_command_handler;

/* ---- The main window's state --------------------------------------------------------------------------------------------- */

/* The handles the frame keeps for the other windows. Each is null until its window is created and null again when it is
   destroyed. A window a release does not have stays null. */
typedef struct iw_ui_state
{
	HINSTANCE instance;
	UINT dpi;
	HWND main;          /* the frame */
	HWND command_bar;   /* the menu bar (iw_menu.c) */
	HWND logo;          /* the animated logo at the right of the first chrome row (iw_chrome.c) */
	HWND toolbar_main;  /* the main toolbar: the items modes' commands (IDR_MAINFRAME) */
	HWND toolbar_edit;  /* the edit toolbar */
	HWND toolbar_print; /* the print toolbar */
	HWND address_bar;   /* the address combo (WP8); null until its attach entry runs */
	HWND status_bar;    /* the status bar (WP8); null until its attach entry runs */
	HWND content;       /* the host of the left pane, the splitter and the active view: the area below the chrome */
	HWND side_folders;  /* the folder tree, the items modes' left pane (WP8) */
	HWND side_search;   /* the search panel, the search mode's left pane (WP10) */
	HWND splitter;      /* the flat bar between the left pane and the view (WP8) */
	iw_view* views[IW_VIEW_COUNT];      /* registered by the attach entries; a null view is absent from the release */
	iw_view* active;                    /* the view the current mode shows: null until the frame activates one */
	iw_translate_filter address_filter; /* the address bar's keys, asked first by the key ladder (WP8) */
	iw_translate_filter side_filter;    /* the search panel's keys (WP10) */
	iw_mode mode;
	bool full_screen;  /* the 2.3 flag; 2.0 and 2.2 read mode == IW_MODE_FULL_SCREEN instead */
	bool control_down; /* the Ctrl key is down (the legacy App.ControlKeyDown) */
	bool create_failed;
	bool exiting; /* set while the frame is destroyed: a worker's late completion is dropped */
	int32_t
		split_position; /* the left pane's share of the content width, 0 to 10000 (the legacy's proportional position) */
	RECT full_screen_rect;              /* the monitor rectangle full screen fills */
	WINDOWPLACEMENT windowed_placement; /* saved when full screen starts, restored when it ends */
	uint32_t windowed_style;
	uint32_t windowed_ex_style;
} iw_ui_state;

/* ---- Entry points of the start-up and the loop (iw_frame.c, iw_keys.c) -------------------------------------------------- */

/* Creates the main window for the arguments: the placement, the chrome, the attach entries of the release, the views and
   the timer, then the workers and the folder that opens first. IW_FAILED leaves no window, and the start-up reports the
   failure. */
iw_status iw_frame_create(const iw_args* args);
/* Destroys the main window, after the message loop has ended. */
void iw_frame_destroy(void);
/* Idle work, run once each time the queue has emptied (the legacy OnIdle, which returns FALSE: no further idle call until
   a message that is not idle has been dispatched). */
void iw_frame_on_idle(void);
/* The key ladder, run on each message before it is translated and dispatched (the legacy PreTranslateMessage). Returns
   true when the message was used and must not be dispatched. */
bool iw_keys_pre_translate(MSG* msg);

/* ---- Entry points the panes and views call on the frame (iw_frame.c) ---------------------------------------------------- */

/* Changes the mode. Returns at once when the mode is unchanged, when the leaving view refuses, or for Edit without an
   image to edit; then the side pane and the view change (the legacy SetMode). */
void iw_frame_set_mode(iw_mode mode);
iw_mode iw_frame_mode(void);
/* True in Normal, Folders and Search: the items modes, which share the main toolbar and the address bar. */
bool iw_frame_items_mode(void);
bool iw_frame_full_screen(void);
/* Enters or leaves full screen (the legacy ViewFullScreen). Returns the value it had before. */
bool iw_frame_set_full_screen(bool full_screen);
/* False when the active view refuses to give up the picture it shows (the legacy CanChangeImage). */
bool iw_frame_can_change_image(void);
/* Edit mode needs an image: the one shown, or the focused item when it is an image (the legacy CanEnterEditMode). */
bool iw_frame_can_enter_edit(void);
/* One rung of the Escape ladder: true when something was left or undone (the legacy OnEscape). */
bool iw_frame_escape(void);
/* Sends a command to the frame as WM_COMMAND, so it takes the same route as a menu item (view, frame, handlers). */
void iw_frame_command(uint32_t id);
/* Recomputes the enabled and checked state of the menus and toolbars (the legacy EnableMenuItems, run on idle). */
void iw_frame_update_commands(void);
/* Lays out the chrome rows and the content area again. Pass true to resize the status bar as well. */
void iw_frame_update_layout(bool resize_bars);
/* Paints the top chrome background into dc for a child window inside the chrome band (gradient in 2.3, flat menu colour
   in 2.0 and 2.2), aligned with the frame's chrome rectangle so rows and controls share one seamless surface. */
void iw_frame_paint_chrome_background(HWND child, HDC dc);
/* Shows and hides the chrome that the mode and full screen choose, then lays out (the legacy UpdateToolbarsShown). */
void iw_frame_update_toolbars_shown(void);
/* Enters full screen on the picture, opening the first picture when none is shown (the legacy ShowImageFullScreen). */
void iw_frame_show_image_full_screen(void);
/* True when the open folder has pictures in it (the legacy _state.Folder.HasImages). */
bool iw_frame_has_images(void);
/* The options pass (the legacy OnOptionsChanged, which WM_SETTINGCHANGE also runs): the palette follows the settings, then each
   registered view is told, the normal view first. The Options dialog calls it after OK. */
void iw_frame_options_changed(void);
/* Shows the left pane the mode chooses (the legacy UpdateSidePane). */
void iw_frame_update_side_pane(void);
/* Tracks a popup menu for a view or the frame, at a screen point, with the command bar's flat look (the legacy
   TrackPopupMenu). The menu's owner is the frame, which the shell's menus need. */
void iw_frame_track_popup(HMENU menu, UINT flags, int x, int y);
/* The status bar's first part: a string-table ID (the legacy SetStatusText of IDS_*), or the text itself. */
void iw_frame_set_status_id(uint32_t string_id);
void iw_frame_set_status_text(iw_wstring text);
/* The title bar: "<folder> - <release name>", with " Debug" in debug builds. */
void iw_frame_update_title(iw_wstring folder_name);
/* Opens a folder, reporting a failure to the user (the legacy OpenFolder). False when it could not be opened. */
bool iw_frame_open_folder(iw_wstring path);
/* The folder changed: the status, the title and the address bar follow it, and the history takes it (the legacy
   OnFolderChanged). */
void iw_frame_folder_changed(void);
/* The thumbnail and search results or the folder's state moved on: the status bar and the logo follow (the legacy
   UpdateSelectStatus and the logo's working state). */
void iw_frame_update_select_status(void);
/* The content host's split: the left pane's share of the width, 0 to 10000 (the legacy's proportional position). */
void iw_frame_set_split_position(int32_t position);
int32_t iw_frame_split_position(void);
/* The active view, or null when none is shown. */
iw_view* iw_frame_active_view(void);
/* The registered view of a kind, or null when the release does not have it. */
iw_view* iw_frame_view(iw_view_kind kind);
/* Registers a view that an attach entry created. The frame keeps the pointer for the life of the window. */
void iw_ui_register_view(iw_view_kind kind, iw_view* view);
/* Registers a claimed command range (see iw_command_handler). Returns false when the table is full. The handler is kept by
   pointer, so it must be static. */
bool iw_ui_register_command(const iw_command_handler* handler);
/* Posts a call to run on the UI thread (WM_CONTEXTSWITCH). */
void iw_ui_post_call(const iw_ui_call* call);

/* The window placement the frame starts with (the legacy CreateMainWindow): the saved placement when it has the structure's
   length, with a minimised show made normal and its rectangle cut to the screen when the cut is not empty. Returns true
   when out holds the saved rectangle, which the frame places before it shows the window; false when the frame takes show
   and the default rectangle. Pure, so the tests can check the cases hidden. */
bool iw_frame_plan_placement(const WINDOWPLACEMENT* saved, bool has_saved, int show, int screen_width,
                             int screen_height, WINDOWPLACEMENT* out);

/* A saved rectangle that lies on no screen, as when its monitor is gone, moved into the work area of the nearest one:
   cut to the work area's size, then shifted until it lies inside it. Pure, so the tests can check it hidden. */
RECT iw_frame_fit_work_area(RECT rect, RECT work);

/* Entry points one package calls in another ------------------------------------------------------------------------- */

/* The message box every legacy prompt uses: caption "ImageWalker" unless given, owned by owner (null for the start-up
   boxes), with the icon and buttons the call names. Returns the button pressed. */
int iw_ui_message(HWND owner, iw_wstring text, iw_wstring caption, UINT type);

/* The Save changes prompt on the document (Yes saves, No discards, Cancel refuses). Implemented by the dialogs package
   from ViewYesNoDlg; the document package calls it through iw_doc_can_replace. Its message names the document's path and
   undo action (IDS_SAVE_CHANGES). */
int iw_dlg_save_changes_doc(HWND owner, const iw_doc_state* doc);

/* Sets the title bar ("<folder> - ImageWalker 2.3", with " Debug" in debug builds). Called through iw_frame_update_title. */
void iw_ui_set_title(iw_wstring folder);
/* Sets the status bar's first part (WP8, iw_status.c): a string-table ID, or the text. */
void iw_ui_set_status_text(uint32_t string_id);
void iw_ui_set_status_text_text(iw_wstring text);

/* Opens the embedded help at the context ID the release's help file defines (helpids.h). */
void iw_ui_help(HWND owner, uint32_t context_id);

/* The frame's posting of a worker's completion: the frame reclaims ownership of the payload when the post fails. */
void iw_ui_post_completion(UINT message, WPARAM wparam, LPARAM lparam);

#ifdef __cplusplus
}
#endif

#endif
