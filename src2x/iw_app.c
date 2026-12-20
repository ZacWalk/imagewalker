#include "iw_app.h"
#include "iw_codec.h"
#include "iw_file.h"
#include "iw_style.h"

#include "resource.h"

#include <stdio.h>

#include <commctrl.h>
#include <objbase.h>
#include <ole2.h>
#include <windows.h>

/* The one state of the program. */
iw_app app;

#define IW_APP_TEXT_CAP 4096

/* A string of the release's string table, copied into the start-up arena. Empty when the arena refuses it. */
static iw_wstring iw_app_load_string(iw_arena* a, UINT id)
{
	iw_wstring out = {NULL, 0};
	wchar_t* buffer = (wchar_t*)iw_arena_alloc_uninit(a, IW_APP_TEXT_CAP * sizeof(wchar_t), sizeof(wchar_t));
	if (buffer == NULL) return out;
	const int n = LoadStringW(app.ui.instance, id, buffer, IW_APP_TEXT_CAP);
	if (n <= 0) return out;
	out.p = buffer;
	out.len = (size_t)n;
	return out;
}

/* dir, a backslash, stem and extension, in the arena with a NUL after them. */
static iw_wstring iw_app_file(iw_arena* a, iw_wstring dir, iw_wstring stem, iw_wstring extension)
{
	iw_wstring out = {NULL, 0};
	size_t total, bytes;
	if (!iw_add_size(dir.len + 1, stem.len, &total) || !iw_add_size(total, extension.len, &total) ||
	    !iw_mul_size(total + 1, sizeof(wchar_t), &bytes))
	{
		a->failed = true;
		return out;
	}
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, bytes, sizeof(wchar_t));
	if (p == NULL) return out;
	iw_wbuf b = iw_wbuf_make((iw_wslice){p, total + 1});
	iw_wbuf_add(&b, dir);
	iw_wbuf_add(&b, IW_WSTR("\\"));
	iw_wbuf_add(&b, stem);
	iw_wbuf_add(&b, extension);
	out = iw_wbuf_text(&b);
	return out;
}

/* The time as the legacy's _tstrtime wrote it: HH:MM:SS, in the arena. */
static iw_wstring iw_app_time_text(iw_arena* a)
{
	SYSTEMTIME now;
	GetLocalTime(&now);
	wchar_t text[16];
	iw_wbuf b = iw_wbuf_make((iw_wslice){text, sizeof text / sizeof text[0]});
	const WORD parts[3] = {now.wHour, now.wMinute, now.wSecond};
	for (size_t i = 0; i < 3; ++i)
	{
		if (i != 0) iw_wbuf_add(&b, IW_WSTR(":"));
		const wchar_t digits[2] = {(wchar_t)(L'0' + (parts[i] / 10) % 10), (wchar_t)(L'0' + parts[i] % 10)};
		iw_wbuf_add(&b, iw_wstring_make(digits, 2));
	}
	return iw_arena_wstring(a, iw_wbuf_text(&b));
}

/* A format with one %s, the way the release's messages are written (IDS_STARTED_AT): the first %s takes the
   argument. */
static iw_wstring iw_app_format_one(iw_arena* a, iw_wstring format, iw_wstring argument)
{
	iw_wstring out = {NULL, 0};
	size_t at = format.len;
	for (size_t i = 0; i + 1 < format.len; ++i)
	{
		if (format.p[i] == L'%' && format.p[i + 1] == L's')
		{
			at = i;
			break;
		}
	}
	size_t total, bytes;
	if (!iw_add_size(format.len, argument.len, &total) || !iw_mul_size(total + 1, sizeof(wchar_t), &bytes))
	{
		a->failed = true;
		return out;
	}
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, bytes, sizeof(wchar_t));
	if (p == NULL) return out;
	iw_wbuf b = iw_wbuf_make((iw_wslice){p, total + 1});
	iw_wbuf_add(&b, iw_wstring_make(format.p, at));
	iw_wbuf_add(&b, argument);
	if (at < format.len) iw_wbuf_add(&b, iw_wstring_make(format.p + at + 2, format.len - at - 2));
	out = iw_wbuf_text(&b);
	return out;
}

/* The help button of the start-up boxes opens the contact topic, as the legacy's ErrorBoxCallBack did. */
static void CALLBACK iw_app_box_help(LPHELPINFO info)
{
	(void)info;
	iw_help_open(app.ui.main, IW_HELP_CONTACT_SUPPORT);
}

/* The start-up message box of the legacy (IW::CMessageBoxIndirect): caption ImageWalker, the error icon, OK and
   Help. */
static void iw_app_box(iw_wstring text)
{
	MSGBOXPARAMSW box;
	memset(&box, 0, sizeof box);
	box.cbSize = sizeof box;
	box.hwndOwner = app.ui.main;
	box.lpszText = text.p;
	box.lpszCaption = L"ImageWalker";
	box.dwStyle = MB_ICONHAND | MB_OK | MB_HELP;
	box.dwContextHelpId = IW_HELP_CONTACT_SUPPORT;
	box.lpfnMsgBoxCallback = iw_app_box_help;
	box.dwLanguageId = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
	MessageBoxIndirectW(&box);
}

static void iw_app_box_resource(UINT id)
{
	const iw_wstring text = iw_app_load_string(&app.startup, id);
	if (text.p != NULL) iw_app_box(text);
}

bool iw_app_start(iw_app* state, iw_args args, HINSTANCE instance)
{
	iw_arena* a = &state->startup;
	/* The log's lock is made here, before any thread can log: /test never opens the log, and two threads must not make
	   it at once. */
	iw_log_init(&state->log);
	state->rel = iw_release_get();
	state->ui.instance = instance;
	state->nav.history_pos = -1;
	iw_arena_init_growable(&state->nav.arena, 4096);
	state->testing = args.mode == IW_RUN_TEST;
	state->exe_stem = iw_module_stem(a);
	state->module_dir = iw_module_dir(a);
	state->settings_path = iw_app_file(a, state->module_dir, state->exe_stem, IW_WSTR(".ini"));
	state->log_path = iw_app_file(a, state->module_dir, state->exe_stem, IW_WSTR(".log"));

	if (!state->testing)
	{
		iw_crash_install(&state->crash, state->rel->crash_name);
		iw_log_open(&state->log, state->module_dir, state->exe_stem);
	}

	/* /test starts COM alone, as the legacy did: its controls and OLE are the tests' business. */
	const HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	if (!state->testing)
	{
		if (FAILED(com) || FAILED(OleInitialize(NULL)))
		{
			iw_app_box_resource(IDS_FAILEDTOSTART_OLE);
			return false;
		}
		const INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_COOL_CLASSES | ICC_BAR_CLASSES |
		                                                            ICC_USEREX_CLASSES | ICC_DATE_CLASSES};
		if (!InitCommonControlsEx(&controls))
		{
			iw_app_box_resource(IDS_FAILEDTOREGISTERCOMMONCONTROLS);
			return false;
		}
		const iw_wstring format = iw_app_load_string(a, IDS_STARTED_AT);
		if (format.p != NULL)
		{
			const iw_wstring line = iw_app_format_one(a, format, iw_app_time_text(a));
			if (line.p != NULL) iw_log_info(&state->log, line);
		}
	}

	iw_settings_load(&state->settings, state->settings_path);
	iw_codec_set_auto_rotate(state->settings.defaults.exif_auto_rotate);
	iw_folder_workers_set_options(state->settings.defaults.walk_folders, state->settings.defaults.hidden);
	iw_style_set_palette(state->rel, state->settings.defaults.mood, state->settings.defaults.black_background);
	state->text_extent = iw_style_text_extent();
	return true;
}

int iw_app_free(iw_app* state, int exit_code)
{
	state->exiting = true;
	iw_workers_stop(&state->workers);
	iw_settings_save(&state->settings);
	iw_arena_free(&state->settings.strings);
	iw_arena_free(&state->nav.arena);
	if (!state->testing) OleUninitialize();
	CoUninitialize();
	if (!state->testing) iw_log_close(&state->log, exit_code);
	iw_arena_free(&state->startup);
	return exit_code;
}

void iw_app_show_start_failure(void)
{
	/* IW::startup_exception's default message, which the legacy wrote between the two paragraphs. */
	const iw_wstring start = iw_app_load_string(&app.startup, IDS_FAILEDTOSTART);
	const iw_wstring advice = iw_app_load_string(&app.startup, IDS_REINSTALL);
	if (start.p == NULL || advice.p == NULL) return;
	const iw_wstring cause = IW_WSTR("Failed to start up");
	size_t total;
	if (!iw_add_size(start.len + advice.len, cause.len + 8 + 1, &total)) return;
	wchar_t* text = (wchar_t*)iw_arena_alloc_uninit(&app.startup, total * sizeof(wchar_t), sizeof(wchar_t));
	if (text == NULL) return;
	iw_wbuf b = iw_wbuf_make((iw_wslice){text, total});
	iw_wbuf_add(&b, start);
	iw_wbuf_add(&b, IW_WSTR("\r\n\r\n"));
	iw_wbuf_add(&b, cause);
	iw_wbuf_add(&b, IW_WSTR("\r\n\r\n"));
	iw_wbuf_add(&b, advice);
	iw_app_box(iw_wbuf_text(&b));
}
