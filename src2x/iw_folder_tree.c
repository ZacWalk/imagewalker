/* ImageWalker 2.0, 2.2 and 2.3 in C: the folder tree, the items modes' left pane in Folders mode (iw_folder_pane.h).

   The legacy shell tree (shelltree.h): a SysTreeView32 that shows the shell's namespace from the desktop down, folders only. An
   item's children are read when it is first expanded; the tree follows the open folder, expanding the path to it; a selection
   opens the folder; a right click shows the shell's context menu of the item; and a drop on a folder is the shell's drop on that
   folder (iw_drop_target_shell with the tree's rules).

   The tree's state is one static block. Its nodes are records in a fixed table, each with its absolute PIDL (owned, freed with the
   tree), and its names and paths in the module's text arena; a tree item keeps its node's index, never a pointer. The table holds
   IW_TREE_MAX_NODES folders; a folder past that is not listed. */

#include "iw_folder_pane.h"

#include "iw_app.h"
#include "iw_shell.h"

#include "resource.h"

#include <commctrl.h>
#include <shlobj.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <windowsx.h>

#define IW_TREE_CONTROL_ID 0x8066u
#define IW_TREE_MAX_NODES 4096
#define IW_TREE_ARENA_CHUNK (64u * 1024u)

typedef struct iw_tree_node
{
	LPITEMIDLIST absolute; /* owned: the folder's PIDL from the desktop, freed with the tree; null for none */
	iw_wstring name;       /* the display name, in the text arena */
	iw_wstring path;       /* the file system path, or empty for a virtual folder */
	bool populated;        /* its children have been listed */
} iw_tree_node;

static struct
{
	HWND container;
	HWND control;
	bool registered;
	bool ready;
	bool syncing; /* the tree selects the open folder itself: that selection does not open a folder */
	iw_arena text;
	iw_tree_node nodes[IW_TREE_MAX_NODES];
	size_t node_count;
	iw_drag_session drag;
	IDropTarget* drop;
	IShellFolder* desktop; /* the desktop's shell folder, for comparing the tree's absolute PIDLs */
	LPITEMIDLIST drives;   /* My Computer's PIDL: the folder whose children are the drives */
} tree;

static LRESULT CALLBACK iw_folder_tree_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

static void iw_folder_tree_init_text(void)
{
	if (!tree.ready)
	{
		iw_arena_init_growable(&tree.text, IW_TREE_ARENA_CHUNK);
		tree.ready = true;
	}
}

static bool iw_folder_tree_is_separator(wchar_t c)
{
	return c == L'\\' || c == L'/';
}

/* A NUL-terminated copy of text in the text arena, for the tree's text. */
static wchar_t* iw_folder_tree_terminated(iw_wstring text)
{
	wchar_t* out = (wchar_t*)iw_arena_array(&tree.text, text.len + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (out == NULL) return NULL;
	if (text.len > 0) memcpy(out, text.p, text.len * sizeof(wchar_t));
	out[text.len] = L'\0';
	return out;
}

/* The node of a tree item, from the index the item keeps in its lParam, or -1. */
static int32_t iw_folder_tree_node_of(HTREEITEM item)
{
	TVITEMW info;
	memset(&info, 0, sizeof info);
	info.mask = TVIF_PARAM;
	info.hItem = item;
	if (!TreeView_GetItem(tree.control, &info)) return -1;
	const size_t index = (size_t)info.lParam;
	return index < tree.node_count ? (int32_t)index : -1;
}

/* A new node: its absolute PIDL is taken, and its name and path are copied into the text arena. */
static int32_t iw_folder_tree_add_node(LPITEMIDLIST absolute, iw_wstring name, iw_wstring path)
{
	if (tree.node_count >= IW_TREE_MAX_NODES)
	{
		iw_pidl_free(absolute);
		return -1;
	}
	iw_folder_tree_init_text();
	iw_tree_node* node = &tree.nodes[tree.node_count];
	node->absolute = absolute;
	node->name = iw_arena_wstring(&tree.text, name);
	node->path = iw_arena_wstring(&tree.text, path);
	node->populated = false;
	return (int32_t)tree.node_count++;
}

/* Inserts a tree item for a node under parent (TVI_ROOT for the desktop) and returns it. Its children arrow is shown when the
   folder has subfolders (SFGAO_HASSUBFOLDER). */
static HTREEITEM iw_folder_tree_insert(HTREEITEM parent, int32_t node_index)
{
	const iw_tree_node* node = &tree.nodes[node_index];
	wchar_t* text = iw_folder_tree_terminated(node->name);
	const int32_t icon = iw_shell_pidl_icon(node->absolute, false);
	const int32_t open_icon = iw_shell_pidl_icon(node->absolute, true);
	TVINSERTSTRUCTW insert;
	memset(&insert, 0, sizeof insert);
	insert.hParent = parent;
	insert.hInsertAfter = TVI_LAST;
	insert.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_CHILDREN | TVIF_PARAM;
	insert.item.pszText = text != NULL ? text : (wchar_t*)L"";
	insert.item.iImage = icon < 0 ? 0 : icon;
	insert.item.iSelectedImage = open_icon < 0 ? 0 : open_icon;
	insert.item.cChildren = iw_shell_pidl_has_subfolders(node->absolute) ? 1 : 0;
	insert.item.lParam = (LPARAM)node_index;
	return (HTREEITEM)SendMessageW(tree.control, TVM_INSERTITEMW, 0, (LPARAM)&insert);
}

/* The folder a node names, opened for its children and for its context menu. Released by the caller. */
static IShellFolder* iw_folder_tree_folder(const iw_tree_node* node)
{
	IShellFolder* folder = NULL;
	if (node->absolute == NULL || iw_shell_folder_open(node->absolute, true, &folder) != IW_OK) return NULL;
	return folder;
}

typedef struct iw_tree_children
{
	HTREEITEM parent;
	int32_t parent_node;
	size_t added;
} iw_tree_children;

/* One subfolder of a node: its absolute PIDL is the node's and the child's, kept for the tree's life. */
static bool iw_folder_tree_visit(void* ctx, LPITEMIDLIST child)
{
	iw_tree_children* c = (iw_tree_children*)ctx;
	const iw_tree_node* parent = &tree.nodes[c->parent_node];
	LPITEMIDLIST absolute = iw_pidl_join(parent->absolute, child);
	iw_pidl_free(child);
	if (absolute == NULL) return true;

	iw_folder_tree_init_text();
	const iw_wstring name = iw_shell_pidl_name(&tree.text, absolute);
	iw_wstring path = {L"", 0};
	iw_shell_file_path(&tree.text, absolute, &path);
	const int32_t node = iw_folder_tree_add_node(absolute, name, path);
	if (node < 0) return false;
	iw_folder_tree_insert(c->parent, node);
	c->added++;
	return true;
}

/* Lists a node's subfolders once, under its tree item. */
static void iw_folder_tree_populate(HTREEITEM item, int32_t node_index)
{
	iw_tree_node* node = &tree.nodes[node_index];
	if (node->populated) return;
	node->populated = true;
	IShellFolder* folder = iw_folder_tree_folder(node);
	if (folder == NULL) return;
	iw_tree_children children;
	children.parent = item;
	children.parent_node = node_index;
	children.added = 0;
	iw_shell_enumerate(folder, true, app.settings.defaults.hidden, iw_folder_tree_visit, &children);
	folder->lpVtbl->Release(folder);
}

/* Only the desktop and My Computer hold the drives a file path lives under, so only they are expanded to find a folder. Other virtual
   folders (the network, the control panel) are not read for a path: reading the network could take as long as the network does. */
static bool iw_folder_tree_holds_drives(int32_t node_index)
{
	if (node_index == 0) return true;
	const LPITEMIDLIST absolute = tree.nodes[node_index].absolute;
	if (tree.desktop == NULL || tree.drives == NULL || absolute == NULL) return false;
	const HRESULT order = tree.desktop->lpVtbl->CompareIDs(tree.desktop, 0, absolute, tree.drives);
	return SUCCEEDED(order) && HRESULT_CODE(order) == 0;
}

/* The item of a node, found from the desktop down along the path the open folder names. Ancestors of the path are expanded on the
   way, so the tree shows where the folder is. Returns null when the path is not in the tree. */
static HTREEITEM iw_folder_tree_seek(HTREEITEM item, iw_wstring target)
{
	const int32_t node_index = iw_folder_tree_node_of(item);
	if (node_index < 0) return NULL;
	const iw_tree_node* node = &tree.nodes[node_index];
	if (node->path.len > 0 && iw_wstring_eq_ci(node->path, target)) return item;

	/* A virtual folder is descended into only when it holds the drives. A folder with a path is descended into only when it is an
	   ancestor of the target. */
	if (node->path.len == 0 && !iw_folder_tree_holds_drives(node_index)) return NULL;
	if (node->path.len > 0)
	{
		if (node->path.len >= target.len || _wcsnicmp(node->path.p, target.p, node->path.len) != 0) return NULL;
		if (!iw_folder_tree_is_separator(target.p[node->path.len]) && node->path.len > 0 &&
		    !iw_folder_tree_is_separator(node->path.p[node->path.len - 1]))
		{
			return NULL;
		}
	}
	iw_folder_tree_populate(item, node_index);
	TreeView_Expand(tree.control, item, TVE_EXPAND);
	for (HTREEITEM child = TreeView_GetChild(tree.control, item); child != NULL;
	     child = TreeView_GetNextSibling(tree.control, child))
	{
		HTREEITEM found = iw_folder_tree_seek(child, target);
		if (found != NULL) return found;
	}
	return NULL;
}

void iw_folder_tree_select_open(void)
{
	if (tree.control == NULL || app.folder.path.len == 0) return;
	HTREEITEM root = TreeView_GetRoot(tree.control);
	if (root == NULL) return;
	HTREEITEM found = iw_folder_tree_seek(root, app.folder.path);
	if (found == NULL) return;
	tree.syncing = true;
	TreeView_SelectItem(tree.control, found);
	tree.syncing = false;
	TreeView_EnsureVisible(tree.control, found);
}

void iw_folder_tree_folder_changed(void)
{
	iw_folder_tree_select_open();
}

HWND iw_folder_tree_window(void)
{
	return tree.container;
}

/* The shell drop host of the tree: the folder under a point, its own drop target, and nothing more (a drop moves no selection). */
static int32_t iw_folder_tree_host_item_at(void* ctx, POINTL at)
{
	(void)ctx;
	POINT p = {at.x, at.y};
	ScreenToClient(tree.control, &p);
	TVHITTESTINFO hit;
	memset(&hit, 0, sizeof hit);
	hit.pt = p;
	HTREEITEM item = TreeView_HitTest(tree.control, &hit);
	if (item == NULL || (hit.flags & (TVHT_ONITEM)) == 0) return -1;
	return iw_folder_tree_node_of(item);
}

static bool iw_folder_tree_host_no_drop(void* ctx, int32_t item)
{
	(void)ctx;
	(void)item;
	return false;
}

static bool iw_folder_tree_host_selected(void* ctx, int32_t item)
{
	(void)ctx;
	(void)item;
	return false;
}

/* A folder's drop target is the view object of the folder itself (the tree asks the item's own folder). */
static HRESULT iw_folder_tree_host_shell_target(void* ctx, int32_t item, IDropTarget** out)
{
	(void)ctx;
	*out = NULL;
	if (item < 0 || (size_t)item >= tree.node_count) return E_FAIL;
	IShellFolder* folder = iw_folder_tree_folder(&tree.nodes[item]);
	if (folder == NULL) return E_FAIL;
	const HRESULT hr = folder->lpVtbl->CreateViewObject(folder, tree.container, &IID_IDropTarget, (void**)out);
	folder->lpVtbl->Release(folder);
	return hr;
}

static void iw_folder_tree_host_over_changed(void* ctx, int32_t from, int32_t to)
{
	(void)ctx;
	(void)from;
	(void)to;
	if (tree.control != NULL) InvalidateRect(tree.control, NULL, FALSE);
}

static void iw_folder_tree_host_move_selection(void* ctx, int32_t item)
{
	(void)ctx;
	(void)item;
}

static void iw_folder_tree_host_repaint(void* ctx)
{
	(void)ctx;
	if (tree.control != NULL) InvalidateRect(tree.control, NULL, FALSE);
}

static const iw_shell_drop_host iw_folder_tree_drop_host = {
	.ctx = NULL,
	.item_at = iw_folder_tree_host_item_at,
	.no_drop = iw_folder_tree_host_no_drop,
	.selected = iw_folder_tree_host_selected,
	.shell_target = iw_folder_tree_host_shell_target,
	.over_changed = iw_folder_tree_host_over_changed,
	.move_selection = iw_folder_tree_host_move_selection,
	.repaint = iw_folder_tree_host_repaint,
};

/* The shell's context menu of the item under the pointer: its parent folder and its child PIDL, at the point (the owner is the
   tree, so the shell's menu works, as the WP3 note asks). */
static void iw_folder_tree_context(HWND owner, POINT screen)
{
	POINT client = screen;
	ScreenToClient(tree.control, &client);
	TVHITTESTINFO hit;
	memset(&hit, 0, sizeof hit);
	hit.pt = client;
	HTREEITEM item = TreeView_HitTest(tree.control, &hit);
	if (item == NULL || (hit.flags & TVHT_ONITEM) == 0) return;
	TreeView_SelectItem(tree.control, item);
	const int32_t node_index = iw_folder_tree_node_of(item);
	if (node_index < 0) return;
	const iw_tree_node* node = &tree.nodes[node_index];
	if (node->absolute == NULL) return;

	LPITEMIDLIST parent_pidl = iw_pidl_parent(node->absolute);
	if (parent_pidl == NULL) return;
	IShellFolder* parent = NULL;
	if (iw_shell_folder_open(parent_pidl, true, &parent) == IW_OK && parent != NULL)
	{
		LPCITEMIDLIST child = iw_pidl_last(node->absolute);
		iw_shell_track_context(owner, parent, &child, 1, screen);
		parent->lpVtbl->Release(parent);
	}
	iw_pidl_free(parent_pidl);
}

/* The selection opens the folder it names, unless the tree selected it itself to follow the open folder, or it has no path. */
static void iw_folder_tree_selection(HTREEITEM item)
{
	if (tree.syncing) return;
	const int32_t node_index = iw_folder_tree_node_of(item);
	if (node_index < 0) return;
	const iw_wstring path = tree.nodes[node_index].path;
	if (path.len > 0) iw_frame_open_folder(path);
}

static LRESULT iw_folder_tree_notify(HWND window, LPARAM lparam)
{
	const NMHDR* header = (const NMHDR*)lparam;
	if (header->hwndFrom != tree.control) return 0;
	(void)window;
	switch (header->code)
	{
	case TVN_ITEMEXPANDINGW:
	{
		const NMTREEVIEWW* change = (const NMTREEVIEWW*)lparam;
		if (change->action == TVE_EXPAND)
		{
			const int32_t node_index = (int32_t)change->itemNew.lParam;
			if (node_index >= 0 && (size_t)node_index < tree.node_count)
			{
				iw_folder_tree_populate(change->itemNew.hItem, node_index);
			}
		}
	}
		return FALSE;

	case TVN_SELCHANGEDW: iw_folder_tree_selection(((const NMTREEVIEWW*)lparam)->itemNew.hItem); return 0;

	case NM_RCLICK:
	{
		POINT at;
		GetCursorPos(&at);
		iw_folder_tree_context(window, at);
	}
		return 1;

	default: break;
	}
	return DefWindowProcW(window, WM_NOTIFY, 0, lparam);
}

static void iw_folder_tree_create_root(void)
{
	if (iw_shell_desktop(&tree.desktop) != IW_OK) tree.desktop = NULL;
	if (iw_shell_pidl_special(tree.container, CSIDL_DRIVES, &tree.drives) != IW_OK) tree.drives = NULL;
	LPITEMIDLIST desktop = NULL;
	if (iw_shell_pidl_special(tree.container, CSIDL_DESKTOP, &desktop) != IW_OK || desktop == NULL) return;
	iw_folder_tree_init_text();
	const iw_wstring name = iw_shell_pidl_name(&tree.text, desktop);
	const int32_t node = iw_folder_tree_add_node(desktop, name, (iw_wstring){L"", 0});
	if (node >= 0) iw_folder_tree_insert(TVI_ROOT, node);
	HTREEITEM root = TreeView_GetRoot(tree.control);
	if (root != NULL) TreeView_Expand(tree.control, root, TVE_EXPAND);
}

static LRESULT CALLBACK iw_folder_tree_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE:
		tree.container = window;
		tree.control = CreateWindowExW(0, WC_TREEVIEWW, NULL,
		                               WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TVS_HASLINES | TVS_LINESATROOT |
		                                   TVS_HASBUTTONS | TVS_SHOWSELALWAYS,
		                               0, 0, 0, 0, window, (HMENU)(INT_PTR)IW_TREE_CONTROL_ID, app.ui.instance, NULL);
		if (tree.control == NULL) return -1;
		TreeView_SetImageList(tree.control, iw_shell_image_list(false), TVSIL_NORMAL);
		iw_folder_tree_create_root();
		if (tree.drop == NULL && iw_drop_target_shell(&iw_folder_tree_drop_host, &tree.drag, true, &tree.drop) == IW_OK)
		{
			if (!iw_drop_register(window, tree.drop, false)) tree.drop = NULL;
		}
		return 0;

	case WM_SIZE:
		if (tree.control != NULL)
			SetWindowPos(tree.control, NULL, 0, 0, LOWORD(lparam), HIWORD(lparam), SWP_NOZORDER | SWP_NOACTIVATE);
		return 0;

	case WM_NOTIFY: return iw_folder_tree_notify(window, lparam);

	case WM_SETFOCUS:
		if (tree.control != NULL) SetFocus(tree.control);
		return 0;

	case WM_ERASEBKGND: return 1;

	/* The frame's broadcast of a folder change: the tree follows the open folder. */
	case IW_WM_FOLDER_CHANGED: iw_folder_tree_select_open(); return 0;

	case WM_DESTROY:
		if (tree.drop != NULL)
		{
			iw_drop_revoke(window, tree.drop, false);
			tree.drop = NULL;
		}
		tree.control = NULL;
		tree.container = NULL;
		return 0;

	default: break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

bool iw_folder_tree_register(void)
{
	if (tree.registered) return true;
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = iw_folder_tree_proc;
	wc.hInstance = app.ui.instance;
	wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
	wc.lpszClassName = IW_CLASS_FOLDER_TREE_PANE;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
	tree.registered = true;
	return true;
}

/* The release's side_folders entry: creates the tree pane under the content host and makes it the Folders mode's left pane
   (app.ui.side_folders). It starts hidden: the frame shows it in Folders mode. */
iw_status iw_folder_tree_attach(HWND frame)
{
	if (frame == NULL || !iw_folder_tree_register()) return IW_FAILED;
	app.ui.side_folders = CreateWindowExW(0, IW_CLASS_FOLDER_TREE_PANE, NULL,
	                                      WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0,
	                                      app.ui.content != NULL ? app.ui.content : frame, NULL, app.ui.instance, NULL);
	if (app.ui.side_folders == NULL) return IW_FAILED;
	tree.drag.over_item = -1;
	tree.drag.button_cancel = MK_RBUTTON;
	tree.drag.button_drop = MK_LBUTTON;
	return IW_OK;
}
