#include "iw_test.h"

#include <inttypes.h>
#include <stdio.h>

#include <commctrl.h>
#include <windows.h>

/* Defined in iw_test_seh_win.c, the one fenced file of the harness: it runs a case and reports a fault as a failure. */
bool iw_test_call_guarded(iw_test_fn fn, iw_check_ctx* ctx);

#define IW_TEST_NAME_WIDTH 48
#define IW_TEST_MAX_DEPTH 64
#define IW_TEST_OUTPUT_BUF 1024
#define IW_TEST_FAIL_BUF 2048

static const wchar_t iw_test_folder_prefix[] = L"ImageWalker-test-";
static const wchar_t iw_test_geometry_property[] = L"ImageWalker.Test.HiddenGeometry";

/* The run's state. Strings the run makes (the banner's text, its folders' names) come from one growable arena, freed
   when the run ends. */
static struct
{
	iw_arena arena;
	bool arena_ready;
	iw_wstring run_folder; /* the folder the run's cases make their files in, made on first use */
	bool run_folder_made;
	uint32_t case_folders; /* folders handed out to cases, for their names */
} iw_test_state;

/* ---- Output ------------------------------------------------------------------------------------------------------ */

/* The standard output when there is one, as the legacy test runner found it: these are /SUBSYSTEM:WINDOWS programs,
   so the C runtime does not bind stdout, and the handle is written directly. Otherwise the parent's console, else
   nothing. */
static HANDLE iw_test_output(void)
{
	static HANDLE handle;
	static bool resolved;
	if (resolved) return handle;
	resolved = true;
	const HANDLE inherited = GetStdHandle(STD_OUTPUT_HANDLE);
	if (inherited != NULL && inherited != INVALID_HANDLE_VALUE && GetFileType(inherited) != FILE_TYPE_UNKNOWN)
	{
		handle = inherited;
		return handle;
	}
	if (!AttachConsole(ATTACH_PARENT_PROCESS) && GetConsoleWindow() == NULL) return NULL;
	handle = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
	                     FILE_ATTRIBUTE_NORMAL, NULL);
	return handle;
}

/* Writes text that snprintf produced; n is what snprintf reports, which may be more than the buffer holds. */
static void iw_test_emit(const char* text, size_t buffer_size, int n)
{
	if (n <= 0) return;
	size_t len = (size_t)n;
	if (len >= buffer_size) len = buffer_size - 1;
	const HANDLE out = iw_test_output();
	DWORD written = 0;
	if (out != NULL) WriteFile(out, text, (DWORD)len, &written, NULL);
}

void iw_test_fail(iw_check_ctx* ctx, const char* expression, const char* file, int line)
{
	char text[IW_TEST_FAIL_BUF];
	const int n = snprintf(text, sizeof text, "\r\n    FAIL %s(%d): %s", file, line, expression);
	iw_test_emit(text, sizeof text, n);
	ctx->failures++;
}

/* ---- Offscreen windows ------------------------------------------------------------------------------------------- */

/* Native dialogs still run their real modal loops, but only this test thread's top-level windows are placed outside the
   desktop and refused activation. */
static void iw_test_place(int* x, int* y, int width, int height)
{
	*x = GetSystemMetrics(SM_XVIRTUALSCREEN) - (width > 0 ? width : 640) - 64;
	*y = GetSystemMetrics(SM_YVIRTUALSCREEN) - (height > 0 ? height : 480) - 64;
}

static LRESULT CALLBACK iw_test_creation_hook(int code, WPARAM wparam, LPARAM lparam)
{
	if (code == HCBT_ACTIVATE || code == HCBT_SETFOCUS) return 1;
	if (code == HCBT_CREATEWND)
	{
		CREATESTRUCTW* window = ((CBT_CREATEWNDW*)lparam)->lpcs;
		if (!(window->style & WS_CHILD))
		{
			iw_test_place(&window->x, &window->y, window->cx, window->cy);
			window->dwExStyle = (window->dwExStyle & ~WS_EX_APPWINDOW) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
		}
	}
	return CallNextHookEx(NULL, code, wparam, lparam);
}

static LRESULT CALLBACK iw_test_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                            DWORD_PTR data)
{
	(void)id;
	(void)data;
	if (message == WM_NCDESTROY)
	{
		RemovePropW(window, iw_test_geometry_property);
		RemoveWindowSubclass(window, iw_test_window_proc, 1);
	}
	const LRESULT result = DefSubclassProc(window, message, wparam, lparam);
	if (message == WM_WINDOWPOSCHANGING)
	{
		WINDOWPOS* position = (WINDOWPOS*)lparam;
		if (GetPropW(window, iw_test_geometry_property))
		{
			position->flags = (position->flags & ~SWP_SHOWWINDOW) | SWP_HIDEWINDOW | SWP_NOACTIVATE;
		}
		else
		{
			RECT bounds;
			GetWindowRect(window, &bounds);
			const int width = position->flags & SWP_NOSIZE ? bounds.right - bounds.left : position->cx;
			const int height = position->flags & SWP_NOSIZE ? bounds.bottom - bounds.top : position->cy;
			iw_test_place(&position->x, &position->y, width, height);
			position->flags = (position->flags & ~SWP_NOMOVE) | SWP_NOACTIVATE;
		}
	}
	return result;
}

static LRESULT CALLBACK iw_test_positioning_hook(int code, WPARAM wparam, LPARAM lparam)
{
	if (code >= 0)
	{
		const CWPSTRUCT* message = (const CWPSTRUCT*)lparam;
		const LONG_PTR style = GetWindowLongPtrW(message->hwnd, GWL_STYLE);
		if ((message->message == WM_CREATE || message->message == WM_INITDIALOG) && (style & (LONG_PTR)WS_CHILD) == 0)
		{
			SetWindowSubclass(message->hwnd, iw_test_window_proc, 1, 0);
			LONG_PTR ex = GetWindowLongPtrW(message->hwnd, GWL_EXSTYLE);
			ex = (ex & ~(LONG_PTR)WS_EX_APPWINDOW) | (LONG_PTR)(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
			SetWindowLongPtrW(message->hwnd, GWL_EXSTYLE, ex);
		}
	}
	return CallNextHookEx(NULL, code, wparam, lparam);
}

bool iw_test_preserve_geometry(HWND window)
{
	ShowWindow(window, SW_HIDE);
	return SetPropW(window, iw_test_geometry_property, (HANDLE)(uintptr_t)1) != FALSE;
}

bool iw_test_outside_desktop(HWND window)
{
	RECT bounds, intersection;
	if (!GetWindowRect(window, &bounds)) return false;
	const int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
	const int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
	const RECT desktop = {x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
	return !IntersectRect(&intersection, &bounds, &desktop);
}

/* ---- Folders for the run's files --------------------------------------------------------------------------------- */

/* A string in the run's arena with a NUL after it: Windows takes the path as a terminated string. The separator is
   added unless dir already ends with one. */
static iw_wstring iw_test_join(iw_arena* a, iw_wstring dir, const wchar_t* name)
{
	iw_wstring out = {NULL, 0};
	const size_t name_len = wcslen(name);
	const bool separator = dir.len != 0 && dir.p[dir.len - 1] != L'\\';
	size_t total, bytes;
	if (!iw_add_size(dir.len + (separator ? 1 : 0), name_len, &total) ||
	    !iw_mul_size(total + 1, sizeof(wchar_t), &bytes))
	{
		a->failed = true;
		return out;
	}
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, bytes, sizeof(wchar_t));
	if (p == NULL) return out;
	if (dir.len != 0) memcpy(p, dir.p, dir.len * sizeof(wchar_t));
	if (separator) p[dir.len] = L'\\';
	const size_t at = dir.len + (separator ? 1 : 0);
	memcpy(p + at, name, name_len * sizeof(wchar_t));
	p[total] = 0;
	out.p = p;
	out.len = total;
	return out;
}

/* The temporary folder, ending in a backslash, as GetTempPathW gives it. */
static bool iw_test_temp_dir(iw_arena* a, iw_wstring* out)
{
	wchar_t temp[MAX_PATH];
	const DWORD n = GetTempPathW(MAX_PATH, temp);
	if (n == 0 || n >= MAX_PATH) return false;
	*out = iw_arena_wstring(a, iw_wstring_make(temp, n));
	return out->p != NULL;
}

/* Whether the process that made a folder is still running. Access denied means it is, though it cannot be opened. */
static bool iw_test_process_alive(DWORD pid)
{
	const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
	if (process == NULL) return GetLastError() == ERROR_ACCESS_DENIED;
	const bool alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
	CloseHandle(process);
	return alive;
}

/* One folder of a removal walk. Its listing stays open while its children are removed, so the walk holds one listing
   per folder on the path and never more than IW_TEST_MAX_DEPTH. */
typedef struct iw_test_walk
{
	iw_wstring path;
	HANDLE search;
	bool started;
} iw_test_walk;

/* The next entry of a folder's listing, the names . and .. left out. False when the listing is done, and its handle is
   closed then. */
static bool iw_test_next_entry(iw_test_walk* walk, WIN32_FIND_DATAW* find, iw_arena* a)
{
	for (;;)
	{
		bool more;
		if (!walk->started)
		{
			walk->started = true;
			const iw_wstring pattern = iw_test_join(a, walk->path, L"*");
			if (pattern.p == NULL) return false;
			walk->search = FindFirstFileW(pattern.p, find);
			more = walk->search != INVALID_HANDLE_VALUE;
		}
		else
		{
			more = walk->search != INVALID_HANDLE_VALUE && FindNextFileW(walk->search, find);
		}
		if (!more)
		{
			if (walk->search != INVALID_HANDLE_VALUE) FindClose(walk->search);
			walk->search = INVALID_HANDLE_VALUE;
			return false;
		}
		if (wcscmp(find->cFileName, L".") != 0 && wcscmp(find->cFileName, L"..") != 0) return true;
	}
}

/* Removes a folder and everything in it, with an explicit stack. A folder nested deeper than IW_TEST_MAX_DEPTH stays,
   and so do the folders above it. */
static void iw_test_remove_tree(iw_arena* a, iw_wstring root)
{
	iw_test_walk stack[IW_TEST_MAX_DEPTH];
	for (size_t i = 0; i < IW_TEST_MAX_DEPTH; ++i)
	{
		stack[i].path.p = NULL;
		stack[i].path.len = 0;
		stack[i].search = INVALID_HANDLE_VALUE;
		stack[i].started = false;
	}
	stack[0].path = root;
	size_t depth = 1;
	while (depth > 0)
	{
		iw_test_walk* top = &stack[depth - 1];
		WIN32_FIND_DATAW find;
		if (!iw_test_next_entry(top, &find, a))
		{
			RemoveDirectoryW(top->path.p);
			depth--;
			continue;
		}
		const iw_wstring child = iw_test_join(a, top->path, find.cFileName);
		if (child.p == NULL) break;
		if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		{
			if (depth < IW_TEST_MAX_DEPTH)
			{
				stack[depth].path = child;
				stack[depth].search = INVALID_HANDLE_VALUE;
				stack[depth].started = false;
				depth++;
			}
		}
		else
		{
			SetFileAttributesW(child.p, FILE_ATTRIBUTE_NORMAL);
			DeleteFileW(child.p);
		}
	}
}

/* Removes the run folders of earlier runs that were killed before they could clean up: any folder named for a process
   that is no longer running. The current process's folder is never one of them. */
static void iw_test_remove_stale_folders(iw_arena* a)
{
	iw_wstring temp;
	if (!iw_test_temp_dir(a, &temp)) return;
	const iw_wstring pattern = iw_test_join(a, temp, L"ImageWalker-test-*");
	if (pattern.p == NULL) return;
	const size_t prefix_len = wcslen(iw_test_folder_prefix);
	WIN32_FIND_DATAW find;
	const HANDLE search = FindFirstFileW(pattern.p, &find);
	if (search == INVALID_HANDLE_VALUE) return;
	do
	{
		if ((find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
		if (wcsncmp(find.cFileName, iw_test_folder_prefix, prefix_len) != 0) continue;
		const wchar_t* digits = find.cFileName + prefix_len;
		uint64_t pid = 0;
		bool numeric = *digits != 0;
		for (const wchar_t* d = digits; *d != 0 && numeric; ++d)
		{
			numeric = *d >= L'0' && *d <= L'9' && pid <= UINT32_MAX;
			if (numeric) pid = pid * 10 + (uint64_t)(*d - L'0');
		}
		if (!numeric || pid > UINT32_MAX || iw_test_process_alive((DWORD)pid)) continue;
		const iw_wstring folder = iw_test_join(a, temp, find.cFileName);
		if (folder.p != NULL) iw_test_remove_tree(a, folder);
	} while (FindNextFileW(search, &find));
	FindClose(search);
}

iw_status iw_test_temp_folder(iw_wstring* folder)
{
	iw_arena* a = &iw_test_state.arena;
	if (!iw_test_state.arena_ready) return IW_FAILED;
	if (!iw_test_state.run_folder_made)
	{
		iw_wstring temp;
		if (!iw_test_temp_dir(a, &temp)) return IW_FAILED;
		wchar_t name[64];
		iw_wbuf b = iw_wbuf_make((iw_wslice){name, sizeof name / sizeof name[0]});
		iw_wbuf_add(&b, IW_WSTR("ImageWalker-test-"));
		iw_wbuf_add_u64(&b, GetCurrentProcessId());
		const iw_wstring run = iw_test_join(a, temp, b.p);
		if (run.p == NULL) return IW_FAILED;
		iw_test_remove_tree(a, run); /* this process's folder from an earlier run that had the same process id */
		if (!CreateDirectoryW(run.p, NULL)) return IW_FAILED;
		iw_test_state.run_folder = run;
		iw_test_state.run_folder_made = true;
	}
	wchar_t name[32];
	iw_wbuf b = iw_wbuf_make((iw_wslice){name, sizeof name / sizeof name[0]});
	iw_wbuf_add(&b, IW_WSTR("case-"));
	iw_wbuf_add_u64(&b, iw_test_state.case_folders);
	const iw_wstring child = iw_test_join(a, iw_test_state.run_folder, b.p);
	if (child.p == NULL || !CreateDirectoryW(child.p, NULL)) return IW_FAILED;
	iw_test_state.case_folders++;
	*folder = child;
	return IW_OK;
}

/* ---- The command line -------------------------------------------------------------------------------------------- */

bool iw_test_requested(iw_wstring command_line)
{
	bool at_token_start = true;
	bool in_quotes = false;
	for (size_t i = 0; i < command_line.len; ++i)
	{
		const wchar_t c = command_line.p[i];
		if (c == L'"')
		{
			in_quotes = !in_quotes;
			at_token_start = false;
			continue;
		}
		if (c == L' ' || c == L'\t')
		{
			at_token_start = !in_quotes;
			continue;
		}
		if (at_token_start && !in_quotes && (c == L'/' || c == L'-') && command_line.len - (i + 1) >= 4 &&
		    iw_wstring_eq_ci(iw_wstring_sub(command_line, i + 1, 4), IW_WSTR("test")))
		{
			const size_t after = i + 5;
			if (after == command_line.len || command_line.p[after] == L' ' || command_line.p[after] == L'\t')
				return true;
		}
		at_token_start = false;
	}
	return false;
}

/* ---- The run ----------------------------------------------------------------------------------------------------- */

int iw_test_run(const iw_test_suite* const* suites, size_t suite_count, iw_wstring release_name)
{
	iw_arena* a = &iw_test_state.arena;
	iw_arena_init_growable(a, 0);
	iw_test_state.arena_ready = true;
	iw_test_state.run_folder = (iw_wstring){NULL, 0};
	iw_test_state.run_folder_made = false;
	iw_test_state.case_folders = 0;

	const iw_string name = iw_wide_to_utf8(a, release_name);
	const char* name_text = name.len != 0 ? (const char*)name.p : "";
	char banner[IW_TEST_OUTPUT_BUF];
	const int banner_len = snprintf(banner, sizeof banner, "%.*s tests\r\n", (int)name.len, name_text);
	iw_test_emit(banner, sizeof banner, banner_len);
	iw_test_remove_stale_folders(a);

	const HHOOK creation = SetWindowsHookExW(WH_CBT, iw_test_creation_hook, NULL, GetCurrentThreadId());
	const HHOOK positioning = SetWindowsHookExW(WH_CALLWNDPROC, iw_test_positioning_hook, NULL, GetCurrentThreadId());
	int result = 1;
	if (creation == NULL || positioning == NULL)
	{
		static const char refusal[] = "FAIL: cannot isolate native test windows; no cases run.\r\n";
		iw_test_emit(refusal, sizeof refusal, (int)(sizeof refusal - 1));
	}
	else
	{
		uint32_t total = 0;
		uint32_t failed = 0;
		uint32_t checks = 0;
		uint32_t failures = 0;
		for (size_t s = 0; s < suite_count; ++s)
		{
			for (size_t c = 0; c < suites[s]->count; ++c)
			{
				const iw_test_case* item = &suites[s]->cases[c];
				total++;
				iw_check_ctx ctx;
				ctx.case_name = item->name;
				ctx.checks = 0;
				ctx.failures = 0;

				char line[IW_TEST_OUTPUT_BUF];
				iw_test_emit(line, sizeof line, snprintf(line, sizeof line, "  %-*s", IW_TEST_NAME_WIDTH, item->name));
				if (!iw_test_call_guarded(item->fn, &ctx))
					iw_test_fail(&ctx, "unhandled structured exception", item->name, 0);
				checks += ctx.checks;
				failures += ctx.failures;
				if (ctx.failures == 0)
				{
					static const char passed[] = " ok\r\n";
					iw_test_emit(passed, sizeof passed, (int)(sizeof passed - 1));
				}
				else
				{
					failed++;
					iw_test_emit(line, sizeof line,
					             snprintf(line, sizeof line, "\r\n  %-*s FAILED\r\n", IW_TEST_NAME_WIDTH, item->name));
				}
			}
		}
		char summary[IW_TEST_OUTPUT_BUF];
		iw_test_emit(summary, sizeof summary,
		             snprintf(summary, sizeof summary,
		                      "%" PRIu32 " of %" PRIu32 " passed, %" PRIu32 " checks, %" PRIu32
		                      " assertion failures\r\n",
		                      total - failed, total, checks, failures));
		result = total == 0 ? 1 : (int)failed;
	}

	if (positioning != NULL) UnhookWindowsHookEx(positioning);
	if (creation != NULL) UnhookWindowsHookEx(creation);
	if (iw_test_state.run_folder_made) iw_test_remove_tree(a, iw_test_state.run_folder);
	iw_arena_free(a);
	iw_test_state.arena_ready = false;
	return result;
}
