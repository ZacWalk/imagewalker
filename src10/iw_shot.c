#include "iw_app.h"

#include <libfiles/encode.h>

#include <shellapi.h>
#include <stdio.h>
#include <string.h>

#define IW_SHOT_DELAY 10000 /* ms from the window's start to the capture */
#define IW_SHOT_MAX_PIXELS UINT64_C(40000000)
#define IW_SHOT_RENDER_FULL_CONTENT 2 /* PW_RENDERFULLCONTENT: a Windows 8.1 flag that older SDKs omit */

/* The report line: stderr, and the debugger. */
static void iw_shot_report(const wchar_t* text, iw_wslice output)
{
	iw_text_buf message;
	iw_text_buf name;
	iw_text_set_wide(&message, text, wcslen(text));
	iw_text_set_wide(&name, output.p, output.len);
	fprintf(stderr, "ImageWalker screenshot: %s%s%s\n", message.text, output.len != 0 ? " " : "", name.text);
	OutputDebugStringW(text);
}

void iw_shot_report_usage(void)
{
	const iw_wslice none = {NULL, 0};
	iw_shot_report(L"usage: --screenshot <new PNG file> [existing folder or image]", none);
}

/* The absolute form of arg, in the arena. */
static iw_wslice iw_shot_full_path(iw_arena* a, const wchar_t* arg)
{
	iw_wslice result = {NULL, 0};
	const DWORD needed = GetFullPathNameW(arg, 0, NULL, NULL);
	wchar_t* p;
	DWORD length;
	if (needed == 0) return result;
	p = (wchar_t*)iw_arena_array(a, needed, sizeof(wchar_t), _Alignof(wchar_t));
	if (p == NULL) return result;
	length = GetFullPathNameW(arg, needed, p, NULL);
	if (length == 0 || length >= needed) return result;
	result.p = p;
	result.len = length;
	return result;
}

/* Whether the file name's extension is .png, ignoring case. */
static bool iw_shot_is_png(iw_wslice path)
{
	size_t dot = SIZE_MAX;
	for (size_t i = 0; i < path.len; ++i)
	{
		const wchar_t c = path.p[i];
		if (c == L'\\' || c == L'/' || c == L':') dot = SIZE_MAX;
		else if (c == L'.') dot = i;
	}
	return dot != SIZE_MAX && _wcsicmp(path.p + dot, L".png") == 0;
}

static bool iw_shot_is_directory(iw_wslice path)
{
	const DWORD attributes = GetFileAttributesW(path.p);
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool iw_shot_is_regular_file(iw_wslice path)
{
	const DWORD attributes = GetFileAttributesW(path.p);
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

/* The request the arguments make. A missing or bad output leaves it enabled with no output, which asks for usage. */
static iw_shot_request iw_shot_parse(iw_arena* a, int count, LPWSTR* args)
{
	iw_shot_request request = {0};
	iw_wslice output;
	if (count < 2 || wcscmp(args[1], L"--screenshot") != 0) return request;
	request.enabled = true;
	if ((count != 3 && count != 4) || args[2][0] == L'\0') return request;
	output = iw_shot_full_path(a, args[2]);
	if (output.p == NULL || !iw_shot_is_png(output)) return request;
	if (count == 4)
	{
		if (args[3][0] == L'\0') return request;
		request.input = iw_shot_full_path(a, args[3]);
		if (request.input.p == NULL ||
		    (!iw_shot_is_directory(request.input) && !iw_shot_is_regular_file(request.input)))
			return request;
	}
	request.output = output;
	return request;
}

iw_shot_request iw_shot_command_line(iw_arena* a)
{
	iw_shot_request request = {0};
	int count = 0;
	LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
	if (args == NULL) return request;
	request = iw_shot_parse(a, count, args);
	LocalFree(args);
	return request;
}

/* Encodes the BGRX8 pixels as a PNG and writes it as a new file at output. */
static bool iw_shot_save_png(iw_wslice output, const uint8_t* pixels, int32_t width, int32_t height, iw_arena* scratch)
{
	const dd_image_view image = {
		.pixels = pixels,
		.stride = (ptrdiff_t)width * 4,
		.width = width,
		.height = height,
		.format = DD_PIXEL_BGRX8,
		.limited_range = false,
		.orientation = DD_ORIENTATION_TOP_LEFT,
	};
	const lf_embedded_metadata none = {0};
	const dd_allocator* alloc = iw_dd_allocator();
	dd_arena out_arena;
	dd_memory_file mf;
	dd_file_writer writer;
	dd_view_u8 data;
	iw_view_u8 bytes;
	bool written = false;
	dd_arena_init_growable(&out_arena, alloc, 64 * 1024);
	dd_memory_file_growable(&mf, &out_arena);
	writer = dd_memory_file_writer(&mf);
	if (lf_encode_png(&image, &none, alloc, NULL, &writer, NULL, NULL) == DD_OK)
	{
		data = dd_memory_file_bytes(&mf);
		bytes.p = data.p;
		bytes.len = data.len;
		written = iw_publish_write_new(scratch, output, bytes);
	}
	dd_arena_free(&out_arena);
	return written;
}

bool iw_shot_capture(HWND window, iw_wslice output, iw_arena* scratch)
{
	DWORD owner = 0;
	RECT bounds = {0};
	BITMAPINFO info = {0};
	void* pixels = NULL;
	HDC dc;
	HBITMAP bitmap;
	LONG width;
	LONG height;
	bool saved = false;

	if (GetWindowThreadProcessId(window, &owner) == 0 || owner != GetCurrentProcessId() || IsIconic(window) ||
	    !GetWindowRect(window, &bounds))
		return false;
	width = bounds.right - bounds.left;
	height = bounds.bottom - bounds.top;
	if (width <= 0 || height <= 0 || (uint64_t)width * (uint64_t)height > IW_SHOT_MAX_PIXELS) return false;

	dc = CreateCompatibleDC(NULL);
	if (dc == NULL) return false;
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = width;
	info.bmiHeader.biHeight = -height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
	if (bitmap != NULL && pixels != NULL)
	{
		HGDIOBJ previous = SelectObject(dc, bitmap);
		if (previous != NULL && previous != HGDI_ERROR)
		{
			if (PrintWindow(window, dc, IW_SHOT_RENDER_FULL_CONTENT))
			{
				GdiFlush();
				saved = iw_shot_save_png(output, (const uint8_t*)pixels, (int32_t)width, (int32_t)height, scratch);
			}
			SelectObject(dc, previous);
		}
	}
	if (bitmap != NULL) DeleteObject(bitmap);
	DeleteDC(dc);
	return saved;
}

static LRESULT CALLBACK iw_shot_dispatch(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                         DWORD_PTR context)
{
	iw_shot_timer* timer = (iw_shot_timer*)context;
	if (message == WM_TIMER && wparam == id)
	{
		KillTimer(window, id);
		timer->attempted = true;
		timer->saved = iw_shot_capture(window, timer->request.output, &iw_app.scratch);
		iw_shot_report(timer->saved ? L"saved:" : L"could not capture or write a new PNG:", timer->request.output);
		PostMessageW(window, WM_CLOSE, 0, 0);
		return 0;
	}
	if (message == WM_NCDESTROY)
	{
		KillTimer(window, id);
		RemoveWindowSubclass(window, iw_shot_dispatch, id);
		timer->window = NULL;
	}
	return DefSubclassProc(window, message, wparam, lparam);
}

bool iw_shot_timer_start(iw_shot_timer* timer, HWND window)
{
	const UINT_PTR id = (UINT_PTR)timer;
	if (!timer->request.enabled) return true;
	if (!SetWindowSubclass(window, iw_shot_dispatch, id, (DWORD_PTR)timer)) return false;
	if (!SetTimer(window, id, IW_SHOT_DELAY, NULL))
	{
		RemoveWindowSubclass(window, iw_shot_dispatch, id);
		return false;
	}
	timer->window = window;
	return true;
}

int32_t iw_shot_timer_result(const iw_shot_timer* timer, int32_t code)
{
	const iw_wslice none = {NULL, 0};
	if (!timer->request.enabled || code != 0 || timer->saved) return code;
	if (!timer->attempted) iw_shot_report(L"the window closed before a screenshot was saved.", none);
	return 1;
}

void iw_shot_timer_stop(iw_shot_timer* timer)
{
	const UINT_PTR id = (UINT_PTR)timer;
	if (timer->window == NULL) return;
	KillTimer(timer->window, id);
	RemoveWindowSubclass(timer->window, iw_shot_dispatch, id);
	timer->window = NULL;
}
