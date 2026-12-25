/* ImageWalker 2.0, 2.2 and 2.3 in C: the main window (iw_ui.h).

   The frame is the window every pane lives in. Its class, procedure and its start-up follow the legacy's CMainFrame: the
   placement (CreateMainWindow), the creation in OnCreate's order, the mode switch (SetMode and SetView), full screen
   (ViewFullScreen), the 50 ms timer, the worker messages (each checked against its generation, and the next request
   arranged even for a dropped result) and the close flow (the view's QueryLeave, then the save prompt). The chrome rows are
   iw_chrome.c's; the commands, toolbars, menus and keys are in their modules.

   The content host holds the left pane, the splitter and the active view. It places them when it is sized, as the legacy's
   splitter did. */

#include "iw_app.h"
#include "iw_chrome.h"
#include "iw_commands.h"
#include "iw_dlg.h"
#include "iw_doc.h"
#include "iw_folder.h"
#include "iw_folder_pane.h"
#include "iw_image_pane.h"
#include "iw_menu.h"
#include "iw_modes.h"
#include "iw_nav.h"
#include "iw_skin.h"
#include "iw_splitter.h"
#include "iw_status.h"
#include "iw_style.h"
#include "iw_test.h"
#include "iw_toolbar.h"
#include "iw_ui.h"

#include "resource.h"

#include <commctrl.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#define IW_FRAME_TIMER_ID 0u
#define IW_FRAME_TIMER_MS 50 /* the legacy's 1000 / 20 */
#define IW_FRAME_SPLIT_MAX 10000
#define IW_FRAME_STYLE (WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN)
#define IW_FRAME_EXSTYLE_EDGES (WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE)
#define IW_FRAME_FAVOURITE_TEXT 260

/* The frame's own state: what no other window needs. The handles live in app.ui. */
static struct
{
	iw_chrome_rows chrome;
	HWND active_root; /* the root window of the active view, placed in the content host */
	int32_t chrome_height;
	bool classes_registered;
} iw_frame_state;

static void iw_frame_layout_content(void);
static void iw_frame_set_view_to(iw_view* next);

/* The views. ------------------------------------------------------------------------------------------------------- */

iw_view* iw_frame_active_view(void)
{
	return app.ui.active;
}

iw_view* iw_frame_view(iw_view_kind kind)
{
	return (int)kind >= 0 && kind < IW_VIEW_COUNT ? app.ui.views[kind] : NULL;
}

void iw_ui_register_view(iw_view_kind kind, iw_view* view)
{
	if ((int)kind >= 0 && kind < IW_VIEW_COUNT) app.ui.views[kind] = view;
}

static iw_view* iw_frame_view_for_mode(iw_mode mode)
{
	switch (mode)
	{
	case IW_MODE_EDIT: return app.ui.views[IW_VIEW_EDIT];
	case IW_MODE_PRINT: return app.ui.views[IW_VIEW_PRINT];
	default: return app.ui.views[IW_VIEW_NORMAL];
	}
}

/* The legacy SetView: the old view leaves, the new one is activated under the content host and placed there. */
static void iw_frame_set_view_to(iw_view* next)
{
	iw_view* previous = app.ui.active;
	if (next != previous)
	{
		if (previous != NULL && previous->ops->deactivate != NULL) previous->ops->deactivate(previous);
		if (IsWindow(iw_frame_state.active_root)) ShowWindow(iw_frame_state.active_root, SW_HIDE);
		iw_frame_state.active_root = NULL;
		app.ui.active = next;
		if (next != NULL && next->ops->activate != NULL)
		{
			iw_frame_state.active_root = next->ops->activate(next, app.ui.content);
		}
	}
	iw_frame_layout_content();
	iw_frame_update_side_pane();
	iw_frame_update_toolbars_shown();
	iw_frame_update_commands();
}

/* The modes. ------------------------------------------------------------------------------------------------------- */

iw_mode iw_frame_mode(void)
{
	return app.ui.mode;
}

bool iw_frame_items_mode(void)
{
	return app.ui.mode == IW_MODE_NORMAL || app.ui.mode == IW_MODE_FOLDERS || app.ui.mode == IW_MODE_SEARCH ||
	       app.ui.mode == IW_MODE_METADATA;
}

bool iw_frame_full_screen(void)
{
	return app.ui.full_screen;
}

bool iw_frame_can_change_image(void)
{
	iw_view* view = app.ui.active;
	return view == NULL || view->ops->query_leave == NULL || view->ops->query_leave(view);
}

bool iw_frame_can_enter_edit(void)
{
	if (app.doc.image.page_count > 0) return true;
	const int32_t focus = iw_folder_focus(&app.folder);
	return focus >= 0 && (iw_folder_item_flags(&app.folder, (size_t)focus) & IW_ITEM_IMAGE) != 0;
}

bool iw_frame_has_images(void)
{
	iw_lock_enter(&app.folder.lock);
	const bool any = app.folder.image_count > 0;
	iw_lock_leave(&app.folder.lock);
	return any;
}

void iw_frame_set_mode(iw_mode mode)
{
	if (mode == app.ui.mode) return;

	/* The mode that is leaving may veto, and the mode arriving may refuse; neither happens once the mode has moved. */
	iw_view* leaving = app.ui.active;
	if (leaving != NULL && leaving->ops->query_leave != NULL && !leaving->ops->query_leave(leaving)) return;
	if (mode == IW_MODE_EDIT && !iw_frame_can_enter_edit()) return;
	if (mode == IW_MODE_EDIT && !iw_image_pane_require_full()) return;
	if (mode == IW_MODE_EDIT) iw_loader_stop();

	app.ui.mode = mode;
	iw_frame_update_side_pane();
	iw_frame_set_view_to(iw_frame_view_for_mode(mode));
	iw_image_pane_refresh_metadata();
}

bool iw_frame_escape(void)
{
	if (app.ui.full_screen)
	{
		iw_frame_set_full_screen(false);
		return true;
	}
	iw_view* view = app.ui.active;
	if (view != NULL && view->ops->escape != NULL && view->ops->escape(view)) return true;
	if (app.ui.mode != IW_MODE_NORMAL)
	{
		iw_frame_set_mode(IW_MODE_NORMAL);
		return true;
	}
	return false;
}

void iw_frame_show_image_full_screen(void)
{
	if (app.ui.mode != IW_MODE_METADATA) iw_frame_set_mode(IW_MODE_NORMAL);
	if (!iw_frame_items_mode()) return; /* the switch can be refused: unsaved edits, or no image to edit */
	if (app.doc.image.page_count == 0)
	{
		iw_view* normal = app.ui.views[IW_VIEW_NORMAL];
		if (normal != NULL && normal->ops->invoke != NULL) normal->ops->invoke(normal, ID_IMAGE_NEXT);
	}
	iw_frame_set_full_screen(!app.ui.full_screen);
}

/* Full screen is a property of the frame: the chrome goes, the window fills its monitor, and the window's frame is
   taken off. The window's placement is kept so leaving restores it (the legacy ViewFullScreen). */
bool iw_frame_set_full_screen(bool full_screen)
{
	const bool old = app.ui.full_screen;
	if (old == full_screen) return old;
	HWND main = app.ui.main;

	if (full_screen)
	{
		MONITORINFO monitor;
		memset(&monitor, 0, sizeof monitor);
		monitor.cbSize = sizeof monitor;
		app.ui.windowed_placement.length = sizeof(WINDOWPLACEMENT);
		if (!GetWindowPlacement(main, &app.ui.windowed_placement) ||
		    !GetMonitorInfoW(MonitorFromWindow(main, MONITOR_DEFAULTTONEAREST), &monitor))
		{
			iw_log_info(&app.log,
			            IW_WSTR("Cannot enter full screen: window placement or monitor information is unavailable."));
			return old;
		}
		app.ui.full_screen_rect = monitor.rcMonitor;
		app.ui.windowed_style = (uint32_t)GetWindowLongW(main, GWL_STYLE);
		app.ui.windowed_ex_style = (uint32_t)GetWindowLongW(main, GWL_EXSTYLE);
	}

	app.ui.full_screen = full_screen;
	if (full_screen)
	{
		if (IsZoomed(main) || IsIconic(main)) ShowWindow(main, SW_RESTORE);
		/* ModifyStyle(frame, 0) and ModifyStyleEx(edges, 0): the window loses its frame and its edges. */
		const LONG style = GetWindowLongW(main, GWL_STYLE) & ~(LONG)IW_FRAME_STYLE;
		const LONG ex_style = GetWindowLongW(main, GWL_EXSTYLE) & ~(LONG)IW_FRAME_EXSTYLE_EDGES;
		SetWindowLongW(main, GWL_STYLE, style);
		SetWindowLongW(main, GWL_EXSTYLE, ex_style);
		SetWindowRgn(main, NULL, FALSE);
		const RECT r = app.ui.full_screen_rect;
		SetWindowPos(main, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
		             SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}
	else
	{
		/* ModifyStyle(frame, saved & frame): the frame bits and edges come back as they were. */
		const LONG style = (GetWindowLongW(main, GWL_STYLE) & ~(LONG)IW_FRAME_STYLE) |
		                   ((LONG)app.ui.windowed_style & (LONG)IW_FRAME_STYLE);
		const LONG ex_style = (GetWindowLongW(main, GWL_EXSTYLE) & ~(LONG)IW_FRAME_EXSTYLE_EDGES) |
		                      ((LONG)app.ui.windowed_ex_style & (LONG)IW_FRAME_EXSTYLE_EDGES);
		SetWindowLongW(main, GWL_STYLE, style);
		SetWindowLongW(main, GWL_EXSTYLE, ex_style);
		/* A hidden window stays hidden: the saved show state would show it. */
		WINDOWPLACEMENT restored = app.ui.windowed_placement;
		if (!IsWindowVisible(main)) restored.showCmd = SW_HIDE;
		SetWindowPlacement(main, &restored);
		SetWindowPos(main, NULL, 0, 0, 0, 0,
		             SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}

	iw_view* normal = app.ui.views[IW_VIEW_NORMAL];
	if (normal != NULL && normal->ops->full_screen_changed != NULL)
		normal->ops->full_screen_changed(normal, full_screen);
	iw_frame_update_toolbars_shown();
	return old;
}

/* The status and the title. -------------------------------------------------------------------------------------------- */

void iw_frame_set_status_id(uint32_t string_id)
{
	iw_ui_set_status_text(string_id);
}

void iw_frame_set_status_text(iw_wstring text)
{
	iw_ui_set_status_text_text(text);
}

void iw_frame_update_title(iw_wstring folder_name)
{
	iw_ui_set_title(folder_name);
}

/* The status text with one %s of a string-table format filled in, as the legacy's CString::Format did. */
static void iw_frame_status_format(uint32_t string_id, iw_wstring argument)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	wchar_t format[IW_FRAME_FAVOURITE_TEXT];
	const int n = LoadStringW(app.ui.instance, string_id, format, IW_FRAME_FAVOURITE_TEXT);
	const size_t length = n > 0 ? (size_t)n : 0;
	size_t at = length;
	for (size_t i = 0; i + 1 < length; ++i)
	{
		if (format[i] == L'%' && format[i + 1] == L's')
		{
			at = i;
			break;
		}
	}
	const size_t total = length + argument.len + 1;
	wchar_t* text = (wchar_t*)iw_arena_alloc_uninit(&scratch, total * sizeof(wchar_t), sizeof(wchar_t));
	if (text != NULL)
	{
		iw_wbuf b = iw_wbuf_make((iw_wslice){text, total});
		iw_wbuf_add(&b, iw_wstring_make(format, at));
		iw_wbuf_add(&b, argument);
		if (at < length) iw_wbuf_add(&b, iw_wstring_make(format + at + 2, length - at - 2));
		iw_frame_set_status_text(iw_wbuf_text(&b));
	}
	iw_arena_free(&scratch);
}

/* The last component of a path, which the legacy's title used as the folder's display name. */
static iw_wstring iw_frame_last_name(iw_wstring path)
{
	size_t start = path.len;
	while (start > 0 && path.p[start - 1] != L'\\' && path.p[start - 1] != L'/') --start;
	iw_wstring name = {path.p + start, path.len - start};
	return name;
}

/* The broadcast of a folder change to every window below the frame: each pane refreshes from the folder. */
static BOOL CALLBACK iw_frame_broadcast_folder(HWND window, LPARAM lparam)
{
	(void)lparam;
	SendMessageW(window, IW_WM_FOLDER_CHANGED, 0, 0);
	return TRUE;
}

void iw_frame_folder_changed(void)
{
	iw_wstring path = app.folder.path;
	iw_frame_status_format(IDS_OPENEDFOLDER, path);
	iw_frame_update_title(iw_frame_last_name(path));
	EnumChildWindows(app.ui.main, iw_frame_broadcast_folder, 0);
	iw_nav_history_add(&app.nav, path);
}

void iw_frame_update_select_status(void)
{
	iw_status_update_folder();
}

/* The folder. ---------------------------------------------------------------------------------------------------------- */

bool iw_frame_open_folder(iw_wstring path)
{
	iw_error error;
	memset(&error, 0, sizeof error);
	const iw_status status = iw_folder_open(&app.folder, path, &error);
	/* The folder already open is refused without an error, as the legacy's OpenFolder refused it. */
	if (status == IW_CANCELLED) return true;
	if (status != IW_OK)
	{
		iw_arena scratch;
		iw_arena_init_growable(&scratch, 0);
		const char* reason = error.text[0] != 0 ? error.text : "The folder cannot be opened.";
		iw_string utf8 = {(const uint8_t*)reason, strlen(reason)};
		iw_wstring text = iw_utf8_to_wide(&scratch, utf8);
		iw_ui_message(app.ui.main, text, IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK);
		iw_arena_free(&scratch);
		return false;
	}
	iw_frame_folder_changed();
	return true;
}

/* Opens what the command line names: a folder, or a picture's folder with the picture shown. The arguments' strings are
   NUL-terminated (iw_sys.h). */
static void iw_frame_open_startup(const iw_args* args)
{
	if (args->path.len == 0)
	{
		iw_folder_open_startup(&app.folder, app.settings.default_folder);
		iw_frame_folder_changed();
		return;
	}
	const DWORD attributes = GetFileAttributesW(args->path.p);
	if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
	{
		iw_frame_open_folder(args->path);
		return;
	}
	/* A picture: its folder opens, and the picture is shown as the walk's first request. */
	size_t cut = args->path.len;
	while (cut > 0 && args->path.p[cut - 1] != L'\\') --cut;
	if (cut == 0) return;
	iw_wstring folder = {args->path.p, cut - 1};
	const iw_wstring name = {args->path.p + cut, args->path.len - cut};
	if (!iw_frame_open_folder(folder)) return;
	const int32_t item = iw_folder_find_name(&app.folder, name, true);
	iw_load_request* request = NULL;
	if (item >= 0 && iw_load_request_create(&request, args->path, item, item, 0, true) == IW_OK)
		iw_loader_show(request);
}

/* The settings. -------------------------------------------------------------------------------------------------------- */

static void iw_frame_load_settings(void)
{
	app.ui.split_position = app.settings.splitter_pos;
	app.ui.mode = IW_MODE_NORMAL;
	if (app.settings.view_mode == IW_MODE_FOLDERS) app.ui.mode = IW_MODE_FOLDERS;
	else if (app.settings.view_mode == IW_MODE_SEARCH) app.ui.mode = IW_MODE_SEARCH;
}

/* The split as the legacy saves it: the proportion of the bar's current position (GetProportionalPos), which answers the middle
   for a bar at 0. Without a content host to measure, the stored position stands. */
static int32_t iw_frame_saved_split(void)
{
	RECT rc;
	if (app.ui.content == NULL || !GetClientRect(app.ui.content, &rc)) return app.ui.split_position;
	const int width = rc.right - rc.left;
	const int bar = iw_splitter_bar_size(true);
	if (width <= bar) return app.ui.split_position;
	return iw_splitter_proportion(iw_splitter_bar_position(app.ui.split_position, width, bar), width, bar);
}

static void iw_frame_save_settings(HWND main)
{
	app.settings.splitter_pos = iw_frame_saved_split();
	app.settings.view_mode = iw_frame_items_mode() ? (int32_t)app.ui.mode : 0;
	/* The folder shown is the next start's (FolderState::Save). */
	const iw_wstring folder = iw_folder_parsing_name(&app.folder, &app.settings.strings);
	if (folder.len > 0) app.settings.default_folder = folder;
	for (int kind = 0; kind < IW_VIEW_COUNT; ++kind)
	{
		iw_view* view = app.ui.views[kind];
		if (view != NULL && view->ops->save_settings != NULL) view->ops->save_settings(view);
	}
	WINDOWPLACEMENT placement;
	memset(&placement, 0, sizeof placement);
	placement.length = sizeof placement;
	if (app.ui.full_screen && app.ui.windowed_placement.length == sizeof(WINDOWPLACEMENT))
	{
		app.settings.placement = app.ui.windowed_placement;
	}
	else if (GetWindowPlacement(main, &placement))
	{
		app.settings.placement = placement;
	}
}

/* The start-up placement (the legacy CreateMainWindow). Pure, so the tests can check its cases with the window hidden. */
bool iw_frame_plan_placement(const WINDOWPLACEMENT* saved, bool has_saved, int show, int screen_width,
                             int screen_height, WINDOWPLACEMENT* out)
{
	memset(out, 0, sizeof *out);
	out->length = sizeof *out;
	out->showCmd = show;
	if (!has_saved || saved == NULL) return false;

	*out = *saved;
	out->length = sizeof *out;
	/* Never start minimised. */
	if (out->showCmd == SW_SHOWMINIMIZED) out->showCmd = show;

	/* Never start bigger than the screen: the rectangle is cut to the screen when the cut is not empty. */
	RECT screen = {0, 0, screen_width, screen_height};
	RECT cut;
	if (IntersectRect(&cut, &out->rcNormalPosition, &screen)) out->rcNormalPosition = cut;
	return !IsRectEmpty(&out->rcNormalPosition);
}

RECT iw_frame_fit_work_area(RECT rect, RECT work)
{
	const LONG work_width = work.right - work.left;
	const LONG work_height = work.bottom - work.top;
	const LONG width = rect.right - rect.left < work_width ? rect.right - rect.left : work_width;
	const LONG height = rect.bottom - rect.top < work_height ? rect.bottom - rect.top : work_height;
	LONG left = rect.left;
	LONG top = rect.top;
	if (left + width > work.right) left = work.right - width;
	if (top + height > work.bottom) top = work.bottom - height;
	if (left < work.left) left = work.left;
	if (top < work.top) top = work.top;
	return (RECT){left, top, left + width, top + height};
}

/* The planned rectangle, brought onto the nearest monitor when no monitor shows any of it. */
static void iw_frame_onto_monitor(WINDOWPLACEMENT* placement)
{
	if (MonitorFromRect(&placement->rcNormalPosition, MONITOR_DEFAULTTONULL) != NULL) return;
	MONITORINFO monitor = {.cbSize = sizeof monitor};
	if (!GetMonitorInfoW(MonitorFromRect(&placement->rcNormalPosition, MONITOR_DEFAULTTONEAREST), &monitor)) return;
	placement->rcNormalPosition = iw_frame_fit_work_area(placement->rcNormalPosition, monitor.rcWork);
}

static void iw_frame_screen_size(int* width, int* height)
{
	HDC display = CreateDCW(L"DISPLAY", NULL, NULL, NULL);
	*width = display != NULL ? GetDeviceCaps(display, HORZRES) : GetSystemMetrics(SM_CXSCREEN);
	*height = display != NULL ? GetDeviceCaps(display, VERTRES) : GetSystemMetrics(SM_CYSCREEN);
	if (display != NULL) DeleteDC(display);
}

/* The chrome. ----------------------------------------------------------------------------------------------------------- */

/* The row the address bar sits in: beside the toolbar while the toolbar leaves it a share of the width, on a row of its
   own when it does not (the legacy's AddressBarRow). */
/* Whether a chrome item is wanted: the active view's answer (the legacy CanShowToolbar). With no view active, the frame answers
   as the normal view does, so its own bars show before the views land: the command bar and the logo, and the toolbar of the
   mode. The address bar belongs to a view only. */
static bool iw_frame_chrome_wanted(iw_chrome_item item)
{
	iw_view* view = app.ui.active;
	if (view != NULL) return view->ops->can_show_toolbar(view, item);
	switch (item)
	{
	case IW_CHROME_COMMAND_BAR:
	case IW_CHROME_LOGO: return true;
	case IW_CHROME_TOOLBAR_MAIN: return iw_frame_items_mode();
	case IW_CHROME_TOOLBAR_EDIT: return app.ui.mode == IW_MODE_EDIT;
	case IW_CHROME_TOOLBAR_PRINT: return app.ui.mode == IW_MODE_PRINT;
	default: return false;
	}
}

/* The row the address bar sits in: beside the toolbar while the toolbar leaves it a share of the width, on a row of its
   own when it does not (the legacy's AddressBarRow). */
static int32_t iw_frame_address_row(int cx_client)
{
	if (cx_client <= 0) return 2;
	HWND bar = NULL;
	if (iw_frame_chrome_wanted(IW_CHROME_TOOLBAR_MAIN)) bar = app.ui.toolbar_main;
	else if (iw_frame_chrome_wanted(IW_CHROME_TOOLBAR_EDIT)) bar = app.ui.toolbar_edit;
	else if (iw_frame_chrome_wanted(IW_CHROME_TOOLBAR_PRINT)) bar = app.ui.toolbar_print;
	if (bar == NULL) return 1;

	SIZE size = {0, 0};
	if (!SendMessageW(bar, TB_GETMAXSIZE, 0, (LPARAM)&size) || size.cx <= 0) return 2;
	/* Seventy per cent is the rule, and a share too small to type a path into drops the address row instead. */
	const int32_t address_min = iw_ui_px(240);
	return (size.cx * 10 <= cx_client * 7 && cx_client - size.cx >= address_min) ? 1 : 2;
}

void iw_frame_update_layout(bool resize_bars)
{
	HWND main = app.ui.main;
	if (main == NULL) return;
	RECT client;
	GetClientRect(main, &client);

	/* The status bar positions itself; the chrome above it does not. */
	if (app.ui.status_bar != NULL && (GetWindowLongW(app.ui.status_bar, GWL_STYLE) & WS_VISIBLE) != 0)
	{
		if (resize_bars) SendMessageW(app.ui.status_bar, WM_SIZE, 0, 0);
		RECT status;
		GetWindowRect(app.ui.status_bar, &status);
		client.bottom -= status.bottom - status.top;
	}

	/* The view decides which bars belong to it, and the frame decides for the bars of no view; the layout decides whether
	   they also fit. Rebuilt every pass. */
	iw_chrome_rows* chrome = &iw_frame_state.chrome;
	iw_chrome_clear(chrome);
	const bool show_chrome = !app.ui.full_screen;
	iw_chrome_add(chrome, 0, app.ui.command_bar, IW_CHROME_TOOLBAR, IW_CHROME_STRETCH, 30,
	              show_chrome && iw_frame_chrome_wanted(IW_CHROME_COMMAND_BAR), 0);
	iw_chrome_add(chrome, 0, app.ui.logo, IW_CHROME_CUSTOM, IW_CHROME_RIGHT, 0,
	              show_chrome && iw_frame_chrome_wanted(IW_CHROME_LOGO), 0);
	iw_chrome_add(chrome, 1, app.ui.toolbar_main, IW_CHROME_TOOLBAR, IW_CHROME_LEFT, 10,
	              show_chrome && iw_frame_chrome_wanted(IW_CHROME_TOOLBAR_MAIN), 0);
	iw_chrome_add(chrome, 1, app.ui.toolbar_edit, IW_CHROME_TOOLBAR, IW_CHROME_LEFT, 10,
	              show_chrome && iw_frame_chrome_wanted(IW_CHROME_TOOLBAR_EDIT), 0);
	iw_chrome_add(chrome, 1, app.ui.toolbar_print, IW_CHROME_TOOLBAR, IW_CHROME_LEFT, 10,
	              show_chrome && iw_frame_chrome_wanted(IW_CHROME_TOOLBAR_PRINT), 0);
	iw_chrome_add(chrome, iw_frame_address_row(client.right - client.left), app.ui.address_bar, IW_CHROME_COMBO,
	              IW_CHROME_STRETCH, 40, show_chrome && iw_frame_chrome_wanted(IW_CHROME_ADDRESS), 0);

	/* Hides the controls even in full screen, but does not reserve the empty chrome's padding above the picture. */
	const int32_t old_chrome_height = iw_frame_state.chrome_height;
	RECT rows = client;
	iw_chrome_layout(chrome, &rows);
	if (show_chrome) client = rows;
	iw_frame_state.chrome_height = client.top;
	if (iw_frame_state.chrome_height != old_chrome_height)
	{
		RECT dirty = {client.left, 0, client.right,
		              iw_frame_state.chrome_height > old_chrome_height ? iw_frame_state.chrome_height
		                                                               : old_chrome_height};
		InvalidateRect(main, &dirty, TRUE);
	}
	iw_modes_layout(&client);

	if (app.ui.content != NULL)
	{
		SetWindowPos(app.ui.content, NULL, client.left, client.top, client.right - client.left,
		             client.bottom - client.top, SWP_NOZORDER | SWP_NOACTIVATE);
	}
	iw_frame_layout_content();
}

void iw_frame_update_toolbars_shown(void)
{
	const bool show_status = !app.ui.full_screen;
	if (app.ui.status_bar != NULL) ShowWindow(app.ui.status_bar, show_status ? SW_SHOW : SW_HIDE);
	iw_status_update_visibility();
	iw_frame_update_layout(true);
}

void iw_frame_update_commands(void)
{
	iw_command_update_all();
}

void iw_frame_options_changed(void)
{
	iw_folder_workers_set_options(app.settings.defaults.walk_folders, app.settings.defaults.hidden);
	iw_style_set_palette(app.rel, app.settings.defaults.mood, app.settings.defaults.black_background);
	iw_status_options_changed();
	const iw_view_kind order[] = {IW_VIEW_NORMAL, IW_VIEW_PRINT, IW_VIEW_EDIT};
	for (size_t i = 0; i < sizeof order / sizeof order[0]; ++i)
	{
		iw_view* view = app.ui.views[order[i]];
		if (view != NULL && view->ops->on_options_changed != NULL) view->ops->on_options_changed(view);
	}
	if (app.ui.main != NULL) RedrawWindow(app.ui.main, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void iw_frame_on_idle(void)
{
	if (app.ui.main != NULL && IsWindowVisible(app.ui.main)) iw_frame_update_commands();
}

void iw_frame_track_popup(HMENU menu, UINT flags, int x, int y)
{
	iw_menu_track(app.ui.main, menu, flags, x, y);
}

void iw_frame_command(uint32_t id)
{
	SendMessageW(app.ui.main, WM_COMMAND, (WPARAM)id, 0);
}

/* The content host: the left pane, the splitter and the active view. ------------------------------------------------ */

static bool iw_frame_side_mode(void)
{
	return app.ui.mode == IW_MODE_FOLDERS || app.ui.mode == IW_MODE_SEARCH;
}

static void iw_frame_layout_content(void)
{
	HWND content = app.ui.content;
	if (content == NULL) return;
	RECT rc;
	GetClientRect(content, &rc);
	const int width = rc.right - rc.left;
	const int height = rc.bottom - rc.top;

	HWND side = app.ui.mode == IW_MODE_FOLDERS  ? app.ui.side_folders
	            : app.ui.mode == IW_MODE_SEARCH ? app.ui.side_search
	                                            : NULL;
	const bool side_shown = !app.ui.full_screen && iw_frame_side_mode() && side != NULL;
	if (app.ui.side_folders != NULL && app.ui.side_folders != side) ShowWindow(app.ui.side_folders, SW_HIDE);
	if (app.ui.side_search != NULL && app.ui.side_search != side) ShowWindow(app.ui.side_search, SW_HIDE);

	RECT root = {0, 0, width, height};
	if (side_shown)
	{
		const int bar = iw_splitter_bar_size(true);
		const int split = iw_splitter_bar_position(app.ui.split_position, width, bar);
		SetWindowPos(side, NULL, 0, 0, split, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
		if (app.ui.splitter != NULL)
		{
			SetWindowPos(app.ui.splitter, NULL, split, 0, bar, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
		}
		root.left = split + (app.ui.splitter != NULL ? bar : 0);
	}
	else if (app.ui.splitter != NULL)
	{
		ShowWindow(app.ui.splitter, SW_HIDE);
	}

	if (IsWindow(iw_frame_state.active_root))
	{
		SetWindowPos(iw_frame_state.active_root, NULL, root.left, root.top, root.right - root.left,
		             root.bottom - root.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	}
}

static LRESULT CALLBACK iw_frame_content_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_SIZE: iw_frame_layout_content(); return 0;

	/* The splitter reports its drag to the host it sits in: the position as the share of the width, and whether it ended. */
	case IW_WM_SPLIT_DRAG:
		app.ui.split_position = (int32_t)(wparam > IW_FRAME_SPLIT_MAX ? IW_FRAME_SPLIT_MAX : wparam);
		iw_frame_layout_content();
		return 0;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

void iw_frame_set_split_position(int32_t position)
{
	app.ui.split_position = position < 0 ? 0 : (position > IW_FRAME_SPLIT_MAX ? IW_FRAME_SPLIT_MAX : position);
	iw_frame_layout_content();
}

int32_t iw_frame_split_position(void)
{
	return app.ui.split_position;
}

void iw_frame_update_side_pane(void)
{
	if (app.ui.side_folders != NULL)
		ShowWindow(app.ui.side_folders, app.ui.mode == IW_MODE_FOLDERS ? SW_SHOW : SW_HIDE);
	if (app.ui.side_search != NULL) ShowWindow(app.ui.side_search, app.ui.mode == IW_MODE_SEARCH ? SW_SHOW : SW_HIDE);
	iw_frame_layout_content();
}

/* The worker messages. ---------------------------------------------------------------------------------------------- */

static void iw_frame_thumbnails_moved(bool working)
{
	iw_logo_set_working(working);
	iw_view* normal = app.ui.views[IW_VIEW_NORMAL];
	if (normal != NULL && normal->ops->thumbnails_changed != NULL) normal->ops->thumbnails_changed(normal);
	iw_view* print = app.ui.views[IW_VIEW_PRINT];
	if (print != NULL && print == app.ui.active && print->ops->thumbnails_changed != NULL)
		print->ops->thumbnails_changed(print);
	iw_frame_update_select_status();
}

/* The viewer's completion: the picture is shown when its generation is still the current one. Either way the next request
   of the walk is arranged (the rule "completion handlers always arrange the next request"), and the completed request is
   freed here, as the message's owner. */
static void iw_frame_load_complete(uint32_t generation, iw_load_request* request)
{
	if (request == NULL) return;
	if (generation == iw_loader_generation())
	{
		if (!request->upgrade && !request->stopped) iw_frame_set_status_id(IDS_READY);
		iw_item item;
		if (request->select_item && request->loaded && !request->stopped && request->item >= 0 &&
		    iw_folder_item(&app.folder, (size_t)request->item, &item) && iw_wstring_eq_ci(item.path, request->path))
		{
			iw_folder_select(&app.folder, request->item, 0);
			iw_folder_pane_on_selection_changed();
			iw_image_pane_on_selection_changed();
			iw_frame_update_select_status();
		}
		iw_view* normal = app.ui.views[IW_VIEW_NORMAL];
		if (normal != NULL && normal->ops->image_loaded != NULL) normal->ops->image_loaded(normal, request);
	}
	iw_load_request* next = iw_loader_next(request);
	if (next != NULL) iw_loader_show(next);
	iw_load_request_free(request);
}

static void iw_frame_worker_message(UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case IW_WM_THUMBNAILING:
		if (iw_folder_is_searching(&app.folder)) return;
		iw_frame_thumbnails_moved(true);
		return;

	case IW_WM_THUMBNAILING_COMPLETE:
		if (iw_folder_is_searching(&app.folder)) return;
		iw_frame_thumbnails_moved(false);
		return;

	case IW_WM_SEARCHING:
		if (!iw_folder_search_current(&app.folder, (uint32_t)wparam)) return;
		iw_frame_thumbnails_moved(true);
		return;

	case IW_WM_SEARCHING_COMPLETE:
		if (!iw_folder_search_current(&app.folder, (uint32_t)wparam)) return;
		iw_frame_thumbnails_moved(false);
		iw_frame_set_status_id(IDS_READY);
		return;

	case IW_WM_SEARCHING_FOLDER:
	{
		if (!iw_folder_search_current(&app.folder, (uint32_t)wparam)) return;
		iw_view* normal = app.ui.views[IW_VIEW_NORMAL];
		if (normal != NULL && normal->ops->thumbnails_changed != NULL) normal->ops->thumbnails_changed(normal);
		const iw_wstring folder = iw_folder_search_folder(&app.folder);
		if (folder.len > 0) iw_frame_status_format(IDS_STATUS_SEARCHINGFOLDER, folder);
		else iw_frame_set_status_id(IDS_READY);
		return;
	}

	case IW_WM_LOAD_COMPLETE: iw_frame_load_complete((uint32_t)wparam, (iw_load_request*)lparam); return;

	case IW_WM_CONTEXT_SWITCH:
	{
		const iw_ui_call* call = (const iw_ui_call*)lparam;
		if (call != NULL && call->run != NULL) call->run(call->ctx);
		return;
	}
	}
}

void iw_ui_post_call(const iw_ui_call* call)
{
	iw_post_to_ui(app.ui.main, IW_WM_CONTEXT_SWITCH, 0, (LPARAM)call);
}

void iw_ui_post_completion(UINT message, WPARAM wparam, LPARAM lparam)
{
	if (iw_post_to_ui(app.ui.main, message, wparam, lparam)) return;
	/* A completion that cannot be posted is the poster's to free, as the legacy's loader freed it. */
	if (message == IW_WM_LOAD_COMPLETE) iw_load_request_free((iw_load_request*)lparam);
}

/* The toolbars' drop-downs: the favourites, the search, tag and view menus. ----------------------------------------- */

/* The favourite menus of the toolbar drop-downs: copy to, move to and go to a favourite folder. */
typedef enum iw_frame_menu_kind
{
	IW_FRAME_MENU_COPY,
	IW_FRAME_MENU_MOVE,
	IW_FRAME_MENU_GOTO
} iw_frame_menu_kind;

static HMENU iw_frame_favourite_menu(iw_frame_menu_kind kind)
{
	HMENU menu = CreatePopupMenu();
	if (menu == NULL) return NULL;
	const iw_wstring_list* list = &app.settings.favourites;
	if (list->count == 0)
	{
		AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"");
		return menu;
	}
	for (size_t i = 0; i < list->count && i < 100; ++i)
	{
		const UINT base = kind == IW_FRAME_MENU_MOVE   ? IW_MOVETO_FIRST
		                  : kind == IW_FRAME_MENU_GOTO ? IW_GOTO_FIRST
		                                               : IW_COPYTO_FIRST;
		const UINT id = base + (UINT)i;
		const iw_wstring text = list->p[i];
		wchar_t buffer[IW_FRAME_FAVOURITE_TEXT];
		const size_t n = text.len < IW_FRAME_FAVOURITE_TEXT - 1 ? text.len : IW_FRAME_FAVOURITE_TEXT - 1;
		memcpy(buffer, text.p, n * sizeof(wchar_t));
		buffer[n] = L'\0';
		AppendMenuW(menu, MF_STRING, id, buffer);
	}
	return menu;
}

static void iw_frame_track_from_bar(HMENU menu, const RECT* at)
{
	if (menu == NULL) return;
	iw_menu_track(app.ui.main, menu, TPM_LEFTALIGN | TPM_RIGHTBUTTON, at->left, at->bottom);
	DestroyMenu(menu);
}

static LRESULT iw_frame_toolbar_dropdown(const NMTOOLBAR* tb)
{
	const HWND toolbar = tb->hdr.hwndFrom;
	const int index = (int)SendMessageW(toolbar, TB_COMMANDTOINDEX, (WPARAM)tb->iItem, 0);
	RECT at = {0, 0, 0, 0};
	if (index < 0 || !SendMessageW(toolbar, TB_GETRECT, (WPARAM)index, (LPARAM)&at)) return TBDDRET_DEFAULT;
	MapWindowPoints(toolbar, NULL, (POINT*)&at, 2);

	switch (tb->iItem)
	{
	case ID_FILE_COPYTO: iw_frame_track_from_bar(iw_frame_favourite_menu(IW_FRAME_MENU_COPY), &at); break;
	case ID_FILE_MOVETO: iw_frame_track_from_bar(iw_frame_favourite_menu(IW_FRAME_MENU_MOVE), &at); break;
	case ID_FILE_GOTO: iw_frame_track_from_bar(iw_frame_favourite_menu(IW_FRAME_MENU_GOTO), &at); break;
	case ID_SEARCH:
	case ID_TAG:
	case ID_THUMBNAILS:
	case ID_VIEW_ARRANGEICONS:
	case ID_BROWSE_BACK:
	case ID_BROWSE_FORWARD:
		/* The history lists and the popups of IDR_POPUPS: the popups are the menus IDR_POPUPS holds, by index. */
		{
			const UINT sub = tb->iItem == ID_SEARCH              ? 3
			                 : tb->iItem == ID_TAG               ? 4
			                 : tb->iItem == ID_THUMBNAILS        ? 0
			                 : tb->iItem == ID_VIEW_ARRANGEICONS ? 1
			                                                     : (UINT)UINT_MAX;
			if (sub == UINT_MAX) break;
			HMENU holder = LoadMenuW(app.ui.instance, MAKEINTRESOURCEW(IDR_POPUPS));
			HMENU popup = holder != NULL ? GetSubMenu(holder, (int)sub) : NULL;
			if (popup != NULL) iw_menu_track(app.ui.main, popup, TPM_LEFTALIGN | TPM_RIGHTBUTTON, at.left, at.bottom);
			if (holder != NULL) DestroyMenu(holder);
			break;
		}
	default: break;
	}
	return TBDDRET_DEFAULT;
}

/* The frame's window procedure. -------------------------------------------------------------------------------------- */

void iw_frame_paint_chrome_background(HWND child, HDC dc)
{
	const iw_colours* colours = iw_style_colours();
	RECT client;
	GetClientRect(child, &client);
	if (app.rel->chrome == IW_CHROME_BLACK_SKIN && app.ui.main != NULL && iw_frame_state.chrome_height > 0)
	{
		RECT frame_rc;
		GetClientRect(app.ui.main, &frame_rc);
		RECT chrome = {frame_rc.left, frame_rc.top, frame_rc.right, frame_rc.top + iw_frame_state.chrome_height};
		if (child != app.ui.main) MapWindowPoints(app.ui.main, child, (POINT*)&chrome, 2);
		if (chrome.bottom < client.bottom)
		{
			HBRUSH fill = CreateSolidBrush(colours->window);
			FillRect(dc, &client, fill);
			DeleteObject(fill);
		}
		if (!IsRectEmpty(&chrome))
		{
			iw_skin_draw_gradient(dc, &chrome, iw_style_emphasize(colours->window, 64), colours->window);
		}
		return;
	}
	HBRUSH brush = CreateSolidBrush(colours->menu_background);
	FillRect(dc, &client, brush);
	DeleteObject(brush);
}

static void iw_frame_erase(HWND hwnd, HDC dc)
{
	RECT rc;
	GetClientRect(hwnd, &rc);
	const iw_colours* colours = iw_style_colours();
	RECT chrome = {rc.left, rc.top, rc.right, rc.top + iw_frame_state.chrome_height};
	if (!IsRectEmpty(&chrome))
	{
		if (app.rel->chrome == IW_CHROME_BLACK_SKIN)
		{
			iw_skin_draw_gradient(dc, &chrome, iw_style_emphasize(colours->window, 64), colours->window);
		}
		else
		{
			HBRUSH brush = CreateSolidBrush(colours->menu_background);
			FillRect(dc, &chrome, brush);
			DeleteObject(brush);
		}
	}
	if (chrome.bottom < rc.bottom)
	{
		RECT rest = {rc.left, chrome.bottom, rc.right, rc.bottom};
		HBRUSH brush = CreateSolidBrush(colours->window);
		FillRect(dc, &rest, brush);
		DeleteObject(brush);
	}
}

static bool iw_frame_custom_draw(const NMHDR* header, LRESULT* out)
{
	const bool main_bar = header->hwndFrom == app.ui.toolbar_main || header->hwndFrom == app.ui.toolbar_edit ||
	                      header->hwndFrom == app.ui.toolbar_print;
	const bool folder_bar = !main_bar && header->idFrom == IW_FOLDER_ID_VIEWBAR;
	if (!main_bar && !folder_bar) return false;

	const NMCUSTOMDRAW* cd = (const NMCUSTOMDRAW*)header;
	if (cd->dwDrawStage == CDDS_PREPAINT)
	{
		*out = CDRF_NOTIFYITEMDRAW;
		return true;
	}
	if (cd->dwDrawStage == CDDS_ITEMPREPAINT)
	{
		const HIMAGELIST images = (HIMAGELIST)SendMessageW(header->hwndFrom, TB_GETIMAGELIST, 0, 0);
		const int32_t glyph = iw_ui_px(main_bar ? 16 : 8);
		iw_skin_draw_button((NMTBCUSTOMDRAW*)header, images, glyph, glyph, main_bar);
		*out = CDRF_SKIPDEFAULT;
		return true;
	}
	return false;
}

static bool iw_frame_setup(HWND hwnd)
{
	app.ui.main = hwnd;
	app.ui.dpi = iw_dpi_window(hwnd);
	iw_style_set_dpi(hwnd, app.ui.dpi);
	app.text_extent = iw_style_text_extent();
	iw_frame_load_settings();

	/* The workers' locks and queue, and the folder's lock, exist before the first command state is asked: it reads the folder
	   under its lock. The threads start at the end, once the window is whole. */
	if (!iw_workers_init(&app.workers, &app.log)) return false;
	iw_folder_init(&app.folder);

	if (!iw_menu_create(hwnd, &app.ui.command_bar)) return false;
	HWND toolbars[IW_TOOLBAR_COUNT];
	if (!iw_toolbar_create(hwnd, toolbars)) return false;
	app.ui.toolbar_main = toolbars[IW_TOOLBAR_MAIN];
	app.ui.toolbar_edit = toolbars[IW_TOOLBAR_EDIT];
	app.ui.toolbar_print = toolbars[IW_TOOLBAR_PRINT];
	iw_toolbar_set_dpi();
	if (!iw_logo_create(hwnd, &app.ui.logo)) return false;

	app.ui.content = CreateWindowExW(0, IW_CLASS_CONTENT, NULL,
	                                 WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_VISIBLE, 0, 0, 0, 0, hwnd, NULL,
	                                 app.ui.instance, NULL);
	if (app.ui.content == NULL) return false;

	/* The dialogs claim the commands they answer before the release's attach entries run (iw_dlg.h). */
	if (!iw_dlg_claim_commands()) return false;

	/* The release's attach entries, in the order iw_release_ops.h gives. A failure is a start-up failure. */
	const iw_release_ops* ops = &app.rel->ops;
	const iw_attach_fn attach[] = {ops->chrome,       ops->status_bar,    ops->address_bar,    ops->splitter,
	                               ops->side_folders, ops->side_search,   ops->normal_view,    ops->edit_view,
	                               ops->print_view,   ops->mode_selector, ops->favourites_bar, ops->image_controls,
	                               ops->info_panel,   ops->mood_controls};
	for (size_t i = 0; i < sizeof attach / sizeof attach[0]; ++i)
	{
		if (attach[i] != NULL && attach[i](hwnd) != IW_OK)
		{
			iw_log_error(&app.log, IW_WSTR("A window of the release failed to start"));
			return false;
		}
	}

	for (int kind = 0; kind < IW_VIEW_COUNT; ++kind)
	{
		iw_view* view = app.ui.views[kind];
		if (view != NULL && view->ops->load_settings != NULL) view->ops->load_settings(view);
	}

	iw_frame_update_side_pane();
	iw_frame_set_view_to(app.ui.views[IW_VIEW_NORMAL]);

	app.ui.exiting = false;
	SetTimer(hwnd, IW_FRAME_TIMER_ID, IW_FRAME_TIMER_MS, NULL);

	if (!iw_loader_prepare()) return false;
	if (!iw_folder_workers_start()) return false;

	return true;
}

static LRESULT CALLBACK iw_frame_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_CREATE: return iw_frame_setup(hwnd) ? 0 : -1;

	case WM_DESTROY:
		if (IsWindow(hwnd)) KillTimer(hwnd, IW_FRAME_TIMER_ID);
		/* A test's window is not the program's: it leaves the settings and the message queue as it found them. */
		if (!app.testing)
		{
			iw_frame_save_settings(hwnd);
			/* A screenshot run's exit code is the screenshot's result, as the legacy posted it. */
			PostQuitMessage(iw_screenshot_result(0));
		}
		app.ui.main = NULL;
		return 0;

	/* Windows may end without destroying the frame: the settings are saved now, as 1.0 saved them. */
	case WM_ENDSESSION:
		if (wparam && !app.testing && app.ui.main != NULL)
		{
			iw_frame_save_settings(hwnd);
			iw_settings_save(&app.settings);
		}
		return 0;

	case WM_CLOSE:
	{
		iw_view* view = app.ui.active;
		if (view != NULL && view->ops->query_leave != NULL && !view->ops->query_leave(view)) return 0;
		iw_progress progress;
		memset(&progress, 0, sizeof progress);
		if (!iw_doc_can_replace(&app.doc, hwnd, &app.settings.codec, progress)) return 0;
		break;
	}

	case WM_SIZE: iw_frame_update_layout(true); return 0;
	case WM_ENTERSIZEMOVE: iw_image_pane_live_resize(true); return 0;
	case WM_EXITSIZEMOVE: iw_image_pane_live_resize(false); return 0;
	case IW_WM_DPICHANGED:
		if (LOWORD(wparam) != 0)
		{
			app.ui.dpi = LOWORD(wparam);
			iw_style_set_dpi(hwnd, app.ui.dpi);
			app.text_extent = iw_style_text_extent();
			iw_toolbar_set_dpi();
			iw_status_set_dpi();
			iw_folder_pane_set_dpi();
			iw_image_pane_set_dpi();
			iw_logo_set_dpi();
			RECT bounds = *(const RECT*)lparam;
			if (app.ui.full_screen)
			{
				MONITORINFO monitor = {.cbSize = sizeof monitor};
				if (GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &monitor))
					bounds = app.ui.full_screen_rect = monitor.rcMonitor;
			}
			if (!iw_dpi_place_window(hwnd, &bounds))
				iw_log_warn(&app.log, IW_WSTR("Could not resize the frame for the monitor DPI"));
			SetWindowPos(hwnd, NULL, 0, 0, 0, 0,
			             SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
			iw_frame_update_layout(true);
			RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
		}
		return 0;

	case WM_SETTINGCHANGE: iw_frame_options_changed(); return 0;

	case WM_GETMINMAXINFO:
	{
		MINMAXINFO* info = (MINMAXINFO*)lparam;
		if (app.ui.full_screen && !IsRectEmpty(&app.ui.full_screen_rect))
		{
			const int width = app.ui.full_screen_rect.right - app.ui.full_screen_rect.left;
			const int height = app.ui.full_screen_rect.bottom - app.ui.full_screen_rect.top;
			info->ptMaxPosition.x = 0;
			info->ptMaxPosition.y = 0;
			info->ptMaxSize.x = width;
			info->ptMaxSize.y = height;
			info->ptMaxTrackSize.x = width;
			info->ptMaxTrackSize.y = height;
			return 0;
		}
		break;
	}

	case WM_TIMER:
		if (IsWindowVisible(hwnd))
		{
			iw_logo_tick();
			iw_view* view = app.ui.active;
			if (view != NULL && view->ops->on_timer != NULL) view->ops->on_timer(view);
		}
		return 0;

	case WM_ERASEBKGND: iw_frame_erase(hwnd, (HDC)wparam); return 1;

	case WM_PAINT:
	{
		PAINTSTRUCT ps;
		BeginPaint(hwnd, &ps);
		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_COMMAND:
		if (iw_command_invoke(LOWORD(wparam))) return 0;
		break;

	case WM_NOTIFY:
	{
		const NMHDR* header = (const NMHDR*)lparam;
		if (header->code == NM_CUSTOMDRAW && app.rel->chrome == IW_CHROME_BLACK_SKIN)
		{
			LRESULT custom = 0;
			if (iw_frame_custom_draw(header, &custom)) return custom;
		}
		if (header->code == TBN_DROPDOWN) return iw_frame_toolbar_dropdown((const NMTOOLBAR*)header);
		if (iw_toolbar_notify(header)) return 0;
		break;
	}

	case WM_MEASUREITEM:
		if (iw_menu_measure((MEASUREITEMSTRUCT*)lparam)) return TRUE;
		break;

	case WM_DRAWITEM:
		if (iw_menu_draw((DRAWITEMSTRUCT*)lparam)) return TRUE;
		break;

	case WM_INITMENUPOPUP: iw_menu_popup_opened((HMENU)wparam); break;

	case WM_UNINITMENUPOPUP: iw_menu_popup_closed((HMENU)wparam); break;

	case WM_MENUSELECT: iw_menu_selected(HIWORD(wparam)); break;

	case WM_NEXTMENU:
		if (iw_menu_next(wparam, (MDINEXTMENU*)lparam)) return 0;
		break;

	case IW_WM_CONTEXT_SWITCH:
	case IW_WM_THUMBNAILING:
	case IW_WM_THUMBNAILING_COMPLETE:
	case IW_WM_SEARCHING:
	case IW_WM_SEARCHING_COMPLETE:
	case IW_WM_SEARCHING_FOLDER:
	case IW_WM_LOAD_COMPLETE: iw_frame_worker_message(message, wparam, lparam); return 0;

	default: break;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

static bool iw_frame_register_classes(void)
{
	if (iw_frame_state.classes_registered) return true;
	WNDCLASSEXW frame;
	memset(&frame, 0, sizeof frame);
	frame.cbSize = sizeof frame;
	frame.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
	frame.lpfnWndProc = iw_frame_proc;
	frame.hInstance = app.ui.instance;
	frame.hIcon = LoadIconW(app.ui.instance, MAKEINTRESOURCEW(IDR_MAINFRAME));
	frame.hIconSm = frame.hIcon;
	frame.hCursor = LoadCursorW(NULL, IDC_ARROW);
	frame.hbrBackground = (HBRUSH)(UINT_PTR)(COLOR_WINDOW + 1);
	frame.lpszClassName = IW_CLASS_FRAME;

	WNDCLASSEXW content;
	memset(&content, 0, sizeof content);
	content.cbSize = sizeof content;
	content.style = CS_HREDRAW | CS_VREDRAW;
	content.lpfnWndProc = iw_frame_content_proc;
	content.hInstance = app.ui.instance;
	content.hCursor = LoadCursorW(NULL, IDC_ARROW);
	content.hbrBackground = (HBRUSH)(UINT_PTR)(COLOR_WINDOW + 1);
	content.lpszClassName = IW_CLASS_CONTENT;

	if (RegisterClassExW(&frame) == 0 || RegisterClassExW(&content) == 0) return false;
	iw_frame_state.classes_registered = true;
	return true;
}

iw_status iw_frame_create(const iw_args* args)
{
	if (app.ui.main != NULL || !iw_frame_register_classes()) return IW_FAILED;

	/* The screenshot run shows its window without activating it, as the legacy did. A test run keeps the window hidden. */
	int show = args->mode == IW_RUN_SCREENSHOT ? SW_SHOWNOACTIVATE : SW_SHOWDEFAULT;
	if (app.testing) show = SW_HIDE;

	int screen_width = 0;
	int screen_height = 0;
	iw_frame_screen_size(&screen_width, &screen_height);
	WINDOWPLACEMENT placement;
	const bool has_saved = app.settings.placement.length == sizeof(WINDOWPLACEMENT);
	const bool saved_rect = iw_frame_plan_placement(&app.settings.placement, has_saved, show, screen_width,
	                                                screen_height, &placement);
	if (saved_rect) iw_frame_onto_monitor(&placement);
	if (app.testing) placement.showCmd = SW_HIDE;

	const RECT rect = saved_rect ? placement.rcNormalPosition : (RECT){0, 0, 0, 0};
	HWND hwnd = CreateWindowExW(WS_EX_WINDOWEDGE, IW_CLASS_FRAME, L"ImageWalker", IW_FRAME_STYLE,
	                            saved_rect ? rect.left : CW_USEDEFAULT, saved_rect ? rect.top : CW_USEDEFAULT,
	                            saved_rect ? rect.right - rect.left : CW_USEDEFAULT,
	                            saved_rect ? rect.bottom - rect.top : CW_USEDEFAULT, NULL, NULL, app.ui.instance, NULL);
	if (hwnd == NULL || app.ui.create_failed)
	{
		if (hwnd != NULL) DestroyWindow(hwnd);
		app.ui.create_failed = true;
		return IW_FAILED;
	}

	/* A test run keeps the frame where its placement puts it, so the placement and full-screen checks see real monitor
	   coordinates; the harness would otherwise move every top-level window off the desktop. */
	if (app.testing) (void)iw_test_preserve_geometry(hwnd);
	if (saved_rect) SetWindowPlacement(hwnd, &placement);
	else ShowWindow(hwnd, show);

	if (args->mode == IW_RUN_SCREENSHOT && !iw_screenshot_arm(hwnd, args->screenshot))
	{
		DestroyWindow(hwnd);
		return IW_FAILED;
	}

	iw_log_info(&app.log, IW_WSTR("Main window created"));
	if (!app.testing) iw_frame_open_startup(args);
	return IW_OK;
}

void iw_frame_destroy(void)
{
	if (app.ui.main != NULL && IsWindow(app.ui.main)) DestroyWindow(app.ui.main);
	app.ui.main = NULL;
	iw_frame_state.active_root = NULL;
	iw_menu_free();
	iw_toolbar_free();
	iw_logo_free();
	app.ui.command_bar = NULL;
	app.ui.logo = NULL;
	app.ui.toolbar_main = NULL;
	app.ui.toolbar_edit = NULL;
	app.ui.toolbar_print = NULL;
	app.ui.content = NULL;
	app.ui.active = NULL;
}
