/* ImageWalker 2.0, 2.2 and 2.3 in C: the command line.

   The legacy main.cpp and AppMainFrame.cpp read it in two ways, and this module keeps both. /test is recognised in the text
   after the program's name, as the legacy's IsRequested did. The --screenshot arguments are read from the whole command
   line, through CommandLineToArgvW, as the legacy's window_screenshot.h read them, and their paths are made absolute from
   the current folder. A path to open is the text after the program's name, with its quotes removed when it starts with one,
   as the legacy's CommandLineToPath did. */

#include "iw_sys.h"
#include "iw_file.h"
#include "iw_test.h"

#include <shellapi.h>
#include <string.h>
#include <wchar.h>

typedef struct iw_screenshot_request
{
	bool enabled;
	iw_wstring output;
	iw_wstring input;
} iw_screenshot_request;

static iw_wstring iw_args_empty(void)
{
	iw_wstring empty = {NULL, 0};
	return empty;
}

static bool iw_args_wide_equal(const wchar_t* a, const wchar_t* b)
{
	return wcscmp(a, b) == 0;
}

/* The arguments of --screenshot, as the legacy's iw::screenshot::parse read them. The request is enabled once the first
   argument is --screenshot; it has an output only when the arguments are complete and valid. */
static iw_screenshot_request iw_args_screenshot(iw_arena* a, int argc, const wchar_t* const* argv)
{
	iw_screenshot_request request = {false, iw_args_empty(), iw_args_empty()};
	if (argc < 2 || argv[1] == NULL || !iw_args_wide_equal(argv[1], L"--screenshot")) return request;
	request.enabled = true;
	if ((argc != 3 && argc != 4) || argv[2] == NULL || argv[2][0] == 0) return request;

	const iw_wstring given = iw_wstring_cstr(argv[2]);
	const iw_wstring output = iw_path_absolute(a, given);
	if (output.len == 0) return request;
	const iw_wstring extension = iw_path_extension(output);
	if (!iw_wstring_eq_ci(extension, IW_WSTR(".png"))) return request;

	iw_wstring input = iw_args_empty();
	if (argc == 4)
	{
		if (argv[3] == NULL || argv[3][0] == 0) return request;
		input = iw_path_absolute(a, iw_wstring_cstr(argv[3]));
		if (input.len == 0) return request;
		const DWORD attributes = GetFileAttributesW(iw_path_extended(a, input).p);
		if (attributes == INVALID_FILE_ATTRIBUTES) return request;
	}
	request.output = output;
	request.input = input;
	return request;
}

/* The path to open: the text as given, with every quote taken out when it starts with one. */
static iw_wstring iw_args_path(iw_arena* a, iw_wstring command_line)
{
	if (command_line.len == 0) return iw_args_empty();
	if (command_line.p[0] != L'"') return iw_arena_wstring(a, command_line);

	size_t kept = 0;
	for (size_t i = 0; i < command_line.len; ++i)
		if (command_line.p[i] != L'"') ++kept;
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, (kept + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return iw_args_empty();
	size_t at = 0;
	for (size_t i = 0; i < command_line.len; ++i)
		if (command_line.p[i] != L'"') p[at++] = command_line.p[i];
	p[kept] = 0;
	return iw_wstring_make(p, kept);
}

iw_args iw_args_parse_argv(iw_arena* a, iw_wstring command_line, int argc, const wchar_t* const* argv)
{
	iw_args args;
	args.mode = IW_RUN_NORMAL;
	args.path = iw_args_empty();
	args.screenshot = iw_args_empty();

	if (iw_test_requested(command_line))
	{
		args.mode = IW_RUN_TEST;
		return args;
	}

	const iw_screenshot_request request = iw_args_screenshot(a, argc, argv);
	if (request.enabled)
	{
		if (request.output.len == 0)
		{
			args.mode = IW_RUN_USAGE;
			return args;
		}
		args.mode = IW_RUN_SCREENSHOT;
		args.path = request.input;
		args.screenshot = request.output;
		return args;
	}

	args.path = iw_args_path(a, command_line);
	return args;
}

iw_args iw_args_parse(iw_arena* a, iw_wstring command_line)
{
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	iw_args args = iw_args_parse_argv(a, command_line, argv != NULL ? argc : 0, (const wchar_t* const*)argv);
	if (argv != NULL) LocalFree(argv);
	return args;
}

void iw_args_report_usage(void)
{
	iw_screenshot_report(IW_WSTR("usage: --screenshot <new PNG file> [existing folder or image]"), iw_args_empty());
}
