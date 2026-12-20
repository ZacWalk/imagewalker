#ifndef IW_APP_H
#define IW_APP_H

/* ImageWalker 1.0's contract. Every module includes this one header. Each module defines the functions declared for it
   in its own .c file, and keeps everything else static to that file. The one state, iw_app, is defined in iw_main.c.

   Text: UTF-8 inside the program (iw_string, iw_text_buf); UTF-16 only at a Win32 call, converted with the iw_text_*
   functions, and at the shell, file and clipboard boundaries. The process code page is UTF-8 (app.manifest).

   Names: a module's functions carry its prefix; a macro names a constant or checks a condition, never a function.
   Variadic functions are not used: a message is formatted with snprintf into a local buffer, then passed as iw_string. */

#include "iw.h"
#include "iw_base.h"
#include "iw_dpi.h"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

/* Before the Windows headers: the C interface macros (lpVtbl calls) for shell, COM and WIC objects. */
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Sizes and identifiers ---------------------------------------------------------------------------------- */

#define IW_TEXT_CAP 8192             /* UTF-8 bytes a state's text holds; what does not fit is cut */
#define IW_PATH_CAP 32768            /* UTF-16 units in a long path: the manifest declares longPathAware */
#define IW_IMAGE_EDGE 80             /* IMAGE_X and IMAGE_Y: a thumbnail's edge in pixels */
#define IW_MAX_CELLS 24              /* kMaxCells: the most collage cells one picture pane draws */
#define IW_JOB_POOL 64               /* job slots: every queued or running job holds one */
#define IW_THUMB_PADDING 2           /* THUMB_PADDING */
#define IW_HELP_IMAGEWALKER10 131080 /* HELP_IMAGEWALKER10 (iw/helpids.h) */

/* Window ids and messages, as ImageView.h, ItemsView.h, MainFrm.h, AddressBar.h and the .rc name them. */
#define IW_ID_SCROLL_V 0x7f01
#define IW_ID_SCROLL_H 0x7f02
#define IW_ID_IMAGE_TOOLBAR 0x7f10
#define IW_ID_IMAGE_SCALE_EDIT 0x7f11
#define IW_ID_IMAGE_ZOOM_TRACK 0x7f12
#define IW_ID_ITEMS_TOOLBAR 0x7f20
#define IW_ID_THUMBNAIL_TRACK 0x7f21
#define IW_ID_ADDRESS_COMBO 1902 /* IDC_ADDRESS_COMBO */
#define IW_ID_STATUS_BAR 1903    /* IDC_STATUS_BAR */
#define IW_WM_SELECTION_CHANGED (WM_APP + 1)
#define IW_STATUS_TIMER 1

#define IW_IMAGE_SCALE_MIN 1
#define IW_IMAGE_SCALE_MAX 1000
#define IW_IMAGE_TRACK_MIN 10
#define IW_IMAGE_TRACK_MAX 500

/* ---- Text ---------------------------------------------------------------------------------------------------- */

/* UTF-8 text held in a state: NUL-terminated in text[len], truncated says what did not fit. */
typedef struct iw_text_buf
{
	char text[IW_TEXT_CAP];
	size_t len;
	bool truncated;
} iw_text_buf;

/* UTF-16 text for a Win32 call: p[len] is 0. Storage comes from an arena. */
typedef struct iw_wslice
{
	wchar_t* p;
	size_t len;
} iw_wslice;

/* A short name for a DIB's description (CDib::m_strInfo): a format name, never a path. */
typedef struct iw_info_text
{
	char text[64];
	size_t len;
} iw_info_text;

typedef struct iw_view_size
{
	const SIZE* p;
	size_t len;
} iw_view_size;

typedef struct iw_slice_rect
{
	RECT* p;
	size_t len;
} iw_slice_rect;

/* ---- Job progress and cancellation (CStatus) ---------------------------------------------------------------- */

/* A job's view of its owner: stale once the owner's counter has moved on (a newer request was made). A null status
   is never stale and reports nothing. */
typedef struct iw_status
{
	volatile LONG* order;
	LONG expected;
} iw_status;

/* True when the job should be abandoned (CStatus::Exit). */
bool iw_status_stale(const iw_status* status);
/* Reports progress; true when the job should be abandoned (CStatus::Status). A null status reports nothing. */
bool iw_status_report(const iw_status* status, int32_t done, int32_t total);

/* ---- Paths and the run log (iw_log.c) ------------------------------------------------------------------------ */

typedef struct iw_paths
{
	wchar_t module[IW_PATH_CAP]; /* the executable's full path */
	wchar_t dir[IW_PATH_CAP];    /* its folder, with the trailing backslash */
	wchar_t stem[IW_PATH_CAP];   /* its file name without the extension: imagewalker10 */
	wchar_t ini[IW_PATH_CAP];    /* <dir><stem>.ini: the settings */
	wchar_t log[IW_PATH_CAP];    /* <dir><stem>.log: the latest run's log */
} iw_paths;

typedef enum iw_log_level
{
	IW_LOG_INFO = 0,
	IW_LOG_WARN = 1,
	IW_LOG_ERROR = 2,
} iw_log_level;

/* Fills iw_app.paths from the executable's location. Called first in wWinMain. */
void iw_paths_init(void);
/* Creates the run log (truncating <stem>.log; a second instance writes <stem>-<pid>.log) and writes the banner. */
void iw_log_open(iw_string app_name);
void iw_log_write(iw_log_level level, iw_string text);
/* The error-level lines logged so far: the count the run log's closing summary reports. */
int32_t iw_log_error_count(void);
/* Logs the last Win32 error against a named operation. */
void iw_log_last_error(iw_string what);
/* A diagnostic counter, dumped by iw_log_close. */
void iw_log_counter(iw_string name, int64_t delta);
void iw_log_close(void);

/* ---- Crash reporting (iw_crash.c) ---------------------------------------------------------------------------- */

/* Installs the unhandled-exception, terminate and invalid-parameter handlers; writes imagewalker10 reports beside the
   executable. */
void iw_crash_install(iw_string app_name);
void iw_crash_install_for_thread(void);
void iw_crash_report(iw_string reason);

/* ---- Text conversions (iw_text.c) ----------------------------------------------------------------------------- */

void iw_text_clear(iw_text_buf* t);
/* Replaces the text with s; what does not fit is cut and `truncated` is set. */
void iw_text_set(iw_text_buf* t, iw_string s);
/* Replaces the text with UTF-16 text (CP_UTF8 conversion). */
void iw_text_set_wide(iw_text_buf* t, const wchar_t* w, size_t len);
iw_string iw_text_view(const iw_text_buf* t);
/* UTF-8 to UTF-16 into out (cap units, NUL-terminated). Returns the units written, not counting the NUL; 0 when it does
   not fit or does not convert. */
size_t iw_text_wide_into(iw_string s, wchar_t* out, size_t cap);
/* A UTF-16 copy of s in the arena, NUL-terminated; p is null when the arena refuses it. */
iw_wslice iw_text_wide_arena(iw_arena* a, iw_string s);
/* A UTF-8 copy in the arena of len UTF-16 units; the result is NUL-terminated and p is null when it does not convert. */
iw_string iw_text_utf8_arena(iw_arena* a, const wchar_t* w, size_t len);
/* ASCII case-insensitive equality of two texts (_stricmp of the old CText). */
bool iw_text_equal_ci(iw_string a, iw_string b);
/* A file size for display: whole KB below a megabyte, one decimal above (FormatFileSize). */
void iw_text_file_size(iw_text_buf* out, int64_t bytes);

/* The helpers the modules share (CWaitCursor, MessagePoint, FitToBox, the popup menus of IDR_MAINFRAME). */
static inline POINT iw_message_point(LPARAM value)
{
	POINT point;
	point.x = (short)LOWORD(value);
	point.y = (short)HIWORD(value);
	return point;
}

/* The largest size with the aspect of size that fits inside box. It enlarges as well as shrinks, so one axis always
   lands exactly on the box. */
static inline SIZE iw_fit_to_box(SIZE size, SIZE box)
{
	SIZE fit = size;
	if (size.cx <= 0 || size.cy <= 0 || box.cx <= 0 || box.cy <= 0) return fit;
	/* Cross-multiplied in 64 bits: the product of two image dimensions does not fit in an int. */
	if ((int64_t)size.cx * box.cy <= (int64_t)size.cy * box.cx)
	{
		fit.cx = MulDiv(size.cx, box.cy, size.cy);
		if (fit.cx < 1) fit.cx = 1;
		fit.cy = box.cy;
	}
	else
	{
		fit.cx = box.cx;
		fit.cy = MulDiv(size.cy, box.cx, size.cx);
		if (fit.cy < 1) fit.cy = 1;
	}
	return fit;
}

/* Shows the wait cursor and returns the one it replaced: SetCursor(previous) ends the wait (CWaitCursor). */
static inline HCURSOR iw_cursor_wait_begin(void)
{
	HCURSOR previous = SetCursor(LoadCursor(NULL, IDC_WAIT));
	return previous;
}

/* The indexes of IDR_MAINFRAME's popup menus, for GetSubMenu. */
typedef enum iw_popup_menu
{
	IW_MENU_FILE,
	IW_MENU_EDIT,
	IW_MENU_IMAGE,
	IW_MENU_VIEW,
	IW_MENU_HELP,
} iw_popup_menu;

/* ---- Settings (iw_settings.c): the ini beside the executable --------------------------------------------------- */

/* The value as UTF-8 in the arena, or def (copied) when the key is absent. Never null. */
iw_string iw_settings_get(iw_arena* a, const char* section, const char* key, iw_string def);
int32_t iw_settings_get_int(const char* section, const char* key, int32_t def);
void iw_settings_put(const char* section, const char* key, iw_string value);
void iw_settings_put_int(const char* section, const char* key, int32_t value);
/* Hex-decoded bytes in the arena; false when the key is absent or not an even run of hex digits. */
bool iw_settings_get_binary(iw_arena* a, const char* section, const char* key, iw_view_u8* out);
void iw_settings_put_binary(const char* section, const char* key, iw_view_u8 bytes);
/* Deletes the section and every key in it (Ini::DeleteSection). */
void iw_settings_delete_section(const char* section);
void iw_settings_save_placement(const WINDOWPLACEMENT* placement, const char* section);
void iw_settings_save_window(HWND window);
bool iw_settings_restore_placement(HWND window, const char* section);

/* ---- Publishing a new file (iw_publish.c) -------------------------------------------------------------------- */

/* A sibling of path with a unique name that starts with prefix (the temporary name a file is written under). Empty
   when none can be made. */
iw_wslice iw_publish_temporary_sibling(iw_arena* a, iw_wslice path, const wchar_t* prefix);
/* Writes bytes to a new file at path, published without replacing anything that exists there. */
bool iw_publish_write_new(iw_arena* a, iw_wslice path, iw_view_u8 bytes);

/* ---- Screenshots (iw_shot.c): --screenshot <new PNG> [folder or image] ----------------------------------------- */

typedef struct iw_shot_request
{
	bool enabled;
	iw_wslice output; /* a new .png file, absolute; empty when not given */
	iw_wslice input;  /* the folder or image to open first; empty when not given */
} iw_shot_request;

typedef struct iw_shot_timer
{
	iw_shot_request request;
	HWND window;
	bool attempted;
	bool saved;
} iw_shot_timer;

/* Parses GetCommandLineW for --screenshot; the strings come from the arena. */
iw_shot_request iw_shot_command_line(iw_arena* a);
void iw_shot_report_usage(void);
/* Captures window (its own client, PrintWindow) to a new PNG at output. */
bool iw_shot_capture(HWND window, iw_wslice output, iw_arena* scratch);
bool iw_shot_timer_start(iw_shot_timer* timer, HWND window);
/* The exit code, or 1 when a requested screenshot was never saved. */
int32_t iw_shot_timer_result(const iw_shot_timer* timer, int32_t code);
void iw_shot_timer_stop(iw_shot_timer* timer);

/* ---- Help (iw_help.c) ---------------------------------------------------------------------------------------- */

/* Writes the embedded help to the temporary folder and opens topic (0: the default topic). */
void iw_help_invoke(HWND owner, uint32_t topic);
/* Writes the embedded help's unmarked copy in folder and returns its path; false when no copy can be written. */
bool iw_help_prepare_in(const wchar_t* folder, wchar_t* path, size_t cap);

/* ---- Collage layout (iw_layout.c): util_layout.h's layout_collage ---------------------------------------------- */

/* Packs sizes into out (which must hold sizes.len rectangles) inside box; returns the number packed. */
size_t iw_layout_collage(RECT box, iw_view_size sizes, iw_slice_rect out);

/* ---- Tests (iw_test.c) --------------------------------------------------------------------------------------- */

/* True when the command line asks for test mode: /test or -test as a whole token outside quotes. */
bool iw_test_requested(const wchar_t* command_line);
/* Runs every case in order, prints the results to the process's stdout and returns the failure count. */
int32_t iw_test_run(iw_string app_name);

/* ---- Pixels: DIBs and the drawing DC (iw_dib.c) ------------------------------------------------------------- */

/* One DIB (CDib): a header and colour table, then its pixels bottom-up. A DIB made without an HBITMAP is one block
   (iw_mem_alloc, one allocation); a DIB with one is a GDI section that GDI owns the pixels of. */
typedef struct iw_dib
{
	BITMAPINFO* info;      /* the header and colour table; null when closed */
	uint8_t* bits;         /* the pixels, rows bottom-up; null when closed */
	HBITMAP hbitmap;       /* the GDI section, or null */
	uint8_t* block;        /* the one allocation holding info and bits, or null for a section */
	int32_t storage_width; /* bytes per row, DWORD aligned */
	SIZE size_original;    /* the pixel size of the file it came from; zero means the same as this DIB */
	uint32_t jpeg_scale;   /* the decoder's denominator, or zero for other formats and resampled pixels */
	iw_info_text info_text;
} iw_dib;

typedef struct iw_ddc
{
	iw_dib dib;        /* the offscreen picture the pane is drawn into */
	HDC dc;            /* compatible with the screen, with dib's section selected */
	HGDIOBJ previous;  /* what dc held before dib's section */
	POINT mapping;     /* the scroll origin */
	RECT mapping_rect; /* the device rectangle being drawn */
	RECT clip;         /* the clip, in dib coordinates */
} iw_ddc;

void iw_dib_close(iw_dib* dib);
/* Makes an empty DIB of the given size and depth, reusing the old one when it already matches. */
bool iw_dib_create(iw_dib* dib, uint32_t width, uint32_t height, uint32_t bpp, bool hbitmap);
/* dst becomes a copy of src (CopyTo); a closed src closes dst. */
void iw_dib_copy(iw_dib* dst, const iw_dib* src);
/* dst takes src's pixels and src is left closed (Attach). */
void iw_dib_attach(iw_dib* dst, iw_dib* src);
bool iw_dib_load_resource(iw_dib* dib, uint32_t resource_id, SIZE size);
bool iw_dib_is_open(const iw_dib* dib);
uint32_t iw_dib_width(const iw_dib* dib);
uint32_t iw_dib_height(const iw_dib* dib);
uint32_t iw_dib_bpp(const iw_dib* dib);
SIZE iw_dib_size(const iw_dib* dib);
SIZE iw_dib_original_size(const iw_dib* dib);
/* The row at line, counted from the top of the picture (GetBitmap(line)). */
uint8_t* iw_dib_row(const iw_dib* dib, uint32_t line);
/* The bytes of pixel (x, y) with y counted from the top (GetBitmap(x, y)). */
uint8_t* iw_dib_pixel(const iw_dib* dib, uint32_t x, uint32_t y);
RGBQUAD* iw_dib_palette(const iw_dib* dib);
/* StretchDIBits of the rectangle rect of the picture, placed at point. */
void iw_dib_draw(const iw_dib* dib, HDC dc, POINT point, RECT rect);
/* Scales src to size into dst (CDibScale::Scale). Returns false, leaving dst as it was, when it is cancelled or cannot
   be made. */
bool iw_dib_scale_to(const iw_dib* src, SIZE size, const iw_status* status, iw_dib* dst);
/* Composites straight-alpha source onto one three-byte BGR pixel. */
void iw_blend24(uint8_t* destination, uint32_t source);

bool iw_ddc_create(iw_ddc* ddc, int32_t x, int32_t y, int32_t bpp);
void iw_ddc_close(iw_ddc* ddc);
/* A paint buffer at least size large: the old one when it fits (EnsurePaintBuffer). */
bool iw_ddc_ensure(iw_ddc* ddc, SIZE size);
void iw_ddc_set_mapping(iw_ddc* ddc, POINT scroll, RECT rect);
void iw_ddc_set_clip(iw_ddc* ddc, RECT rect);
POINT iw_ddc_viewport_origin(const iw_ddc* ddc);
/* Fills rect (in scrolled coordinates) with the colour rgb, blended over the picture. */
void iw_ddc_fill(iw_ddc* ddc, RECT rect, uint32_t rgb);
void iw_ddc_frame_focus(iw_ddc* ddc, RECT rect);
void iw_ddc_draw_dib(iw_ddc* ddc, const iw_dib* dib, POINT point);
/* Draws dib scaled into rect (Draw(dib, rect)). */
void iw_ddc_draw_scaled(iw_ddc* ddc, const iw_dib* dib, RECT rect);
/* Smooths a scaled thumbnail, drawing only the portion inside the paint clip. */
void iw_ddc_draw_filtered(iw_ddc* ddc, const iw_dib* dib, RECT rect, iw_arena* scratch);
/* Draws the cache when it is already at rect's size, else dib scaled into rect (Draw(dib, rect, scale)). */
void iw_ddc_tile(iw_ddc* ddc, const iw_dib* dib, POINT offset);

/* ---- Loading pictures (iw_load.c): libfiles' decoders, with WIC as the fallback ---------------------------------- */

/* Decodes the file at path (UTF-8) into dib. A thumbnail is reduced to fit edge x edge. */
bool iw_load_path(iw_dib* dib, iw_string path, const iw_status* status, bool thumbnail, int32_t edge);
/* Fits a JPEG decode to the pane using its reduced transform when possible; other files load normally. */
/* JPEG preview target: a containing box when fit_box is true, minimum decoded dimensions otherwise. */
bool iw_load_preview(iw_dib* dib, iw_string path, const iw_status* status, SIZE target, bool fit_box);
bool iw_load_bytes(iw_dib* dib, iw_view_u8 bytes, const iw_status* status, bool thumbnail);
bool iw_load_resource(iw_dib* dib, uint32_t resource_id, const iw_status* status, bool thumbnail);

/* ---- Shell items and folders (iw_shell.c) -------------------------------------------------------------------- */

/* A PIDL the shell allocated, owned by the struct that holds it: freed with CoTaskMemFree. pidl is null when none. */
typedef struct iw_item
{
	LPITEMIDLIST pidl;
} iw_item;

typedef struct iw_shell_folder
{
	IShellFolder* folder; /* null when not open */
} iw_shell_folder;

typedef struct iw_shell_items
{
	IEnumIDList* items; /* null when not open */
} iw_shell_items;

iw_item iw_item_clone(LPCITEMIDLIST pidl);
void iw_item_free(iw_item* item);
/* Takes ownership of pidl, freeing what item held. */
void iw_item_attach(iw_item* item, LPITEMIDLIST pidl);
/* Gives up ownership of item's PIDL: item becomes null. */
LPITEMIDLIST iw_item_detach(iw_item* item);
bool iw_item_is_null(const iw_item* item);
bool iw_item_is_desktop(const iw_item* item);
bool iw_item_same(const iw_item* a, const iw_item* b);
uint32_t iw_item_depth(const iw_item* item);
/* The PIDL one level up (ILRemoveLastID). */
void iw_item_strip_to_parent(iw_item* item);
/* out = parent followed by child (ILCombine). */
void iw_item_cat(iw_item* out, const iw_item* parent, const iw_item* child);
/* The special folder csidl, into item. */
bool iw_item_open_special(iw_item* item, HWND owner, int32_t csidl);
/* The file system path of item (SIGDN_FILESYSPATH), UTF-8 in the arena. False when it has none. */
bool iw_item_path(iw_arena* a, const iw_item* item, iw_string* out);
bool iw_shell_show_file(iw_wslice path);
bool iw_shell_copy_file_path(HWND owner, iw_wslice path);
/* The item's type name (SHGFI_TYPENAME), UTF-8 in the arena. */
iw_string iw_item_type_name(iw_arena* a, const iw_item* item);
/* The SFGAO bits of a fully qualified item, restricted to mask. */
uint32_t iw_item_attributes(const iw_item* item, uint32_t mask);
/* The hash the thumbnail map is keyed on (ShellHashKey). */
uint32_t iw_item_hash_key(const iw_item* item);
uint32_t iw_item_size(const iw_item* item);
/* A PIDL the settings file holds as hex, when it is valid (ShellItemProfileRead). */
bool iw_item_from_settings(iw_item* item, const char* section, const char* key);
void iw_item_to_settings(const iw_item* item, const char* section, const char* key);
/* The desktop's PIDL, and the folder at it. */
iw_item iw_item_desktop(void);
iw_shell_folder iw_shell_desktop_folder(void);
/* The first of My Pictures, My Documents and the desktop that open accepts; remembered is tried first. */
iw_item iw_shell_startup_folder(HWND owner, const iw_item* remembered, bool (*open)(void* ctx, const iw_item* item),
                                void* ctx);
HRESULT iw_shell_folder_open(iw_shell_folder* folder, const iw_item* item);
void iw_shell_folder_close(iw_shell_folder* folder);
/* The display name of item in folder, UTF-8 in the arena (GetDisplayNameOf). */
iw_string iw_shell_folder_name(iw_arena* a, const iw_shell_folder* folder, const iw_item* item, DWORD flags);
/* Replaces a shortcut in item with the PIDL it targets (ResolveLink). */
void iw_shell_resolve_link(iw_item* item);
/* Parses a display name in folder (ParseDisplayName); the name is UTF-16. */
HRESULT iw_shell_parse(const iw_shell_folder* folder, HWND owner, iw_wslice name, iw_item* out);
HRESULT iw_shell_items_create(iw_shell_items* items, HWND owner, const iw_shell_folder* folder, DWORD flags);
void iw_shell_items_close(iw_shell_items* items);
/* The next PIDL (S_OK, to be freed by the caller with CoTaskMemFree) or S_FALSE at the end. */
HRESULT iw_shell_items_next(iw_shell_items* items, LPITEMIDLIST* pidl);

/* ---- Folder listings and thumbnails (iw_thumb.c) ------------------------------------------------------------- */

typedef struct iw_thumb
{
	LPCITEMIDLIST pidl; /* a copy of the item's PIDL in the listing's arena, relative to the folder */
	uint32_t pidl_size;
	uint32_t key; /* its map key: the hash, moved on past any other item that has it */
	FILETIME time_file;
	int64_t size_file;
	uint32_t attribs;   /* SFGAO bits */
	uint32_t extension; /* the first three letters of its extension, lower case, packed */
	int32_t decoded_edge;
	bool delete_flag; /* set while a refresh checks what is still there */
	iw_dib dib;       /* its thumbnail, when decoded */
} iw_thumb;

/* Comparison of two listing thumbs under a folder, as CThumb::Compare* (a negative, zero or positive result). */
typedef int32_t (*iw_compare_fn)(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b);

typedef struct iw_folder
{
	iw_shell_folder shell; /* the folder's IShellFolder */
	iw_item item;          /* the folder's own PIDL */
	HWND owner;
	iw_arena arena;   /* the listing: thumbs, PIDL copies and the index; freed whole when the folder closes */
	iw_thumb* thumbs; /* count entries in the arena */
	size_t count;
	size_t capacity;
	uint32_t* index; /* open-addressed key table over thumbs, in the arena */
	size_t index_capacity;
	bool open;
} iw_folder;

typedef struct iw_thumb_grid
{
	int32_t edge; /* the thumbnail's edge */
	int32_t columns;
	int32_t left;
	int32_t row_height;
} iw_thumb_grid;

/* Opens item as a folder and reads it (CFolder's constructor). False when it cannot be opened or read. */
bool iw_folder_open(iw_folder* folder, HWND owner, const iw_item* item);
/* Reads the folder again, keeping the thumbnails of items still there (CFolder::Refresh). False when it cannot be read;
   the listing is then left as it was. */
bool iw_folder_refresh(iw_folder* folder);
void iw_folder_close(iw_folder* folder);
/* The folder's path with its trailing backslash (CFolder::GetPath). */
bool iw_folder_path(iw_folder* folder, iw_string* out);
iw_thumb* iw_folder_find(iw_folder* folder, uint32_t key);
/* The key an item takes in folder: its hash, moved on past any key another item holds (FindItemKey). */
uint32_t iw_folder_key_of(const iw_folder* folder, const iw_item* item);
/* Whether a thumb is a file a picture can be loaded from (IsLoadable), and whether it is a folder (IsFolder). */
bool iw_thumb_loadable(const iw_thumb* thumb);
bool iw_thumb_is_folder(const iw_thumb* thumb);
int32_t iw_thumb_compare_name(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b);
int32_t iw_thumb_compare_size(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b);
int32_t iw_thumb_compare_type(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b);
int32_t iw_thumb_compare_date(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b);
/* The rectangle a thumbnail of size occupies in cell, with its padding (ThumbnailImageRect). */
RECT iw_thumb_image_rect(RECT cell, SIZE size, int32_t edge);
int32_t iw_grid_cell_width(const iw_thumb_grid* grid);
void iw_grid_layout(iw_thumb_grid* grid, int32_t width, int32_t count, int32_t size, int32_t caption_height);
RECT iw_grid_cell(const iw_thumb_grid* grid, int32_t index);
int32_t iw_grid_hit(const iw_thumb_grid* grid, POINT point, int32_t count);

/* ---- Selection (iw_selection.c) ------------------------------------------------------------------------------ */

/* Explorer-style selection: a focus, an anchor and a set. The flags live in an arena the owner gives. */
typedef struct iw_selection
{
	uint8_t* flags;   /* one byte per item: 0 or 1 */
	int32_t size;     /* the number of items */
	int32_t selected; /* how many are selected */
	int32_t focus;    /* -1: none */
	int32_t anchor;   /* -1: none */
} iw_selection;

void iw_selection_reset(iw_selection* sel, iw_arena* a, int32_t count);
/* control toggles, shift extends from the anchor, neither replaces. */
void iw_selection_click(iw_selection* sel, int32_t n, bool control, bool shift);
void iw_selection_select_only(iw_selection* sel, int32_t n);
void iw_selection_select_all(iw_selection* sel);
void iw_selection_invert(iw_selection* sel);
void iw_selection_clear(iw_selection* sel);
void iw_selection_band_begin(iw_selection* sel);
void iw_selection_band_hit(iw_selection* sel, int32_t n, bool hit, UINT mods);
void iw_selection_band_end(iw_selection* sel, int32_t last_hit, bool cancel);
bool iw_selection_contains(const iw_selection* sel, int32_t n);
/* The selected indexes in ascending order, written to out (cap entries); returns how many there are. */
int32_t iw_selection_list(const iw_selection* sel, int32_t* out, size_t cap);

/* ---- Work: worker threads, the job pool and the UI queue (iw_work.c) ---------------------------------------------- */

typedef enum iw_job_kind
{
	IW_JOB_NONE = 0,
	IW_JOB_THUMB,       /* one thumbnail for the items pane */
	IW_JOB_LOAD,        /* one preview or full-size picture for the image pane */
	IW_JOB_SCALE,       /* the scaled copy of the picture the image pane shows */
	IW_JOB_CELL,        /* one cell of the collage */
	IW_JOB_WATCH,       /* watches a folder until stopped or superseded */
	IW_JOB_DIR_CHANGED, /* the watched folder changed: refresh it */
} iw_job_kind;

/* A job from the pool. Its arena and path are reused each time the slot is taken; its status ties it to its owner. */
typedef struct iw_job
{
	iw_job_kind kind;
	bool in_use;
	iw_status status;
	const bool* alive;   /* the owning view's alive flag: a job whose view has gone is drained, not completed */
	iw_arena arena;      /* the job's own scratch and copies; reset when the slot is taken */
	iw_wslice path;      /* the file or folder it works on */
	uint32_t key;        /* thumb: the item's map key */
	int32_t edge;        /* thumb and cell: the edge it decodes to */
	int32_t index;       /* cell: its position in the collage */
	SIZE size;           /* scale: the size; load and cell: the box */
	SIZE source_size;    /* cell: the file's own pixels */
	uint32_t jpeg_scale; /* load: requested replacement tier, or zero for the initial decode */
	bool loaded;         /* load: the decode succeeded */
	uint32_t generation; /* dir changed: the folder generation it was queued for */
	iw_dib dib;          /* the result: thumb, load, scale and cell */
	iw_dib source;       /* scale: the job's input copy; load: the optional fit mip */
	HANDLE wake;         /* watch: the worker's wake handle */
} iw_job;

/* One worker thread with its queue. The queue is a ring of pool slots; a closed queue refuses pushes. */
typedef struct iw_worker
{
	HANDLE thread;
	HANDLE wake; /* manual reset: signalled while jobs wait, or the worker is stopping */
	CRITICAL_SECTION lock;
	bool lock_ready;
	iw_job* queue[IW_JOB_POOL];
	size_t head;
	size_t count;
	bool closed;
} iw_worker;

/* The pool and the UI thread's completion queue. */
typedef struct iw_jobs
{
	iw_job slots[IW_JOB_POOL];
	CRITICAL_SECTION lock;
	bool lock_ready;
	iw_job* done[IW_JOB_POOL]; /* completed jobs, waiting for the UI thread */
	size_t done_head;
	size_t done_count;
	HANDLE done_event; /* manual reset: signalled while done holds jobs, or the queue is closed */
	bool closed;
} iw_jobs;

/* Takes a free pool slot for kind, with its arena reset; null when every slot is in use. */
iw_job* iw_job_acquire(iw_job_kind kind, const bool* alive, const iw_status* status);
/* Returns a slot to the pool once its result has been taken. */
void iw_job_release(iw_job* job);
bool iw_worker_start(iw_worker* worker);
/* Queues job on worker; false when the worker is stopping, in which case the job is not taken. */
bool iw_worker_post(iw_worker* worker, iw_job* job);
bool iw_worker_stopping(iw_worker* worker);
HANDLE iw_worker_wake(const iw_worker* worker);
/* Closes the worker's queue and waits for its thread. */
void iw_worker_stop(iw_worker* worker);
/* Takes the next queued job without waiting; null when the queue is empty. */
iw_job* iw_worker_pop(iw_worker* worker);
/* Waits for the next queued job; null once the queue is closed. */
iw_job* iw_worker_take(iw_worker* worker);
/* Closes the queue and releases the jobs it held; the wake event stays signalled. */
void iw_worker_close(iw_worker* worker);
/* Makes ready the locks and the event of the pool and the UI queue; called before any job is taken. */
bool iw_jobs_init(void);
/* Pushes a finished job onto the UI queue (the worker's UiQueue().Push). */
void iw_ui_push(iw_job* job);
/* Runs Complete for every finished job whose owner is alive, then releases it, and then asks the panes for the requests
   a full pool refused: the slots are back by then. */
void iw_ui_drain(void);
/* True while the UI queue holds a finished job. */
bool iw_ui_pending(void);
HANDLE iw_ui_handle(void);
void iw_ui_close(void);
/* Blocks until a message arrives or one of the handles is signalled (MsgWaitForMultipleObjectsEx). */
DWORD iw_wait_message_or_handles(const HANDLE* handles, DWORD count, DWORD timeout);

/* The jobs themselves (iw_jobs.c): what a worker does, and what the UI thread does with the result. */
void iw_job_work(iw_job* job);
void iw_job_complete(iw_job* job);

/* How the content is placed when its size is published (CViewBase::JUST). */
typedef enum iw_view_just
{
	IW_JUST_NONE,
	IW_JUST_CENTER,
	IW_JUST_CENTERX,
	IW_JUST_TOP,
} iw_view_just;

/* The shared scrolling pane (iw_view.c): the scroll bars in their gutters and the offscreen picture. */
typedef struct iw_view_base
{
	HWND hwnd;
	HWND bar_v;        /* the vertical scroll bar, a child */
	HWND bar_h;        /* the horizontal scroll bar, a child */
	POINT scroll;      /* m_pointScroll */
	SIZE scroll_size;  /* m_sizeScroll: the content */
	SIZE gutter;       /* m_sizeGutter: what the bars take now */
	SIZE gutter_min;   /* m_sizeGutterMin: what the view always takes */
	int32_t bar_cx;    /* the vertical bar's width */
	int32_t bar_cy;    /* the horizontal bar's height */
	HBRUSH background; /* a fixed background; null for the powder tile */
	int32_t
		reserved_bottom; /* m_nReservedBottom: what the derived view's controls take at the far end of the bottom gutter */
	int32_t reserved_right;                                 /* m_nReservedRight */
	int32_t line_y;                                         /* m_nScrollLineY: one wheel step or arrow */
	iw_ddc ddc;                                             /* the offscreen picture */
	void (*draw)(struct iw_view_base* view, iw_ddc* ddc);   /* OnDraw: the picture, in scrolled coordinates */
	void (*layout)(struct iw_view_base* view, RECT client); /* LayoutControls: the derived view's own strip */
	void (*scrolled)(void);                                 /* LayoutControls: the derived view's own strip */
} iw_view_base;

/* The powder tile behind both panes: IDR_BACKGROUND, loaded once. */
iw_dib* iw_view_background_tile(void);
void iw_view_init(iw_view_base* view, HWND hwnd);
void iw_view_set_dpi(iw_view_base* view);
/* Creates the two scroll bars as children of hwnd. */
bool iw_view_create_bars(iw_view_base* view);
RECT iw_view_rect(const iw_view_base* view);
void iw_view_scroll_to(iw_view_base* view, int32_t x, int32_t y);
/* Publishes the content size and re-lays the gutters (SetScrollSize). */
void iw_view_set_scroll_size(iw_view_base* view, int32_t cx, int32_t cy, iw_view_just just);
/* The WM_PAINT, WM_PRINTCLIENT, scroll, wheel and erase messages of a view; false when the message is not one of them. */
bool iw_view_message(iw_view_base* view, UINT message, WPARAM wparam, LPARAM lparam, LRESULT* result);
void iw_view_draw_to(iw_view_base* view, HDC dc, RECT dirty);
void iw_view_place_control(HWND control, RECT rect);
void iw_view_hide_control(HWND control);

/* ---- The picture pane (iw_image.c) --------------------------------------------------------------------------- */

typedef enum iw_scale_type
{
	IW_SCALE_NORMAL,
	IW_SCALE_FIT,
	IW_SCALE_UP,
	IW_SCALE_DOWN,
} iw_scale_type;

typedef enum iw_cell_state
{
	IW_CELL_NONE,
	IW_CELL_QUEUED,
	IW_CELL_RESIDENT,
	IW_CELL_SKIPPED,
} iw_cell_state;

/* One tile of the multi-selection collage: it decodes at its own size. */
typedef struct iw_cell
{
	iw_string name;
	SIZE size_source; /* the file's own pixels: what packs the layout */
	RECT rect;
	iw_dib dib; /* the thumbnail first, then the cell-sized decode */
	iw_cell_state state;
	bool focus;
} iw_cell;

/* One thing the frame wants shown. The thumbnail is borrowed from the items pane for the duration of the call. */
typedef struct iw_preview_item
{
	iw_string name; /* in the arena the selection was made in */
	iw_dib* thumb;  /* borrowed; null when none */
	int64_t bytes;
	bool image;
	bool focus;
} iw_preview_item;

/* The whole selection: only the first IW_MAX_CELLS items get a collage cell, so the count and size are carried too. */
typedef struct iw_preview_selection
{
	iw_preview_item* items; /* in the arena the selection was made in */
	size_t count;
	int32_t selected;
	int64_t bytes;
} iw_preview_selection;

typedef struct iw_image_state
{
	iw_view_base view; /* first: the shared scrolling pane */
	bool alive;
	HWND tool_bar;         /* m_toolBar */
	HWND edit_scale;       /* m_editScale */
	HWND track_zoom;       /* m_trackZoom */
	iw_text_buf tool_text; /* the tooltip's text, which the tooltip control keeps a pointer to */
	iw_worker loader;      /* m_threadLoader */
	LONG load_order;       /* m_nLoadOrder: bumped for each new picture */
	LONG scale_order;      /* m_nScaleOrder */
	iw_dib preview;        /* m_dibPreview: the picture, or its stand-in thumbnail */
	iw_dib mip;            /* optional reduced copy above the last load's display size */
	iw_dib scaled;         /* the cached scaled copy the display uses (CDibScale's m_dib), when open */
	iw_arena paths;        /* full paths for the displayed selection; freed together */
	iw_string file_name;   /* m_strFileName */
	iw_cell cells[IW_MAX_CELLS];
	size_t cell_count;               /* m_cells.size() */
	iw_text_buf caption;             /* m_strCaption */
	int64_t bytes;                   /* m_nBytes */
	uint32_t pixel_bits;             /* m_nPixelBits */
	int32_t caption_height;          /* m_nCaptionHeight */
	bool collage;                    /* m_bCollage */
	int32_t cell_size;               /* m_nCellSize: the longest cell edge the resident decodes were made for */
	iw_scale_type scale_type;        /* m_eScaleType */
	int32_t scale_set;               /* m_nScaleSet: what the user asked for */
	int32_t scale;                   /* m_nScale: what is on screen, as a percentage */
	iw_scale_type window_scale_type; /* m_windowScaleType */
	int32_t window_scale;            /* m_windowScale */
	bool fullscreen;
	SIZE size_image;  /* m_sizeImage: the source picture's own pixel size */
	SIZE size_scaled; /* m_sizeScaled: where the picture goes, cached */
	bool load_initial;
	bool load_pending;
	uint32_t failed_jpeg_scale;
	bool scale_refused;
	bool placeholder; /* m_bPlaceholder: the preview is the stand-in thumbnail */
	bool panning;     /* m_bPanning */
	POINT pan_start;  /* m_pointPanStart */
	POINT pan_origin; /* m_pointPanOrigin */
	bool tracking;    /* m_bTracking: the zoom slider's thumb is being dragged */
} iw_image_state;

/* Creates the pane's window as a child of parent. */
bool iw_image_create(HWND parent, RECT bounds, DWORD style);
/* Runs a picture pane command (the menu, toolbar and keys), false when the id is not one of its own. */
bool iw_image_command(int32_t id);
iw_string iw_image_file_path(const POINT* client_point);
/* The one entry point: shows the selection; an empty one clears the pane. selection is borrowed for the call. */
void iw_image_show(const iw_preview_selection* selection);
/* The status bar text for what is on screen (StatusText). */
void iw_image_status_text(iw_text_buf* out);
void iw_image_set_fullscreen(bool fullscreen);
bool iw_image_pan_with_key(WPARAM key);
bool iw_image_end_pan(void);
/* Reads the scale edit and applies it; the frame calls this on Enter. */
void iw_image_apply_scale_text(void);
bool iw_image_scale_edit_has_focus(void);
bool iw_image_create_footer(HWND footer);
void iw_image_set_dpi(void);
void iw_image_resize_finished(void);
/* Returns the right edge of the controls' status-bar part. */
int32_t iw_image_layout_footer(RECT client);
void iw_image_on_loaded(iw_job* job);
void iw_image_on_scaled(iw_job* job);
void iw_image_on_cell_loaded(iw_job* job);
/* Asks again for image work a full pool refused. */
void iw_image_retry_refused(void);
iw_scale_type iw_image_scale_type(void);

/* ---- The items pane (iw_items.c) ------------------------------------------------------------------------------- */

/* One row of the folder: its thumb (in the listing) and the size it was last asked to decode at. */
typedef struct iw_view_entry
{
	iw_thumb* thumb;
	uint32_t key;
	int32_t attempted_edge;
} iw_view_entry;

typedef struct iw_items_state
{
	iw_view_base view; /* first: the shared scrolling pane */
	bool alive;
	iw_folder folder; /* m_pFolder: the folder shown, when has_folder */
	bool has_folder;
	iw_arena arena;         /* the entries, the history and the selection's flags */
	iw_view_entry* entries; /* m_items: count entries in arena */
	size_t entry_count;
	size_t entry_capacity;
	iw_selection selection; /* m_selection */
	iw_item* history;       /* m_history, in arena */
	size_t history_count;
	size_t history_capacity;
	size_t history_index;   /* m_nHistory */
	int32_t sort_command;   /* m_nSortCommand: ID_VIEW_SORT_* */
	iw_compare_fn compare;  /* m_Compare */
	bool detail;            /* m_bDetail: detail rows rather than thumbnails */
	iw_thumb_grid grid;     /* m_grid */
	int32_t thumbnail_size; /* m_nThumbnailSize */
	int32_t decode_size;    /* m_nDecodeSize */
	size_t cache_first;
	size_t cache_end;
	bool cache_dirty;
	bool thumb_tracking;
	int32_t thumb_anchor;  /* first visible item when the current slider drag began */
	int32_t row_height;    /* m_nRowHeight */
	int32_t loaded;        /* m_nLoaded: thumbnails decoded for this folder */
	HWND tool_bar;         /* m_toolBar */
	HWND tool_tip;         /* m_toolTip */
	HFONT font;            /* m_font */
	int32_t tool_item;     /* m_nToolTipItem: -1 when none */
	iw_text_buf tool_text; /* m_strToolText */
	iw_worker loader;      /* m_threadLoader: thumbnail jobs */
	iw_worker directory;   /* m_threadDirectory: the folder watch */
	LONG thumb_order;      /* m_nThumbOrder: bumped when the items a job may name are rebuilt */
	int32_t thumb_jobs;    /* m_nThumbJobsInFlight */
	LONG watch_generation; /* the folder generation the watch serves */
	LONG watch_pending;    /* a refresh is queued and not yet taken: at most one */
} iw_items_state;

bool iw_items_create(HWND parent, RECT bounds, DWORD style);
void iw_items_set_dpi(void);
void iw_items_save_settings(void);
bool iw_items_command(int32_t id);
iw_string iw_items_focused_path(iw_arena* arena);
/* The selection as the picture pane shows it: each selected item with its thumbnail, in the scratch arena. */
void iw_items_selected(iw_arena* scratch, iw_preview_selection* out);
iw_item iw_items_folder_item(void);
void iw_items_navigate(const iw_item* item);
void iw_items_activate_focus(void);
bool iw_items_focus_photo(void);
void iw_items_step_photo(int32_t direction);
void iw_items_status_text(iw_text_buf* out);
bool iw_items_can_go_back(void);
bool iw_items_can_go_forward(void);
bool iw_items_can_go_parent(void);
bool iw_items_is_detail(void);
int32_t iw_items_thumbnail_size(void);
void iw_items_set_thumbnail_size(int32_t size, bool tracking);
int32_t iw_items_sort_command(void);
void iw_items_layout_controls(RECT client);
void iw_items_draw(iw_ddc* ddc);
void iw_items_on_thumb_complete(iw_job* job);
/* Asks again for the thumbnail the chain could not post while the pool was full. */
void iw_items_retry_refused(void);
void iw_items_on_dir_changed(iw_job* job);

/* ---- The frame (iw_frame.c, iw_address.c, iw_splash.c) ------------------------------------------------------- */

/* The address bar: a ComboBoxEx of the folders reachable from the desktop, with its edit. */
typedef struct iw_address_state
{
	HWND combo;        /* the ComboBoxEx: m_hWnd */
	iw_text_buf label; /* label_: the text the bar shows when it is not being edited */
	iw_item* items;    /* items_: one PIDL per combo row, in the frame arena */
	size_t count;
	size_t capacity;
	iw_arena arena;
} iw_address_state;

typedef struct iw_frame_state
{
	HWND hwnd;
	UINT dpi;
	HFONT font;
	HWND tool_bar;                    /* m_toolBar */
	iw_address_state address;         /* m_wndAddress */
	HWND status_bar;                  /* m_statusBar */
	HWND thumbnail_slider;            /* m_thumbnailSlider */
	HACCEL accelerators;              /* m_accelerators */
	RECT splitter_bounds;             /* m_splitterBounds */
	int32_t split_position;           /* m_splitPosition: -1 when unset */
	int32_t split_offset;             /* m_splitOffset */
	bool split_dragging;              /* m_splitDragging */
	bool live_sizing;
	bool ready;                       /* m_ready: set once the panes exist */
	bool fullscreen;                  /* m_fullscreen */
	HMENU window_menu;                /* m_windowMenu: the menu kept while full screen */
	DWORD window_style;               /* m_windowStyle */
	WINDOWPLACEMENT window_placement; /* m_windowPlacement */
	bool show_address;                /* m_bShowAddress */
	bool show_toolbar;                /* m_bShowToolBar */
	bool show_status_bar;             /* m_bShowStatusBar */
	iw_text_buf folder;               /* m_strFolder */
	iw_text_buf status_items;         /* m_strStatusItems */
	iw_text_buf status_image;         /* m_strStatusImage */
	int32_t status_parts[4];          /* m_statusParts: {0, 0, 0, -1} */
	RECT thumbnail_slider_bounds;     /* m_thumbnailSliderBounds */
} iw_frame_state;

/* The main window: CMainFrame::Create. Null when it cannot be created. */
HWND iw_frame_create(void);
void iw_frame_file_menu(POINT screen_point, iw_string path, bool image);
/* The message loop's accelerator and address-bar hook (CMainFrame::PreTranslateMessage). */
bool iw_frame_pre_translate(MSG* message);
void iw_address_create(iw_address_state* address, HWND owner, int32_t id);
void iw_address_set(iw_address_state* address, iw_string label, int32_t icon);
void iw_address_restore(iw_address_state* address);
void iw_address_drop_down(iw_address_state* address, const iw_item* current);
iw_item iw_address_selected_folder(const iw_address_state* address);
bool iw_address_has_key(const iw_address_state* address, const MSG* message);
/* Enter or Escape in the address edit (CAddressBar::HandleKey): true when the key was handled. */
bool iw_address_handle_key(iw_address_state* address, const MSG* message, const iw_item* current);

/* The startup splash, shown over the frame while it comes up. */
typedef struct iw_splash_state
{
	HWND hwnd;
	iw_dib dib;
} iw_splash_state;

bool iw_splash_show(iw_splash_state* splash, HWND owner);

/* ---- The application's one state (iw_main.c) ------------------------------------------------------------------ */

typedef struct iw_app_state
{
	iw_paths paths;
	iw_arena scratch;       /* per-operation scratch: each operation saves its mark and restores it */
	iw_arena forever;       /* what lives as long as the process: the command line */
	iw_string command_line; /* g_strCmdLine: the folder named on the command line, UTF-8 */
	iw_shot_timer shot;
	iw_splash_state splash;
	iw_frame_state frame;
	iw_image_state image;
	iw_items_state items;
	iw_jobs jobs;
} iw_app_state;

extern iw_app_state iw_app;

static inline int32_t iw_ui_px(int32_t value)
{
	return iw_dpi_scale(value, iw_app.frame.dpi);
}

#endif
