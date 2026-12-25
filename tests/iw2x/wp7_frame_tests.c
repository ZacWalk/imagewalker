/* WP7 frame checks, run hidden as /test runs them: the start-up placement (the legacy CreateMainWindow's cases, through
   iw_frame_plan_placement and then a frame that starts from a saved placement at monitor coordinates), full screen on the
   monitor and its restoration, and the title. Each case puts back the placement the settings held before it. */

#include "wp7_fixture.h"

#include "iw_codec.h"
#include "iw_commands.h"
#include "iw_dlg.h"
#include "iw_folder_pane.h"
#include "iw_frames.h"
#include "iw_image_pane.h"
#include "iw_print.h"
#include "iw_render_surface.h"
#include "iw_splitter.h"
#include "iw_style.h"
#include "resource.h"

#include <commctrl.h>
#include <string.h>

static void wp7_placement_planner_cases(iw_check_ctx* ctx)
{
	WINDOWPLACEMENT saved;
	WINDOWPLACEMENT out;
	const RECT inside = {100, 100, 500, 400};
	const RECT sticking_out = {1000, 600, 1500, 1000};
	const RECT cut = {1000, 600, 1280, 800};
	const RECT off_screen = {2000, 100, 2400, 400};
	const RECT empty = {10, 10, 10, 10};

	memset(&saved, 0, sizeof saved);
	saved.length = sizeof saved;
	saved.showCmd = SW_SHOWMINIMIZED;
	saved.rcNormalPosition = inside;

	/* Nothing saved: the frame takes the show it is given and the default rectangle. */
	IW_TEST_CHECK(ctx, !iw_frame_plan_placement(&saved, false, SW_SHOWNORMAL, 1280, 800, &out));
	IW_TEST_CHECK(ctx, out.length == sizeof out && out.showCmd == SW_SHOWNORMAL);

	/* A minimised start becomes the show it is given, and a rectangle on the screen is kept. */
	IW_TEST_CHECK(ctx, iw_frame_plan_placement(&saved, true, SW_SHOWNORMAL, 1280, 800, &out));
	IW_TEST_CHECK(ctx, out.showCmd == SW_SHOWNORMAL);
	IW_TEST_CHECK(ctx, EqualRect(&out.rcNormalPosition, &inside));

	/* A rectangle that sticks out is cut to the screen, since the cut is not empty. */
	saved.showCmd = SW_SHOWNORMAL;
	saved.rcNormalPosition = sticking_out;
	IW_TEST_CHECK(ctx, iw_frame_plan_placement(&saved, true, SW_SHOWNORMAL, 1280, 800, &out));
	IW_TEST_CHECK(ctx, EqualRect(&out.rcNormalPosition, &cut));

	/* A rectangle with no part on the screen is kept as saved, and an empty one takes the default. */
	saved.rcNormalPosition = off_screen;
	IW_TEST_CHECK(ctx, iw_frame_plan_placement(&saved, true, SW_SHOWNORMAL, 1280, 800, &out));
	IW_TEST_CHECK(ctx, EqualRect(&out.rcNormalPosition, &off_screen));
	saved.rcNormalPosition = empty;
	IW_TEST_CHECK(ctx, !iw_frame_plan_placement(&saved, true, SW_SHOWNORMAL, 1280, 800, &out));

	/* A rectangle on no screen moves into the nearest work area, keeping its size, or cut to the area when bigger. */
	const RECT work = {0, 0, 1280, 760};
	const RECT moved = {880, 100, 1280, 400};
	RECT fitted = iw_frame_fit_work_area(off_screen, work);
	IW_TEST_CHECK(ctx, EqualRect(&fitted, &moved));
	const RECT above_left = {-3000, -2000, -2600, -1700};
	const RECT corner = {0, 0, 400, 300};
	fitted = iw_frame_fit_work_area(above_left, work);
	IW_TEST_CHECK(ctx, EqualRect(&fitted, &corner));
	const RECT huge = {-5000, 0, 0, 3000};
	fitted = iw_frame_fit_work_area(huge, work);
	IW_TEST_CHECK(ctx, EqualRect(&fitted, &work));
}

/* The primary monitor's work area, and a placement in it, 400 by 320 pixels from its top left corner. */
static RECT wp7_work_area_placement(void)
{
	MONITORINFO monitor;
	const POINT origin = {0, 0};
	RECT rect = {0, 0, 0, 0};
	memset(&monitor, 0, sizeof monitor);
	monitor.cbSize = sizeof monitor;
	if (GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &monitor))
	{
		rect.left = monitor.rcWork.left + 100;
		rect.top = monitor.rcWork.top + 80;
		rect.right = rect.left + 400;
		rect.bottom = rect.top + 320;
	}
	return rect;
}

/* A check that a rectangle is the expected one. A failure says both rectangles, so it can be read without a debugger. */
static void wp7_check_rect(iw_check_ctx* ctx, const char* what, const RECT* expected, const RECT* actual)
{
	char message[192];
	ctx->checks++;
	if (EqualRect(expected, actual)) return;
	(void)snprintf(message, sizeof message, "%s: expected %ld,%ld,%ld,%ld, got %ld,%ld,%ld,%ld", what, expected->left,
	               expected->top, expected->right, expected->bottom, actual->left, actual->top, actual->right,
	               actual->bottom);
	iw_test_fail(ctx, message, __FILE__, __LINE__);
}

static void wp7_frame_starts_hidden_at_the_saved_placement(iw_check_ctx* ctx)
{
	const WINDOWPLACEMENT settings_placement = app.settings.placement;
	const RECT rect = wp7_work_area_placement();
	WINDOWPLACEMENT placed;

	memset(&app.settings.placement, 0, sizeof app.settings.placement);
	app.settings.placement.length = sizeof(WINDOWPLACEMENT);
	app.settings.placement.showCmd = SW_SHOWNORMAL;
	app.settings.placement.rcNormalPosition = rect;

	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
	}
	else
	{
		RECT window;
		placed.length = sizeof placed;
		IW_TEST_CHECK(ctx, GetWindowPlacement(app.ui.main, &placed) != FALSE);
		wp7_check_rect(ctx, "placement", &rect, &placed.rcNormalPosition);
		IW_TEST_CHECK(ctx, GetWindowRect(app.ui.main, &window) != FALSE);
		wp7_check_rect(ctx, "window", &rect, &window);
		IW_TEST_CHECK(ctx, !IsWindowVisible(app.ui.main));
		iw_frame_destroy();
	}
	app.settings.placement = settings_placement;
}

static void wp7_full_screen_fills_the_monitor_hidden_and_restores(iw_check_ctx* ctx)
{
	const WINDOWPLACEMENT settings_placement = app.settings.placement;
	const RECT rect = wp7_work_area_placement();
	WINDOWPLACEMENT before;
	WINDOWPLACEMENT after;
	MONITORINFO monitor;
	RECT window;
	LONG style;
	LONG ex_style;

	memset(&app.settings.placement, 0, sizeof app.settings.placement);
	app.settings.placement.length = sizeof(WINDOWPLACEMENT);
	app.settings.placement.showCmd = SW_SHOWNORMAL;
	app.settings.placement.rcNormalPosition = rect;

	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		app.settings.placement = settings_placement;
		return;
	}

	before.length = sizeof before;
	(void)GetWindowPlacement(app.ui.main, &before);
	memset(&monitor, 0, sizeof monitor);
	monitor.cbSize = sizeof monitor;
	(void)GetMonitorInfoW(MonitorFromWindow(app.ui.main, MONITOR_DEFAULTTONEAREST), &monitor);

	IW_TEST_CHECK(ctx, !iw_frame_full_screen());
	IW_TEST_CHECK(ctx, !iw_frame_set_full_screen(true));
	IW_TEST_CHECK(ctx, iw_frame_full_screen());
	IW_TEST_CHECK(ctx, GetWindowRect(app.ui.main, &window) != FALSE);
	wp7_check_rect(ctx, "full screen", &monitor.rcMonitor, &window);
	style = GetWindowLongW(app.ui.main, GWL_STYLE);
	ex_style = GetWindowLongW(app.ui.main, GWL_EXSTYLE);
	IW_TEST_CHECK(ctx, (style & WS_CAPTION) == 0 && (style & WS_THICKFRAME) == 0);
	IW_TEST_CHECK(ctx,
	              (ex_style & (WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME | WS_EX_STATICEDGE)) == 0);
	IW_TEST_CHECK(ctx, !IsWindowVisible(app.ui.main));

	IW_TEST_CHECK(ctx, iw_frame_set_full_screen(false));
	IW_TEST_CHECK(ctx, !iw_frame_full_screen());
	after.length = sizeof after;
	(void)GetWindowPlacement(app.ui.main, &after);
	IW_TEST_CHECK(ctx, EqualRect(&after.rcNormalPosition, &before.rcNormalPosition));
	IW_TEST_CHECK(ctx, (GetWindowLongW(app.ui.main, GWL_STYLE) & WS_CAPTION) == WS_CAPTION);
	IW_TEST_CHECK(ctx, !IsWindowVisible(app.ui.main));

	iw_frame_destroy();
	app.settings.placement = settings_placement;
}

static void wp7_title_names_the_folder_and_the_release(iw_check_ctx* ctx)
{
	wchar_t title[256];
	wchar_t expected[256];
	const wchar_t* suffix = L"";

	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}
	iw_frame_update_title(iw_wstring_cstr(L"Pictures"));
	(void)GetWindowTextW(app.ui.main, title, 256);
#ifdef _DEBUG
	suffix = L" Debug";
#endif
	(void)swprintf(expected, 256, L"Pictures - %.*ls%ls", (int)app.rel->name.len, app.rel->name.p, suffix);
	IW_TEST_CHECK(ctx, wcscmp(title, expected) == 0);
	iw_frame_destroy();
}

static COLORREF wp7_probe_background(HWND window, UINT message);
static bool wp7_write_picture(iw_wstring path, int32_t width, int32_t height, unsigned channel, iw_view_u8 xmp);

static void wp7_full_screen_strip_resizes_independently(iw_check_ctx* ctx)
{
	iw_wstring fixture = {0};
	wchar_t filename[MAX_PATH];
	if (iw_test_temp_folder(&fixture) != IW_OK || swprintf_s(filename, MAX_PATH, L"%ls\\strip.bmp", fixture.p) < 0 ||
	    !wp7_write_picture(iw_wstring_cstr(filename), 64, 32, 2, (iw_view_u8){0}))
	{
		iw_test_fail(ctx, "could not create the film strip fixture", __FILE__, __LINE__);
		return;
	}
	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		goto cleanup;
	}
	iw_error error;
	if (iw_folder_open(&app.folder, fixture, &error) != IW_OK)
	{
		iw_test_fail(ctx, "could not open the film strip fixture folder", __FILE__, __LINE__);
		iw_frame_destroy();
		goto cleanup;
	}
	iw_folder_pane_on_folder_changed();
	HWND root = iw_normal_view_window();
	HWND folder = iw_folder_pane_window();
	HWND gutter = iw_image_gutter_bar();
	RECT windowed = {0};
	RECT before = {0};
	RECT after = {0};
	IW_TEST_CHECK(ctx, (gutter != NULL) == (app.rel->image_controls == IW_IMAGE_CONTROLS_GUTTER));
	IW_TEST_CHECK(ctx, GetClientRect(folder, &windowed));
	(void)wp7_probe_background(folder, WM_PRINTCLIENT);
	const int32_t windowed_box = app.folder.box_height;
	iw_frame_set_full_screen(true);
	SendMessageW(root, IW_WM_SPLIT_DRAG, 8750, 1);
	IW_TEST_CHECK(ctx, GetClientRect(folder, &before));
	if (gutter != NULL) IW_TEST_CHECK(ctx, !SendMessageW(gutter, TB_ISBUTTONHIDDEN, ID_VIEW_FILMSTRIP, 0));
	(void)wp7_probe_background(folder, WM_PRINTCLIENT);
	const int32_t small_box = app.folder.box_height;
	IW_TEST_CHECK(ctx, small_box > 0 && small_box < before.bottom);
	SendMessageW(root, IW_WM_SPLIT_DRAG, 5000, 0);
	(void)wp7_probe_background(folder, WM_PRINTCLIENT);
	IW_TEST_CHECK_EQ(ctx, app.folder.box_height, small_box);
	SendMessageW(root, IW_WM_SPLIT_DRAG, 2000, 1);
	IW_TEST_CHECK(ctx, GetClientRect(folder, &after));
	IW_TEST_CHECK(ctx, after.bottom > before.bottom);
	(void)wp7_probe_background(folder, WM_PRINTCLIENT);
	IW_TEST_CHECK(ctx, app.folder.box_height > small_box && app.folder.box_height < after.bottom);
	iw_frame_set_full_screen(false);
	IW_TEST_CHECK(ctx, GetClientRect(folder, &after));
	IW_TEST_CHECK(ctx, EqualRect(&after, &windowed));
	(void)wp7_probe_background(folder, WM_PRINTCLIENT);
	IW_TEST_CHECK_EQ(ctx, app.folder.box_height, windowed_box);
	iw_frame_destroy();
cleanup:
	DeleteFileW(filename);
	RemoveDirectoryW(fixture.p);
}

static bool wp7_capture(HWND window, UINT message, iw_surface* surface)
{
	RECT rc = {0};
	GetClientRect(window, &rc);
	if (!iw_surface_create(surface, NULL, rc)) return false;
	iw_surface_fill(surface, RGB(255, 0, 255), surface->clip);
	SendMessageW(window, message, (WPARAM)surface->dc, message == WM_PRINTCLIENT ? PRF_CLIENT : 0);
	return true;
}

static COLORREF wp7_probe(HWND window, UINT message, int x, int y, bool percent)
{
	iw_surface surface;
	if (!wp7_capture(window, message, &surface)) return CLR_INVALID;
	const COLORREF pixel = GetPixel(surface.dc, percent ? surface.clip.right * x / 100 : x,
	                                percent ? surface.clip.bottom * y / 100 : y);
	iw_surface_free(&surface);
	return pixel;
}

static COLORREF wp7_probe_pixel(HWND window, UINT message, int x_percent, int y_percent)
{
	return wp7_probe(window, message, x_percent, y_percent, true);
}

static COLORREF wp7_probe_background(HWND window, UINT message)
{
	return wp7_probe_pixel(window, message, 0, 0);
}

static bool wp7_write_picture(iw_wstring path, int32_t width, int32_t height, unsigned channel, iw_view_u8 xmp)
{
	iw_image image;
	iw_page page;
	iw_arena encoded;
	iw_view_u8 bytes;
	iw_error error;
	iw_image_init(&image);
	image.metadata[IW_META_XMP] = xmp;
	iw_arena_init_growable(&encoded, 0);
	bool written = false;
	if (iw_page_alloc(&image.arena, IW_PF_24, 0, 0, width, height, &page) == IW_OK)
	{
		for (int32_t y = 0; y < height; ++y)
		{
			uint8_t* row = iw_page_row(&page, y);
			for (int32_t x = 0; x < width; ++x) row[3 * x + channel] = 255;
		}
		const iw_loader* loader = iw_loader_for_extension(iw_path_extension(path));
		if (iw_image_append_page(&image, &page) == IW_OK && loader != NULL &&
		    iw_encode_image(&image, loader, NULL, &encoded, &bytes, (iw_progress){0}, &error) == IW_OK)
		{
			HANDLE file = CreateFileW(path.p, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
			if (file != INVALID_HANDLE_VALUE)
			{
				DWORD count = 0;
				written = WriteFile(file, bytes.p, (DWORD)bytes.len, &count, NULL) && count == bytes.len;
				CloseHandle(file);
			}
		}
	}
	iw_arena_free(&encoded);
	iw_image_free(&image);
	return written;
}

static void wp7_compare_shows_both_pictures(iw_check_ctx* ctx)
{
	iw_wstring folder = {0};
	wchar_t first[MAX_PATH];
	wchar_t second[MAX_PATH];
	if (iw_test_temp_folder(&folder) != IW_OK || swprintf_s(first, MAX_PATH, L"%ls\\a-small.bmp", folder.p) < 0 ||
	    swprintf_s(second, MAX_PATH, L"%ls\\b-large.bmp", folder.p) < 0)
	{
		iw_test_fail(ctx, "could not create the comparison fixture folder", __FILE__, __LINE__);
		return;
	}
	if (!wp7_write_picture(iw_wstring_cstr(first), 64, 32, 2, (iw_view_u8){0}) ||
	    !wp7_write_picture(iw_wstring_cstr(second), 2048, 1024, 1, (iw_view_u8){0}))
		iw_test_fail(ctx, "could not write both comparison pictures", __FILE__, __LINE__);
	else if (!wp7_frame_open()) iw_test_fail(ctx, "could not open the hidden frame", __FILE__, __LINE__);
	else
	{
		iw_error error;
		if (iw_folder_open(&app.folder, folder, &error) != IW_OK)
			iw_test_fail(ctx, "could not open the comparison folder", __FILE__, __LINE__);
		else
		{
			iw_folder_select_all(&app.folder);
			iw_image_pane_on_selection_changed();
			for (int i = 0; i < 12; ++i) iw_image_pane_on_timer();
			HWND image = iw_image_pane_window();
			IW_TEST_CHECK_EQ(ctx, wp7_probe_pixel(image, WM_PRINTCLIENT, 25, 52), RGB(255, 0, 0));
			IW_TEST_CHECK_EQ(ctx, wp7_probe_pixel(image, WM_PRINTCLIENT, 75, 52), RGB(0, 255, 0));
		}
		iw_frame_destroy();
	}
	DeleteFileW(first);
	DeleteFileW(second);
	RemoveDirectoryW(folder.p);
}

static bool wp7_wait_for_image_load(void)
{
	const ULONGLONG start = GetTickCount64();
	while (iw_load_requests_live() != 0 && GetTickCount64() - start < 5000)
	{
		MSG msg;
		if (PeekMessageW(&msg, app.ui.main, IW_WM_LOAD_COMPLETE, IW_WM_LOAD_COMPLETE, PM_REMOVE))
			DispatchMessageW(&msg);
		else Sleep(5);
	}
	return iw_load_requests_live() == 0;
}

static bool wp7_navigator_popup_seen;

static LRESULT CALLBACK wp7_pan_navigator_popup(int code, WPARAM wparam, LPARAM lparam)
{
	if (code >= 0)
	{
		const CWPSTRUCT* call = (const CWPSTRUCT*)lparam;
		wchar_t name[32];
		if (call->message == WM_CREATE && GetClassNameW(call->hwnd, name, ARRAYSIZE(name)) != 0 &&
		    wcscmp(name, IW_CLASS_NAVIGATOR) == 0)
		{
			RECT rect;
			GetClientRect(call->hwnd, &rect);
			wp7_navigator_popup_seen = true;
			const LPARAM point = MAKELPARAM(rect.right - 1, rect.bottom / 2);
			PostMessageW(call->hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point);
			PostMessageW(call->hwnd, WM_LBUTTONUP, 0, point);
			PostMessageW(call->hwnd, WM_CLOSE, 0, 0);
		}
	}
	return CallNextHookEx(NULL, code, wparam, lparam);
}

static void wp7_navigator_zooms_and_pans(iw_check_ctx* ctx)
{
	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "could not open the hidden frame", __FILE__, __LINE__);
		return;
	}
	iw_image image;
	iw_image_init(&image);
	iw_page page;
	if (iw_page_alloc(&image.arena, IW_PF_24, 0, 0, 2048, 512, &page) != IW_OK)
		iw_test_fail(ctx, "could not make the navigator fixture", __FILE__, __LINE__);
	else
	{
		for (int32_t y = 0; y < page.height; ++y)
		{
			uint8_t* row = iw_page_row(&page, y);
			for (int32_t x = 0; x < page.width; ++x) row[3 * x + (x < 1536 ? 2 : 1)] = 255;
		}
		image.width = page.width;
		image.height = page.height;
		if (iw_image_append_page(&image, &page) != IW_OK ||
		    iw_doc_open(&app.doc, IW_WSTR("navigator.bmp"), NULL, &image, NULL) != IW_OK)
			iw_test_fail(ctx, "could not open the navigator fixture", __FILE__, __LINE__);
		else
		{
			const HWND pane = iw_image_pane_window();
			const bool show_description = app.settings.defaults.show_description;
			app.settings.defaults.show_description = false;
			SetWindowPos(pane, NULL, 0, 0, 320, 240, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			iw_image_pane_on_new_image(true);
			iw_frame_command(ID_SCALE_FIT);
			IW_TEST_CHECK_EQ(ctx, wp7_probe_pixel(pane, WM_PRINTCLIENT, 50, 45), RGB(255, 0, 0));
			if (app.rel->image_controls == IW_IMAGE_CONTROLS_GUTTER)
			{
				const HWND gutter = iw_image_gutter_bar();
				NMTOOLBARW dropdown = {.hdr = {gutter, (UINT_PTR)GetDlgCtrlID(gutter), TBN_DROPDOWN}, .iItem = ID_NAVIGATE};
				IW_TEST_CHECK(ctx, SendMessageW(gutter, TB_ISBUTTONENABLED, ID_NAVIGATE, 0));
				IW_TEST_CHECK(ctx, SendMessageW(gutter, TB_GETRECT, ID_NAVIGATE, (LPARAM)&dropdown.rcButton));
				wp7_navigator_popup_seen = false;
				const HHOOK click = SetWindowsHookExW(WH_CALLWNDPROC, wp7_pan_navigator_popup, NULL, GetCurrentThreadId());
				IW_TEST_CHECK(ctx, click != NULL);
				if (click != NULL)
				{
					SendMessageW(pane, WM_NOTIFY, dropdown.hdr.idFrom, (LPARAM)&dropdown);
					UnhookWindowsHookEx(click);
					IW_TEST_CHECK(ctx, wp7_navigator_popup_seen);
				}
			}
			else
			{
				const LPARAM chip = MAKELPARAM(8, 8);
				SendMessageW(pane, WM_LBUTTONDOWN, MK_LBUTTON, chip);
				SendMessageW(pane, WM_LBUTTONUP, 0, chip);
				const LPARAM preview = MAKELPARAM(314, 12);
				SendMessageW(pane, WM_LBUTTONDOWN, MK_LBUTTON, preview);
				SendMessageW(pane, WM_LBUTTONUP, 0, preview);
			}
			IW_TEST_CHECK(ctx, iw_wstring_eq(iw_image_pane_scale_text(), IW_WSTR("100%")));
			IW_TEST_CHECK_EQ(ctx, wp7_probe_pixel(pane, WM_PRINTCLIENT, 50, 45), RGB(0, 255, 0));
			app.settings.defaults.show_description = show_description;
		}
	}
	iw_image_free(&image);
	iw_frame_destroy();
}

static void wp7_jpeg_zoom_changes_decode_tier(iw_check_ctx* ctx)
{
	iw_wstring folder = {0};
	wchar_t filename[MAX_PATH];
	if (iw_test_temp_folder(&folder) != IW_OK || swprintf_s(filename, MAX_PATH, L"%ls\\preview.jpg", folder.p) < 0 ||
	    !wp7_write_picture(iw_wstring_cstr(filename), 2048, 1024, 2, (iw_view_u8){0}))
	{
		iw_test_fail(ctx, "could not create the JPEG fixture", __FILE__, __LINE__);
		return;
	}
	if (!wp7_frame_open()) iw_test_fail(ctx, "could not open the hidden frame", __FILE__, __LINE__);
	else
	{
		SetWindowPos(app.ui.main, NULL, 0, 0, 800, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		iw_image_pane_invoke(ID_SCALE_FIT);
		iw_load_request* request = NULL;
		if (iw_load_request_create(&request, iw_wstring_cstr(filename), -1, -1, 0, false) != IW_OK)
			iw_test_fail(ctx, "could not queue the JPEG fixture", __FILE__, __LINE__);
		else
		{
			iw_loader_show(request);
			IW_TEST_CHECK(ctx, wp7_wait_for_image_load());
			IW_TEST_CHECK(ctx, app.doc.placeholder && app.doc.image.page_count == 1);
			const int32_t fit_width = app.doc.image.page_count != 0 ? app.doc.image.pages[0].width : 0;
			IW_TEST_CHECK(ctx, fit_width >= 256 && fit_width <= 512);
			iw_image_pane_invoke(ID_SCALE_50);
			IW_TEST_CHECK(ctx, wp7_wait_for_image_load());
			IW_TEST_CHECK(ctx,
			              app.doc.placeholder && app.doc.image.page_count == 1 && app.doc.image.pages[0].width == 1024);
			iw_image_pane_invoke(ID_SCALE_FIT);
			IW_TEST_CHECK(ctx, wp7_wait_for_image_load());
			IW_TEST_CHECK(ctx, app.doc.placeholder && app.doc.image.page_count == 1 &&
			                       app.doc.image.pages[0].width == fit_width);
			iw_image_pane_invoke(ID_SCALE_100);
			IW_TEST_CHECK(ctx, wp7_wait_for_image_load());
			IW_TEST_CHECK(ctx, !app.doc.placeholder && app.doc.image.page_count == 1 &&
			                       app.doc.image.pages[0].width == 2048);
			const uint32_t generation = iw_loader_generation();
			iw_image_pane_invoke(ID_SCALE_50);
			IW_TEST_CHECK(ctx, wp7_wait_for_image_load());
			IW_TEST_CHECK(ctx, iw_loader_generation() != generation);
			IW_TEST_CHECK(ctx, !app.doc.placeholder && app.doc.image.page_count == 1 &&
			                       app.doc.image.pages[0].width == 2048);
		}
		iw_frame_destroy();
	}
	DeleteFileW(filename);
	RemoveDirectoryW(folder.p);
}

static bool wp7_channel_between(int v, int a, int b)
{
	const int lo = a < b ? a : b;
	const int hi = a > b ? a : b;
	return v >= lo && v <= hi;
}

static bool wp7_colour_in_gradient(COLORREF c, COLORREF top, COLORREF bottom)
{
	return wp7_channel_between(GetRValue(c), GetRValue(top), GetRValue(bottom)) &&
	       wp7_channel_between(GetGValue(c), GetGValue(top), GetGValue(bottom)) &&
	       wp7_channel_between(GetBValue(c), GetBValue(top), GetBValue(bottom));
}

static void wp7_address_bar_paints_chrome_background_without_region(iw_check_ctx* ctx)
{
	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}
	IW_TEST_CHECK(ctx, app.ui.address_bar != NULL && IsWindow(app.ui.address_bar));
	if (app.ui.address_bar != NULL)
	{
		HRGN rgn = CreateRectRgn(0, 0, 0, 0);
		IW_TEST_CHECK(ctx, GetWindowRgn(app.ui.address_bar, rgn) == ERROR);
		DeleteObject(rgn);

		const iw_colours* colours = iw_style_colours();
		const COLORREF erase = wp7_probe_background(app.ui.address_bar, WM_ERASEBKGND);
		const COLORREF print = wp7_probe_background(app.ui.address_bar, WM_PRINTCLIENT);
		if (app.rel->chrome == IW_CHROME_BLACK_SKIN)
		{
			const COLORREF top = iw_style_emphasize(colours->window, 64) & 0x00FFFFFFu;
			const COLORREF bottom = colours->window & 0x00FFFFFFu;
			IW_TEST_CHECK(ctx, wp7_colour_in_gradient(erase, top, bottom));
			IW_TEST_CHECK(ctx, wp7_colour_in_gradient(print, top, bottom));
			IW_TEST_CHECK(ctx, erase == print);
			IW_TEST_CHECK(ctx, wp7_colour_in_gradient(wp7_probe_background(app.ui.main, WM_ERASEBKGND), top, bottom));
		}
		else
		{
			const COLORREF expected = colours->menu_background & 0x00FFFFFFu;
			IW_TEST_CHECK(ctx, erase == expected);
			IW_TEST_CHECK(ctx, print == expected);
		}
	}
	iw_frame_destroy();
}

static void wp7_address_dropdown_shows_folder_rows(iw_check_ctx* ctx)
{
	const INITCOMMONCONTROLSEX controls = {.dwSize = sizeof controls, .dwICC = ICC_USEREX_CLASSES};
	const BOOL initialized = InitCommonControlsEx(&controls);
	IW_TEST_CHECK(ctx, initialized);
	if (!initialized) return;

	const HWND host = CreateWindowExW(0, L"STATIC", NULL, WS_POPUP, 0, 0, 500, 400, NULL, NULL, app.ui.instance, NULL);
	IW_TEST_CHECK(ctx, host != NULL);
	if (host == NULL) return;

	const HWND saved_bar = app.ui.address_bar;
	const iw_translate_filter saved_filter = app.ui.address_filter;
	if (iw_address_attach(host) == IW_OK)
	{
		const HWND bar = app.ui.address_bar;
		const HWND combo = FindWindowExW(bar, NULL, WC_COMBOBOXEXW, NULL);
		const HWND inner = (HWND)SendMessageW(combo, CBEM_GETCOMBOCONTROL, 0, 0);
		IW_TEST_CHECK(ctx, inner != NULL);

		wchar_t folder[] = L"Folder A";
		COMBOBOXEXITEMW item = {.mask = CBEIF_TEXT, .iItem = -1, .pszText = folder};
		for (int i = 0; i < 3; ++i)
		{
			IW_TEST_CHECK(ctx, SendMessageW(combo, CBEM_INSERTITEMW, 0, (LPARAM)&item) == i);
			++folder[7];
		}

		IW_TEST_CHECK(ctx, SetWindowPos(bar, NULL, 0, 0, 360, 30, SWP_NOZORDER | SWP_NOACTIVATE));
		COMBOBOXINFO info = {.cbSize = sizeof info};
		IW_TEST_CHECK(ctx, GetComboBoxInfo(inner, &info));
		IW_TEST_CHECK(ctx, SendMessageW(inner, CB_SHOWDROPDOWN, TRUE, 0));
		IW_TEST_CHECK(ctx, SendMessageW(inner, CB_GETDROPPEDSTATE, 0, 0));
		RECT list = {0};
		const LRESULT row_height = SendMessageW(inner, CB_GETITEMHEIGHT, 0, 0);
		IW_TEST_CHECK(ctx, GetClientRect(info.hwndList, &list));
		IW_TEST_CHECK(ctx, row_height > 0 && list.bottom - list.top >= 3 * row_height);
		SendMessageW(inner, CB_SHOWDROPDOWN, FALSE, 0);
	}
	else iw_test_fail(ctx, "the address bar could not be created", __FILE__, __LINE__);

	DestroyWindow(host);
	app.ui.address_bar = saved_bar;
	app.ui.address_filter = saved_filter;
}

static void wp7_mode_bar_paints_button_face_background(iw_check_ctx* ctx)
{
	if (app.rel->mode_selector != IW_MODE_SELECTOR_BAR) return;
	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}
	HWND mode_bar = FindWindowExW(app.ui.main, NULL, L"ImageWalkerModeBar", NULL);
	IW_TEST_CHECK(ctx, mode_bar != NULL);
	if (mode_bar != NULL)
	{
		const COLORREF expected = GetSysColor(COLOR_BTNFACE) & 0x00FFFFFFu;
		IW_TEST_CHECK(ctx, wp7_probe_background(mode_bar, WM_ERASEBKGND) == expected);
		IW_TEST_CHECK(ctx, wp7_probe_background(mode_bar, WM_PRINTCLIENT) == expected);
	}
	iw_frame_destroy();
}

static void wp7_mode_tabs_switch_modes_on_click(iw_check_ctx* ctx)
{
	if (app.rel->mode_selector != IW_MODE_SELECTOR_TABS) return;
	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}
	HWND tabs = FindWindowExW(app.ui.main, NULL, L"ImageWalkerModeTabs", NULL);
	IW_TEST_CHECK(ctx, tabs != NULL);
	if (tabs != NULL)
	{
		RECT rc = {0, 0, 0, 0};
		GetClientRect(tabs, &rc);
		const int w = rc.right - rc.left;
		const int y = (rc.bottom - rc.top) / 2;
		static const struct
		{
			int index;
			iw_mode expected;
		} clicks[] = {
			{1, IW_MODE_METADATA}, {2, IW_MODE_FOLDERS}, {3, IW_MODE_SEARCH}, {5, IW_MODE_PRINT}, {0, IW_MODE_NORMAL},
		};
		for (size_t i = 0; i < sizeof clicks / sizeof clicks[0]; ++i)
		{
			const int x = (clicks[i].index * w) / 6 + w / 12;
			const LPARAM lp = MAKELPARAM(x, y);
			SendMessageW(tabs, WM_MOUSEMOVE, 0, lp);
			SendMessageW(tabs, WM_LBUTTONDOWN, MK_LBUTTON, lp);
			SendMessageW(tabs, WM_LBUTTONUP, 0, lp);
			MSG msg;
			while (PeekMessageW(&msg, app.ui.main, WM_COMMAND, WM_COMMAND, PM_REMOVE)) DispatchMessageW(&msg);
			IW_TEST_CHECK(ctx, iw_frame_mode() == clicks[i].expected);
		}
	}
	iw_frame_destroy();
}

static void wp7_metadata_scrolls_with_image(iw_check_ctx* ctx)
{
#define WP7_CAPTION_LINE "A long caption wraps in a narrow image viewport without horizontal scrolling. "
	static const char xmp[] =
		"<x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'>"
		"<rdf:Description rdf:about='' xmlns:dc='http://purl.org/dc/elements/1.1/'><dc:description><rdf:Alt>"
		"<rdf:li xml:lang='x-default'>" WP7_CAPTION_LINE WP7_CAPTION_LINE WP7_CAPTION_LINE WP7_CAPTION_LINE
			WP7_CAPTION_LINE WP7_CAPTION_LINE
		"Caption end.</rdf:li></rdf:Alt></dc:description></rdf:Description></rdf:RDF></x:xmpmeta>";
#undef WP7_CAPTION_LINE
	iw_wstring folder = {0};
	wchar_t first[MAX_PATH];
	wchar_t second[MAX_PATH];
	if (iw_test_temp_folder(&folder) != IW_OK || swprintf_s(first, MAX_PATH, L"%ls\\tagged.png", folder.p) < 0 ||
	    swprintf_s(second, MAX_PATH, L"%ls\\plain.bmp", folder.p) < 0)
	{
		iw_test_fail(ctx, "could not create the metadata fixture folder", __FILE__, __LINE__);
		return;
	}
	if (!wp7_write_picture(iw_wstring_cstr(first), 64, 32, 2, (iw_view_u8){(const uint8_t*)xmp, sizeof xmp - 1}) ||
	    !wp7_write_picture(iw_wstring_cstr(second), 32, 16, 1, (iw_view_u8){0}))
		iw_test_fail(ctx, "could not write both metadata fixtures", __FILE__, __LINE__);
	else if (!wp7_frame_open()) iw_test_fail(ctx, "could not open the hidden frame", __FILE__, __LINE__);
	else
	{
		const HWND pane = iw_image_pane_window();
		RECT normal = {0};
		GetClientRect(pane, &normal);
		iw_image_pane_set_percent(200);
		iw_frame_command(ID_VIEW_DESCRIPTION);
		IW_TEST_CHECK(ctx, iw_frame_mode() == IW_MODE_METADATA);
		IW_TEST_CHECK(ctx, FindWindowExW(GetParent(pane), NULL, L"Edit", NULL) == NULL);
		iw_error error;
		if (iw_folder_open(&app.folder, folder, &error) == IW_OK)
		{
			const int32_t tagged = iw_folder_find_name(&app.folder, IW_WSTR("tagged.png"), false);
			const int32_t plain = iw_folder_find_name(&app.folder, IW_WSTR("plain.bmp"), false);
			IW_TEST_CHECK(ctx, tagged >= 0 && plain >= 0);
			iw_folder_set_focus(&app.folder, tagged);
			iw_normal_view_items_changed(true);
			IW_TEST_CHECK(ctx, wp7_wait_for_image_load());
			RECT inline_rect = {0};
			GetClientRect(pane, &inline_rect);
			IW_TEST_CHECK(ctx, EqualRect(&normal, &inline_rect));
			iw_arena report_text;
			iw_arena_init_growable(&report_text, 0);
			iw_metadata_table report;
			iw_metadata_report(&report_text, &report);
			bool name = false;
			bool caption = false;
			for (size_t i = 0; i < report.count; ++i)
			{
				const iw_metadata_pair* row = &report.pairs[i];
				if (iw_wstring_eq(row->key, IW_WSTR("Name")) && iw_wstring_eq(row->value, IW_WSTR("tagged.png")))
					name = true;
				if (iw_wstring_eq(row->key, IW_WSTR("Description")) && wcsstr(row->value.p, L"Caption end.") != NULL)
					caption = true;
			}
			IW_TEST_CHECK(ctx, name && caption);
			wchar_t token[257];
			wmemset(token, L'W', ARRAYSIZE(token) - 1);
			token[ARRAYSIZE(token) - 1] = L'\0';
			iw_metadata_pair long_value = {.key = IW_WSTR("Value"), .value = iw_wstring_cstr(token)};
			iw_metadata_table wrapping = {.pairs = &long_value, .count = 1};
			const int32_t wide_height = iw_metadata_layout(&wrapping, iw_ui_px(420));
			IW_TEST_CHECK(ctx, iw_metadata_layout(&wrapping, iw_ui_px(120)) > wide_height);
			SetWindowPos(pane, NULL, 0, 0, iw_ui_px(900), iw_ui_px(180), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			GetClientRect(pane, &inline_rect);
			const bool gutter = app.rel->image_controls == IW_IMAGE_CONTROLS_GUTTER;
			const int32_t cap = inline_rect.bottom * 3 / 5;
			if (gutter)
			{
				const HWND controls[] = {iw_image_gutter_bar(), iw_image_gutter_mode_button(),
				                         iw_image_gutter_scroll(false), FindWindowExW(pane, NULL, L"Edit", NULL)};
				for (size_t i = 0; i < ARRAYSIZE(controls); ++i)
					IW_TEST_CHECK(ctx,
					              controls[i] != NULL && (GetWindowLongPtrW(controls[i], GWL_STYLE) & WS_VISIBLE) == 0);
			}
			const int32_t centre = (inline_rect.right - (gutter ? iw_ui_metric(SM_CXVSCROLL) : 0)) / 2;
			iw_image_pane_set_percent(50);
			IW_TEST_CHECK(ctx, iw_wstring_eq(iw_image_pane_scale_text(), IW_WSTR("200%")));
			IW_TEST_CHECK_EQ(ctx, wp7_probe(pane, WM_PRINTCLIENT, centre, cap - 1, false), RGB(255, 0, 0));
			IW_TEST_CHECK(ctx, wp7_probe(pane, WM_PRINTCLIENT, centre, cap, false) != RGB(255, 0, 0));
			IW_TEST_CHECK_EQ(ctx, wp7_probe(pane, WM_PRINTCLIENT, centre - cap + 1, cap / 2, false), RGB(255, 0, 0));
			IW_TEST_CHECK(ctx, wp7_probe(pane, WM_PRINTCLIENT, centre - cap - 2, cap / 2, false) != RGB(255, 0, 0));
			iw_surface painted;
			if (wp7_capture(pane, WM_PRINTCLIENT, &painted))
			{
				const int32_t heading_top = cap + iw_ui_px(8);
				const int32_t heading_height =
					iw_style_measure(IW_FONT_HEADING, IW_TEXT_NORMAL, IW_WSTR("File"), (RECT){0, 0, 100, 0}).bottom;
				const int32_t table_left = (inline_rect.right - (gutter ? iw_ui_metric(SM_CXVSCROLL) : 0) -
				                            iw_ui_px(720)) /
				                           2;
				int32_t first_ink = -1;
				for (int32_t x = 0; x < centre && first_ink < 0; ++x)
					for (int32_t y = heading_top; y < heading_top + heading_height; ++y)
						if (GetPixel(painted.dc, x, y) != iw_style_colours()->window)
						{
							first_ink = x;
							break;
						}
				IW_TEST_CHECK(ctx, first_ink >= table_left && first_ink <= table_left + iw_ui_px(4));
				iw_surface_free(&painted);
			}
			else iw_test_fail(ctx, "could not capture the metadata table", __FILE__, __LINE__);
			SetWindowPos(pane, NULL, 0, 0, iw_ui_px(190), iw_ui_px(180), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			if (gutter)
				IW_TEST_CHECK(ctx, (GetWindowLongPtrW(iw_image_gutter_scroll(true), GWL_STYLE) & WS_VISIBLE) != 0);
			IW_TEST_CHECK_EQ(ctx, wp7_probe_pixel(pane, WM_PRINTCLIENT, 50, 45), RGB(255, 0, 0));
			for (int i = 0; i < 30; ++i) SendMessageW(pane, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
			IW_TEST_CHECK(ctx, wp7_probe_pixel(pane, WM_PRINTCLIENT, 50, 45) != RGB(255, 0, 0));
			for (int i = 0; i < 30; ++i) SendMessageW(pane, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
			IW_TEST_CHECK_EQ(ctx, wp7_probe_pixel(pane, WM_PRINTCLIENT, 50, 45), RGB(255, 0, 0));

			iw_folder_set_focus(&app.folder, plain);
			iw_normal_view_items_changed(true);
			IW_TEST_CHECK(ctx, wp7_wait_for_image_load());
			iw_metadata_report(&report_text, &report);
			bool dimensions = false;
			caption = false;
			for (size_t i = 0; i < report.count; ++i)
			{
				const iw_metadata_pair* row = &report.pairs[i];
				if (iw_wstring_eq(row->key, IW_WSTR("Dimensions")) &&
				    iw_wstring_eq(row->value, IW_WSTR("32 x 16 pixels")))
					dimensions = true;
				if (wcsstr(row->value.p, L"Caption end.") != NULL) caption = true;
			}
			IW_TEST_CHECK(ctx, dimensions && !caption);
			iw_arena_free(&report_text);
			iw_frame_show_image_full_screen();
			IW_TEST_CHECK(ctx, iw_frame_full_screen() && iw_frame_mode() == IW_MODE_METADATA);
			if (gutter) IW_TEST_CHECK(ctx, (GetWindowLongPtrW(iw_image_gutter_bar(), GWL_STYLE) & WS_VISIBLE) != 0);
			for (int i = 0; i < 30; ++i) SendMessageW(pane, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
			GetClientRect(pane, &inline_rect);
			IW_TEST_CHECK_EQ(ctx,
			                 wp7_probe(pane, WM_PRINTCLIENT, inline_rect.right / 2,
			                           (inline_rect.bottom - (gutter ? iw_image_gutter_height() : 0)) / 2, false),
			                 RGB(0, 255, 0));
			iw_frame_show_image_full_screen();
			IW_TEST_CHECK(ctx, !iw_frame_full_screen() && iw_frame_mode() == IW_MODE_METADATA);
		}
		else iw_test_fail(ctx, "could not open the metadata fixture folder or pane", __FILE__, __LINE__);

		if (app.rel->info_panel)
		{
			const bool shown = app.settings.defaults.show_description;
			iw_frame_command(IW_COMMAND_IMAGE_INFO);
			IW_TEST_CHECK(ctx, app.settings.defaults.show_description != shown && iw_frame_mode() == IW_MODE_METADATA);
			iw_frame_command(IW_COMMAND_IMAGE_INFO);
		}
		iw_frame_command(ID_VIEW_DESCRIPTION);
		IW_TEST_CHECK(ctx, iw_frame_mode() == IW_MODE_NORMAL);
		if (app.rel->mode_buttons_in_toolbars)
		{
			iw_frame_command(ID_IMAGE_SHOWMETADATA);
			iw_frame_command(ID_IMAGE_SHOWMETADATA);
			IW_TEST_CHECK(ctx, iw_frame_mode() == IW_MODE_METADATA);
		}
		iw_frame_destroy();
	}
	DeleteFileW(first);
	DeleteFileW(second);
	RemoveDirectoryW(folder.p);
}

static void wp7_thumbnail_slider_resizes_items(iw_check_ctx* ctx)
{
	const int32_t previous = app.settings.thumbnail_size;
	const int32_t previous_view = app.settings.folder_view;
	iw_wstring folder = {0};
	wchar_t filename[MAX_PATH];
	if (iw_test_temp_folder(&folder) != IW_OK || swprintf_s(filename, MAX_PATH, L"%ls\\thumb.bmp", folder.p) < 0 ||
	    !wp7_write_picture(iw_wstring_cstr(filename), 512, 256, 2, (iw_view_u8){0}))
	{
		iw_test_fail(ctx, "could not create the thumbnail fixture", __FILE__, __LINE__);
		return;
	}
	iw_error error;
	if (!wp7_frame_open() || iw_folder_open(&app.folder, folder, &error) != IW_OK)
	{
		iw_test_fail(ctx, "could not open the hidden frame or folder", __FILE__, __LINE__);
		if (app.ui.main != NULL) iw_frame_destroy();
		return;
	}
	iw_folder_pane_on_folder_changed();
	iw_frame_command(ID_THUMBNAILS_THUMBNAIL);
	const HWND status = app.ui.status_bar;
	const HWND slider = FindWindowExW(status, NULL, TRACKBAR_CLASSW, NULL);
	const HWND items = iw_folder_pane_window();
	SetWindowPos(items, NULL, 0, 0, iw_ui_px(256), iw_ui_px(256), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	IW_TEST_CHECK(ctx, slider != NULL && (GetWindowLongPtrW(slider, GWL_STYLE) & WS_VISIBLE) != 0);
	if (slider != NULL)
	{
		RECT thumb = {0};
		SendMessageW(slider, TBM_GETTHUMBRECT, 0, (LPARAM)&thumb);
		POINT point = {(thumb.left + thumb.right) / 2, (thumb.top + thumb.bottom) / 2};
		MapWindowPoints(slider, status, &point, 1);
		IW_TEST_CHECK(ctx, ChildWindowFromPointEx(status, point, CWP_SKIPINVISIBLE) == slider);

		SendMessageW(slider, WM_KEYDOWN, VK_HOME, 0);
		const int32_t small_size = app.settings.thumbnail_size;
		IW_TEST_CHECK_EQ(ctx, small_size, SendMessageW(slider, TBM_GETRANGEMIN, 0, 0));
		(void)wp7_probe_background(items, WM_PRINTCLIENT);
		int32_t small_width, small_height;
		iw_folder_box(&app.folder, &small_width, &small_height);
		iw_item item = {0};
		const ULONGLONG deadline = GetTickCount64() + 5000;
		bool ready = false;
		while (GetTickCount64() < deadline)
		{
			/* The old dimensions survive cache eviction, but the preview needs a populated slot. */
			if (iw_folder_item(&app.folder, 0, &item) && item.thumb_slot != IW_SLOT_NONE)
			{
				ready = true;
				break;
			}
			Sleep(10);
		}
		IW_TEST_CHECK(ctx, ready && item.thumb.width > 0 && item.thumb.width <= small_width);
		const int32_t x = iw_ui_px(120);
		const int32_t y = iw_ui_px(100);
		const COLORREF before = wp7_probe(items, WM_PRINTCLIENT, x, y, false);
		IW_TEST_CHECK(ctx, GetRValue(before) < 240 || GetGValue(before) > 16 || GetBValue(before) > 16);
		const int32_t large_size = (int32_t)SendMessageW(slider, TBM_GETRANGEMAX, 0, 0);
		SendMessageW(slider, TBM_SETPOS, TRUE, large_size);
		SendMessageW(status, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, large_size), (LPARAM)slider);
		IW_TEST_CHECK_EQ(ctx, app.settings.thumbnail_size, large_size);
		IW_TEST_CHECK(ctx, large_size > small_size);
		const COLORREF preview = wp7_probe(items, WM_PRINTCLIENT, x, y, false);
		IW_TEST_CHECK(ctx, GetRValue(preview) >= 240 && GetGValue(preview) <= 16 && GetBValue(preview) <= 16);
		int32_t width, height;
		iw_folder_box(&app.folder, &width, &height);
		IW_TEST_CHECK(ctx, width == small_width && height == small_height);
		SendMessageW(status, WM_HSCROLL, TB_ENDTRACK, (LPARAM)slider);
		(void)wp7_probe_background(items, WM_PRINTCLIENT);
		iw_folder_box(&app.folder, &width, &height);
		IW_TEST_CHECK(ctx, width > small_width && height > small_height);
		SendMessageW(slider, WM_KEYDOWN, VK_HOME, 0);
		(void)wp7_probe_background(items, WM_PRINTCLIENT);
		iw_folder_box(&app.folder, &width, &height);
		IW_TEST_CHECK(ctx, width == small_width && height == small_height);
	}
	iw_frame_destroy();
	app.settings.thumbnail_size = previous;
	app.settings.folder_view = previous_view;
	DeleteFileW(filename);
	RemoveDirectoryW(folder.p);
}

static void wp7_print_view_recreates_with_frame(iw_check_ctx* ctx)
{
	for (int i = 0; i < 2; ++i)
	{
		if (!wp7_frame_open())
		{
			iw_test_fail(ctx, "could not open the print preview frame", __FILE__, __LINE__);
			return;
		}
		iw_frame_set_mode(IW_MODE_PRINT);
		iw_view* print = iw_frame_view(IW_VIEW_PRINT);
		const HWND canvas = print != NULL ? print->ops->image_window(print) : NULL;
		IW_TEST_CHECK(ctx, canvas != NULL && IsChild(app.ui.content, canvas));
		iw_frame_destroy();
	}
}

static void wp7_print_preview_shows_picture(iw_check_ctx* ctx)
{
	iw_wstring folder = {0};
	wchar_t filename[MAX_PATH];
	if (iw_test_temp_folder(&folder) != IW_OK)
	{
		iw_test_fail(ctx, "could not create the print preview folder", __FILE__, __LINE__);
		return;
	}
	const bool named = swprintf_s(filename, MAX_PATH, L"%ls\\preview.bmp", folder.p) >= 0;
	if (!named || !wp7_write_picture(iw_wstring_cstr(filename), 512, 256, 2, (iw_view_u8){0}))
	{
		iw_test_fail(ctx, "could not write the print preview fixture", __FILE__, __LINE__);
		if (named) DeleteFileW(filename);
		RemoveDirectoryW(folder.p);
		return;
	}
	const iw_print_settings previous = app.settings.print;
	const int32_t previous_split = app.settings.print_splitter_pos;
	app.settings.print = (iw_print_settings){.columns = 3, .rows = 3, .background = RGB(255, 255, 255)};
	app.settings.print_splitter_pos = 3 * IW_SPLITTER_MAX / 4;
	iw_error error;
	if (!wp7_frame_open() || iw_folder_open(&app.folder, folder, &error) != IW_OK)
		iw_test_fail(ctx, "could not open the print preview folder", __FILE__, __LINE__);
	else
	{
		IW_TEST_CHECK(ctx, SetWindowPos(app.ui.main, NULL, 0, 0, iw_ui_px(800), iw_ui_px(600),
		                              SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
		IW_TEST_CHECK_EQ(ctx, iw_print_picture_count(false), 1);
		iw_frame_set_mode(IW_MODE_PRINT);
		iw_view* print = iw_frame_view(IW_VIEW_PRINT);
		const HWND canvas = print != NULL ? print->ops->image_window(print) : NULL;
		iw_surface preview;
		if (canvas != NULL && wp7_capture(canvas, WM_PRINTCLIENT, &preview))
		{
			bool red = false;
			bool blue = false;
			bool white = false;
			GdiFlush();
			for (int32_t y = 0; y < preview.clip.bottom && !red; ++y)
				for (int32_t x = 0; x < preview.clip.right; ++x)
				{
					const uint8_t* pixel = preview.bits + (size_t)y * preview.stride + (size_t)x * 4;
					if (pixel[0] >= 240 && pixel[1] <= 16 && pixel[2] <= 16) blue = true;
					if (pixel[0] >= 240 && pixel[1] >= 240 && pixel[2] >= 240) white = true;
					if (pixel[2] >= 240 && pixel[1] <= 16 && pixel[0] <= 16)
					{
						red = true;
						break;
					}
				}
			++ctx->checks;
			if (!red)
			{
				char message[160];
				(void)snprintf(message, sizeof message, "preview %ldx%ld contains no red fixture pixels (white: %d, blue: %d)",
				               preview.clip.right, preview.clip.bottom, (int)white, (int)blue);
				iw_test_fail(ctx, message, __FILE__, __LINE__);
			}
			iw_surface_free(&preview);
		}
		else iw_test_fail(ctx, "could not capture the print preview canvas", __FILE__, __LINE__);
	}
	if (app.ui.main != NULL) iw_frame_destroy();
	app.settings.print_splitter_pos = previous_split;
	app.settings.print = previous;
	DeleteFileW(filename);
	RemoveDirectoryW(folder.p);
}

static const iw_test_case iw2x_wp7_frame_cases[] = {
	{"PlacementPlannerCases", wp7_placement_planner_cases},
	{"HiddenFrameStartsAtTheSavedPlacement", wp7_frame_starts_hidden_at_the_saved_placement},
	{"FullScreenFillsTheMonitorHiddenAndRestores", wp7_full_screen_fills_the_monitor_hidden_and_restores},
	{"FullScreenStripResizesIndependently", wp7_full_screen_strip_resizes_independently},
	{"CompareShowsBothPictures", wp7_compare_shows_both_pictures},
	{"JpegZoomChangesDecodeTier", wp7_jpeg_zoom_changes_decode_tier},
	{"NavigatorZoomsAndPans", wp7_navigator_zooms_and_pans},
	{"TitleNamesTheFolderAndTheRelease", wp7_title_names_the_folder_and_the_release},
	{"AddressBarPaintsChromeBackgroundWithoutRegion", wp7_address_bar_paints_chrome_background_without_region},
	{"AddressDropdownShowsFolderRows", wp7_address_dropdown_shows_folder_rows},
	{"ModeBarPaintsButtonFaceBackground", wp7_mode_bar_paints_button_face_background},
	{"ModeTabsSwitchModesOnClick", wp7_mode_tabs_switch_modes_on_click},
	{"MetadataScrollsWithImage", wp7_metadata_scrolls_with_image},
	{"ThumbnailSliderResizesItems", wp7_thumbnail_slider_resizes_items},
	{"PrintViewRecreatesWithFrame", wp7_print_view_recreates_with_frame},
	{"PrintPreviewShowsPicture", wp7_print_preview_shows_picture},
};

const iw_test_suite iw2x_wp7_frame = IW_TEST_SUITE("frame", iw2x_wp7_frame_cases);
