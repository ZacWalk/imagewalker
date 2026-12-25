/* ImageWalker 2.0, 2.2 and 2.3 in C: the open folder, its items and their order, selection and focus, the thumbnails in their
   pools, the search and the load requests the viewer takes.

   The legacy IW::Folder (ViewModelItems.h), FolderState (ViewModelFolder.h), FolderItemLoader and the two folder threads
   (AppThreadFolder.h) and the viewer's request (ViewModelImage.h) are ported here with their orders, limits and stale-result
   rules. Favourites and history are in iw_nav.h, the search criteria in iw_search.h and rename in iw_rename.h.

   Memory. The listing's items, names, paths and tags live in the folder's arena, which is replaced whole when a folder opens or
   refreshes and freed at exit; a search's matches live in the search's own arena, reset when the next search starts. A
   thumbnail is one slot of one of the two pools (iw_thumb.c): an item holds its pool and slot index, never a pointer. No
   allocation is made per item or per message.

   Locking. state->lock guards everything in iw_folder_state: the listing, the pools, the search state and the counters. A
   worker never holds an item or a slot across work that takes time. It copies what it needs, decodes outside the lock, and
   finds its item again by identity (hash_code) when it publishes, so a listing that was replaced meanwhile is simply not
   written to. The implementations are iw_folder.c (listing, sort, selection), iw_folder_workers.c (the threads of the folder)
   and iw_image_loader.c (the viewer's thread and requests). */

#ifndef IW_FOLDER_H
#define IW_FOLDER_H

#include "iw_base.h"
#include "iw_file.h"
#include "iw_image.h"
#include "iw_nav.h"
#include "iw_search.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_work.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <shlobj.h>
#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Items ------------------------------------------------------------------------------------------------------------- */

/* The flags of an item (the legacy's THUMB_* values). */
enum
{
	IW_ITEM_LOADED = 0x0001, /* file facts have been read, whether or not its pixels are cached */
	IW_ITEM_SELECTED = 0x0002,
	IW_ITEM_IMAGE = 0x0004, /* a picture the program decoded: its thumbnail is a picture */
	IW_ITEM_FOCUS = 0x0008, /* the focus marker a sort or refresh carries across */
	IW_ITEM_SHOWN = 0x0010,
	IW_ITEM_DELETE = 0x0020,        /* marked by a refresh; dropped unless it matches an entry of the new listing */
	IW_ITEM_LOADING = 0x0040,       /* a thumbnail job holds it */
	IW_ITEM_INVALIDATE = 0x0100,    /* the pane must redraw it */
	IW_ITEM_IMAGE_ICON = 0x0200,    /* its thumbnail is a folder's picture of its contents */
	IW_ITEM_THUMB_MISSING = 0x0400, /* facts are known, but the preview is outside the pixel cache */
	IW_ITEM_IS_SEARCH_RESULT = 0x0800,
	IW_ITEM_ANCHOR = 0x1000,
	IW_ITEM_BAND_BASE = 0x2000,
	IW_ITEM_BAND_MEMBER = 0x4000
};

/* A file or folder in the listing. The strings are in the arena of the listing (or the search) that holds the item. The
   pidl is owned, relative to parent, and freed with the shell's allocator; parent is a reference the item owns. Both are
   released when the item is dropped (iw_folder_item_release), never one by one anywhere else. */
typedef struct iw_item
{
	uint64_t creation_time;    /* FILETIME */
	uint64_t last_write_time;  /* FILETIME */
	uint64_t date_taken;       /* FILETIME the picture was taken, 0 when it states none (the legacy's DateTaken) */
	uint64_t size;             /* bytes */
	uint32_t file_attributes;  /* FindFirstFile's attributes */
	uint32_t shell_attributes; /* the SFGAO bits the shell gave when the item was read */
	uint32_t extension_key;    /* iw_shell_extension_key of the name */
	uint32_t flags;            /* IW_ITEM_* */
	int32_t image_index;       /* the system icon index, -1 for none */
	int32_t width;             /* the picture's size as the file states it (OriginalImageSize), 0 until it is decoded */
	int32_t height;
	uint32_t depth;          /* bits per pixel of the picture's first page, 0 until it is decoded */
	uint32_t page_count;     /* pages or frames of the picture */
	uint32_t image_flags;    /* IW_IMAGE_HAS_* of the picture: its metadata blocks and whether it had an error */
	uint32_t sub_item_count; /* the pictures a folder holds (IW_FOLDER_WALK types) */
	uint32_t hash_code;      /* the item's identity, unique for the process: a result finds its item by it */
	iw_thumb_shape thumb;    /* the thumbnail's plan: its pool, format, size and stride */
	uint32_t thumb_slot;     /* its slot in thumb.pool, IW_SLOT_NONE until it has a thumbnail */
	LPITEMIDLIST pidl;       /* owned: the child's PIDL, relative to parent */
	IShellFolder* parent;    /* owned reference: the folder the item is in */
	iw_wstring name;         /* SHGDN_FORPARSING | SHGDN_INFOLDER: the file name */
	iw_wstring path;         /* SHGDN_FORPARSING: the parsing name, the file's path when it has one */
	iw_wstring display_name; /* SHGDN_NORMAL | SHGDN_INFOLDER: as the list shows it */
	iw_wstring display_path; /* SHGDN_NORMAL */
	iw_wstring tags;         /* the picture's keywords, which SelectTag matches; empty when none */
} iw_item;

/* The sort keys, in the order of the Arrange Icons dialog (ViewSortDlg.h). */
typedef enum iw_sort_key
{
	IW_SORT_NAME,          /* IDS_FILENAME */
	IW_SORT_TYPE,          /* IDS_FILETYPE: by the extension key */
	IW_SORT_SIZE,          /* IDS_FILESIZE */
	IW_SORT_MODIFIED,      /* IDS_FILEMODIFIED: the last write's date */
	IW_SORT_CREATED,       /* IDS_FILECREATED: the creation date */
	IW_SORT_PATH,          /* IDS_FILEPATH: sorts by name, as the legacy does */
	IW_SORT_MODIFIED_TIME, /* IDS_FILEMODIFIED_TIME: the same key as IW_SORT_MODIFIED */
	IW_SORT_CREATED_TIME,  /* IDS_FILECREATED_TIME: the same key as IW_SORT_CREATED */
	IW_SORT_WIDTH,         /* IDS_WIDTH: no tie-break */
	IW_SORT_HEIGHT,        /* IDS_HEIGHT: no tie-break */
	IW_SORT_DEPTH,         /* IDS_DEPTH: the legacy's default, which sorts by name */
	IW_SORT_DATE_TAKEN     /* "Date Taken": the picture's date, else the creation date */
} iw_sort_key;

/* The three-way comparison of two items for a key, in ascending order: negative when a sorts before b. A non-name key falls
   back to the name on a tie and whenever either item is a folder; the shell orders names (CompareIDs of parent). A descending
   listing negates the result. The sort compares the items this way, with the legacy's introsort, so equal keys keep the
   order the legacy gave them. */
int iw_item_compare(IShellFolder* parent, const iw_item* a, const iw_item* b, iw_sort_key key);

/* ---- The thumbnail pools ------------------------------------------------------------------------------------------------ */

/* The extension key to system icon index cache that app.icons names. The shell keeps the icons themselves
   in the cache of iw_shell_file_icon (iw_shell.c), so this record has nothing to hold; it is reserved so the application's state has
   its place for the cache. */
typedef struct iw_icon_cache
{
	uint32_t reserved; /* zero */
} iw_icon_cache;

/* ---- The thumbnail pools ------------------------------------------------------------------------------------------------ */

/* A folder keeps its thumbnails in two pools, one per pixel depth (iw_thumb_pool): 15-bit slots for opaque pictures and
   32-bit slots for pictures with alpha or at high quality. Each slot is the whole box the thumbnail size gives, at its pool's
   depth. Slots come from chunks of about IW_THUMB_CHUNK_BYTES; a released slot is the next one handed out. iw_folder_thumbs_init
   (iw_thumb.c) sets up both pools for a box and clears every item's slot, and iw_folder_thumbs_free frees both whole. Slots are
   taken, written and released under state->lock. */
#define IW_THUMB_CHUNK_BYTES (256u * 1024u)

/* The bytes of one slot of a pool for a box: a row of the pool's depth times the box's height. False when the box is empty or the
   slot does not fit a size_t. */
static inline bool iw_thumb_slot_bytes(iw_thumb_pool pool, int32_t box_width, int32_t box_height, size_t* bytes)
{
	size_t row;
	if (box_height <= 0 || !iw_thumb_row_bytes(pool, box_width, &row)) return false;
	return iw_mul_size(row, (size_t)box_height, bytes);
}

/* The slots in one chunk of a pool whose slots are slot_bytes long: as many as fit IW_THUMB_CHUNK_BYTES, and at least one. */
static inline uint32_t iw_thumb_slots_per_chunk(size_t slot_bytes)
{
	if (slot_bytes == 0 || slot_bytes >= IW_THUMB_CHUNK_BYTES) return 1;
	return (uint32_t)(IW_THUMB_CHUNK_BYTES / slot_bytes);
}

/* ---- The folder ------------------------------------------------------------------------------------------------------- */

typedef struct iw_folder_state
{
	iw_lock lock;   /* guards everything below, and each item of the listing */
	iw_arena arena; /* the folder's listing: items, names, paths and tags of the open folder */
	iw_arena
		search_arena; /* the matches of the current search, their strings and its text; reset when a search starts */
	bool in_search_arena;                /* the listing is the search's: its items array lives in search_arena */
	iw_pool thumbs[IW_THUMB_POOL_COUNT]; /* the thumbnails, one pool per pixel depth */
	int32_t box_width;                   /* the thumbnail box the pools were made for; 0 until a folder opens */
	int32_t box_height;
	iw_item* items; /* the shown listing: the folder's items, or the matches of a search */
	size_t item_count;
	size_t item_capacity;

	iw_wstring path;   /* the folder shown: its file system path, empty when it has none (the folder watch needs one) */
	iw_wstring key;    /* the folder's parsing name: a repeated open of the same folder is compared with it */
	LPITEMIDLIST pidl; /* absolute, owned; null before a folder is open */
	IShellFolder* shell; /* the folder's shell folder: owned */
	bool opened;         /* a folder has been opened: the first open always proceeds, as the legacy's bFirstTime does */

	uint32_t sort_key; /* iw_sort_key */
	bool ascending;
	int32_t focus_index; /* -1 when none */
	size_t image_count;  /* items that are pictures */
	size_t loaded_count; /* items whose facts have been read */
	size_t load_cursor;  /* where the thumbnail pass continues, round robin */
	size_t visible_first;
	size_t visible_end;
	size_t evict_cursor;
	bool thumbnailing;       /* a thumbnail pass is running */
	uint8_t selection_level; /* 0, 1, or 2 (two or more selected items) */
	uint32_t time_first; /* GetTickCount values the progress estimate is made from */
	uint32_t time_last;
	int32_t time_remaining; /* the smoothed estimate, INT32_MAX until the first one */
	uint64_t refresh_due;   /* GetTickCount64 at which the watched folder refreshes; 0 when none is due */
	uint32_t
		listing_generation; /* counts each listing and each thumbnail pass: a result made for an older one is dropped */

	/* The search. The text of its spec is in search_arena. */
	iw_search_spec search;
	iw_search_type search_type;
	uint32_t
		search_generation;    /* the search asked for last: a match or a completion of another generation is dropped */
	bool search_mode;         /* the listing shows a search */
	bool searching;           /* a search is running or waiting for the search thread */
	bool search_pending;      /* the search thread has a search to run */
	iw_flag abort;            /* Abort: the thumbnail pass and the search stop; the pass clears it when it starts */
	iw_wstring search_folder; /* the folder the running search is in, for IW_WM_SEARCHING_FOLDER: in search_arena */
} iw_folder_state;

/* Frees both pools, then initialises each for the box (iw_thumb.c). Clears every item's slot and LOADED flag. False when the box
   is empty or its slots cannot be represented; the pools are then freed. Called under the lock. */
bool iw_folder_thumbs_init(iw_folder_state* state, int32_t box_width, int32_t box_height);
/* Frees both pools whole (iw_thumb.c). Called under the lock. */
void iw_folder_thumbs_free(iw_folder_state* state);

/* Makes the folder's lock and arenas, once: calling it again does nothing. */
void iw_folder_init(iw_folder_state* state);
/* Frees everything the folder holds: items (their PIDLs and shell references), the pools, the arenas and the shell folder. Called at
   exit, after the workers have stopped. */
void iw_folder_close(iw_folder_state* state);

/* Opens a folder (FolderState::OpenFolder): path is its file system path or its parsing name. Stops the thumbnail and search work
   first. Returns IW_OK when the folder was opened; IW_CANCELLED when it is the folder already open and no search is running, which the
   legacy refuses without an error; IW_FAILED when the folder cannot be read, with the reason in error. */
iw_status iw_folder_open(iw_folder_state* state, iw_wstring path, iw_error* error);
/* The startup folder (OpenDefaultFolder): the remembered folder when it opens, else My Pictures, Personal, and the desktop. */
iw_status iw_folder_open_startup(iw_folder_state* state, iw_wstring remembered);
/* The open folder's parsing name (FolderState::Save, SHGDN_FORPARSING from the desktop), copied into a, which
   iw_folder_open_startup opens again. Empty before a folder is open or when the shell gives no name. */
iw_wstring iw_folder_parsing_name(iw_folder_state* state, iw_arena* a);
/* The folder above the open one (OpenParent). IW_FAILED at the desktop. */
iw_status iw_folder_open_parent(iw_folder_state* state);
/* Re-reads the open folder (RefreshList): full also sorts and clears every item's LOADED flag, so every thumbnail is read again.
   Keeps the focus and the selection. IW_FAILED when the folder cannot be read; the listing is then unchanged and the caller may open
   the parent (the legacy does). Also cancels a due refresh. A refresh while a search is shown ends the search first (the legacy's
   StopLoading), keeping the matches. */
iw_status iw_folder_refresh(iw_folder_state* state, bool full, iw_error* error);
/* Whether the watched folder changed a second ago and the refresh is due (the legacy's GetRefreshFolder() < GetTickCount()). */
bool iw_folder_refresh_due(iw_folder_state* state);
/* Sets the thumbnail box from the settings (Settings\Defaults ThumbCX and ThumbCY). Pools are made again for the new box, every
   thumbnail is read again, and the pass is woken. */
void iw_folder_set_thumbnail_box(iw_folder_state* state, int32_t box_width, int32_t box_height);
void iw_folder_set_visible_thumbs(iw_folder_state* state, size_t first, size_t end);

size_t iw_folder_count(iw_folder_state* state);
/* A copy of item index. Its strings are views into the listing, valid until the listing or the search is replaced. False for an
   index out of range. The copy's thumbnail slot is a snapshot: read the picture with iw_folder_thumb_draw or iw_folder_thumb_image. */
bool iw_folder_item(iw_folder_state* state, size_t index, iw_item* out);
/* The flags of an item, or 0 for an index out of range. */
uint32_t iw_folder_item_flags(iw_folder_state* state, size_t index);
/* Sets and clears flags (ModifyItemFlags). */
void iw_folder_modify_flags(iw_folder_state* state, size_t index, uint32_t remove, uint32_t add);
/* Draws an item's thumbnail into destination, under the lock (the slot is read there). False when the item has none. */
bool iw_folder_thumb_draw(iw_folder_state* state, size_t index, HDC dc, RECT destination);
/* A copy of an item's thumbnail picture into out, which must be initialised (iw_image_init). */
iw_status iw_folder_thumb_image(iw_folder_state* state, size_t index, iw_image* out);
/* Whether the item cannot take a drop (the legacy's IsItemDropTarget, which answers true when the shell refuses the drop) and
   whether it can be browsed into (IsItemBrowsable). */
bool iw_folder_item_refuses_drop(iw_folder_state* state, size_t index);
bool iw_folder_item_browsable(iw_folder_state* state, size_t index);

/* ---- Sorting ----------------------------------------------------------------------------------------------------------- */

/* Sets the key and the direction and sorts (SetSortOrder(key, ascending)). */
void iw_folder_set_sort(iw_folder_state* state, iw_sort_key key, bool ascending);
/* A click on a key: the same key flips the direction, a new key starts ascending (SetSortOrder(key)). */
void iw_folder_click_sort(iw_folder_state* state, iw_sort_key key);
/* Sorts the shown listing by the current key and direction, and keeps the focus on its item (FolderState::Sort). */
void iw_folder_sort_now(iw_folder_state* state);

/* ---- Selection and focus ------------------------------------------------------------------------------------------------ */

/* A click on item index with the MK_* modifiers of the message (Folder::Select): a plain click replaces the selection, MK_CONTROL
   toggles, MK_SHIFT selects from the focus item, and both XOR. True when the focus item changed. */
bool iw_folder_select(iw_folder_state* state, int32_t index, uint32_t modifiers);
void iw_folder_select_none(iw_folder_state* state, bool reset_anchor);
void iw_folder_band_begin(iw_folder_state* state);
int32_t iw_folder_band_update(iw_folder_state* state, uint32_t mods, bool (*intersects)(void*, size_t), void* ctx);
bool iw_folder_band_end(iw_folder_state* state, int32_t last_hit, bool cancel);
void iw_folder_select_all(iw_folder_state* state);
void iw_folder_select_inverse(iw_folder_state* state);
void iw_folder_select_images(iw_folder_state* state);
/* Selects the items with a keyword equal to tag, ignoring case, and deselects the rest. Returns how many matched. */
size_t iw_folder_select_tag(iw_folder_state* state, iw_wstring tag);
/* The index of the item with this file name (ignoring case), or -1. Selects it when select is set (Find, then Select). */
int32_t iw_folder_find_name(iw_folder_state* state, iw_wstring name, bool select);
/* The index of the item whose PIDL, relative to the listing's folder, equals child, or -1. */
int32_t iw_folder_find_child(iw_folder_state* state, LPCITEMIDLIST child);
int32_t iw_folder_focus(iw_folder_state* state);
void iw_folder_set_focus(iw_folder_state* state, int32_t index);
bool iw_folder_has_selection(iw_folder_state* state);
bool iw_folder_has_multiple_selection(iw_folder_state* state);
size_t iw_folder_selected_count(iw_folder_state* state);
/* The selection's count, its pictures and its total size (GetSelectStatus). */
void iw_folder_selection_status(iw_folder_state* state, size_t* count, size_t* images, uint64_t* bytes);
/* The shell's attributes common to the selection (GetSelectionAttributes): 0 when nothing is selected. */
uint32_t iw_folder_selection_attributes(iw_folder_state* state);
/* The paths of the selection, each followed by "\n", and a last "\n" (GetSelectedFileList), copied into a. */
iw_status iw_folder_selected_paths(iw_folder_state* state, iw_arena* a, iw_wstring* out);
/* Moves the selection to position index (DragSelection), keeping its order. */
void iw_folder_drag_selection(iw_folder_state* state, int32_t index);

/* ---- Progress -------------------------------------------------------------------------------------------------------- */

/* The share of items with a thumbnail, 0 to 100 (GetPercentComplete). */
int32_t iw_folder_percent_loaded(iw_folder_state* state);
/* The estimated seconds left for the thumbnails (GetTimeRemaining), or 0. */
int32_t iw_folder_time_remaining(iw_folder_state* state);
/* Starts the progress estimate again (ResetCounters). */
void iw_folder_reset_counters(iw_folder_state* state);

/* ---- Search state ------------------------------------------------------------------------------------------------------- */

bool iw_folder_is_search_mode(iw_folder_state* state);
bool iw_folder_is_searching(iw_folder_state* state);
/* Starts a search of the scope type with spec (FolderState::Search): stops the thumbnail work, empties the listing and hands the
   search to the search thread, which publishes its matches into the search's arena. IW_FAILED when the search cannot start, with
   the reason in error. */
iw_status iw_folder_search_begin(iw_folder_state* state, iw_search_type type, const iw_search_spec* spec,
                                 iw_error* error);
/* Abort (StopLoadingThumbs): stops the thumbnail pass, drops a pending search, and leaves search mode when it is on. True when
   search mode was left, so the caller updates the status bar. */
bool iw_folder_stop_work(iw_folder_state* state);

/* ---- Workers (iw_folder_workers.c) ---------------------------------------------------------------------------------------- */

/* Makes the folder state's locks and starts the three workers: the folder watch, the thumbnail and search thread and the viewer's
   loader, with the priorities of the legacy. Called once at start-up, after the log is open; iw_app_free stops them. False when a
   thread cannot start. */
bool iw_folder_workers_start(void);
/* The settings the workers read (WalkFolders and ShowHidden), published by the UI thread when the settings load and whenever the
   options change; the workers never read app.settings. */
void iw_folder_workers_set_options(bool walk_folders, bool include_hidden);
/* ResetWaitForFolderToChangeThread: the watch re-arms on the open folder. */
void iw_folder_watch_arm(iw_folder_state* state);
/* ResetThumbThread: the thumbnail and search thread makes a pass. */
void iw_folder_thumbnails_wake(iw_folder_state* state);
/* Test seam: wakes the watch to inject count consecutive WAIT_FAILED results, as a broken change handle would. */
void iw_folder_test_fail_watch_waits(uint32_t count);
/* How many injected failures the worker has handled in the requested batch. */
uint32_t iw_folder_test_watch_failures_observed(void);

/* ---- WP6 internal: what iw_folder_workers.c and iw_image_loader.c call (the rules are in iw_folder.c) ------------------------ */

/* What a decode of one item produced, written by the worker into scratch and installed under the lock. */
typedef struct iw_folder_picture
{
	int32_t box_width;
	int32_t box_height;
	bool loaded;         /* the job finished: its item is LOADED. False when a cancel stopped it, so it is read again */
	bool has_thumb;      /* a thumbnail was rendered */
	bool folder_picture; /* the thumbnail is a folder's picture of its contents (IW_ITEM_IMAGE_ICON) */
	iw_thumb_shape shape; /* the thumbnail's plan: its pool, format and size */
	const uint8_t* bytes; /* the rendered slot: iw_thumb_slot_bytes of the shape's pool and the box long */
	size_t byte_count;
	uint32_t width; /* the picture as the file states it */
	uint32_t height;
	uint32_t depth;
	uint32_t page_count;
	uint32_t image_flags;
	uint64_t date_taken;
	uint32_t sub_item_count;
	iw_wstring tags; /* the picture's keywords, in the worker's scratch: copied into the listing when installed */
} iw_folder_picture;

/* A thumbnail job the pass takes: the item it is for, by identity, and what kind of work it needs. path is in the worker's scratch. */
typedef struct iw_folder_job
{
	uint32_t generation;
	int32_t box_width;
	int32_t box_height;
	uint32_t hash_code;
	size_t index; /* where the item was when the job was taken: the first place a result looks for it */
	bool folder;
	bool offline;
	iw_wstring path;
} iw_folder_job;

/* Starts a thumbnail pass: clears abort and returns the listing's generation, which the pass's messages carry. */
uint32_t iw_folder_pass_begin(iw_folder_state* state);
/* Ends a thumbnail pass: the folder is no longer thumbnailing. */
void iw_folder_pass_end(iw_folder_state* state);
/* The folder watch: a change makes the refresh due one second on (outside search mode). */
void iw_folder_refresh_in_second(iw_folder_state* state);
/* The folder's file system path, copied into out (capacity wide, NUL-terminated). False when the folder has none, or it does not fit. */
bool iw_folder_watch_path(iw_folder_state* state, wchar_t* out, size_t capacity);
/* Whether the pass of generation still runs: no abort, the listing is the same one, and the process is not exiting. */
bool iw_folder_pass_current(iw_folder_state* state, uint32_t generation);
/* The next item a pass loads (CanLoad: neither LOADED nor LOADING, the focus item first, then round robin), marked LOADING. Its path
   is copied into scratch. False when no item can load. */
bool iw_folder_next_job(iw_folder_state* state, uint32_t generation, iw_arena* scratch, iw_folder_job* job);
/* LoadJobEnd: installs the picture into the job's item, found by identity, and clears LOADING. */
void iw_folder_job_end(iw_folder_state* state, const iw_folder_job* job, const iw_folder_picture* picture);
/* The thumbnail box the pools were made for, read under the lock. */
void iw_folder_box(iw_folder_state* state, int32_t* box_width, int32_t* box_height);
/* The open folder's shell folder, with a reference (the caller releases it), or null; key receives the folder's identity (its path or
   its name), copied into a, for the search's status. Used to start a search at the open folder. */
IShellFolder* iw_folder_search_root(iw_folder_state* state, iw_arena* a, iw_wstring* key);
/* Takes the pending search for the search thread: its generation (0 when none is pending), its spec and type, with the text copied
   into scratch. The search then runs with no lock held. */
uint32_t iw_folder_search_take(iw_folder_state* state, iw_arena* scratch, iw_search_spec* spec, iw_search_type* type);
/* Whether a search of generation still runs and is shown. */
bool iw_folder_search_current(iw_folder_state* state, uint32_t generation);
/* Records the folder a search is reading (IW_WM_SEARCHING_FOLDER's text). False when the search is no longer current. */
bool iw_folder_search_set_folder(iw_folder_state* state, uint32_t generation, iw_wstring folder);
/* The folder the search last recorded, or an empty string. Its text is in the search's arena, which only the UI thread resets, so
   the UI thread may keep it until it next opens, refreshes or searches a folder. */
iw_wstring iw_folder_search_folder(iw_folder_state* state);
/* Publishes a match: the candidate's strings are copied into the search's arena, its PIDL and parent move with it, and the picture
   is installed. count receives the matches so far. False when the search is no longer current; the caller then stops and releases
   the candidate with iw_folder_item_release. */
bool iw_folder_publish_match(iw_folder_state* state, uint32_t generation, iw_item* candidate,
                             const iw_folder_picture* picture, uint32_t* count);
/* FinishSearch: ends the search of generation when it is still current. count receives the matches. False when it was not current. */
bool iw_folder_search_finish(iw_folder_state* state, uint32_t generation, uint32_t* count);
/* Reads the item of parent named by pidl: its names, attributes, times, size and extension key, with the icon the shell gives. The
   item takes pidl and a reference to parent on success; on failure the caller keeps pidl and frees it. Its strings are in a. */
bool iw_folder_item_read(iw_item* item, iw_arena* a, IShellFolder* parent, LPITEMIDLIST pidl);
/* Releases what an item that is not kept holds: its PIDL and its parent reference. */
void iw_folder_item_release(iw_item* item);
/* The viewer's thread and the test that checks its stop. Both are started by iw_folder_workers_start. */
void iw_image_loader_run(void* ctx);

/* ---- Pictures for the viewer (iw_image_loader.c) ------------------------------------------------------------------------- */

/* A request to show a picture, and the decode it became. The request is one allocation: its struct and its path together,
   made by iw_load_request_create and freed by iw_load_request_free. The viewer takes it, the worker decodes into its image, and
   the completion posted to the UI hands it over whole. A request that is superseded before the viewer takes it is freed by the
   viewer. */
typedef struct iw_load_request
{
	iw_arena arena;      /* the request's own strings, fixed over the block's tail */
	iw_wstring path;     /* the picture's file, in arena */
	uint32_t generation; /* numbered by iw_loader_show; a completion of another generation is dropped by the UI */
	int32_t item;        /* the folder item it shows, or -1 */
	int32_t start_item;  /* where the walk it belongs to began */
	int32_t direction;   /* 0: one picture; +1 or -1: a walk that seeks on past a file that is not a picture */
	bool select_item;    /* the completion selects the item in the folder */
	bool stopped;        /* the decode was stopped by a newer request: set by the worker */
	bool loaded;         /* the decode produced a picture: set by the worker */
	bool upgrade;        /* change only the raster tier of the currently shown JPEG */
	bool reduced;        /* display only; the page is smaller than the original image geometry */
	bool allow_reduced;  /* a reduced JPEG can cover the requested display */
	bool preview_only;   /* the document already has full pixels; no full decode fallback is needed */
	iw_size preview_target;
	iw_file_stamp stamp; /* the file's stamp taken when it was read (for an in-place save) */
	iw_image image;      /* the decoded picture */
	iw_image mip;        /* optional display-only reduction of one still page */
	iw_error error;      /* why the decode failed */
} iw_load_request;

/* Creates a request for path. item, start_item and direction are as iw_load_request says. */
iw_status iw_load_request_create(iw_load_request** out, iw_wstring path, int32_t item, int32_t start_item,
                                 int32_t direction, bool select_item);
void iw_load_request_free(iw_load_request* request);
/* The number of requests made and not yet freed: a test checks that a failed post frees its payload. */
size_t iw_load_requests_live(void);

/* ShowImage: makes request the pending picture of the viewer, numbering it with the next viewer load generation, and stops
   a decode in progress. A pending request that is replaced is freed. The status text names the file. Takes the request. */
void iw_loader_show(iw_load_request* request);
uint32_t iw_loader_generation(void);
/* StopLoading: a decode in progress is stopped and its completion reports so; the next generation is taken so nothing it posts is
   shown. */
void iw_loader_stop(void);
/* The request waiting for the viewer, or the one a step or a load of an item makes: LoadImage(item) and StepImage(step), which the
   frame's Home, End and the step commands use. The walk stops at the start item. */
void iw_loader_load_item(int32_t item, bool select_item);
void iw_loader_step(int32_t step);
/* Creates the viewer's wake event, before its thread starts. False when it cannot be made. */
bool iw_loader_prepare(void);
/* The request a completed walk step arranges (LoadNext): the next item of the folder in the walk's direction, or null when the walk
   ends (a picture was loaded, the walk is back at its start, or the step was stopped). The caller frees it or shows it. */
iw_load_request* iw_loader_next(const iw_load_request* done);

#ifdef __cplusplus
}
#endif

#endif
