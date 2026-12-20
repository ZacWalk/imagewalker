/* The main window: its class and messages, the toolbar, the address bar, the status bar with the thumbnail slider, the
   splitter between the two panes, the layout, the full-screen mode and the accelerators. */

#include "iw_app.h"
#include "resource.h"

#include <shellapi.h>

static const char kSection[] = "Default";
static const char kSplitKey[] = "Preview Window Width";
static const char kAddressKey[] = "Show Address";
static const char kToolBarKey[] = "Show Toolbar";
static const char kStatusKey[] = "Show Status Bar";
static const char kPlacement[] = "Window";

enum
{
	kGlyphBack = 0,
	kGlyphForward = 1,
	kGlyphParent = 16,
	kStatusImage = 1,
	kStatusItems = 2,
	kStatusPartCount = 4,
	kButtonCount = 3,
	kSortCount = 4,
	kThumbnailMin = 64,  /* CThumbnailGrid::minEdge */
	kThumbnailMax = 256, /* CThumbnailGrid::maxEdge */
	kThumbnailTrackWidth = 144,
	kTipUnits = 80, /* the szText of a NMTTDISPINFOW */
};

/* The toolbar's image lists: the toolbar does not destroy them, so the frame does when its window is gone. */
static HIMAGELIST toolbar_cold;
static HIMAGELIST toolbar_hot;

static int32_t i32_max(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static int32_t i32_min(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

/* std::clamp for the ranges this window uses. */
static int32_t i32_clamp(int32_t value, int32_t low, int32_t high)
{
	return value < low ? low : (value > high ? high : value);
}

static int32_t rect_width(const RECT* r)
{
	return r->right - r->left;
}

static int32_t rect_height(const RECT* r)
{
	return r->bottom - r->top;
}

static bool has_style(HWND window, DWORD style)
{
	return ((DWORD)GetWindowLongPtrW(window, GWL_STYLE) & style) != 0;
}

static bool needs_place(HWND child, RECT bounds)
{
	RECT current;
	if (!GetWindowRect(child, &current) || !has_style(child, WS_VISIBLE)) return true;
	MapWindowPoints(NULL, GetParent(child), (POINT*)&current, 2);
	return !EqualRect(&current, &bounds);
}

/* Puts child at bounds, in its parent's client coordinates, and shows it, unless it is already there. */
static void place(HWND child, RECT bounds)
{
	if (needs_place(child, bounds))
		SetWindowPos(child, NULL, bounds.left, bounds.top, rect_width(&bounds), rect_height(&bounds),
		             SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void place_panes(RECT image, RECT items)
{
	const HWND panes[] = {iw_app.image.view.hwnd, iw_app.items.view.hwnd};
	const RECT bounds[] = {image, items};
	const bool move[] = {needs_place(panes[0], image), needs_place(panes[1], items)};
	if (!move[0] && !move[1]) return;

	/* Both layouts change together, and neither pane can reuse pixels from its old layout. */
	const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS;
	HDWP batch = BeginDeferWindowPos(ARRAYSIZE(panes));
	for (size_t i = 0; batch != NULL && i < ARRAYSIZE(panes); ++i)
	{
		if (move[i])
			batch = DeferWindowPos(batch, panes[i], NULL, bounds[i].left, bounds[i].top, rect_width(&bounds[i]),
			                       rect_height(&bounds[i]), flags);
	}
	if (batch != NULL && EndDeferWindowPos(batch)) return;
	iw_log_last_error(IW_STR("Resize the panes together"));
	for (size_t i = 0; i < ARRAYSIZE(panes); ++i)
	{
		if (move[i] && !SetWindowPos(panes[i], NULL, bounds[i].left, bounds[i].top, rect_width(&bounds[i]),
		                             rect_height(&bounds[i]), flags))
			iw_log_last_error(IW_STR("Resize a pane"));
	}
}

/* A string-table entry as UTF-8 in the scratch arena, as CText::LoadString reads it; empty when there is none. */
static iw_string resource_text(UINT id)
{
	const wchar_t* text = NULL;
	/* A zero count makes LoadStringW point at the resource's own characters rather than copy them. */
	const int32_t count = LoadStringW(GetModuleHandleW(NULL), id, (LPWSTR)&text, 0);
	if (count <= 0) return IW_STR("");
	const iw_string utf8 = iw_text_utf8_arena(&iw_app.scratch, text, (size_t)count);
	return utf8.p != NULL ? utf8 : IW_STR("");
}

static void set_status_text(int32_t pane, UINT flags, iw_string text)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice wide = iw_text_wide_arena(&iw_app.scratch, text);
	SendMessageW(iw_app.frame.status_bar, SB_SETTEXTW, (WPARAM)(pane | flags), (LPARAM)wide.p);
	iw_arena_restore(&iw_app.scratch, mark);
}

/* The items text follows two tabs (MainFrm's UpdateStatus). */
static void set_items_status(iw_string items)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_string_buf text = iw_string_buf_make(iw_arena_bytes(&iw_app.scratch, items.len + 3));
	iw_string_buf_add(&text, IW_STR("\t\t"));
	iw_string_buf_add(&text, items);
	set_status_text(kStatusItems, SBT_NOBORDERS, iw_string_buf_text(&text));
	iw_arena_restore(&iw_app.scratch, mark);
}

static void set_frame_title(iw_string name)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_string title = resource_text(IDR_MAINFRAME);
	iw_string text = title;
	if (name.len != 0)
	{
		iw_string_buf joined = iw_string_buf_make(iw_arena_bytes(&iw_app.scratch, name.len + title.len + 4));
		iw_string_buf_add(&joined, name);
		iw_string_buf_add(&joined, IW_STR(" - "));
		iw_string_buf_add(&joined, title);
		text = iw_string_buf_text(&joined);
	}
	const iw_wslice wide = iw_text_wide_arena(&iw_app.scratch, text);
	SetWindowTextW(iw_app.frame.hwnd, wide.p);
	iw_arena_restore(&iw_app.scratch, mark);
}

static void enable_menu_item(HMENU menu, UINT id, bool enabled)
{
	EnableMenuItem(menu, id, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
}

static void check_menu_item(HMENU menu, UINT id, bool checked)
{
	CheckMenuItem(menu, id, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
}

static void navigate(const iw_item* item)
{
	iw_items_navigate(item);
	SetFocus(iw_app.items.view.hwnd);
}

static void release_frame_resources(void)
{
	iw_address_state* address = &iw_app.frame.address;
	for (size_t i = 0; i < address->count; ++i) iw_item_free(&address->items[i]);
	address->count = 0;
	if (toolbar_cold != NULL) ImageList_Destroy(toolbar_cold);
	if (toolbar_hot != NULL) ImageList_Destroy(toolbar_hot);
	toolbar_cold = NULL;
	toolbar_hot = NULL;
	if (iw_app.frame.font != NULL) DeleteObject(iw_app.frame.font);
	iw_app.frame.font = NULL;
	iw_app.frame.dpi = 0;
}

static void frame_chrome_dpi(void)
{
	iw_frame_state* frame = &iw_app.frame;
	const HINSTANCE module = GetModuleHandleW(NULL);
	const int32_t size = iw_ui_px(22);
	const COLORREF mask = RGB(255, 0, 255);
	HIMAGELIST cold = iw_dpi_glyph_strip(module, IDB_BAR_COLD, 22, size, mask);
	HIMAGELIST hot = iw_dpi_glyph_strip(module, IDB_BAR_HOT, 22, size, mask);
	if (cold != NULL && hot != NULL)
	{
		SendMessageW(frame->tool_bar, TB_SETIMAGELIST, 0, (LPARAM)cold);
		SendMessageW(frame->tool_bar, TB_SETHOTIMAGELIST, 0, (LPARAM)hot);
		if (toolbar_cold != NULL) ImageList_Destroy(toolbar_cold);
		if (toolbar_hot != NULL) ImageList_Destroy(toolbar_hot);
		toolbar_cold = cold;
		toolbar_hot = hot;
	}
	else
	{
		if (cold != NULL) ImageList_Destroy(cold);
		if (hot != NULL) ImageList_Destroy(hot);
		iw_log_write(IW_LOG_WARN, IW_STR("Could not scale the main toolbar glyphs"));
	}
	SendMessageW(frame->tool_bar, TB_SETBITMAPSIZE, 0, MAKELPARAM(size, size));
	SendMessageW(frame->tool_bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(iw_ui_px(30), iw_ui_px(26)));
	SendMessageW(frame->status_bar, SB_SETMINHEIGHT, (WPARAM)(iw_dpi_metric(SM_CYHSCROLL, frame->dpi) + iw_ui_px(2)),
	             0);
	const LOGFONTW logfont = iw_dpi_logfont(frame->dpi, SPI_GETNONCLIENTMETRICS);
	HFONT font = CreateFontIndirectW(&logfont);
	if (font != NULL)
	{
		HFONT old = frame->font;
		frame->font = font;
		SendMessageW(frame->address.combo, WM_SETFONT, (WPARAM)font, TRUE);
		SendMessageW(frame->status_bar, WM_SETFONT, (WPARAM)font, TRUE);
		SendMessageW(iw_app.image.edit_scale, WM_SETFONT, (WPARAM)font, TRUE);
		if (old != NULL) DeleteObject(old);
	}
}

static void update_layout(void);

static void layout_status_bar(RECT client)
{
	const int32_t client_height = rect_height(&client);
	const UINT dpi = iw_app.frame.dpi;
	const int32_t right = i32_max(0, rect_width(&client) - iw_dpi_metric(SM_CXVSCROLL, dpi) - iw_ui_px(6));
	const int32_t width = i32_min(iw_ui_px(kThumbnailTrackWidth), i32_max(0, (right - iw_ui_px(320)) / 2));
	RECT slider = {0, 0, 0, 0};
	if (width >= iw_ui_px(64) && client_height > 0)
	{
		const int32_t height = i32_min(client_height, iw_dpi_metric(SM_CYHSCROLL, dpi));
		const int32_t top = (client_height - height) / 2;
		SetRect(&slider, right - width, top, right, top + height);
	}
	if (!EqualRect(&slider, &iw_app.frame.thumbnail_slider_bounds))
	{
		iw_app.frame.thumbnail_slider_bounds = slider;
		if (IsRectEmpty(&slider)) ShowWindow(iw_app.frame.thumbnail_slider, SW_HIDE);
		else place(iw_app.frame.thumbnail_slider, slider);
	}

	const int32_t items_end = IsRectEmpty(&slider) ? right : slider.left - iw_ui_px(8);
	const int32_t controls_end = iw_image_layout_footer((RECT){0, 0, items_end, client_height});
	const int32_t image_end = items_end - i32_min(iw_ui_px(190), (items_end - controls_end) * 2 / 3);
	const int32_t parts[kStatusPartCount] = {controls_end, image_end, items_end, -1};
	if (memcmp(parts, iw_app.frame.status_parts, sizeof parts) != 0)
	{
		memcpy(iw_app.frame.status_parts, parts, sizeof parts);
		SendMessageW(iw_app.frame.status_bar, SB_SETPARTS, kStatusPartCount, (LPARAM)iw_app.frame.status_parts);
	}
}

static void update_layout(void)
{
	if (!iw_app.frame.ready) return;
	const HWND window = iw_app.frame.hwnd;
	RECT client;
	GetClientRect(window, &client);
	if (iw_app.frame.fullscreen)
	{
		SetRectEmpty(&iw_app.frame.splitter_bounds);
		ShowWindow(iw_app.frame.tool_bar, SW_HIDE);
		ShowWindow(iw_app.frame.address.combo, SW_HIDE);
		ShowWindow(iw_app.frame.status_bar, SW_HIDE);
		ShowWindow(iw_app.items.view.hwnd, SW_HIDE);
		place(iw_app.image.view.hwnd, client);
		return;
	}
	if (iw_app.frame.show_status_bar)
	{
		if (!has_style(iw_app.frame.status_bar, WS_VISIBLE)) ShowWindow(iw_app.frame.status_bar, SW_SHOWNA);
		SendMessageW(iw_app.frame.status_bar, WM_SIZE, 0, 0);
		RECT bar;
		GetClientRect(iw_app.frame.status_bar, &bar);
		client.bottom = i32_max(0, client.bottom - rect_height(&bar));
		layout_status_bar(bar);
	}

	RECT tools = {0, 0, 0, iw_ui_px(26)};
	const int32_t buttons = (int32_t)SendMessageW(iw_app.frame.tool_bar, TB_BUTTONCOUNT, 0, 0);
	if (buttons > 0) SendMessageW(iw_app.frame.tool_bar, TB_GETITEMRECT, (WPARAM)(buttons - 1), (LPARAM)&tools);
	const int32_t tool_width = tools.right + iw_ui_px(4);
	const int32_t client_width = rect_width(&client);
	const bool show_tools = iw_app.frame.show_toolbar &&
	                        (!iw_app.frame.show_address || client_width >= tool_width + iw_ui_px(85));
	int32_t row_height = 0;
	if (show_tools)
	{
		row_height = i32_max(tools.bottom + iw_ui_px(2), iw_ui_px(28));
		place(iw_app.frame.tool_bar, (RECT){0, 0, i32_min(tool_width, client_width), row_height});
	}
	else ShowWindow(iw_app.frame.tool_bar, SW_HIDE);

	HWND combo = iw_app.frame.address.combo;
	if (iw_app.frame.show_address)
	{
		const int32_t address_left = show_tools ? tool_width : iw_ui_px(3);
		const int32_t edit_height = (int32_t)SendMessageW(combo, CB_GETITEMHEIGHT, (WPARAM)(-1), 0);
		row_height = i32_max(row_height, edit_height + iw_ui_px(10));
		/* The height includes the dropdown, not just the visible field. */
		RECT current;
		GetWindowRect(combo, &current);
		MapWindowPoints(NULL, window, (POINT*)&current, 2);
		const int32_t right = i32_max(address_left, client_width - iw_ui_px(3));
		const int32_t top = iw_ui_px(2);
		if (current.left != address_left || current.top != top || current.right != right ||
		    !has_style(combo, WS_VISIBLE))
			SetWindowPos(combo, NULL, address_left, top, right - address_left, iw_ui_px(300),
			             SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
	}
	else ShowWindow(combo, SW_HIDE);
	client.top = i32_min(client.bottom, row_height);

	const int32_t splitter = i32_min(i32_max(iw_ui_px(4), iw_dpi_metric(SM_CXSIZEFRAME, iw_app.frame.dpi)),
	                                 client_width);
	const int32_t space = client_width - splitter;
	const int32_t minimum = i32_min(iw_ui_px(72), space / 2);
	const int32_t left = i32_clamp(iw_app.frame.split_position < 0 ? space / 2 : iw_ui_px(iw_app.frame.split_position),
	                               minimum, space - minimum);
	const RECT old = iw_app.frame.splitter_bounds;
	SetRect(&iw_app.frame.splitter_bounds, left, client.top, left + splitter, client.bottom);
	place_panes((RECT){0, client.top, left, client.bottom},
	            (RECT){iw_app.frame.splitter_bounds.right, client.top, client.right, client.bottom});
	if (!EqualRect(&old, &iw_app.frame.splitter_bounds))
	{
		InvalidateRect(window, &old, TRUE);
		InvalidateRect(window, &iw_app.frame.splitter_bounds, TRUE);
	}
}

static void update_status(void)
{
	const HWND tool_bar = iw_app.frame.tool_bar;
	SendMessageW(tool_bar, TB_ENABLEBUTTON, ID_BROWSE_PARENT, MAKELPARAM(iw_items_can_go_parent() ? 1 : 0, 0));
	SendMessageW(tool_bar, TB_ENABLEBUTTON, ID_BROWSE_BACK, MAKELPARAM(iw_items_can_go_back() ? 1 : 0, 0));
	SendMessageW(tool_bar, TB_ENABLEBUTTON, ID_BROWSE_FORWARD, MAKELPARAM(iw_items_can_go_forward() ? 1 : 0, 0));
	const bool thumbnails = !iw_items_is_detail();
	if ((IsWindowEnabled(iw_app.frame.thumbnail_slider) != FALSE) != thumbnails)
		EnableWindow(iw_app.frame.thumbnail_slider, thumbnails);

	iw_text_buf items;
	iw_text_clear(&items);
	iw_items_status_text(&items);
	if (!iw_string_eq(iw_text_view(&items), iw_text_view(&iw_app.frame.status_items)))
	{
		iw_app.frame.status_items = items;
		set_items_status(iw_text_view(&items));
	}

	iw_text_buf image;
	iw_text_clear(&image);
	iw_image_status_text(&image);
	if (!iw_string_eq(iw_text_view(&image), iw_text_view(&iw_app.frame.status_image)))
	{
		iw_app.frame.status_image = image;
		set_status_text(kStatusImage, SBT_NOBORDERS, iw_text_view(&image));
	}
}

static void update_folder(void)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_item item = iw_items_folder_item();
	iw_string path = IW_STR("");
	if (!iw_item_path(&iw_app.scratch, &item, &path)) path = IW_STR("");
	iw_shell_folder desktop = iw_shell_desktop_folder();
	const iw_string name = iw_shell_folder_name(&iw_app.scratch, &desktop, &item, SHGDN_NORMAL);
	iw_shell_folder_close(&desktop);

	const iw_string label = path.len == 0 ? name : path;
	if (!iw_string_eq(label, iw_text_view(&iw_app.frame.folder)))
	{
		iw_text_set(&iw_app.frame.folder, label);
		set_frame_title(name);
		SHFILEINFOW info = {0};
		SHGetFileInfoW((LPCWSTR)item.pidl, 0, &info, sizeof info, SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
		iw_address_set(&iw_app.frame.address, label, info.iIcon);
	}
	iw_item_free(&item);
	iw_arena_restore(&iw_app.scratch, mark);
}

static void on_selection_changed(void)
{
	if (!iw_app.frame.ready) return;
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_preview_selection selection = {0};
	iw_items_selected(&iw_app.scratch, &selection);
	iw_image_show(&selection);
	iw_arena_restore(&iw_app.scratch, mark);
	update_folder();
	update_status();
}

static bool on_address_command(int32_t code)
{
	switch (code)
	{
	case CBN_DROPDOWN:
	{
		iw_item folder = iw_items_folder_item();
		iw_address_drop_down(&iw_app.frame.address, &folder);
		iw_item_free(&folder);
		return true;
	}
	case CBN_SELENDOK:
	{
		iw_item item = iw_address_selected_folder(&iw_app.frame.address);
		if (!iw_item_is_null(&item)) navigate(&item);
		iw_item_free(&item);
		return true;
	}
	case CBN_CLOSEUP: iw_address_restore(&iw_app.frame.address); return true;
	}
	return false;
}

static bool resize_to_monitor(HMONITOR target)
{
	MONITORINFO monitor = {sizeof monitor};
	if (!GetMonitorInfoW(target, &monitor)) return false;
	const RECT bounds = monitor.rcMonitor;
	return SetWindowPos(iw_app.frame.hwnd, HWND_TOP, bounds.left, bounds.top, rect_width(&bounds), rect_height(&bounds),
	                    SWP_FRAMECHANGED | SWP_NOACTIVATE) != FALSE;
}

/* The part of leaving full screen that does not lay the window out again. */
static void leave_fullscreen(void)
{
	const HWND window = iw_app.frame.hwnd;
	iw_app.frame.fullscreen = false;
	SetWindowLongPtrW(window, GWL_STYLE, (LONG_PTR)iw_app.frame.window_style);
	if (iw_app.frame.window_menu != NULL)
	{
		if (SetMenu(window, iw_app.frame.window_menu)) iw_app.frame.window_menu = NULL;
		else iw_log_last_error(IW_STR("Restore the menu after fullscreen"));
	}
	if (!SetWindowPlacement(window, &iw_app.frame.window_placement))
		iw_log_last_error(IW_STR("Restore window placement after fullscreen"));
	SetWindowPos(window, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	iw_image_set_fullscreen(false);
	SetFocus(iw_app.items.view.hwnd);
}

static void set_fullscreen(bool fullscreen)
{
	if (fullscreen == iw_app.frame.fullscreen) return;
	const HWND window = iw_app.frame.hwnd;
	if (!fullscreen)
	{
		leave_fullscreen();
		update_layout();
		return;
	}
	if (!iw_items_focus_photo()) return;
	const HMONITOR target = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
	if (!GetWindowPlacement(window, &iw_app.frame.window_placement))
	{
		iw_log_last_error(IW_STR("Save window placement before fullscreen"));
		return;
	}
	const HMENU menu = GetMenu(window);
	if (!SetMenu(window, NULL))
	{
		iw_log_last_error(IW_STR("Hide the menu for fullscreen"));
		return;
	}
	iw_app.frame.window_menu = menu;
	if (IsZoomed(window)) ShowWindow(window, SW_RESTORE);
	iw_app.frame.window_style = (DWORD)GetWindowLongPtrW(window, GWL_STYLE);
	iw_app.frame.fullscreen = true;
	iw_image_set_fullscreen(true);
	SetWindowLongPtrW(window, GWL_STYLE, (LONG_PTR)(iw_app.frame.window_style & ~(WS_CAPTION | WS_THICKFRAME)));
	if (!resize_to_monitor(target))
	{
		iw_log_last_error(IW_STR("Open fullscreen on the current monitor"));
		leave_fullscreen();
		update_layout();
		return;
	}
	SetFocus(iw_app.image.view.hwnd);
	update_layout();
}

/* Escape and Ctrl+F4: leaves the innermost thing the user is in, one step at a time (MainFrm's BackOut). */
static bool back_out(void)
{
	if (iw_image_end_pan()) return true;
	if (iw_app.frame.split_dragging && GetCapture() == iw_app.frame.hwnd && ReleaseCapture()) return true;
	if ((iw_app.frame.fullscreen || GetFocus() == iw_app.image.view.hwnd) && iw_image_scale_type() != IW_SCALE_FIT)
	{
		iw_image_command(ID_MODE_FITTOWINDOW);
		return true;
	}
	if (!iw_app.frame.fullscreen) return false;
	set_fullscreen(false);
	return true;
}

static bool file_path_absolute(iw_string path)
{
	return path.len >= 3 &&
	       ((path.p[1] == ':' && (path.p[2] == '\\' || path.p[2] == '/')) || (path.p[0] == '\\' && path.p[1] == '\\'));
}

static iw_string command_file_path(iw_arena* arena)
{
	const HWND focus = GetFocus();
	if (iw_app.frame.fullscreen || focus == iw_app.image.view.hwnd || IsChild(iw_app.image.view.hwnd, focus))
		return iw_image_file_path(NULL);
	return iw_items_focused_path(arena);
}

static void init_menu_popup(HMENU menu)
{
	if (GetMenuState(menu, ID_FILE_EXPLORE, MF_BYCOMMAND) != (UINT)-1 ||
	    GetMenuState(menu, ID_EDIT_COPY_PATH, MF_BYCOMMAND) != (UINT)-1)
	{
		const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
		const bool enabled = file_path_absolute(command_file_path(&iw_app.scratch));
		iw_arena_restore(&iw_app.scratch, mark);
		enable_menu_item(menu, ID_FILE_EXPLORE, enabled);
		enable_menu_item(menu, ID_EDIT_COPY_PATH, enabled);
	}
	enable_menu_item(menu, ID_BROWSE_PARENT, iw_items_can_go_parent());
	enable_menu_item(menu, ID_BROWSE_BACK, iw_items_can_go_back());
	enable_menu_item(menu, ID_BROWSE_FORWARD, iw_items_can_go_forward());
	check_menu_item(menu, ID_VIEW_ADDRESSBAR, iw_app.frame.show_address);
	check_menu_item(menu, ID_VIEW_TOOLBAR, iw_app.frame.show_toolbar);
	check_menu_item(menu, ID_VIEW_STATUS_BAR, iw_app.frame.show_status_bar);
	/* These IDs are not contiguous: Refresh and Address Bar also use this range. */
	static const UINT kSortIds[kSortCount] = {ID_VIEW_SORT_NAME, ID_VIEW_SORT_TYPE, ID_VIEW_SORT_SIZE,
	                                          ID_VIEW_SORT_DATE};
	for (size_t i = 0; i < kSortCount; ++i)
		check_menu_item(menu, kSortIds[i], kSortIds[i] == (UINT)iw_items_sort_command());
	check_menu_item(menu, ID_ITEMS_THUMBNAILS, !iw_items_is_detail());
	check_menu_item(menu, ID_ITEMS_DETAILS, iw_items_is_detail());

	const iw_scale_type scale = iw_image_scale_type();
	check_menu_item(menu, ID_MODE_FITTOWINDOW, scale == IW_SCALE_FIT);
	check_menu_item(menu, ID_MODE_SCALEDOWNTOFIT, scale == IW_SCALE_DOWN);
	check_menu_item(menu, ID_MODE_SCALEUPTOFIT, scale == IW_SCALE_UP);
	check_menu_item(menu, ID_MODE_ACTUALSIZE, scale == IW_SCALE_NORMAL && iw_app.image.scale_set == 100);
	check_menu_item(menu, ID_MODE_FULLSCREEN, iw_app.frame.fullscreen);
}

static void file_command(UINT id, iw_wslice path)
{
	const HWND owner = iw_app.frame.hwnd;
	if (path.p == NULL) iw_log_write(IW_LOG_ERROR, IW_STR("Could not convert the selected path to Unicode"));
	const bool ok = path.p != NULL &&
	                (id == ID_FILE_EXPLORE ? iw_shell_show_file(path) : iw_shell_copy_file_path(owner, path));
	if (!ok) MessageBeep(MB_ICONWARNING);
}

void iw_frame_file_menu(POINT screen_point, iw_string path, bool image)
{
	const bool fullscreen = image && iw_app.frame.fullscreen;
	const bool has_file = file_path_absolute(path);
	if (!fullscreen && !has_file) return;
	iw_arena arena;
	iw_arena_init_growable(&arena, 0);
	const iw_wslice wide = has_file ? iw_text_wide_arena(&arena, path) : (iw_wslice){0};
	if (has_file && wide.p == NULL)
		iw_log_write(IW_LOG_ERROR, IW_STR("Could not convert the selected path to Unicode"));
	const HINSTANCE instance = GetModuleHandleW(NULL);
	const HMENU menu = LoadMenuW(instance, MAKEINTRESOURCEW(fullscreen ? IDR_MAINFRAME : IDR_FILE_CONTEXT));
	const HMENU popup = menu != NULL ? GetSubMenu(menu, fullscreen ? IW_MENU_IMAGE : 0) : NULL;
	if (popup != NULL)
	{
		if (fullscreen)
		{
			init_menu_popup(popup);
			wchar_t explore[64], copy[64];
			if (GetMenuStringW(GetSubMenu(menu, IW_MENU_FILE), ID_FILE_EXPLORE, explore, ARRAYSIZE(explore),
			                   MF_BYCOMMAND) > 0 &&
			    GetMenuStringW(GetSubMenu(menu, IW_MENU_EDIT), ID_EDIT_COPY_PATH, copy, ARRAYSIZE(copy), MF_BYCOMMAND) >
			        0)
			{
				AppendMenuW(popup, MF_SEPARATOR, 0, NULL);
				AppendMenuW(popup, MF_STRING, ID_FILE_EXPLORE, explore);
				AppendMenuW(popup, MF_STRING, ID_EDIT_COPY_PATH, copy);
			}
		}
		enable_menu_item(popup, ID_FILE_EXPLORE, wide.p != NULL);
		enable_menu_item(popup, ID_EDIT_COPY_PATH, wide.p != NULL);
		const HWND owner = iw_app.frame.hwnd;
		const UINT id = (UINT)TrackPopupMenu(popup, TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_RETURNCMD, screen_point.x,
		                                     screen_point.y, 0, owner, NULL);
		if (id == ID_FILE_EXPLORE || id == ID_EDIT_COPY_PATH) file_command(id, wide);
		else if (id != 0) SendMessageW(owner, WM_COMMAND, id, 0);
	}
	else iw_log_last_error(IW_STR("Load file context menu"));
	if (menu != NULL) DestroyMenu(menu);
	iw_arena_free(&arena);
}

static void set_dialog_text(HWND window, int32_t id, iw_string text)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice wide = iw_text_wide_arena(&iw_app.scratch, text);
	SetDlgItemTextW(window, id, wide.p);
	iw_arena_restore(&iw_app.scratch, mark);
}

static void show_message(HWND window, iw_string text, iw_string title, UINT flags)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice wide_text = iw_text_wide_arena(&iw_app.scratch, text);
	const iw_wslice wide_title = iw_text_wide_arena(&iw_app.scratch, title);
	MessageBoxW(window, wide_text.p, wide_title.p, flags);
	iw_arena_restore(&iw_app.scratch, mark);
}

static HINSTANCE open_link(HWND window, const wchar_t* url)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice verb = iw_text_wide_arena(&iw_app.scratch, IW_STR("open"));
	const HINSTANCE result = ShellExecuteW(window, verb.p, url, NULL, NULL, SW_SHOWNORMAL);
	iw_arena_restore(&iw_app.scratch, mark);
	return result;
}

static INT_PTR CALLBACK about_dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_INITDIALOG:
#if defined(_WIN64)
		set_dialog_text(window, IDC_ABOUT_DETAILS, IW_STR("64-bit build of " __DATE__ "."));
#else
		set_dialog_text(window, IDC_ABOUT_DETAILS, IW_STR("32-bit build of " __DATE__ "."));
#endif
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL)
		{
			EndDialog(window, LOWORD(wparam));
			return TRUE;
		}
		break;
	case WM_NOTIFY:
	{
		const NMHDR* header = (const NMHDR*)lparam;
		if (header != NULL && header->idFrom == IDC_THEME_SONG &&
		    (header->code == NM_CLICK || header->code == NM_RETURN))
		{
			const NMLINK* link = (const NMLINK*)header;
			if ((INT_PTR)open_link(window, link->item.szUrl) <= 32)
				show_message(window, IW_STR("Windows could not open the theme song link."), IW_STR("ImageWalker 1.0"),
				             MB_ICONWARNING);
			return TRUE;
		}
		break;
	}
	}
	return FALSE;
}

static bool command(int32_t id)
{
	switch (id)
	{
	case ID_FILE_EXPLORE:
	case ID_EDIT_COPY_PATH:
	{
		iw_arena arena;
		iw_arena_init_growable(&arena, 0);
		const iw_string path = command_file_path(&arena);
		if (file_path_absolute(path)) file_command((UINT)id, iw_text_wide_arena(&arena, path));
		iw_arena_free(&arena);
		return true;
	}
	case ID_APP_EXIT: PostMessageW(iw_app.frame.hwnd, WM_CLOSE, 0, 0); return true;
	case ID_MODE_FULLSCREEN: set_fullscreen(!iw_app.frame.fullscreen); return true;
	case ID_VIEW_ACTIVATE:
		if (iw_app.frame.fullscreen) iw_items_step_photo(1);
		else iw_items_activate_focus();
		return true;
	case ID_EDIT_TOGGLE_FOCUS:
		if (!iw_app.frame.fullscreen) iw_items_command(id);
		return true;
	case ID_HELP_FINDER: iw_help_invoke(iw_app.frame.hwnd, IW_HELP_IMAGEWALKER10); return true;
	case ID_APP_ABOUT:
		if (DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_ABOUTBOX), iw_app.frame.hwnd, about_dialog,
		                    0) == -1)
			iw_log_last_error(IW_STR("Open About dialog"));
		return true;
	case ID_VIEW_ADDRESSBAR: iw_app.frame.show_address = !iw_app.frame.show_address; break;
	case ID_VIEW_TOOLBAR: iw_app.frame.show_toolbar = !iw_app.frame.show_toolbar; break;
	case ID_VIEW_STATUS_BAR:
		iw_app.frame.show_status_bar = !iw_app.frame.show_status_bar;
		ShowWindow(iw_app.frame.status_bar, iw_app.frame.show_status_bar ? SW_SHOWNA : SW_HIDE);
		break;
	default: return iw_items_command(id) || iw_image_command(id);
	}
	update_layout();
	return true;
}

static int32_t on_create(void)
{
	const HWND window = iw_app.frame.hwnd;
	const HINSTANCE module = GetModuleHandleW(NULL);
	iw_app.frame.dpi = iw_dpi_window(window);
	iw_app.frame.show_address = iw_settings_get_int(kSection, kAddressKey, 1) != 0;
	iw_app.frame.show_toolbar = iw_settings_get_int(kSection, kToolBarKey, 1) != 0;
	iw_app.frame.show_status_bar = iw_settings_get_int(kSection, kStatusKey, 1) != 0;
	iw_app.frame.split_position = iw_settings_get_int(kSection, kSplitKey, -1);

	const HMENU menu = LoadMenuW(module, MAKEINTRESOURCEW(IDR_MAINFRAME));
	if (menu == NULL) return -1;
	if (!SetMenu(window, menu))
	{
		DestroyMenu(menu);
		return -1;
	}
	iw_app.frame.accelerators = LoadAcceleratorsW(module, MAKEINTRESOURCEW(IDR_MAINFRAME));
	if (iw_app.frame.accelerators == NULL) return -1;

	iw_app.frame.tool_bar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
	                                        WS_CHILD | CCS_NODIVIDER | CCS_NORESIZE | CCS_NOPARENTALIGN | TBSTYLE_FLAT |
	                                            TBSTYLE_TOOLTIPS,
	                                        0, 0, 0, 0, window, (HMENU)(UINT_PTR)ID_VIEW_TOOLBAR, module, NULL);
	if (iw_app.frame.tool_bar == NULL) return -1;
	const HWND tool_bar = iw_app.frame.tool_bar;
	SendMessageW(tool_bar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	const TBBUTTON buttons[kButtonCount] = {
		{kGlyphBack, ID_BROWSE_BACK, TBSTATE_ENABLED, BTNS_BUTTON, {0, 0}, 0, 0},
		{kGlyphForward, ID_BROWSE_FORWARD, TBSTATE_ENABLED, BTNS_BUTTON, {0, 0}, 0, 0},
		{kGlyphParent, ID_BROWSE_PARENT, TBSTATE_ENABLED, BTNS_BUTTON, {0, 0}, 0, 0},
	};
	SendMessageW(tool_bar, TB_ADDBUTTONSW, kButtonCount, (LPARAM)buttons);

	iw_address_create(&iw_app.frame.address, window, IW_ID_ADDRESS_COMBO);
	if (iw_app.frame.address.combo == NULL) return -1;
	{
		const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
		const iw_wslice folder = iw_text_wide_arena(&iw_app.scratch, IW_STR("Folder"));
		SHFILEINFOW info = {0};
		const DWORD_PTR images = SHGetFileInfoW(folder.p, FILE_ATTRIBUTE_DIRECTORY, &info, sizeof info,
		                                        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
		SendMessageW(iw_app.frame.address.combo, CBEM_SETIMAGELIST, 0, (LPARAM)images);
		iw_arena_restore(&iw_app.scratch, mark);
	}

	iw_app.frame.status_bar = CreateWindowExW(0, STATUSCLASSNAMEW, NULL,
	                                          WS_CHILD | WS_CLIPCHILDREN | SBARS_SIZEGRIP |
	                                              (iw_app.frame.show_status_bar ? WS_VISIBLE : 0),
	                                          0, 0, 0, 0, window, (HMENU)(UINT_PTR)IW_ID_STATUS_BAR, module, NULL);
	if (iw_app.frame.status_bar == NULL) return -1;
	const HWND status_bar = iw_app.frame.status_bar;
	SendMessageW(status_bar, SB_SETPARTS, kStatusPartCount, (LPARAM)iw_app.frame.status_parts);
	{
		const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
		const iw_wslice title = iw_text_wide_arena(&iw_app.scratch, IW_STR("Thumbnail size"));
		iw_app.frame.thumbnail_slider = CreateWindowExW(0, TRACKBAR_CLASSW, title.p,
		                                                WS_CHILD | WS_CLIPSIBLINGS | TBS_HORZ | TBS_NOTICKS |
		                                                    TBS_TOOLTIPS,
		                                                0, 0, 0, 0, status_bar, (HMENU)(UINT_PTR)IW_ID_THUMBNAIL_TRACK,
		                                                module, NULL);
		iw_arena_restore(&iw_app.scratch, mark);
	}
	if (iw_app.frame.thumbnail_slider == NULL) return -1;
	const HWND slider = iw_app.frame.thumbnail_slider;
	SendMessageW(slider, TBM_SETRANGE, FALSE, MAKELPARAM(kThumbnailMin, kThumbnailMax));
	SendMessageW(slider, TBM_SETLINESIZE, 0, 8);
	SendMessageW(slider, TBM_SETPAGESIZE, 0, 16);

	/* The slider takes the item pane's thumbnail size, which exists once the pane is created. */
	const DWORD pane_style = WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
	const RECT none = {0, 0, 0, 0};
	if (!iw_image_create(window, none, pane_style) || !iw_items_create(window, none, pane_style) ||
	    !iw_image_create_footer(status_bar))
		return -1;
	frame_chrome_dpi();
	SendMessageW(slider, TBM_SETPOS, TRUE, iw_items_thumbnail_size());
	if (SetTimer(window, IW_STATUS_TIMER, 150, NULL) == 0) return -1;
	iw_app.frame.ready = true;
	update_layout();
	on_selection_changed();
	return 0;
}

static void save_frame_settings(void)
{
	iw_settings_put_int(kSection, kSplitKey, iw_app.frame.split_position);
	iw_settings_put_int(kSection, kAddressKey, iw_app.frame.show_address ? 1 : 0);
	iw_settings_put_int(kSection, kToolBarKey, iw_app.frame.show_toolbar ? 1 : 0);
	iw_settings_put_int(kSection, kStatusKey, iw_app.frame.show_status_bar ? 1 : 0);
	if (iw_app.frame.fullscreen) iw_settings_save_placement(&iw_app.frame.window_placement, kPlacement);
	else iw_settings_save_window(iw_app.frame.hwnd);
}

static void on_destroy(void)
{
	if (!iw_app.frame.ready) return;
	iw_app.frame.ready = false;
	KillTimer(iw_app.frame.hwnd, IW_STATUS_TIMER);
	save_frame_settings();
	if (iw_app.frame.window_menu != NULL)
	{
		DestroyMenu(iw_app.frame.window_menu);
		iw_app.frame.window_menu = NULL;
	}
	PostQuitMessage(0);
}

/* The tooltip of a toolbar button is the part of its string-table entry after the first newline (TTN_GETDISPINFO). */
static bool tooltip_text(NMTTDISPINFOW* tip)
{
	const wchar_t* text = NULL;
	const int32_t count = LoadStringW(GetModuleHandleW(NULL), (UINT)tip->hdr.idFrom, (LPWSTR)&text, 0);
	if (count <= 0) return false;
	int32_t start = 0;
	for (int32_t i = 0; i < count; ++i)
	{
		if (text[i] == '\n')
		{
			start = i + 1;
			break;
		}
	}
	const int32_t length = i32_min(count - start, kTipUnits - 1);
	for (int32_t i = 0; i < length; ++i) tip->szText[i] = text[start + i];
	tip->szText[length] = 0;
	tip->lpszText = tip->szText;
	return true;
}

static LRESULT CALLBACK frame_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_NCCREATE: iw_app.frame.hwnd = window; break;
	case WM_NCDESTROY:
		release_frame_resources();
		iw_app.frame.hwnd = NULL;
		break;
	case WM_CREATE: return on_create();
	case WM_DESTROY: on_destroy(); return 0;
	case WM_ENDSESSION:
		if (wparam && iw_app.frame.ready)
		{
			save_frame_settings();
			iw_items_save_settings();
		}
		return 0;
	case WM_SIZE:
		if (wparam != SIZE_MINIMIZED) update_layout();
		return 0;
	case WM_SIZING: iw_app.frame.live_sizing = true; break;
	case WM_EXITSIZEMOVE:
		if (iw_app.frame.live_sizing)
		{
			iw_app.frame.live_sizing = false;
			iw_image_resize_finished();
		}
		break;
	case IW_WM_DPICHANGED:
		if (LOWORD(wparam) != 0 && iw_app.frame.ready)
		{
			iw_app.frame.dpi = LOWORD(wparam);
			frame_chrome_dpi();
			iw_items_set_dpi();
			iw_image_set_dpi();
			if (iw_app.frame.fullscreen)
				resize_to_monitor(MonitorFromRect((const RECT*)lparam, MONITOR_DEFAULTTONEAREST));
			else if (!iw_dpi_place_window(window, (const RECT*)lparam))
				iw_log_write(IW_LOG_WARN, IW_STR("Could not resize the frame for the monitor DPI"));
			update_layout();
			SendMessageW(iw_app.items.view.hwnd, WM_SIZE, 0, 0);
			SendMessageW(iw_app.image.view.hwnd, WM_SIZE, 0, 0);
		}
		return 0;
	case WM_TIMER:
		if (wparam != IW_STATUS_TIMER) break;
		update_status();
		return 0;
	case WM_SETFOCUS:
		if (iw_app.frame.fullscreen) SetFocus(iw_app.image.view.hwnd);
		else if (IsWindow(iw_app.items.view.hwnd)) SetFocus(iw_app.items.view.hwnd);
		return 0;
	case WM_DISPLAYCHANGE:
		if (iw_app.frame.fullscreen && !resize_to_monitor(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)))
			set_fullscreen(false);
		break;
	case WM_CONTEXTMENU:
		if (iw_app.frame.fullscreen && (HWND)wparam == window)
		{
			POINT point = iw_message_point(lparam);
			if (point.x == -1 && point.y == -1) GetCursorPos(&point);
			iw_frame_file_menu(point, iw_image_file_path(NULL), true);
			return 0;
		}
		break;
	case WM_ERASEBKGND:
	{
		RECT rect;
		GetClientRect(window, &rect);
		FillRect((HDC)wparam, &rect, GetSysColorBrush(COLOR_BTNFACE));
		return TRUE;
	}
	case WM_SETCURSOR:
		if (LOWORD(lparam) == HTCLIENT && (HWND)wparam == window)
		{
			POINT point = {0, 0};
			if (GetCursorPos(&point) && ScreenToClient(window, &point) &&
			    PtInRect(&iw_app.frame.splitter_bounds, point))
			{
				SetCursor(LoadCursorW(NULL, IDC_SIZEWE));
				return TRUE;
			}
		}
		break;
	case WM_LBUTTONDOWN:
	{
		const POINT point = iw_message_point(lparam);
		if (PtInRect(&iw_app.frame.splitter_bounds, point))
		{
			iw_app.frame.split_offset = point.x - iw_app.frame.splitter_bounds.left;
			SetCapture(window);
			iw_app.frame.split_dragging = GetCapture() == window;
			return 0;
		}
		break;
	}
	case WM_MOUSEMOVE:
		if (iw_app.frame.split_dragging)
		{
			RECT rect;
			GetClientRect(window, &rect);
			const POINT point = iw_message_point(lparam);
			iw_app.frame.split_position = MulDiv(i32_clamp(point.x - iw_app.frame.split_offset, 0, rect_width(&rect)),
			                                     IW_DPI_BASE, (int32_t)iw_app.frame.dpi);
			update_layout();
			return 0;
		}
		break;
	case WM_LBUTTONUP:
	case WM_CANCELMODE:
		if (iw_app.frame.split_dragging && GetCapture() == window) ReleaseCapture();
		break;
	case WM_CAPTURECHANGED:
		if (iw_app.frame.split_dragging)
		{
			iw_app.frame.split_dragging = false;
			iw_image_resize_finished();
		}
		break;
	case WM_INITMENUPOPUP:
		if (HIWORD(lparam) == 0) init_menu_popup((HMENU)wparam);
		break;
	case IW_WM_SELECTION_CHANGED: on_selection_changed(); return 0;
	case WM_HSCROLL:
		if (iw_app.frame.thumbnail_slider != NULL && (HWND)lparam == iw_app.frame.thumbnail_slider)
		{
			if (!iw_items_is_detail())
				iw_items_set_thumbnail_size((int32_t)SendMessageW(iw_app.frame.thumbnail_slider, TBM_GETPOS, 0, 0),
				                            LOWORD(wparam) == TB_THUMBTRACK);
			return 0;
		}
		break;
	case WM_COMMAND:
		if (LOWORD(wparam) == IW_ID_ADDRESS_COMBO)
		{
			if (on_address_command((int32_t)HIWORD(wparam))) return 0;
		}
		else if (command((int32_t)LOWORD(wparam)))
		{
			return 0;
		}
		break;
	case WM_NOTIFY:
	{
		NMHDR* header = (NMHDR*)lparam;
		if (header != NULL && header->code == TTN_GETDISPINFOW && tooltip_text((NMTTDISPINFOW*)header)) return 0;
		break;
	}
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

HWND iw_frame_create(void)
{
	const HINSTANCE module = GetModuleHandleW(NULL);
	iw_app.frame.window_placement.length = sizeof(WINDOWPLACEMENT);
	iw_app.frame.split_position = -1;
	iw_app.frame.show_address = true;
	iw_app.frame.show_toolbar = true;
	iw_app.frame.show_status_bar = true;
	iw_app.frame.status_parts[0] = 0;
	iw_app.frame.status_parts[1] = 0;
	iw_app.frame.status_parts[2] = 0;
	iw_app.frame.status_parts[3] = -1;

	/* The class name is kept for the life of the process: the window class refers to it. */
	const iw_wslice class_name = iw_text_wide_arena(&iw_app.forever, IW_STR("IWImageWalker10Frame"));
	WNDCLASSEXW klass = {0};
	klass.cbSize = sizeof klass;
	klass.lpfnWndProc = frame_proc;
	klass.hInstance = module;
	klass.hCursor = LoadCursorW(NULL, IDC_ARROW);
	klass.hIcon = LoadIconW(module, MAKEINTRESOURCEW(IDR_MAINFRAME));
	klass.lpszClassName = class_name.p;
	if (!RegisterClassExW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return NULL;

	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice title = iw_text_wide_arena(&iw_app.scratch, IW_STR("ImageWalker 1.0"));
	const HWND window = CreateWindowExW(0, class_name.p, title.p, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
	                                    CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, module, NULL);
	iw_arena_restore(&iw_app.scratch, mark);
	return window;
}

/* The accelerators and the address bar's keys, before the message is translated (CMainFrame::PreTranslateMessage). */
bool iw_frame_pre_translate(MSG* message)
{
	const HWND window = iw_app.frame.hwnd;
	if (message->message >= WM_KEYFIRST && message->message <= WM_KEYLAST)
	{
		if (iw_address_has_key(&iw_app.frame.address, message))
		{
			if (message->message == WM_KEYDOWN && (message->wParam == VK_RETURN || message->wParam == VK_ESCAPE))
			{
				iw_item folder = iw_items_folder_item();
				const bool handled = iw_address_handle_key(&iw_app.frame.address, message, &folder);
				iw_item_free(&folder);
				return handled;
			}
			return false;
		}
		if (iw_image_scale_edit_has_focus())
		{
			if (message->message != WM_KEYDOWN || message->wParam != VK_RETURN) return false;
			iw_image_apply_scale_text();
			return true;
		}
		if (message->message == WM_KEYDOWN)
		{
			const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
			const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
			if (GetFocus() == iw_app.items.view.hwnd && !shift &&
			    (message->wParam == VK_SPACE ||
			     (message->wParam == VK_ESCAPE && !control &&
			      (iw_app.items.selection.selected != 0 || GetCapture() == iw_app.items.view.hwnd))))
				return false;
			if (!shift && ((message->wParam == VK_ESCAPE && !control) || (message->wParam == VK_F4 && control)))
			{
				if (back_out()) return true;
				if (control)
				{
					PostMessageW(window, WM_CLOSE, 0, 0);
					return true;
				}
			}
			if (iw_app.frame.fullscreen && !control && !shift && iw_image_pan_with_key(message->wParam)) return true;
			if (iw_app.frame.fullscreen && !control && !shift &&
			    (message->wParam == VK_LEFT || message->wParam == VK_RIGHT))
			{
				iw_items_step_photo(message->wParam == VK_RIGHT ? 1 : -1);
				return true;
			}
			const HWND focus = GetFocus();
			if (!control && !shift && (message->wParam == VK_RETURN || message->wParam == VK_SPACE) &&
			    IsChild(iw_app.frame.status_bar, focus))
				return false;
		}
	}
	return TranslateAcceleratorW(window, iw_app.frame.accelerators, message) != 0;
}
