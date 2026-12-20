/* ImageWalker 2.0, 2.2 and 2.3 in C: the shell, the COM objects the program implements, and the clipboard.

   The shell is called through its C interfaces with COBJMACROS, on the same shell objects the legacy wrappers used.
   PIDLs and the strings a shell call returns are freed with the shell's allocator (CoTaskMemFree, which is IMalloc).
   The objects the program implements - the data object and its enumerator, the drop targets and the drop source - are
   hand-written vtables over a struct with an interlocked reference count. Their memory comes from iw_mem_alloc and is
   freed when the count reaches zero.

   A call that needs a NUL-terminated copy of a path or name makes it in the scratch arena the caller passes. Text a
   call returns is copied into the arena the caller passes, unless the function says otherwise.

   Implementations: iw_shell.c (PIDLs, folders, enumeration, names, icons, types, shell actions, browse, recycle and
   transfer), iw_shell_menu.c (context menus and owner-drawn popups), iw_com_dataobject.c, iw_com_drop.c and
   iw_clipboard.c (the clipboard and the DIB conversions). */

#ifndef IW_SHELL_H
#define IW_SHELL_H

#include "iw_base.h"
#include "iw_image.h"
#include "iw_sys.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <oleidl.h>
#include <shlobj.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- PIDLs ---------------------------------------------------------------------------------------------------------- */

/* Frees a PIDL with the shell's allocator. Null is ignored. */
void iw_pidl_free(LPITEMIDLIST pidl);
/* A copy of the PIDL, or null when memory is refused. Freed with iw_pidl_free. */
LPITEMIDLIST iw_pidl_copy(LPCITEMIDLIST pidl);
/* Parent followed by child. A null or desktop parent gives a copy of child. Null when memory is refused. */
LPITEMIDLIST iw_pidl_join(LPCITEMIDLIST parent, LPCITEMIDLIST child);
/* A copy of pidl without its last item. A top-level item (My Computer, say) has the desktop as its parent: the empty PIDL, as the
   legacy's StripToParent gave. Null for the desktop itself, or when memory is refused. */
LPITEMIDLIST iw_pidl_parent(LPCITEMIDLIST pidl);
/* The last item of pidl, inside it: the name relative to its parent. */
LPCITEMIDLIST iw_pidl_last(LPCITEMIDLIST pidl);
/* The number of items in pidl; the desktop has none. */
size_t iw_pidl_depth(LPCITEMIDLIST pidl);

/* ---- Folders ----------------------------------------------------------------------------------------------------------- */

/* The desktop folder. The caller releases *out. */
iw_status iw_shell_desktop(IShellFolder** out);
/* The folder an absolute PIDL names. With build_up, a PIDL of more than one item is bound one item at a time from the
   desktop, as the legacy CShellFolder::Open did. The caller releases *out. */
iw_status iw_shell_folder_open(LPCITEMIDLIST absolute, bool build_up, IShellFolder** out);
/* The absolute PIDL of a file system path or shell name, in the desktop's namespace. Freed with iw_pidl_free. */
iw_status iw_shell_pidl_from_path(iw_arena* scratch, iw_wstring path, LPITEMIDLIST* out);
/* The absolute PIDL of a special folder (a CSIDL), freed with iw_pidl_free. */
iw_status iw_shell_pidl_special(HWND owner, int folder, LPITEMIDLIST* out);

/* Calls visit for each child of folder, with the child's PIDL relative to folder. The visitor owns the PIDL and either keeps
   it or frees it with iw_pidl_free. Returning false stops the enumeration. folders_only lists folders alone; include_hidden
   adds hidden items. Children come in the shell's order. The enumeration has no window, as the legacy search had none. */
typedef bool (*iw_shell_visit_fn)(void* ctx, LPITEMIDLIST child);
iw_status iw_shell_enumerate(IShellFolder* folder, bool folders_only, bool include_hidden, iw_shell_visit_fn visit,
                             void* ctx);

/* The attributes of one child (GetAttributesOf), restricted to the SFGAO bits in mask. */
uint32_t iw_shell_attributes(IShellFolder* parent, LPCITEMIDLIST child, uint32_t mask);
/* The name of one child for the SHGDN_* flags, copied into a. Empty when the shell gives none. */
iw_wstring iw_shell_name(iw_arena* a, IShellFolder* parent, LPCITEMIDLIST child, uint32_t flags);
/* The display name of an absolute PIDL, copied into a. */
iw_wstring iw_shell_pidl_name(iw_arena* a, LPCITEMIDLIST absolute);
/* The file system path of an absolute PIDL, copied into a. The buffer is MAX_PATH, as the legacy GetPath used, so an item
   with a longer path has none. IW_FAILED when the item has no path. The desktop has its directory's path, as the shell gives
   it, so the virtual desktop and that directory share one path. */
iw_status iw_shell_file_path(iw_arena* a, LPCITEMIDLIST absolute, iw_wstring* out);
/* Whether a folder has subfolders (SFGAO_HASSUBFOLDER), for the folder tree's expand arrow. */
bool iw_shell_pidl_has_subfolders(LPCITEMIDLIST absolute);

/* ---- Icons and type names ------------------------------------------------------------------------------------------- */

/* The extension key of a file name: FNV-1a 32 over the upper-cased extension without its dot, with 0 read as 1. It is 0
   when the name has no extension. The icon cache is keyed by it. */
uint32_t iw_shell_extension_key(iw_wstring file_name);
/* The system image list index of a file (SHGFI_SYSICONINDEX, the large icon as the item icons read it). It is cached by
   extension key, except for .EXE, .LNK, .SCR, .DLL and .COM, whose icons differ per file, and which are asked for each
   file. -1 when the shell gives none. The path is copied into scratch when the shell needs it terminated. */
int32_t iw_shell_file_icon(iw_arena* scratch, iw_wstring path);
/* The small icon index of an absolute PIDL, open or closed (SHGFI_PIDL | SHGFI_SMALLICON), for the folder tree. */
int32_t iw_shell_pidl_icon(LPCITEMIDLIST absolute, bool open);
/* The type name of a file (SHGFI_TYPENAME). Real answers are cached per upper-cased extension, so the text returned for a
   cached extension lives until the process ends. Folders and names without an extension are not cached: their text is
   copied into scratch. Empty when the shell gives no name. */
iw_wstring iw_shell_type_name(iw_arena* scratch, iw_wstring path, bool is_folder);
/* The shell's system image list, small or large, shared for the process. */
HIMAGELIST iw_shell_image_list(bool large);

/* ---- Shell actions ---------------------------------------------------------------------------------------------------- */

/* ShellExecute with "open" and SW_SHOWNORMAL, for one file. The legacy opened each selected file, with no limit. */
iw_status iw_shell_open(HWND owner, iw_arena* scratch, iw_wstring path);
/* The "OpenAs" verb, which shows Open With (ShellExecuteEx with the DDE wait the legacy used). */
iw_status iw_shell_open_with(HWND owner, iw_arena* scratch, iw_wstring path);
/* The "explore" verb on a folder. */
iw_status iw_shell_explore(HWND owner, iw_arena* scratch, iw_wstring folder);
/* The "open" verb on an address, with SW_SHOW (web links). */
iw_status iw_shell_open_url(HWND owner, iw_arena* scratch, iw_wstring url);
/* Opens folder in Explorer with file selected (SHOpenFolderAndSelectItems). A file without a PIDL explores folder. */
iw_status iw_shell_show_in_folder(HWND owner, iw_arena* scratch, iw_wstring file, iw_wstring folder);
/* Moves the paths to the Recycle Bin: ITransferSource::RecycleItem with TSF_NORMAL, never a permanent delete. Every path is
   checked before anything moves: a path must be absolute, on a drive, with a file name and none of the characters the shell
   refuses. A refused path refuses the whole call. A failure while recycling stops at the first item that does not go, and
   the items before it stay in the bin. IW_FAILED for any refusal or failure. */
iw_status iw_shell_recycle(iw_arena* scratch, const iw_wstring* paths, size_t count);
/* Copies or moves the sources into destination (SHFileOperation with FOF_ALLOWUNDO, FOF_RENAMEONCOLLISION and
   FOF_NO_CONNECTED_ELEMENTS). A name in use gets a new name, so nothing is replaced. IW_CANCELLED when the user aborts, which
   is silent; IW_FAILED for refusals and failures. */
iw_status iw_shell_transfer(HWND owner, iw_arena* scratch, const iw_wstring* sources, size_t count,
                            iw_wstring destination, bool move);
/* Asks for a folder ("Select Folder...", BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE), starting at start: forward slashes read as
   backslashes, and empty starts nowhere. Returns the chosen file system path, copied into a. False when the user cancels or
   the choice has no file system path. */
bool iw_shell_browse_folder(HWND owner, iw_arena* a, iw_wstring start, iw_wstring* chosen);

/* ---- Shell context menus ----------------------------------------------------------------------------------------------- */

/* The shell's context menu for items of one folder, or for the folder's background when count is 0. Made as the legacy
   made it: CMF_EXPLORE, command IDs from 1 to 0x7fff. Freed with iw_shell_context_free. */
typedef struct iw_shell_context
{
	IContextMenu* menu;
	HMENU hmenu;
} iw_shell_context;

iw_status iw_shell_context_build(HWND owner, IShellFolder* folder, LPCITEMIDLIST* children, size_t count,
                                 iw_shell_context* out);
void iw_shell_context_free(iw_shell_context* context);
/* Builds the menu, tracks it at screen_at and invokes the command chosen, with MAKEINTRESOURCE(id - 1) and SW_SHOWNORMAL.
   While it is tracked, the owner's window procedure passes the menu's messages to iw_shell_menu_forward. */
iw_status iw_shell_track_context(HWND owner, IShellFolder* folder, LPCITEMIDLIST* children, size_t count,
                                 POINT screen_at);
/* Invokes a verb by name ("paste", "Properties") on a folder's background (count 0) or on a selection. */
iw_status iw_shell_invoke_verb(HWND owner, IShellFolder* folder, LPCITEMIDLIST* children, size_t count,
                               const char* verb);
/* Passes WM_INITMENUPOPUP, WM_MEASUREITEM, WM_DRAWITEM and WM_MENUCHAR to the tracked context menu. Returns true when the menu
   handled the message, with *result set. */
bool iw_shell_menu_forward(UINT message, WPARAM wparam, LPARAM lparam, LRESULT* result);

/* ---- Owner-drawn popups of shell items ------------------------------------------------------------------------------- */

/* An item of an owner-drawn popup: its icon in the small shell image list, and its text. Its itemData is a pointer to this
   record, which lives in the popup's arena. */
#define IW_POPUP_ITEM_MAGIC 0x1919u

typedef struct iw_popup_item
{
	uint32_t magic;
	int32_t icon;
	iw_wstring text;
} iw_popup_item;

/* A popup menu the program owns. Its records and text are in one arena, freed with the popup. */
typedef struct iw_popup
{
	HMENU menu;
	iw_arena arena;
} iw_popup;

iw_status iw_popup_create(iw_popup* popup);
void iw_popup_destroy(iw_popup* popup);
iw_status iw_popup_add_text(iw_popup* popup, UINT id, iw_wstring text);
iw_status iw_popup_add_separator(iw_popup* popup);
/* A shell item: its text is prefix followed by its path, or by its display name when it has no path. */
iw_status iw_popup_add_pidl(iw_popup* popup, UINT id, LPCITEMIDLIST absolute, iw_wstring prefix);
/* WM_MEASUREITEM: true when the item is an owner-drawn item of the program, with its size set. */
bool iw_popup_measure(MEASUREITEMSTRUCT* measure);
/* WM_DRAWITEM: the record of an owner-drawn item of the program, or null. The window paints the record. */
const iw_popup_item* iw_popup_item_of(const DRAWITEMSTRUCT* draw);

/* ---- Objects the program implements ------------------------------------------------------------------------------------ */

/* The data object of a picture or a selection, for the clipboard and for drag and drop. It aggregates the shell's data object
   for the selection (shell, which may be null), offers a picture's CF_DIB and CF_METAFILEPICT, and offers the preferred drop
   effect when it is set for a move. Create it with iw_dataobject_create. A picture is cached with iw_dataobject_cache_image,
   or the focused item by its PIDL with iw_dataobject_cache_item, which is decoded the first time a picture format is asked
   for. The object is released with IUnknown::Release. */
iw_status iw_dataobject_create(IDataObject* shell, IDataObject** out);
/* SetForMove: the object is for a cut (move = true) or a copy. Valid only on an object from iw_dataobject_create. */
void iw_dataobject_set_move(IDataObject* data, bool move);
iw_status iw_dataobject_cache_item(IDataObject* data, LPCITEMIDLIST item);
iw_status iw_dataobject_cache_image(IDataObject* data, const iw_image* image);
/* An IEnumFORMATETC over copies of formats. Each target device is copied with CoTaskMemAlloc and freed with the enumerator. */
iw_status iw_enum_formatetc_create(const FORMATETC* formats, size_t count, IEnumFORMATETC** out);

/* The state a window keeps for one drag over it. The window owns it for as long as the window lives; the drop target and the
   drop source share it. */
typedef struct iw_drag_session
{
	int32_t over_item;   /* the item the drag is over: -1 for none, -2 for the window with no item under the point */
	bool in_drag_over;   /* a drag is over the window */
	bool dragging;       /* a drag from this window is running */
	bool searching;      /* the folder is a search result: drops onto it and onto its selection are refused */
	bool started;        /* the drag has crossed the pointer threshold */
	bool shell_held;     /* the shell's target for the item under the drag is held */
	DWORD button_cancel; /* the MK_* button that cancels the drag */
	DWORD button_drop;   /* the MK_* button that completes it */
	HWND badge;
} iw_drag_session;

/* The image pane's bitmap drop: a CF_DIB picture is accepted with DROPEFFECT_COPY and handed to load, which imports it and
   returns whether the window took it. */
typedef struct iw_bitmap_drop_host
{
	void* ctx;
	bool (*load)(void* ctx, HGLOBAL dib);
} iw_bitmap_drop_host;

/* The items pane's and the folder tree's drop onto the shell's own targets. The window answers where the point is and what
   the item is; the rules are in iw_com_drop.c. */
typedef struct iw_shell_drop_host
{
	void* ctx;
	/* The item under the point, with the window's scroll and its image rectangle applied, or -1 for none. */
	int32_t (*item_at)(void* ctx, POINTL at);
	/* IsItemDropTarget: the shell cannot take a drop on the item, which then reads as the background. */
	bool (*no_drop)(void* ctx, int32_t item);
	bool (*selected)(void* ctx, int32_t item);
	/* The shell's IDropTarget for an item (GetUIObjectOf; the tree asks the item's own folder) or for the background (-1:
	   CreateViewObject). The caller releases *out. */
	HRESULT (*shell_target)(void* ctx, int32_t item, IDropTarget** out);
	/* The item the drag is over changed from one to another: the window repaints or highlights them. */
	void (*over_changed)(void* ctx, int32_t from, int32_t to);
	/* A drop of the window's own items onto an item, with no shell target: the selection moves there (DragSelection). */
	void (*move_selection)(void* ctx, int32_t item);
	/* The window's own drag ended: it repaints. */
	void (*repaint)(void* ctx);
} iw_shell_drop_host;

/* The image pane's drop target (the rules of CDropTargetImpl) and the items pane's or the tree's (the shell's rules). tree
   selects the tree's rules where they differ from the items pane's. Each target is created with one reference, which
   iw_drop_register takes over. The host and the session must outlive the target. */
iw_status iw_drop_target_bitmap(const iw_bitmap_drop_host* host, IDropTarget** out);
iw_status iw_drop_target_shell(const iw_shell_drop_host* host, iw_drag_session* session, bool tree, IDropTarget** out);
/* RegisterDragDrop, after CoLockObjectExternal when lock_external (the items pane). It takes over the target's reference,
   which is released if registration fails. */
bool iw_drop_register(HWND window, IDropTarget* target, bool lock_external);
/* Undoes iw_drop_register: the lock is released, then RevokeDragDrop releases the registration's reference. The target may be
   freed by the call, so it must not be used afterwards. */
void iw_drop_revoke(HWND window, IDropTarget* target, bool lock_external);
/* The drop source of a session: QueryContinueDrag follows the session's buttons, and GiveFeedback shows the insert cursor over
   an item of the window. The caller releases *out. */
iw_status iw_drop_source_create(iw_drag_session* session, IDropSource** out);
/* DoDragDrop with copy, move and link allowed, with the session's drop source. *effect receives the effect. */
HRESULT iw_drag_run(iw_drag_session* session, IDataObject* data, DWORD* effect);
/* Exports filesystem paths from multiple shell folders as CF_HDROP. The list ends with two newlines. */
HRESULT iw_drop_paths_object(iw_wstring list, IDataObject** out);

/* ---- Clipboard and DIBs ------------------------------------------------------------------------------------------------ */

/* A device-independent bitmap of the picture's first page, in a global block the caller frees or hands to the clipboard: the
   header, the colours (the masks of 16 and 32 bits, the palette of palette formats) and the rows, bottom-up. */
iw_status iw_dib_from_image(const iw_image* image, HGLOBAL* out);
/* The picture a DIB holds: BI_RGB at 1 to 32 bits keeps its pixel format, and any other layout is drawn by GDI into a 24-bit
   page. out must be initialised with iw_image_init; it is filled, and left empty when the call fails, with error saying why. */
iw_status iw_image_from_dib(HGLOBAL dib, iw_image* out, iw_error* error);
/* OleSetClipboard: the data object becomes the clipboard's contents. The program flushes them at exit. */
iw_status iw_clipboard_set_object(IDataObject* data);
/* Edit > Copy: the picture's CF_DIB on the clipboard of owner, after EmptyClipboard. */
iw_status iw_clipboard_set_dib(HWND owner, const iw_image* image);
/* CF_UNICODETEXT of text on the clipboard of owner, after EmptyClipboard. */
iw_status iw_clipboard_set_text(HWND owner, iw_wstring text);
bool iw_clipboard_has_format(UINT format);
/* The clipboard's CF_DIB as a picture (the Paste New Image path). out is as for iw_image_from_dib. IW_FAILED when there is no
   CF_DIB. */
iw_status iw_clipboard_read_image(HWND owner, iw_image* out, iw_error* error);

#ifdef __cplusplus
}
#endif

#endif
