#include "iw_app.h"
#include "iw_test.h"

#include <ole2.h>
#include <windows.h>

/* The message loop of the legacy CMessageLoop, with the one message filter the program has: the key ladder, which
   runs on each message before it is translated and dispatched. Idle work runs once each time the queue empties, and
   again only after a message that is not idle (WM_MOUSEMOVE, WM_NCMOUSEMOVE, WM_PAINT and the caret's timer do not
   count). */
static bool iw_main_is_idle_message(const MSG* msg)
{
	switch (msg->message)
	{
	case WM_MOUSEMOVE:
	case WM_NCMOUSEMOVE:
	case WM_PAINT:
	case 0x0118: /* WM_SYSTIMER, the caret's blink */ return false;
	default: return true;
	}
}

static int iw_main_loop(void)
{
	MSG msg;
	memset(&msg, 0, sizeof msg);
	bool idle = true;
	for (;;)
	{
		if (idle && !PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE))
		{
			iw_frame_on_idle();
			idle = false;
		}
		const BOOL got = GetMessageW(&msg, NULL, 0, 0);
		if (got == -1) continue;
		if (got == 0) break;
		if (!iw_keys_pre_translate(&msg))
		{
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		if (iw_main_is_idle_message(&msg)) idle = true;
	}
	return (int)msg.wParam;
}

/* /test: the release, the settings and COM, then the in-app suites, which print their report. No window, no log. */
static int iw_main_tests(HINSTANCE instance, iw_args args)
{
	iw_app_start(&app, args, instance);
	const int failures = iw_test_run(iw2x_test_suites, iw2x_test_suite_count, app.rel->name);
	return iw_app_free(&app, failures);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR command_line, int show)
{
	(void)previous;
	(void)show;
	iw_arena_init_growable(&app.startup, 0);
	const iw_args args = iw_args_parse(&app.startup, iw_wstring_cstr(command_line));
	if (args.mode == IW_RUN_TEST) return iw_main_tests(instance, args);
	if (args.mode == IW_RUN_USAGE)
	{
		iw_args_report_usage();
		return 2;
	}
	if (!iw_app_start(&app, args, instance)) return 0;

	if (iw_frame_create(&args) != IW_OK)
	{
		iw_app_show_start_failure();
		iw_log_close(&app.log, 0);
		return 0;
	}
	const int code = iw_main_loop();
	/* A delayed-render clipboard object renders out of the frame's state, so the flush comes while the frame exists. */
	OleFlushClipboard();
	iw_frame_destroy();
	return iw_app_free(&app, code);
}
