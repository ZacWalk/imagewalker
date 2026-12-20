/* The entry point: the order a run goes in, the message loop, and the teardown. The application's one state is here. */

#include "iw_app.h"
#include "resource.h"

#include <inttypes.h>
#include <stdio.h>

iw_app_state iw_app;

static const char kPlacement[] = "Window";

static bool is_blank(uint8_t c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* The command line as UTF-8 in forever: its quotes removed, and the blanks at either end trimmed. */
static iw_string command_line_text(const wchar_t* wide, size_t len)
{
	const iw_string empty = IW_STR("");
	if (len == 0) return empty;
	const iw_string utf8 = iw_text_utf8_arena(&iw_app.forever, wide, len);
	if (utf8.p == NULL) return empty;
	const iw_slice_u8 kept = iw_arena_bytes(&iw_app.forever, utf8.len);
	if (kept.p == NULL) return empty;
	size_t n = 0;
	for (size_t i = 0; i < utf8.len; ++i)
		if (utf8.p[i] != '"') kept.p[n++] = utf8.p[i];
	size_t start = 0;
	size_t end = n;
	while (start < end && is_blank(kept.p[start])) ++start;
	while (end > start && is_blank(kept.p[end - 1])) --end;
	return iw_string_make(kept.p + start, end - start);
}

/* The screenshot report: "ImageWalker screenshot: " and the text to stderr, and to the debugger. iw_app.h declares no
   report of its own, so the one line the entry point writes is made here. */
static void report_screenshot(iw_string text)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_string prefix = IW_STR("ImageWalker screenshot: ");
	iw_string_buf line = iw_string_buf_make(iw_arena_bytes(&iw_app.scratch, prefix.len + text.len + 2));
	iw_string_buf_add(&line, prefix);
	iw_string_buf_add(&line, text);
	iw_string_buf_add(&line, IW_STR("\n"));
	const HANDLE error = GetStdHandle(STD_ERROR_HANDLE);
	DWORD written = 0;
	if (error != NULL && error != INVALID_HANDLE_VALUE)
		WriteFile(error, iw_string_buf_text(&line).p, (DWORD)line.len, &written, NULL);
	const iw_wslice wide = iw_text_wide_arena(&iw_app.scratch, text);
	OutputDebugStringW(wide.p);
	iw_arena_restore(&iw_app.scratch, mark);
}

/* Background jobs come back as work items rather than as a pointer in a message parameter, so the loop looks at the
   queue as well as at input. */
static int32_t run_message_loop(void)
{
	MSG message = {0};
	const HANDLE dispatch = iw_ui_handle();
	for (;;)
	{
		iw_ui_drain();
		if (!PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE))
		{
			/* Block on input and on the queue together, so a finished job wakes the loop without a message. */
			iw_wait_message_or_handles(&dispatch, 1, INFINITE);
			continue;
		}
		const BOOL result = GetMessageW(&message, NULL, 0, 0);
		if (result == -1)
		{
			iw_log_last_error(IW_STR("GetMessage"));
			return 1;
		}
		if (result == 0) break;
		if (!iw_frame_pre_translate(&message))
		{
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	}
	return (int32_t)message.wParam;
}

/* Shows the frame, the splash over it, and runs the loop until the window is gone. Returns the exit code. */
static int32_t run_frame(int show, bool screenshot)
{
	const HWND frame = iw_app.frame.hwnd;
	if (screenshot) ShowWindow(frame, SW_SHOWNOACTIVATE);
	else if (!iw_settings_restore_placement(frame, kPlacement)) ShowWindow(frame, show);
#ifndef _DEBUG
	if (!screenshot && !IsIconic(frame)) iw_splash_show(&iw_app.splash, frame);
#endif
	UpdateWindow(frame);

	iw_log_write(IW_LOG_INFO, IW_STR("entering message loop"));
	int32_t code = 1;
	if (iw_shot_timer_start(&iw_app.shot, frame))
	{
		code = iw_shot_timer_result(&iw_app.shot, run_message_loop());
	}
	else
	{
		report_screenshot(IW_STR("could not start the capture timer."));
		DestroyWindow(frame);
	}
	if (IsWindow(iw_app.frame.hwnd)) DestroyWindow(iw_app.frame.hwnd);
	return code;
}

/* After window destruction, cancel pending jobs before stopping workers so a late result has nothing to complete into. */
static void close_panes(void)
{
	InterlockedIncrement(&iw_app.items.thumb_order);
	iw_worker_stop(&iw_app.items.directory);
	iw_worker_stop(&iw_app.items.loader);
	iw_app.items.alive = false;
	if (iw_app.items.font != NULL) DeleteObject(iw_app.items.font);
	iw_folder_close(&iw_app.items.folder);
	iw_app.items.has_folder = false;

	InterlockedIncrement(&iw_app.image.load_order);
	InterlockedIncrement(&iw_app.image.scale_order);
	iw_worker_stop(&iw_app.image.loader);
	iw_app.image.alive = false;
	iw_dib_close(&iw_app.image.preview);
	iw_dib_close(&iw_app.image.scaled);
	for (size_t i = 0; i < iw_app.image.cell_count; ++i) iw_dib_close(&iw_app.image.cells[i].dib);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR command_line, int show)
{
	(void)instance;
	(void)previous;
	iw_arena_init_growable(&iw_app.forever, 0);
	iw_arena_init_growable(&iw_app.scratch, 0);
	/* Before anything else: the test run reports through a modal box, and a faulting case must reach the harness. */
	if (iw_test_requested(command_line)) return iw_test_run(IW_STR("ImageWalker 1.0"));

	const iw_shot_request screenshot = iw_shot_command_line(&iw_app.forever);
	if (screenshot.enabled && screenshot.output.len == 0)
	{
		iw_shot_report_usage();
		return 2;
	}
	iw_app.shot.request = screenshot;

	iw_paths_init();
	iw_crash_install(IW_STR("imagewalker10"));
	iw_log_open(IW_STR("ImageWalker 1.0"));
	if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)))
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Shell COM initialization failed"));
		return 1;
	}

	INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_WIN95_CLASSES | ICC_USEREX_CLASSES | ICC_LINK_CLASS};
	if (!InitCommonControlsEx(&icc)) iw_log_last_error(IW_STR("InitCommonControlsEx"));

	if (screenshot.enabled)
		iw_app.command_line = iw_text_utf8_arena(&iw_app.forever, screenshot.input.p, screenshot.input.len);
	else iw_app.command_line = command_line_text(command_line, (size_t)lstrlenW(command_line));

	const bool jobs = iw_jobs_init();
	if (!jobs) iw_log_write(IW_LOG_ERROR, IW_STR("Failed to create the work queues"));
	int32_t code = 1;
	bool panes = false;
	if (jobs)
	{
		if (iw_frame_create() == NULL)
		{
			iw_log_write(IW_LOG_ERROR, IW_STR("Failed to create the main frame"));
			if (screenshot.enabled) report_screenshot(IW_STR("could not open the capture window or requested input."));
		}
		else
		{
			panes = iw_app.frame.ready;
			code = run_frame(show, screenshot.enabled);
		}

		/* Close before the panes go, not after: nothing drains this queue once the loop has returned. */
		iw_ui_close();
		if (panes) close_panes();
	}
	iw_dib_close(&iw_app.splash.dib);

	CoUninitialize();
	char text[64];
	snprintf(text, sizeof text, "exit code %" PRId32, code);
	iw_log_write(IW_LOG_INFO, iw_string_cstr(text));
	/* Shuts the work queues down: the queue is already closed, so this only confirms it. */
	if (jobs) iw_ui_close();
	iw_log_close();
	iw_shot_timer_stop(&iw_app.shot);
	return code;
}
