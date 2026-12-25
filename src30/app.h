// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Main application frame and lifecycle. Declares startup/shutdown callbacks for pf_run,
// the main window's slots and view-ops routing, frame functions called by the model, views, and commands,
// and coalesced view invalidation on the UI thread.

#ifndef IW3_APP_H
#define IW3_APP_H

#include "app_command_ids.h"
#include "app_theme.h"
#include "iw3_base.h"
#include "libdesktop/platform/app.h"
#include "libdesktop/ui/window.h"
#include "model_items.h"
#include "ui_view.h"

#ifdef __cplusplus
extern "C"
{
#endif

struct iw3_av_player;
struct iw3_tools_table;
struct iw3_undo_history;

/* ---- Main window and slots ----------------------------------------------------------------------------------- */

enum
{
	IW3_WINDOW_MAIN = 1,
	IW3_WINDOW_OTHER_SCREEN = 2
};

typedef enum iw3_slot
{
	IW3_SLOT_TITLE = 1,
	IW3_SLOT_STATUS,
	IW3_SLOT_MODE_BAR,
	IW3_SLOT_FOLDER_TREE,
	IW3_SLOT_CLIENT
} iw3_slot;

/* ---- Command list (declared in app_commands.h; guarded if app.h is included first) ---------------------------- */

typedef struct iw3_command_list iw3_command_list;

/* ---- Application lifecycle (pf_app callbacks) ---------------------------------------------------------------- */

/* The test program's entry: runs the self-tests whose names filter matches (empty: all), leaving the clipboard alone
   where asked, and answers the exit code. */
typedef int iw3_app_test_fn(bool skip_clipboard, dd_string filter);

/* Fills the platform's description of ImageWalker 3.0 and its lifecycle callbacks: what main hands pf_run. The test
   program passes its runner, and ImageWalker then starts in its console mode and runs the tests in place of the
   window; the application passes NULL. Before pf_run. */
void iw3_app_config(pf_config* config, pf_app* app, iw3_app_test_fn* tests);

/* Parses the command line, runs the tests (in the test program) if requested, initializes settings/workers/player,
   and opens the main window (unless deferred by -mcp-ui:none). UI thread. */
dd_status iw3_app_start(void* ctx, const pf_start* start);

/* Clean shutdown: saves settings, stops workers, closes other screen and player,
   and shuts down the string intern pool last. UI thread. */
void iw3_app_stop(void* ctx);

/* Whether shutdown has begun; workers poll this to abandon long loops early. Any thread. */
bool iw3_app_is_closing(void);

/* Opens the main window if not already started (e.g. on demand from an agent tool). UI thread. */
dd_status iw3_frame_start_window(bool offscreen, dd_error* error);

/* ---- Frame queries and window access ------------------------------------------------------------------------- */

/* Returns the main window's ui_window, or NULL while the main window is not open. UI thread. */
ui_window* iw3_frame_window(void);

/* Whether the main window is currently open. UI thread. */
bool iw3_frame_is_open(void);

/* Coalesces IW3_VIEW_INVALID_* bits and schedules UI-thread handling in dependency order. Any thread. */
void iw3_frame_invalidate_view(uint32_t invalid);

/* Drains pending IW3_VIEW_INVALID_* bits immediately on the UI thread in dependency order. UI thread. */
void iw3_frame_complete_pending_events(void);

/* Toggles or sets full screen on the main window and updates bars, mode bar, and other screen. UI thread. */
void iw3_frame_toggle_full_screen(void);
void iw3_frame_set_fullscreen(bool fullscreen);
bool iw3_frame_is_full_screen(void);

/* Called when focus item changes in the listing. UI thread. */
void iw3_frame_item_focus_changed(uint64_t focus_key, uint64_t previous_key);

/* Scrolls the Items view so item_key is visible. UI thread. */
void iw3_frame_make_visible(uint64_t item_key);

/* Called when the displayed item changes: notifies active view and updates other screen. UI thread. */
void iw3_frame_display_changed(void);

/* Switches the client slot to match view, deactivating the old view and activating the new one. UI thread. */
void iw3_frame_view_changed(iw3_view_type view);

/* Runs command id as its button or menu row would. UI thread. */
void iw3_frame_invoke(iw3_command id);

/* Updates hovered command for tooltip display. UI thread. */
void iw3_frame_command_hover(iw3_command id, ld_rect window_bounds);

/* Shows a dynamic command menu at `at` (in view's dips). UI thread. */
void iw3_frame_track_menu(ui_view* view, ld_pointf at, iw3_command_list commands);

/* Moves keyboard focus to the active client view. UI thread. */
void iw3_frame_focus_view(void);

/* Releases cached graphics resources (display textures, item thumbnails) either for offscreen items or all.
   UI thread. */
void iw3_frame_free_graphics_resources(bool items_only, bool offscreen_only);

/* Sets or clears transient status text on the status bar. UI thread. */
void iw3_frame_set_status(dd_string title, dd_string text);
void iw3_frame_clear_status(void);

/* Reports or finishes progress on the status bar under source key. UI thread. */
void iw3_frame_work_progress(const void* source, int64_t done, int64_t total);
void iw3_frame_work_finished(const void* source);

/* Returns the iw3_view_ops table for type, or NULL for IW3_VIEW_TYPE_NONE. Any thread. */
const iw3_view_ops* iw3_frame_view_ops(iw3_view_type type);

/* Returns the currently active client view type. UI thread. */
iw3_view_type iw3_frame_active_view(void);

/* ---- Common view event handler ------------------------------------------------------------------------------- */

/* Shared view event handler called by views returning UI_DEFAULT: routes UI_EV_COMMAND, UI_EV_POSTED,
   UI_EV_TIMER, UI_Q_MENU (IW3_MENU_COMMANDS), UI_Q_WHY, UI_Q_CLOSE, UI_Q_DROP / UI_EV_DROP, and unhandled UI_EV_KEY.
   UI thread. */
uint32_t iw3_frame_common_event(ui_view* view, const ui_event* e, ui_reply* reply);
bool iw3_frame_task_event(ui_view* view, const ui_event* e, iw3_view_type type);

/* ---- Navigation, collection, and display controls ------------------------------------------------------------ */

/* Opens folder at path (updating history and folder tree if requested); if initial_item is non-empty,
   selects and opens it once the scan completes. Returns true if the scan started. UI thread. */
bool iw3_frame_open_folder(dd_string path, bool add_history, bool synchronize_tree, dd_string initial_item);

/* Opens the startup folder (initial_path, or remembered last folder, or Pictures/Desktop/cwd). UI thread. */
void iw3_frame_open_default_folder(void);

/* Activates an item: opens folder if directory, else opens image/media in canvas. UI thread. */
void iw3_frame_activate_item(dd_string path);

/* Navigates Back (-1) or Forward (+1) in folder history. UI thread. */
void iw3_frame_navigate_history(int32_t direction);

/* Current folder path (interned; empty if none). UI thread. */
dd_string iw3_frame_folder(void);

/* Returns the folder collection state. UI thread. */
iw3_collection_state* iw3_frame_collection(void);

/* Applies current sort/filter from collection_state to view_items and refreshes status. False, the load failed, when
   the view could not be built. UI thread. */
bool iw3_frame_apply_collection_view(void);

/* Sets sort field and direction, re-sorts, and probes dimensions if needed. UI thread. */
void iw3_frame_set_sort_field(iw3_sort_field field);
void iw3_frame_set_sort(iw3_sort_field field, bool ascending);

/* Updates status bar text from selection/collection state. UI thread. */
void iw3_frame_update_selection_status(void);
void iw3_frame_update_title(void);
void iw3_frame_update_visibility(void);

/* Thumbnail size (64..256 dips). UI thread. */
void iw3_frame_set_thumbnail_size(int32_t size);
int32_t iw3_frame_thumbnail_size(void);

/* Detail-view bitmask per iw3_item_kind. UI thread. */
void iw3_frame_set_detail_kinds(uint32_t kinds);
uint32_t iw3_frame_detail_kinds(void);
void iw3_frame_toggle_details(bool focused_group);

/* Theme appearance. UI thread. */
void iw3_frame_set_appearance(iw3_appearance appearance);
void iw3_frame_appearance_changed(void);

/* Verbose metadata toggle. UI thread. */
void iw3_frame_set_verbose_metadata(bool visible);
bool iw3_frame_verbose_metadata(void);

/* Folder tree & mode bar visibility. UI thread. */
void iw3_frame_show_folder_tree(bool shown);
bool iw3_frame_folder_tree_shown(void);
void iw3_frame_show_mode_bar(bool shown);
bool iw3_frame_mode_bar_shown(void);

/* Other-screen presentation. UI thread. */
void iw3_frame_update_other_screen(void);
bool iw3_frame_other_screen_shown(void);
bool iw3_frame_other_screen_left(void);
void iw3_frame_toggle_other_screen(void);
typedef void iw3_presentation_test_fn(void* ctx, const iw3_image* image, bool is_photo);
void iw3_frame_set_presentation_test_handler(iw3_presentation_test_fn* fn, void* ctx);

/* Zoom mode flag (hides chrome when zoomed). UI thread. */
void iw3_frame_set_zoom_mode(bool zoomed);
bool iw3_frame_zoom_mode(void);

/* Settings, exit, and keyboard helpers. UI thread. */
void iw3_frame_save_settings(void);
bool iw3_frame_can_exit(void);
void iw3_frame_request_exit(void);
void iw3_frame_show_main_menu(void);
bool iw3_frame_enter(void);
bool iw3_frame_escape_active_view(void);

/* Pickers and dialogs. UI thread. */
void iw3_frame_open_file_picker(void);
void iw3_frame_open_folder_picker(void);
void iw3_frame_show_options(void);
struct iw3_dialog_spec;

void iw3_about_dialog_spec(struct iw3_dialog_spec* out);
void iw3_frame_show_about(void);
void iw3_frame_show_tool_configuration(void);
void iw3_frame_show_update_dialog(void);

/* Update availability. UI thread. */
bool iw3_frame_new_version_available(void);
dd_string iw3_frame_available_version(void);
bool iw3_frame_file_operation_active(void);
bool iw3_frame_checking_for_updates(void);

/* Undo. UI thread. */
bool iw3_frame_can_undo_last_action(void);
void iw3_frame_undo_last_action(void);

/* ---- Declarations implemented by IW10b (MainWindowFiles / MainWindowTasks) ----------------------------------- */

/* Tasks & mode bar (MainWindowTasks.cpp). UI thread. */
bool iw3_frame_task_active(void);
bool iw3_frame_open_task(iw3_view_type type);
bool iw3_frame_close_task(void);
void iw3_frame_open_convert_task(void);
void iw3_frame_open_rename_task(void);
void iw3_frame_open_edit_task(void);
bool iw3_frame_has_photo_selection(void);
dd_string iw3_frame_editable_item(void);
void iw3_frame_toggle_favorite_folder(void);
bool iw3_frame_is_favorite_folder(dd_string path);
bool iw3_frame_is_place_folder(dd_string path);
bool iw3_frame_is_pinned_folder(dd_string path);
bool iw3_frame_can_add_favorite_folder(void);
void iw3_frame_update_mode_bar(void);
void iw3_frame_mode_bar_command(uint32_t id, dd_string path);
void iw3_frame_remove_shortcut(dd_string path);

/* File operations & dialogs (MainWindowFiles.cpp). UI thread. */
void iw3_frame_copy_or_move_to_folder(bool move);
void iw3_frame_show_open_with_menu(ui_view* view, ld_pointf at);
void iw3_frame_open_with_chooser(void);
void iw3_frame_rename_selected(void);
void iw3_frame_delete_selected(void);
void iw3_frame_delete_path(dd_string path);
void iw3_frame_rotate_photo(dd_string path, bool clockwise);
void iw3_frame_copy_selected(bool cut);
bool iw3_clipboard_set_files(dd_view_string paths, bool cut);
void iw3_frame_paste_files(void);
void iw3_frame_import_dropped_files(dd_view_string paths);
uint32_t iw3_frame_drop_effect(const ui_drop* drop, dd_string folder);
bool iw3_frame_transfer_dropped_files(dd_view_string paths, dd_string folder, bool move);
void iw3_frame_show_in_file_browser(void);

/* ---- Module state accessors ---------------------------------------------------------------------------------- */

struct iw3_av_player* iw3_app_player(void);
struct iw3_tools_table* iw3_app_tools(void);
struct iw3_undo_history* iw3_app_undo_history(void);
iw3_image_save_format iw3_app_paste_image_format(void);

#ifdef __cplusplus
}
#endif

#endif
