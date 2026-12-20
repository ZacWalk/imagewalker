/* ImageWalker 2.0, 2.2 and 2.3 in C: --screenshot. The contract is iw_sys.h; the rules are the legacy window_screenshot.h,
   ported step for step. Ten seconds after the main window is shown, the window is captured with PrintWindow, encoded as a
   PNG by libfiles, and published with the no-replace rule of iw_file_temp under a ".iw-capture-" temporary. The result is
   1 when the window closes without a saved PNG. */

#include "iw_sys.h"

#include "iw_codec.h"
#include "iw_file.h"

#include "libfiles/encode.h"
#include "libfiles/pixels.h"

#include <commctrl.h>

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define IW_SCREENSHOT_TIMER_ID 1
#define IW_SCREENSHOT_DELAY_MS 10000
#define IW_SCREENSHOT_MAX_PIXELS 40000000
/* PW_RENDERFULLCONTENT, which the Windows SDK headers of the preserved editions omit. */
#define IW_SCREENSHOT_RENDER_FULL_CONTENT 2

/* The run's state: the output path lives in the arena, which is never freed, as the process ends with the run. */
static struct
{
	iw_arena arena;
	HWND window; /* the window the timer and the subclass are set on, or null */
	iw_wstring output;
	bool armed;
	bool attempted;
	bool saved;
} run;

void iw_screenshot_report(iw_wstring text, iw_wstring path)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 1024);
	const iw_wstring message = iw_arena_wstring(&scratch, text);
	const iw_wstring file = iw_arena_wstring(&scratch, path);
	if (message.p != NULL) OutputDebugStringW(message.p);
	fwprintf(stderr, L"ImageWalker screenshot: %ls%ls%ls\n", message.p != NULL ? message.p : L"",
	         file.len != 0 ? L" " : L"", file.p != NULL ? file.p : L"");
	iw_arena_free(&scratch);
}

/* A drive path or a UNC path, with a backslash or a slash after the drive: std::filesystem's is_absolute on Windows. */
static bool is_absolute_path(iw_wstring path)
{
	if (path.len >= 3 && path.p[1] == L':' && (path.p[2] == L'\\' || path.p[2] == L'/')) return true;
	return path.len >= 2 && (path.p[0] == L'\\' || path.p[0] == L'/') && (path.p[1] == L'\\' || path.p[1] == L'/');
}

/* Publishes bytes as the new file at path: a temporary beside it, then a rename that does not replace anything. */
static bool write_new(iw_wstring path, iw_view_u8 bytes)
{
	if (!is_absolute_path(path) || bytes.len == 0 || bytes.len > MAXDWORD) return false;
	iw_file_temp temp;
	memset(&temp, 0, sizeof temp);
	const iw_progress none = {NULL, NULL, NULL};
	if (iw_file_temp_create(&temp, path, IW_WSTR(".iw-capture-"), false) != IW_OK) return false;
	if (!iw_file_temp_write(&temp, bytes))
	{
		iw_file_temp_abort(&temp);
		return false;
	}
	return iw_file_temp_commit(&temp, none) == IW_OK;
}

static bool encode_and_publish(const void* pixels, LONG width, LONG height, iw_wstring output)
{
	const dd_image_view image = {(const uint8_t*)pixels,
	                             (ptrdiff_t)width * 4,
	                             (int)width,
	                             (int)height,
	                             DD_PIXEL_BGRX8,
	                             false,
	                             DD_ORIENTATION_TOP_LEFT,
	                             NULL,
	                             0,
	                             DD_YUV_DEFAULT,
	                             DD_CHROMA_CENTRE};
	lf_embedded_metadata none;
	memset(&none, 0, sizeof none);
	dd_arena out_arena;
	dd_memory_file mf;
	dd_file_writer writer;
	dd_arena_init_growable(&out_arena, iw_dd_allocator(), 64 * 1024);
	dd_memory_file_growable(&mf, &out_arena);
	writer = dd_memory_file_writer(&mf);
	bool written = false;
	if (lf_encode_png(&image, &none, iw_dd_allocator(), NULL, &writer, NULL, NULL) == DD_OK)
	{
		const dd_view_u8 data = dd_memory_file_bytes(&mf);
		written = write_new(output, iw_view_u8_make(data.p, data.len));
	}
	dd_arena_free(&out_arena);
	return written;
}

/* Captures the window's whole content, as PrintWindow renders it, into a 32-bit top-down bitmap and publishes it. */
static bool capture_window(HWND window, iw_wstring output)
{
	DWORD owner = 0;
	RECT bounds;
	memset(&bounds, 0, sizeof bounds);
	if (!GetWindowThreadProcessId(window, &owner) || owner != GetCurrentProcessId() || IsIconic(window) ||
	    !GetWindowRect(window, &bounds))
		return false;
	const LONG width = bounds.right - bounds.left;
	const LONG height = bounds.bottom - bounds.top;
	if (width <= 0 || height <= 0 || (uint64_t)width * (uint64_t)height > IW_SCREENSHOT_MAX_PIXELS) return false;

	const HDC dc = CreateCompatibleDC(NULL);
	if (dc == NULL) return false;
	BITMAPINFO info;
	memset(&info, 0, sizeof info);
	info.bmiHeader.biSize = sizeof info.bmiHeader;
	info.bmiHeader.biWidth = width;
	info.bmiHeader.biHeight = -height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	void* pixels = NULL;
	const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
	bool saved = false;
	if (bitmap != NULL && pixels != NULL)
	{
		const HGDIOBJ previous = SelectObject(dc, bitmap);
		if (previous != NULL && previous != HGDI_ERROR)
		{
			if (PrintWindow(window, dc, IW_SCREENSHOT_RENDER_FULL_CONTENT))
			{
				GdiFlush();
				saved = encode_and_publish(pixels, width, height, output);
			}
			SelectObject(dc, previous);
		}
	}
	if (bitmap != NULL) DeleteObject(bitmap);
	DeleteDC(dc);
	return saved;
}

/* The subclass of the main window: the timer captures it, then asks it to close. */
static LRESULT CALLBACK screenshot_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                        DWORD_PTR context)
{
	(void)context;
	if (message == WM_TIMER && wparam == id)
	{
		KillTimer(window, id);
		run.attempted = true;
		run.saved = capture_window(window, run.output);
		iw_screenshot_report(run.saved ? IW_WSTR("saved:") : IW_WSTR("could not capture or write a new PNG:"),
		                     run.output);
		PostMessageW(window, WM_CLOSE, 0, 0);
		return 0;
	}
	if (message == WM_NCDESTROY)
	{
		KillTimer(window, id);
		RemoveWindowSubclass(window, screenshot_proc, id);
		run.window = NULL;
	}
	return DefSubclassProc(window, message, wparam, lparam);
}

bool iw_screenshot_arm(HWND main_window, iw_wstring png_path)
{
	iw_arena_init_growable(&run.arena, 1024);
	run.output = iw_arena_wstring(&run.arena, png_path);
	run.armed = true;
	if (!SetWindowSubclass(main_window, screenshot_proc, IW_SCREENSHOT_TIMER_ID, 0) ||
	    !SetTimer(main_window, IW_SCREENSHOT_TIMER_ID, IW_SCREENSHOT_DELAY_MS, NULL))
	{
		RemoveWindowSubclass(main_window, screenshot_proc, IW_SCREENSHOT_TIMER_ID);
		iw_screenshot_report(IW_WSTR("could not start the capture timer."), iw_wstring_make(NULL, 0));
		return false;
	}
	run.window = main_window;
	return true;
}

int iw_screenshot_result(int code)
{
	if (run.window != NULL)
	{
		KillTimer(run.window, IW_SCREENSHOT_TIMER_ID);
		RemoveWindowSubclass(run.window, screenshot_proc, IW_SCREENSHOT_TIMER_ID);
		run.window = NULL;
	}
	if (!run.armed || code != 0 || run.saved) return code;
	if (!run.attempted)
		iw_screenshot_report(IW_WSTR("the window closed before a screenshot was saved."), iw_wstring_make(NULL, 0));
	return 1;
}
