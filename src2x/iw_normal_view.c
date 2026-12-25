/* ImageWalker 2.0, 2.2 and 2.3 in C: the normal view (IW_VIEW_NORMAL), the browse window of the items modes.

   The legacy NormalView (ViewNormal.h): the image column on the left and the items pane on the right, joined by a splitter.
   Metadata is drawn in the image viewport. Full screen turns the main splitter on its side: the items pane becomes the film strip under the
   picture, one row tall (OnFullScreenChanged and SizeStrip), and the edges go.

   The picture is WP9's image pane (iw_image_pane.h), created under the image column and driven through the view interface: the
   view's calls reach its entries, and a selection change reaches its selection entry.
   The view's state is one static block. The frame drives it through the view interface (iw_ui.h). */

#include "iw_folder_pane.h"
#include "iw_frames.h"

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_image_pane.h"
#include "iw_nav.h"
#include "iw_shell.h"
#include "iw_splitter.h"
#include "iw_status.h"

#include "resource.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#define IW_CLASS_NORMAL_VIEW L"ImageWalkerNormalView"
#define IW_CLASS_COLUMN L"ImageWalkerNormalColumn"
/* SizeStrip: one thumbnail row, its horizontal scroll bar and four pixels (ViewNormal.h). */
/* The windowed split's default and its range, on the settings' 0 to 10000 scale (NormalSplitterPos 5000). */
#define IW_NORMAL_SPLIT_DEFAULT 5000
#define IW_NORMAL_SPLIT_MAX 10000

static struct
{
	HWND root;
	HWND column;
	HWND image;  /* WP9's image pane, once its entry has landed; null until then */
	HWND folder;   /* the items pane */
	HWND splitter; /* the bar between the image column and the items pane */
	bool registered;
	bool film_strip;   /* full screen: the items pane is the strip under the picture */
	bool strip_hidden; /* full screen, 2.0 and 2.2: ID_VIEW_FILMSTRIP hid the strip (the picture takes the window) */
	int32_t split; /* the image column's share of the width (windowed) or the height (film strip), 0 to 10000 */
	int32_t windowed_split; /* the windowed share, kept while full screen lasts (_nWindowedSplitterPos) */
	int32_t film_split;     /* full-screen share; -1 uses the default one-row strip */
	iw_view view;
} normal;

static LRESULT CALLBACK iw_normal_view_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
static LRESULT CALLBACK iw_normal_view_column_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
static void iw_normal_view_layout(void);
static void iw_normal_view_place_column(void);

/* A share on the settings' 0 to 10000 scale, clamped to it. */
static int32_t iw_normal_view_share(int32_t share)
{
	return share < 0 ? 0 : (share > IW_NORMAL_SPLIT_MAX ? IW_NORMAL_SPLIT_MAX : share);
}

/* The window's edges: the frames of 2.0 and 2.2 have a client edge, which full screen removes (SetPaneBorder). */
static void iw_normal_view_set_edge(HWND window, bool edge)
{
	if (window == NULL) return;
	const LONG ex = GetWindowLongW(window, GWL_EXSTYLE);
	const LONG next = edge ? (ex | WS_EX_CLIENTEDGE) : (ex & ~(LONG)WS_EX_CLIENTEDGE);
	if (next == ex) return;
	SetWindowLongW(window, GWL_EXSTYLE, next);
	SetWindowPos(window, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

static bool iw_normal_view_class(LPCWSTR name, WNDPROC proc)
{
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = proc;
	wc.hInstance = app.ui.instance;
	wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
	wc.lpszClassName = name;
	return RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

static bool iw_normal_view_register(void)
{
	if (normal.registered) return true;
	normal.registered = iw_normal_view_class(IW_CLASS_NORMAL_VIEW, iw_normal_view_proc) &&
	                    iw_normal_view_class(IW_CLASS_COLUMN, iw_normal_view_column_proc);
	return normal.registered;
}

typedef struct iw_normal_placement
{
	HWND window;
	int32_t x, y, width, height;
	bool shown;
} iw_normal_placement;

static void iw_normal_view_place(const iw_normal_placement children[3])
{
	HDWP batch = BeginDeferWindowPos(3);
	for (int i = 0; i < 3 && batch != NULL; ++i)
	{
		const iw_normal_placement* c = &children[i];
		if (c->window != NULL)
			batch = DeferWindowPos(batch, c->window, NULL, c->x, c->y, c->width, c->height,
			                       SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS |
			                           (c->shown ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
	}
	if (batch != NULL && EndDeferWindowPos(batch)) return;
	for (int i = 0; i < 3; ++i)
	{
		const iw_normal_placement* c = &children[i];
		if (c->window != NULL)
			SetWindowPos(c->window, NULL, c->x, c->y, c->width, c->height,
			             SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | (c->shown ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
	}
}

/* Places the image column, the bar and the items pane: side by side in windowed mode, the picture over the strip in full
   screen. The initial strip height is one thumbnail row; dragging the bar overrides it. */
static void iw_normal_view_layout(void)
{
	if (normal.root == NULL) return;
	RECT rc;
	GetClientRect(normal.root, &rc);
	const int32_t width = rc.right - rc.left;
	const int32_t height = rc.bottom - rc.top;

	if (normal.film_strip)
	{
		const int32_t bar = iw_splitter_bar_size(false);
		const int32_t strip = iw_folder_pane_preferred_strip_height();
		const bool hidden = normal.strip_hidden;
		const int32_t available = height > bar ? height - bar : 0;
		const int32_t minimum = iw_ui_px(48) < available / 2 ? iw_ui_px(48) : available / 2;
		int32_t split = normal.film_split < 0 ? available - strip
		                                      : iw_splitter_bar_position(normal.film_split, height, bar);
		if (split < minimum) split = minimum;
		if (split > available - minimum) split = available - minimum;
		if (hidden) split = height;
		const int32_t top = split + bar;
		iw_normal_view_place((const iw_normal_placement[3]){
			{normal.column, 0, 0, width, split, true},
			{normal.splitter, 0, split, width, bar, !hidden},
			{normal.folder, 0, top, width, height - top > 0 ? height - top : 0, !hidden},
		});
		return;
	}

	const int32_t bar = iw_splitter_bar_size(true);
	const int32_t split = iw_splitter_bar_position(normal.split, width, bar);
	const int32_t left = split + bar;
	iw_normal_view_place((const iw_normal_placement[3]){
		{normal.column, 0, 0, split, height, true},
		{normal.splitter, split, 0, bar, height, true},
		{normal.folder, left, 0, width - left > 0 ? width - left : 0, height, true},
	});
}

static LRESULT CALLBACK iw_normal_view_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_SIZE:
		if (wparam != SIZE_MINIMIZED) iw_normal_view_layout();
		return 0;

	case WM_ERASEBKGND: return 1;

	case IW_WM_FOLDER_CHANGED: iw_image_pane_refresh_metadata(); return 0;

	/* The splitter reports its drag as the share of the width (or of the height in full screen) the image column takes. */
	case IW_WM_SPLIT_DRAG:
	{
		const int32_t share = iw_normal_view_share((int32_t)wparam);
		iw_image_pane_live_resize(true);
		if (normal.film_strip)
		{
			iw_folder_pane_set_strip_resizing(true);
			normal.film_split = share;
		}
		else normal.split = share;
		iw_normal_view_layout();
		if (lparam != 0)
		{
			iw_folder_pane_set_strip_resizing(false);
			iw_image_pane_live_resize(false);
		}
		return 0;
	}

	default: break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static void iw_normal_view_place_column(void)
{
	if (normal.column == NULL || normal.image == NULL) return;
	RECT rc;
	GetClientRect(normal.column, &rc);
	SetWindowPos(normal.image, NULL, 0, 0, rc.right, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
}

static LRESULT CALLBACK iw_normal_view_column_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_SIZE:
		if (wparam != SIZE_MINIMIZED) iw_normal_view_place_column();
		return 0;

	case WM_ERASEBKGND: return 1;

	default: break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

/* ---- The view interface ----------------------------------------------------------------------------------------------------------- */

static HWND iw_normal_view_activate(iw_view* view, HWND parent)
{
	(void)view;
	(void)parent;
	if (normal.root == NULL) return NULL;
	ShowWindow(normal.root, SW_SHOW);
	iw_image_pane_on_activate();
	return normal.root;
}

static void iw_normal_view_deactivate(iw_view* view)
{
	(void)view;
	iw_image_pane_on_deactivate();
	if (normal.root != NULL) ShowWindow(normal.root, SW_HIDE);
}

/* The legacy's CanShowToolbar: the main toolbar, the address, the logo and the command bar, and none in full screen. */
static bool iw_normal_view_can_show_toolbar(const iw_view* view, iw_chrome_item item)
{
	(void)view;
	if (app.ui.full_screen) return false;
	return item == IW_CHROME_TOOLBAR_MAIN || item == IW_CHROME_ADDRESS || item == IW_CHROME_LOGO ||
	       item == IW_CHROME_COMMAND_BAR;
}

static bool iw_normal_view_can_edit_images(const iw_view* view)
{
	(void)view;
	return true;
}

static bool iw_normal_view_query_leave(iw_view* view)
{
	(void)view;
	return true;
}

static bool iw_normal_view_escape(iw_view* view)
{
	(void)view;
	return iw_image_pane_escape();
}

static void iw_normal_view_on_timer(iw_view* view)
{
	(void)view;
	iw_image_pane_on_timer();
	iw_folder_pane_on_timer();
}

static bool iw_normal_view_pre_translate(iw_view* view, MSG* msg)
{
	(void)view;
	return iw_image_pane_pre_translate(msg);
}

/* The history: the back and forward entries of the navigation list, opened as folders (ID_BROWSE_BACK and the ranged items). */
static bool iw_normal_view_history(int32_t delta)
{
	iw_wstring path = {L"", 0};
	const int32_t from = app.nav.history_pos;
	if (!iw_nav_history_move(&app.nav, delta, &path)) return false;
	/* A folder that cannot be opened leaves the history where it was, on the folder still shown. */
	if (!iw_frame_open_folder(path)) app.nav.history_pos = from;
	return true;
}

/* A favourite: the folder it names, opened (ID_GOTO_FIRST plus its index). */
static bool iw_normal_view_favourite(uint32_t index)
{
	iw_wstring path = {L"", 0};
	if (!iw_nav_favourite_use(&app.settings, index, &path)) return false;
	iw_frame_open_folder(path);
	return true;
}

static bool iw_normal_view_invoke(iw_view* view, uint32_t id)
{
	(void)view;
	if (iw_image_pane_invoke(id)) return true;
	if (id >= IW_HISTORY_BACK_FIRST && id <= IW_HISTORY_BACK_LAST)
	{
		return iw_normal_view_history(-(int32_t)(id - IW_HISTORY_BACK_FIRST) - 1);
	}
	if (id >= IW_HISTORY_FORWARD_FIRST && id <= IW_HISTORY_FORWARD_LAST)
	{
		return iw_normal_view_history((int32_t)(id - IW_HISTORY_FORWARD_FIRST) + 1);
	}
	if (id >= IW_GOTO_FIRST && id <= IW_GOTO_LAST)
	{
		return iw_normal_view_favourite(id - IW_GOTO_FIRST);
	}
	switch (id)
	{
	case ID_BROWSE_BACK: return iw_normal_view_history(-1);
	case ID_BROWSE_FORWARD: return iw_normal_view_history(1);
	case ID_GOTO_ADDCURRENT: return iw_nav_favourite_add(&app.settings, app.folder.path) == IW_OK;
	case ID_VIEW_FILMSTRIP:
		if (normal.film_strip && app.rel->film_strip)
		{
			normal.strip_hidden = !normal.strip_hidden;
			SendMessageW(iw_image_gutter_bar(), TB_CHECKBUTTON, ID_VIEW_FILMSTRIP, MAKELPARAM(!normal.strip_hidden, 0));
			iw_normal_view_layout();
		}
		return true;
	default: break;
	}
	return iw_folder_pane_invoke(id);
}

/* InDesktopFolder: the folder has no parent, which is the desktop itself (an empty item list). */
static bool iw_normal_view_in_desktop(void)
{
	iw_lock_enter(&app.folder.lock);
	const bool desktop = app.folder.pidl == NULL || iw_pidl_depth(app.folder.pidl) == 0;
	iw_lock_leave(&app.folder.lock);
	return desktop;
}

static bool iw_normal_view_command_state(iw_view* view, uint32_t id, bool* enabled, bool* checked)
{
	(void)view;
	if (iw_image_pane_command_state(id, enabled, checked)) return true;
	switch (id)
	{
	case ID_BROWSE_BACK: *enabled = iw_nav_can_back(&app.nav); return true;
	case ID_BROWSE_FORWARD: *enabled = iw_nav_can_forward(&app.nav); return true;
	case ID_BROWSE_PARENT: *enabled = !iw_normal_view_in_desktop(); return true;
	case ID_FILE_GOTO:
	case ID_GOTO_ADDCURRENT:
	case ID_GOTO_NEWLOCATION: *enabled = true; return true;
	case ID_VIEW_FILMSTRIP:
		*enabled = normal.film_strip && app.rel->film_strip;
		*checked = *enabled && !normal.strip_hidden;
		return true;
	default: break;
	}
	return iw_folder_pane_command_state(id, enabled, checked);
}

static void iw_normal_view_on_options_changed(iw_view* view)
{
	(void)view;
	iw_image_pane_on_options_changed();
	iw_folder_pane_on_options_changed();
}

static void iw_normal_view_on_new_image(iw_view* view, bool scroll_to_centre)
{
	(void)view;
	iw_image_pane_on_new_image(scroll_to_centre);
}

static void iw_normal_view_begin_fade(iw_view* view, int32_t steps)
{
	(void)view;
	iw_image_pane_begin_fade(steps);
}

static void iw_normal_view_image_loaded(iw_view* view, iw_load_request* request)
{
	(void)view;
	iw_image_pane_on_image_loaded(request);
}

static void iw_normal_view_control_key(iw_view* view)
{
	(void)view;
	iw_image_pane_control_key();
}

static HWND iw_normal_view_image_window(const iw_view* view)
{
	(void)view;
	return normal.image;
}

static void iw_normal_view_after_copy(iw_view* view, bool move)
{
	(void)view;
	(void)move;
	iw_error error;
	memset(&error, 0, sizeof error);
	iw_folder_refresh(&app.folder, true, &error);
	iw_folder_pane_on_folder_refreshed();
}

static iw_status iw_normal_view_selected_paths(iw_view* view, iw_arena* a, iw_wstring* out)
{
	(void)view;
	return iw_folder_selected_paths(&app.folder, a, out);
}

static void iw_normal_view_load_settings(iw_view* view)
{
	(void)view;
	const int32_t saved = app.settings.normal_splitter_pos;
	normal.split = saved <= 0 || saved >= IW_NORMAL_SPLIT_MAX ? IW_NORMAL_SPLIT_DEFAULT : saved;
	normal.windowed_split = normal.split;
	iw_image_pane_load_settings();
	iw_folder_pane_set_view((iw_folder_view)app.settings.folder_view);
}

static void iw_normal_view_save_settings(iw_view* view)
{
	(void)view;
	app.settings.normal_splitter_pos = normal.film_strip ? normal.windowed_split : normal.split;
	app.settings.folder_view = (int32_t)iw_folder_pane_view();
	iw_image_pane_save_settings();
}

/* OnFullScreenChanged: the splitter turns on its side, the items pane becomes the film strip, and the edges go. Leaving restores
   the windowed split and the items pane's own view. */
static void iw_normal_view_full_screen_changed(iw_view* view, bool full_screen)
{
	(void)view;
	if (normal.root == NULL) return;
	if (full_screen)
	{
		normal.windowed_split = normal.split;
		iw_splitter_set_vertical(normal.splitter, false);
		normal.film_strip = true;
		normal.strip_hidden = false;
		iw_folder_pane_set_film_strip(true);
	}
	else
	{
		iw_splitter_set_vertical(normal.splitter, true);
		normal.film_strip = false;
		normal.strip_hidden = false;
		iw_folder_pane_set_film_strip(false);
		normal.split = normal.windowed_split;
	}
	iw_image_pane_full_screen_changed(full_screen);
	if (full_screen) SendMessageW(iw_image_gutter_bar(), TB_CHECKBUTTON, ID_VIEW_FILMSTRIP, MAKELPARAM(TRUE, 0));
	const bool edges = app.rel->pane_style == IW_PANE_STYLE_FRAMED && !full_screen;
	iw_normal_view_set_edge(normal.folder, edges);
	iw_normal_view_set_edge(normal.image, edges);
	iw_normal_view_layout();
}

static void iw_normal_view_thumbnails_changed(iw_view* view)
{
	(void)view;
	iw_image_pane_on_thumbnails_changed();
	iw_folder_pane_on_thumbnails_changed();
}

static void iw_normal_view_thumbnail_size_changed(iw_view* view)
{
	(void)view;
	iw_folder_pane_on_thumbnail_size_changed(false);
}

static void iw_normal_view_start_searching(iw_view* view)
{
	(void)view;
	iw_folder_pane_on_folder_changed();
	iw_image_pane_refresh_metadata();
}

static bool iw_normal_view_save_new_image(iw_view* view, const iw_image* image)
{
	(void)view;
	return iw_folder_pane_save_new_image(image);
}

static bool iw_normal_view_thumbnail_mode(const iw_view* view)
{
	(void)view;
	return iw_folder_pane_view() == IW_FOLDER_VIEW_NORMAL;
}

static void iw_normal_view_open_focus_item(iw_view* view)
{
	(void)view;
	iw_folder_pane_open_focus(true, true);
}

static const iw_view_ops iw_normal_view_table = {
	.activate = iw_normal_view_activate,
	.deactivate = iw_normal_view_deactivate,
	.can_show_toolbar = iw_normal_view_can_show_toolbar,
	.can_edit_images = iw_normal_view_can_edit_images,
	.query_leave = iw_normal_view_query_leave,
	.escape = iw_normal_view_escape,
	.on_timer = iw_normal_view_on_timer,
	.pre_translate = iw_normal_view_pre_translate,
	.invoke = iw_normal_view_invoke,
	.command_state = iw_normal_view_command_state,
	.on_options_changed = iw_normal_view_on_options_changed,
	.on_new_image = iw_normal_view_on_new_image,
	.image_window = iw_normal_view_image_window,
	.after_copy = iw_normal_view_after_copy,
	.selected_paths = iw_normal_view_selected_paths,
	.load_settings = iw_normal_view_load_settings,
	.save_settings = iw_normal_view_save_settings,
	.full_screen_changed = iw_normal_view_full_screen_changed,
	.thumbnails_changed = iw_normal_view_thumbnails_changed,
	.thumbnail_size_changed = iw_normal_view_thumbnail_size_changed,
	.start_searching = iw_normal_view_start_searching,
	.begin_fade = iw_normal_view_begin_fade,
	.save_new_image = iw_normal_view_save_new_image,
	.image_loaded = iw_normal_view_image_loaded,
	.thumbnail_mode = iw_normal_view_thumbnail_mode,
	.control_key = iw_normal_view_control_key,
	.open_focus_item = iw_normal_view_open_focus_item,
};

/* ---- Entry points -------------------------------------------------------------------------------------------------------------------- */

/* The release's normal_view entry: creates the view's root under the content host, its splitter and the items pane, and
   registers the view. The root stays hidden until the frame activates the view. */
iw_status iw_normal_view_attach(HWND frame)
{
	(void)frame;
	if (!iw_normal_view_register()) return IW_FAILED;
	normal.root = CreateWindowExW(0, IW_CLASS_NORMAL_VIEW, NULL, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0,
	                              0, app.ui.content, NULL, app.ui.instance, NULL);
	if (normal.root == NULL) return IW_FAILED;
	normal.column = CreateWindowExW(0, IW_CLASS_COLUMN, NULL, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0,
	                                normal.root, NULL, app.ui.instance, NULL);
	normal.image = iw_image_pane_create(normal.column);
	normal.splitter = iw_splitter_create(normal.root);
	normal.folder = iw_folder_pane_create(normal.root);
	if (normal.column == NULL || normal.splitter == NULL || normal.folder == NULL) return IW_FAILED;
	if (normal.image == NULL) return IW_FAILED;
	iw_normal_view_place_column();
	iw_normal_view_set_edge(normal.image, app.rel->pane_style == IW_PANE_STYLE_FRAMED);
	normal.view.ops = &iw_normal_view_table;
	normal.split = IW_NORMAL_SPLIT_DEFAULT;
	normal.windowed_split = IW_NORMAL_SPLIT_DEFAULT;
	normal.film_split = -1;
	iw_ui_register_view(IW_VIEW_NORMAL, &normal.view);
	return IW_OK;
}

HWND iw_normal_view_window(void)
{
	return normal.root;
}

/* The items pane's selection or focus changed. The focus item's picture is loaded (the legacy's OnFocusChanged); a selection
   that is not a focus change leaves the picture as it is. */
void iw_normal_view_items_changed(bool focus_changed)
{
	if (normal.image != NULL) iw_image_pane_on_selection_changed();
	if (!focus_changed) return;
	const int32_t focus = iw_folder_focus(&app.folder);
	iw_item item;
	if (focus >= 0 && iw_folder_item(&app.folder, (size_t)focus, &item))
	{
		const iw_loader* loader = iw_loader_for_extension(iw_path_extension(item.path));
		const bool picture = (item.flags & IW_ITEM_IMAGE) != 0 ||
		                     ((item.flags & IW_ITEM_LOADED) == 0 && loader != NULL &&
		                      (loader->flags & IW_LOADER_THUMBONLY) == 0);
		if (picture && (item.shell_attributes & SFGAO_FOLDER) == 0)
		{
			iw_loader_load_item(focus, false);
		}
		else if (!app.doc.dirty)
		{
			iw_loader_stop();
			iw_doc_close(&app.doc);
			iw_frame_set_status_id(IDS_READY);
			iw_image_pane_set_no_preview(iw_path_file_name(item.path), (iw_wstring){0});
			iw_image_pane_on_new_image(true);
			return;
		}
	}
	iw_image_pane_refresh_metadata();
}
