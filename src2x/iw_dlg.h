/* ImageWalker 2.0, 2.2 and 2.3 in C: the dialogs, the description pages and the shared dialog helpers (WP10).

   Each dialog is a template of the release's resource file (res\NN\*.rc, used as it is) run by DialogBoxParamW or
   CreateDialogParamW, with one module per dialog (iw_dlg_*.c). A modal dialog runs its own message loop on the UI thread,
   as the legacy CDialogImpl::DoModal did, and returns the button the user chose. Escape reaches the dialog's IDCANCEL
   button, so each dialog's Escape behaviour is its Cancel behaviour.

   The commands a dialog answers are claimed by iw_dlg_claim_commands (the frame calls it once at start-up): About,
   Options, Sort, Tag, Rename and the three tools. The attach entries (iw_release_ops.h) create the search panel
   (side_search) and the print view (print_view). The image view uses the read-only metadata report. */

#ifndef IW_DLG_H
#define IW_DLG_H

/* Light on purpose: the release tables include this header, and their test targets link no libfiles, so it reaches no codec
   header. The codec, document, folder and rename types are named by their tags; the files that use them include their own. */
#include "iw_base.h"
#include "iw_image.h"
#include "iw_settings.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_work.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

/* Incomplete tags of the types the declarations below name by pointer. The files that use those types include their own
   headers (iw_codec.h, iw_doc.h, iw_rename.h). */
struct iw_doc_state;
struct iw_loader;
struct iw_rename_plan;

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Attach entries and command claims ----------------------------------------------------------------------------- */

/* The search panel (IDD_SEARCH_PANEL), the left pane of the search mode: side_search. */
iw_status iw_dlg_search_attach(HWND frame);
/* Registers the handlers of the commands this package answers outside the views (see the header comment). Called once by
   the frame, before its attach entries run. Returns false when the handler table is full. */
bool iw_dlg_claim_commands(void);

/* ---- About, Options and the Save changes prompt --------------------------------------------------------------------- */

/* The About box (ID_APP_ABOUT): the release's title, details, theme song and links. */
void iw_dlg_about(HWND owner);
/* The Options dialog (ID_TOOLS_OPTIONS). True when OK was pressed; the settings are then written, and the caller runs its
   options-changed pass (iw_frame_options_changed). */
bool iw_dlg_options(HWND owner);
/* The Save changes prompt of a document: Yes saves it with the codec settings, No discards it, Cancel refuses. Its message
   names the file and the actions the picture has (IDS_SAVE_CHANGES). Declared in iw_ui.h too, which the frame owns. */
int iw_dlg_save_changes_doc(HWND owner, const struct iw_doc_state* doc);
/* The same prompt for the edit view's preview: geometry and colour say which kinds of change the picture holds
   (IDS_EDIT_GEOMETRY, IDS_EDIT_COLOR). Returns IDYES, IDNO or IDCANCEL. */
int iw_dlg_save_changes_edit(HWND owner, const iw_image* preview, iw_wstring file_name, bool geometry, bool colour);

/* ---- Folder dialogs ------------------------------------------------------------------------------------------------- */

/* The commands the items view's legacy handler ran, claimed by iw_dlg_claim_commands. The parent is the frame. */
/* Arrange Icons (ID_ARRANGEICONS_MORE): the key and the direction the user picks, applied to the folder. */
void iw_dlg_arrange_more(HWND owner);
/* Select Tagged Images (ID_TAG_SELECT): the tags the user types are saved, trimmed and selected in the folder. */
void iw_dlg_tag_select(HWND owner);
/* Rename (ID_BROWSE_RENAME): one selected file gets a new name; several get renamed copies, as the legacy's RenameSelection. */
void iw_dlg_rename_selection(HWND owner);

/* Add Property (the options' and the print panel's lists): the metadata type the user picks in the list of metadata types, which
   is in the legacy's order and sorted by name by the combo. False on Cancel. */
bool iw_dlg_property_add(HWND owner, uint32_t* property);

/* ---- Metadata properties (iw_dlg_property.c) ------------------------------------------------------------------------- */

/* The metadata types the lists hold: the legacy's twenty (iw_dlg_property.c). */
#define IW_METADATA_TYPE_MAX 20

/* A metadata type of the lists the annotations and detail columns hold: its number, which the settings file stores, and its
   title. */
typedef struct iw_metadata_type
{
	uint32_t id;
	iw_wstring title;
} iw_metadata_type;

/* The twenty metadata types, in the legacy's order (App.cpp BuildMetaDataTypes), with their titles copied into a. Writes at
   most cap entries and returns how many. */
size_t iw_dlg_metadata_types(iw_arena* a, iw_metadata_type* out, size_t cap);
/* A list of properties with Add, Remove, Up and Down (CPropertyListEditor and CPropertyDlgImpl). The list shows each title. */
void iw_dlg_property_list_fill(HWND list, const iw_metadata_type* types, size_t count, const uint32_t* values,
                               size_t value_count);
size_t iw_dlg_property_list_read(HWND list, uint32_t* values, size_t cap);
/* Add: the dialog's choice is appended. last is the property the dialog opens on, and it takes the choice. */
void iw_dlg_property_list_add(HWND owner, HWND list, const iw_metadata_type* types, size_t count, uint32_t* last);
void iw_dlg_property_list_remove(HWND list);
/* Moves the selected entry by step (-1 up, 1 down); a move past either end does nothing. */
void iw_dlg_property_list_move(HWND list, int step);

/* Rename one item (ID_BROWSE_RENAME on one selected file): the name and the extension the user keeps. The name is copied into
   a. False on Cancel. */
bool iw_dlg_rename_single(HWND owner, iw_arena* a, iw_wstring name, iw_wstring* out_name);
/* Create Renamed Copies (ID_BROWSE_RENAME on several files): the template and start number the user chose. The plan is built by
   WP6's iw_rename_plan_*; the dialog shows its preview and keeps the template and start in settings.rename. False on Cancel. */
bool iw_dlg_rename_copies(HWND owner, struct iw_rename_plan* plan, iw_arena* scratch, iw_wstring* templ,
                          int32_t* start);

/* Save As (the Save dialog of a picture): the filter from iw_loader_save_filter, the default extension, and the codec settings
   panel. On OK the codec settings are committed to app.settings.codec, and the chosen path and loader are returned (the path
   is copied into a). False on Cancel. initial_key is the loader key of the picture (empty for JPEG). */
bool iw_dlg_save_file(HWND owner, iw_wstring initial_path, iw_wstring initial_key, iw_arena* a, iw_wstring* path,
                      const struct iw_loader** loader);

/* ---- Progress ------------------------------------------------------------------------------------------------------- */

/* A progress dialog: one instance block the operation owns. It disables its owner while open, as the legacy CProgressDlg did,
   and pumps the messages of the UI thread from each report. advanced: IDD_PROGRESS_ADVANCED (two bars), else IDD_PROGRESS. */
typedef struct iw_dlg_progress
{
	HWND window;
	HWND owner;
	bool owner_disabled;
	bool cancelled;
	int32_t percent;
	int32_t percent_high;
	iw_progress callbacks;
} iw_dlg_progress;

/* Opens the dialog with the title string title_id (loaded from the resource file), centred on owner. False when it cannot be
   created. */
bool iw_dlg_progress_open(iw_dlg_progress* progress, HWND owner, uint32_t title_id, bool advanced);
void iw_dlg_progress_close(iw_dlg_progress* progress);
/* The callbacks a codec or file operation polls: report sets the percentage by MulDiv over the clamped count, and pumps.
   Cancel sets cancelled and leaves the dialog open. */
iw_progress iw_dlg_progress_callbacks(iw_dlg_progress* progress);
void iw_dlg_progress_status(iw_dlg_progress* progress, iw_wstring text);
void iw_dlg_progress_status_high(iw_dlg_progress* progress, iw_wstring text);
void iw_dlg_progress_pump(iw_dlg_progress* progress);

/* ---- Shared helpers (iw_dlg_common.c) ------------------------------------------------------------------------------- */

/* A string of the release's string table, copied into a with a NUL after it. Empty when the ID is missing. */
iw_wstring iw_dlg_string(iw_arena* a, uint32_t id);
/* format with each %s filled in order from args, copied into a with a NUL after it (the string table's printf formats). */
iw_wstring iw_dlg_format(iw_arena* a, iw_wstring format, const iw_wstring* args, size_t count);
/* The text of a control, copied into a with a NUL after it. */
iw_wstring iw_dlg_item_text(iw_arena* a, HWND dialog, int id);
/* Sets a control's text. The text must be NUL terminated after its length (iw_dlg_string and iw_dlg_format results are). */
void iw_dlg_set_item_text(HWND dialog, int id, iw_wstring text);
/* Centres a dialog on its owner, kept inside the owner's monitor work area, as CenterWindow(GetParent()) does. */
void iw_dlg_center(HWND dialog, HWND owner);
/* Dispatches the messages waiting for the UI thread while a modal or progress dialog is open (the legacy PumpMessages). */
void iw_dlg_pump(HWND dialog);
/* Opens the URL in the default browser (ShellExecute with "open"). */
void iw_dlg_open_url(HWND owner, iw_wstring url);

/* The loader list of a dialog that saves pictures (CImageLoaderDlgImpl): every SAVE loader, named "EXT - Title", with the
   JPEG settings panel under it. Owned by the dialog's static state. */
typedef struct iw_dlg_loaders
{
	HWND combo;
	HWND host;
	HWND none;
	HWND panel;
	HWND dialog;
	iw_codec_settings* codec;
	const struct iw_loader* chosen;
} iw_dlg_loaders;

/* Fills the list of combo with the SAVE loaders and selects the one that matches default_key (a loader key or extension,
   case-insensitively; the first loader when none does), then shows its settings. codec is the dialog's own copy. */
void iw_dlg_loaders_init(iw_dlg_loaders* list, HWND dialog, int combo_id, int host_id, int none_id,
                         iw_codec_settings* codec, iw_wstring default_key);
/* The selection changed: the settings panel of the new loader replaces the old one. */
void iw_dlg_loaders_changed(iw_dlg_loaders* list);
/* The loader the list shows. */
const struct iw_loader* iw_dlg_loaders_selected(const iw_dlg_loaders* list);
/* The JPEG settings panel (IDD_JPEG_SETTINGS): a child of parent that edits settings in place. Null when it cannot be made. */
HWND iw_dlg_jpeg_panel_create(HWND parent, iw_codec_settings* settings);

/* The Resize Images tool's options page (IDD_TOOL_RESIZE): the fields of the resize tool, which write settings as the user
   changes them. A child of parent; null when it cannot be made. */
HWND iw_dlg_resize_panel_create(HWND parent, iw_resize_tool* settings);

typedef struct iw_metadata_pair
{
	iw_wstring key; /* empty for a section heading or message */
	iw_wstring value;
	int32_t top;
	int32_t bottom;
} iw_metadata_pair;

typedef struct iw_metadata_table
{
	iw_metadata_pair* pairs;
	size_t count;
	iw_metadata_pair fallback;
} iw_metadata_table;

/* Builds the focused item's read-only report; rows and text live in arena or in the report itself. */
void iw_metadata_report(iw_arena* arena, iw_metadata_table* table);
/* Measures the rows for the given table width. Draw uses the same width, with bounds in window coordinates. */
struct iw_surface;
int32_t iw_metadata_layout(iw_metadata_table* table, int32_t width);
void iw_metadata_draw(const iw_metadata_table* table, const struct iw_surface* surface, RECT bounds);

#ifdef __cplusplus
}
#endif

#endif
