/* ImageWalker 1.0's in-app tests: test.cpp, commontests.h, channelaveragetests.h and testrunner.h, in C. Run with /test. */

#include "iw_app.h"

#include "resource.h"

#include <libfiles/document.h>
#include <libfiles/encode.h>
#include <libfiles/pixels.h>
#include <libfiles/result.h>

#include <crtdbg.h>
#include <wchar.h>

#define IW_TEST_NAME_WIDTH 48
#define IW_TEST_THUMB_X (IW_IMAGE_EDGE + IW_THUMB_PADDING * 4)
#define IW_TEST_THUMB_Y (IW_IMAGE_EDGE + IW_THUMB_PADDING * 4)
#define IW_TEST_CHECK(expression) iw_test_check(!!(expression), #expression, __FILE__, __LINE__)
#define IW_TEST_CHECK_EQ(a, b) iw_test_check(!!((a) == (b)), #a " == " #b, __FILE__, __LINE__)

typedef void (*iw_test_fn)(void);

typedef struct iw_test_case
{
	const char* name;
	iw_test_fn run;
} iw_test_case;

static int32_t iw_test_checks;
static int32_t iw_test_failures;

static const uint8_t loader_colors[4][3] = {{229, 31, 67}, {17, 193, 83}, {43, 71, 211}, {241, 179, 23}};

/* ---- Output and checks ------------------------------------------------------------------------------------- */

/* The standard output handle: the inherited one when it is open, else the parent console
   through CONOUT$, else none. The apps are GUI executables, so the CRT never binds stdout. */
static HANDLE iw_test_output(void)
{
	static HANDLE handle;
	static bool resolved;
	if (!resolved)
	{
		const HANDLE inherited = GetStdHandle(STD_OUTPUT_HANDLE);
		resolved = true;
		if (inherited != NULL && inherited != INVALID_HANDLE_VALUE && GetFileType(inherited) != FILE_TYPE_UNKNOWN)
			handle = inherited;
		else if (AttachConsole(ATTACH_PARENT_PROCESS) || GetConsoleWindow() != NULL)
			handle = CreateFileA("CONOUT$", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
			                     FILE_ATTRIBUTE_NORMAL, NULL);
		else handle = NULL;
	}
	return handle;
}

static void iw_test_write(iw_string text)
{
	DWORD written = 0;
	if (text.len != 0) WriteFile(iw_test_output(), text.p, (DWORD)text.len, &written, NULL);
}

static void iw_test_fail(const char* expression, const char* file, int32_t line)
{
	uint8_t text[2048];
	iw_string_buf out = iw_string_buf_make(iw_slice_u8_make(text, sizeof text));
	++iw_test_failures;
	iw_string_buf_add(&out, IW_STR("\r\n    FAIL "));
	iw_string_buf_add(&out, iw_string_cstr(file));
	iw_string_buf_add(&out, IW_STR("("));
	iw_string_buf_add_u64(&out, (uint64_t)line);
	iw_string_buf_add(&out, IW_STR("): "));
	iw_string_buf_add(&out, iw_string_cstr(expression));
	iw_test_write(iw_string_buf_text(&out));
}

static void iw_test_check(bool ok, const char* expression, const char* file, int32_t line)
{
	++iw_test_checks;
	if (!ok) iw_test_fail(expression, file, line);
}

static void iw_test_write_name(const char* name)
{
	uint8_t text[128];
	const iw_string name_text = iw_string_cstr(name);
	iw_string_buf line = iw_string_buf_make(iw_slice_u8_make(text, sizeof text));
	iw_string_buf_add(&line, IW_STR("  "));
	iw_string_buf_add(&line, name_text);
	for (size_t pad = name_text.len; pad < IW_TEST_NAME_WIDTH; ++pad) iw_string_buf_add(&line, IW_STR(" "));
	iw_test_write(iw_string_buf_text(&line));
}

static void iw_test_write_header(iw_string app_name)
{
	uint8_t text[160];
	iw_string_buf line = iw_string_buf_make(iw_slice_u8_make(text, sizeof text));
	iw_string_buf_add(&line, app_name);
	iw_string_buf_add(&line, IW_STR(" tests\r\n"));
	iw_test_write(iw_string_buf_text(&line));
}

static void iw_test_write_totals(int32_t total, int32_t failed)
{
	uint8_t text[160];
	iw_string_buf line = iw_string_buf_make(iw_slice_u8_make(text, sizeof text));
	iw_string_buf_add_u64(&line, (uint64_t)(total - failed));
	iw_string_buf_add(&line, IW_STR(" of "));
	iw_string_buf_add_u64(&line, (uint64_t)total);
	iw_string_buf_add(&line, IW_STR(" passed, "));
	iw_string_buf_add_u64(&line, (uint64_t)iw_test_checks);
	iw_string_buf_add(&line, IW_STR(" checks, "));
	iw_string_buf_add_u64(&line, (uint64_t)iw_test_failures);
	iw_string_buf_add(&line, IW_STR(" assertion failures\r\n"));
	iw_test_write(iw_string_buf_text(&line));
}

/* A case runs under a structured-exception guard: a fault is a failure of that case, and the run goes on. */
static void iw_test_guarded(const iw_test_case* item)
{
	__try
	{
		item->run();
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		iw_test_fail("unhandled structured exception", item->name, 0);
	}
}

/* ---- Native windows: kept off the desktop, and never activated (testwindows.h) -------------------------------- */

typedef struct iw_test_hooks
{
	HHOOK creation;
	HHOOK positioning;
} iw_test_hooks;

/* Beyond the bottom right corner of the virtual desktop, so a native window the tests create is never seen. */
static void iw_test_place(int* x, int* y, int width, int height)
{
	*x = GetSystemMetrics(SM_XVIRTUALSCREEN) - (width > 0 ? width : 640) - 64;
	*y = GetSystemMetrics(SM_YVIRTUALSCREEN) - (height > 0 ? height : 480) - 64;
}

static LRESULT CALLBACK iw_test_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                            DWORD_PTR context)
{
	LRESULT result;
	(void)id;
	(void)context;
	if (message == WM_NCDESTROY) RemoveWindowSubclass(window, iw_test_window_proc, 1);
	result = DefSubclassProc(window, message, wparam, lparam);
	if (message == WM_WINDOWPOSCHANGING)
	{
		WINDOWPOS* position = (WINDOWPOS*)lparam;
		RECT bounds = {0};
		int width;
		int height;
		GetWindowRect(window, &bounds);
		width = (position->flags & SWP_NOSIZE) != 0 ? bounds.right - bounds.left : position->cx;
		height = (position->flags & SWP_NOSIZE) != 0 ? bounds.bottom - bounds.top : position->cy;
		iw_test_place(&position->x, &position->y, width, height);
		position->flags = (position->flags & ~(UINT)SWP_NOMOVE) | SWP_NOACTIVATE;
	}
	return result;
}

static LRESULT CALLBACK iw_test_creation_hook(int code, WPARAM wparam, LPARAM lparam)
{
	if (code == HCBT_ACTIVATE || code == HCBT_SETFOCUS) return 1;
	if (code == HCBT_CREATEWND)
	{
		CREATESTRUCTW* window = ((CBT_CREATEWNDW*)lparam)->lpcs;
		if ((window->style & WS_CHILD) == 0)
		{
			iw_test_place(&window->x, &window->y, window->cx, window->cy);
			window->dwExStyle = (window->dwExStyle & ~(DWORD)WS_EX_APPWINDOW) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
		}
	}
	return CallNextHookEx(NULL, code, wparam, lparam);
}

static LRESULT CALLBACK iw_test_positioning_hook(int code, WPARAM wparam, LPARAM lparam)
{
	if (code >= 0)
	{
		const CWPSTRUCT* message = (const CWPSTRUCT*)lparam;
		if ((message->message == WM_CREATE || message->message == WM_INITDIALOG) &&
		    ((DWORD)GetWindowLongPtrW(message->hwnd, GWL_STYLE) & WS_CHILD) == 0)
		{
			const DWORD ex_style = (DWORD)GetWindowLongPtrW(message->hwnd, GWL_EXSTYLE);
			SetWindowSubclass(message->hwnd, iw_test_window_proc, 1, 0);
			SetWindowLongPtrW(message->hwnd, GWL_EXSTYLE,
			                  (LONG_PTR)((ex_style & ~(DWORD)WS_EX_APPWINDOW) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW));
		}
	}
	return CallNextHookEx(NULL, code, wparam, lparam);
}

static void iw_test_hooks_begin(iw_test_hooks* hooks)
{
	const DWORD thread = GetCurrentThreadId();
	hooks->creation = SetWindowsHookExW(WH_CBT, iw_test_creation_hook, NULL, thread);
	hooks->positioning = SetWindowsHookExW(WH_CALLWNDPROC, iw_test_positioning_hook, NULL, thread);
}

static void iw_test_hooks_end(iw_test_hooks* hooks)
{
	if (hooks->positioning != NULL) UnhookWindowsHookEx(hooks->positioning);
	if (hooks->creation != NULL) UnhookWindowsHookEx(hooks->creation);
	hooks->positioning = NULL;
	hooks->creation = NULL;
}

/* ---- Helpers shared by the cases ---------------------------------------------------------------------------- */

static RECT iw_test_rect(LONG left, LONG top, LONG right, LONG bottom)
{
	RECT rect;
	rect.left = left;
	rect.top = top;
	rect.right = right;
	rect.bottom = bottom;
	return rect;
}

static LONG iw_test_width(RECT rect)
{
	return rect.right - rect.left;
}

static LONG iw_test_height(RECT rect)
{
	return rect.bottom - rect.top;
}

static POINT iw_test_center(RECT rect)
{
	POINT point;
	point.x = (rect.left + rect.right) / 2;
	point.y = (rect.top + rect.bottom) / 2;
	return point;
}

static LONG iw_test_abs(LONG value)
{
	return value < 0 ? -value : value;
}

static bool iw_test_near(uint8_t got, uint8_t want, int32_t tolerance)
{
	const int32_t difference = (int32_t)got - (int32_t)want;
	return (difference < 0 ? -difference : difference) <= tolerance;
}

static HWND iw_test_popup(int width, int height)
{
	return CreateWindowExW(0, L"STATIC", NULL, WS_POPUP, 0, 0, width, height, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

static bool iw_test_joins(const wchar_t* text, const wchar_t* first, const wchar_t* second, const wchar_t* third)
{
	const size_t first_len = wcslen(first);
	const size_t second_len = wcslen(second);
	return wcsncmp(text, first, first_len) == 0 && wcsncmp(text + first_len, second, second_len) == 0 &&
	       wcscmp(text + first_len + second_len, third) == 0;
}

/* out becomes first followed by second; out must not be either of them. */
static void iw_test_wide_join(wchar_t* out, size_t cap, const wchar_t* first, const wchar_t* second)
{
	wcscpy_s(out, cap, first);
	wcscat_s(out, cap, second);
}

static void iw_test_wide_cat(wchar_t* out, size_t cap, const wchar_t* text)
{
	wcscat_s(out, cap, text);
}

static void iw_test_child_path(wchar_t* out, size_t cap, const wchar_t* folder, const wchar_t* name)
{
	iw_test_wide_join(out, cap, folder, L"\\");
	iw_test_wide_cat(out, cap, name);
}

static bool iw_test_visible(HWND window)
{
	return (((DWORD)GetWindowLongPtrW(window, GWL_STYLE)) & WS_VISIBLE) != 0;
}

/* The first byte of the picture's top row is set: a marker the copy tests check. */
static void iw_test_set_first(iw_dib* dib, uint8_t value)
{
	iw_dib_row(dib, 0)[0] = value;
}

static void iw_test_wide_append_u32(wchar_t* out, size_t cap, uint32_t value)
{
	wchar_t digits[16];
	size_t count = 0;
	size_t len = wcslen(out);
	do
	{
		digits[count++] = (wchar_t)(L'0' + value % 10);
		value /= 10;
	} while (value != 0 && count < ARRAYSIZE(digits));
	while (count != 0 && len + 1 < cap) out[len++] = digits[--count];
	out[len] = L'\0';
}

/* A load job for the file at path, which the job's arena keeps a copy of. */
static iw_job* iw_test_load_job(const wchar_t* path)
{
	const size_t len = wcslen(path);
	iw_job* job = iw_job_acquire(IW_JOB_LOAD, &iw_app.image.alive, NULL);
	wchar_t* copy;
	if (job == NULL) return NULL;
	copy = (wchar_t*)iw_arena_array(&job->arena, len + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (copy == NULL)
	{
		iw_job_release(job);
		return NULL;
	}
	memcpy(copy, path, (len + 1) * sizeof(wchar_t));
	job->path.p = copy;
	job->path.len = len;
	return job;
}

static iw_job* iw_test_scale_job(const bool* alive, const iw_status* status, uint32_t source_edge, int32_t edge)
{
	iw_job* job = iw_job_acquire(IW_JOB_SCALE, alive, status);
	iw_dib source = {0};
	if (job == NULL) return NULL;
	if (iw_dib_create(&source, source_edge, source_edge, 24, false)) iw_dib_copy(&job->source, &source);
	iw_dib_close(&source);
	job->size = (SIZE){edge, edge};
	return job;
}

/* A new empty file in the temporary folder, deleted when the returned handle closes: a picture that cannot decode. */
static HANDLE iw_test_empty_file(wchar_t* path, size_t cap)
{
	wchar_t temp[MAX_PATH] = {0};
	wchar_t id[40] = {0};
	GUID unique = {0};
	const DWORD length = GetTempPathW(ARRAYSIZE(temp), temp);
	if (!length || length >= ARRAYSIZE(temp) || FAILED(CoCreateGuid(&unique))) return INVALID_HANDLE_VALUE;
	StringFromGUID2(&unique, id, ARRAYSIZE(id));
	iw_test_wide_join(path, cap, temp, id);
	iw_test_wide_cat(path, cap, L".jpg");
	return CreateFileW(path, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
	                   CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
}

/* Ini::ReadDword and Ini::ReadBool as the old suite used them: false when the key is absent or empty. */
static bool iw_test_read_dword(iw_arena* a, const char* section, const char* key, uint32_t* value)
{
	if (iw_settings_get(a, section, key, IW_STR("")).len == 0) return false;
	*value = (uint32_t)iw_settings_get_int(section, key, 0);
	return true;
}

static bool iw_test_read_bool(iw_arena* a, const char* section, const char* key, bool* value)
{
	if (iw_settings_get(a, section, key, IW_STR("")).len == 0) return false;
	*value = iw_settings_get_int(section, key, 0) != 0;
	return true;
}

/* Posts job to worker; a job the worker refuses is released here, as the pool requires. */
static bool iw_test_post(iw_worker* worker, iw_job* job)
{
	const bool posted = job != NULL && iw_worker_post(worker, job);
	if (job != NULL && !posted) iw_job_release(job);
	return posted;
}

static bool iw_test_status_is(iw_string expected)
{
	iw_text_buf text = {{0}};
	iw_image_status_text(&text);
	return iw_string_eq(iw_text_view(&text), expected);
}

/* Whether the items pane shows the folder at path (case-insensitive). */
static bool iw_test_items_show(iw_arena* a, const wchar_t* path)
{
	iw_item folder = iw_items_folder_item();
	iw_string shown = IW_STR("");
	const iw_string expected = iw_text_utf8_arena(a, path, wcslen(path));
	bool same = false;
	if (!iw_item_is_null(&folder) && iw_item_path(a, &folder, &shown) && expected.p != NULL)
		same = iw_text_equal_ci(shown, expected);
	iw_item_free(&folder);
	return same;
}

/* ---- Byte fixtures: small files built in memory, as the old suite built them ------------------------------- */

static iw_slice_u8 iw_test_zeroed(iw_arena* a, size_t len)
{
	iw_slice_u8 out = {NULL, 0};
	uint8_t* p = (uint8_t*)iw_arena_alloc(a, len != 0 ? len : 1, 1);
	if (p != NULL) out = iw_slice_u8_make(p, len);
	return out;
}

static iw_slice_u8 iw_test_copy(iw_arena* a, iw_view_u8 source)
{
	iw_slice_u8 out = iw_test_zeroed(a, source.len);
	if (out.p != NULL && source.len != 0) memcpy(out.p, source.p, source.len);
	return out;
}

/* Stores the low bytes of value at p, least significant first. */
static void iw_test_store(uint8_t* p, uint32_t value, size_t bytes)
{
	for (size_t i = 0; i < bytes; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

static void iw_test_put16(iw_writer* w, uint32_t value, bool big)
{
	if (big) iw_write_u16be(w, (uint16_t)value);
	else iw_write_u16le(w, (uint16_t)value);
}

static void iw_test_put32(iw_writer* w, uint32_t value, bool big)
{
	if (big) iw_write_u32be(w, value);
	else iw_write_u32le(w, value);
}

static iw_slice_u8 iw_test_palette_pixels(iw_arena* a, iw_view_u8 indices, bool alpha)
{
	iw_slice_u8 out = iw_test_zeroed(a, indices.len * 4);
	for (size_t i = 0; i < indices.len && out.p != NULL; ++i)
	{
		const uint8_t index = indices.p[i];
		out.p[i * 4 + 0] = loader_colors[index][0];
		out.p[i * 4 + 1] = loader_colors[index][1];
		out.p[i * 4 + 2] = loader_colors[index][2];
		out.p[i * 4 + 3] = (uint8_t)(alpha ? index * 85 : 255);
	}
	return out;
}

/* A BMP of width x height pixels: indexed (8 bits, the palette of loader_colors) or 24-bit, its rows bottom-up and padded
   to four bytes with 0xAD. */
static iw_view_u8 iw_test_make_bmp(iw_arena* a, uint32_t width, uint32_t height, iw_view_u8 indices, bool indexed)
{
	const uint32_t bpp = indexed ? 8 : 24;
	const uint32_t stride = ((width * (bpp / 8)) + 3) & ~UINT32_C(3);
	const uint32_t offset = 54 + (indexed ? 256 * 4 : 0);
	const size_t total = (size_t)offset + (size_t)stride * height;
	iw_view_u8 empty = {NULL, 0};
	iw_slice_u8 out = iw_test_zeroed(a, total);
	uint8_t* b = out.p;
	if (b == NULL) return empty;
	b[0] = 'B';
	b[1] = 'M';
	iw_test_store(b + 2, (uint32_t)total, 4);
	iw_test_store(b + 10, offset, 4);
	iw_test_store(b + 14, 40, 4);
	iw_test_store(b + 18, width, 4);
	iw_test_store(b + 22, height, 4);
	iw_test_store(b + 26, 1, 2);
	iw_test_store(b + 28, bpp, 2);
	iw_test_store(b + 34, stride * height, 4);
	iw_slice_u8_fill(iw_slice_u8_sub(out, offset, total - offset), 0xAD);
	if (indexed)
	{
		for (size_t i = 0; i < 4; ++i)
		{
			b[54 + i * 4] = loader_colors[i][2];
			b[54 + i * 4 + 1] = loader_colors[i][1];
			b[54 + i * 4 + 2] = loader_colors[i][0];
		}
	}
	for (uint32_t y = 0; y < height; ++y)
	{
		for (uint32_t x = 0; x < width; ++x)
		{
			const uint8_t index = indices.p[y * width + x];
			const size_t pos = offset + (size_t)(height - 1 - y) * stride + (size_t)x * (bpp / 8);
			if (indexed)
			{
				b[pos] = index;
				continue;
			}
			for (size_t channel = 0; channel < 3; ++channel) b[pos + channel] = loader_colors[index][2 - channel];
		}
	}
	return iw_slice_u8_view(out);
}

/* Appends one LZW code of width bits to raster, least significant bit first. */
static void iw_test_emit_code(uint8_t* raster, size_t* len, uint32_t* bits, uint32_t code, uint32_t width)
{
	for (uint32_t bit = 0; bit < width; ++bit, ++*bits)
	{
		if (*bits % 8 == 0) raster[(*len)++] = 0;
		raster[*len - 1] |= (uint8_t)(((code >> bit) & 1) << (*bits % 8));
	}
}

/* A 3 x 5 GIF with four colours, index 2 transparent, interlaced or not. */
static iw_view_u8 iw_test_make_gif(iw_arena* a, iw_view_u8 indices, bool interlaced)
{
	static const uint8_t header[] = {'G', 'I', 'F', '8', '9', 'a', 3, 0, 5, 0, 0x81, 0, 0};
	static const uint8_t control[] = {0x21, 0xF9, 4, 1, 0, 0, 2, 0};
	static const uint32_t interlace_rows[] = {0, 4, 2, 1, 3};
	iw_view_u8 empty = {NULL, 0};
	iw_slice_u8 out = iw_test_zeroed(a, 256);
	uint8_t raster[64] = {0};
	size_t raster_len = 0;
	uint32_t bits = 0;
	iw_writer w;
	if (out.p == NULL) return empty;
	w = iw_writer_make(out);
	iw_write_bytes(&w, iw_view_u8_make(header, sizeof header));
	for (size_t i = 0; i < 4; ++i) iw_write_bytes(&w, iw_view_u8_make(loader_colors[i], 3));
	iw_write_bytes(&w, iw_view_u8_make(control, sizeof control));
	iw_write_u8(&w, 0x2C);
	iw_write_u16le(&w, 0);
	iw_write_u16le(&w, 0);
	iw_write_u16le(&w, 3);
	iw_write_u16le(&w, 5);
	iw_write_u8(&w, (uint8_t)(interlaced ? 0x40 : 0));
	iw_write_u8(&w, 2);
	for (uint32_t row = 0; row < 5; ++row)
	{
		for (uint32_t x = 0; x < 3; ++x)
		{
			iw_test_emit_code(raster, &raster_len, &bits, 4, 3);
			iw_test_emit_code(raster, &raster_len, &bits, indices.p[(interlaced ? interlace_rows[row] : row) * 3 + x],
			                  3);
		}
	}
	iw_test_emit_code(raster, &raster_len, &bits, 5, 3);
	iw_write_u8(&w, (uint8_t)raster_len);
	iw_write_bytes(&w, iw_view_u8_make(raster, raster_len));
	iw_write_u8(&w, 0);
	iw_write_u8(&w, 0x3B);
	if (w.failed) return empty;
	return iw_view_u8_make(out.p, w.pos);
}

/* A GIF of 2 x 1 pixels whose palette is the grey ramp, with the LZW codes 256, 255, 254, 257 at nine bits: 255 and
   254 are the stored indices. */
static iw_view_u8 iw_test_make_high_index_gif(iw_arena* a)
{
	static const uint8_t header[] = {'G', 'I', 'F', '8', '9', 'a', 2, 0, 1, 0, 0x87, 0, 0};
	static const uint8_t descriptor[] = {0x2C, 0, 0, 0, 0, 2, 0, 1, 0, 0, 8};
	static const uint32_t codes[] = {256, 255, 254, 257};
	iw_view_u8 empty = {NULL, 0};
	iw_slice_u8 out = iw_test_zeroed(a, 1024);
	uint8_t raster[16] = {0};
	size_t raster_len = 0;
	uint32_t bits = 0;
	iw_writer w;
	if (out.p == NULL) return empty;
	w = iw_writer_make(out);
	iw_write_bytes(&w, iw_view_u8_make(header, sizeof header));
	for (uint32_t i = 0; i < 256; ++i)
	{
		for (size_t channel = 0; channel < 3; ++channel) iw_write_u8(&w, (uint8_t)i);
	}
	iw_write_bytes(&w, iw_view_u8_make(descriptor, sizeof descriptor));
	for (size_t i = 0; i < ARRAYSIZE(codes); ++i)
	{
		for (uint32_t bit = 0; bit < 9; ++bit, ++bits)
		{
			if (bits % 8 == 0) raster[raster_len++] = 0;
			raster[raster_len - 1] |= (uint8_t)(((codes[i] >> bit) & 1) << (bits % 8));
		}
	}
	iw_write_u8(&w, (uint8_t)raster_len);
	iw_write_bytes(&w, iw_view_u8_make(raster, raster_len));
	iw_write_u8(&w, 0);
	iw_write_u8(&w, 0x3b);
	if (w.failed) return empty;
	return iw_view_u8_make(out.p, w.pos);
}

static iw_view_u8 iw_test_make_pcx(iw_arena* a, iw_view_u8 indices)
{
	iw_view_u8 empty = {NULL, 0};
	iw_slice_u8 out = iw_test_zeroed(a, 128 + indices.len * 2 + 1 + 256 * 3);
	iw_writer w;
	size_t palette;
	if (out.p == NULL) return empty;
	out.p[0] = 0x0A;
	out.p[1] = 5;
	out.p[2] = 1;
	out.p[3] = 8;
	out.p[8] = 3;
	out.p[10] = 2;
	out.p[65] = 1;
	out.p[66] = 4;
	out.p[68] = 1;
	w = iw_writer_make(out);
	w.pos = 128;
	for (size_t i = 0; i < indices.len;)
	{
		size_t count = 1;
		uint8_t value;
		while (count < 4 - (i % 4) && indices.p[i + count] == indices.p[i]) ++count;
		value = (uint8_t)(indices.p[i] == 3 ? 0xE3 : indices.p[i]);
		if (count > 1 || value >= 0xC0) iw_write_u8(&w, (uint8_t)(0xC0 | count));
		iw_write_u8(&w, value);
		i += count;
	}
	iw_write_u8(&w, 0x0C);
	palette = w.pos;
	for (size_t i = 0; i < 4; ++i) memcpy(out.p + palette + (i == 3 ? 0xE3 : i) * 3, loader_colors[i], 3);
	if (w.failed) return empty;
	return iw_view_u8_make(out.p, palette + 256 * 3);
}

static iw_view_u8 iw_test_make_png(iw_arena* a, uint32_t width, uint32_t height, iw_view_u8 rgba)
{
	iw_view_u8 empty = {NULL, 0};
	iw_view_u8 out = empty;
	iw_slice_u8 bgra = iw_test_zeroed(a, rgba.len);
	const dd_image_view image = {
		.pixels = bgra.p,
		.stride = (ptrdiff_t)width * 4,
		.width = (int)width,
		.height = (int)height,
		.format = DD_PIXEL_BGRA8,
		.limited_range = false,
		.orientation = DD_ORIENTATION_TOP_LEFT,
	};
	const lf_embedded_metadata none = {0};
	const dd_allocator* alloc = iw_dd_allocator();
	dd_arena out_arena;
	dd_memory_file mf;
	dd_file_writer writer;
	dd_status status;
	if (bgra.p == NULL) return empty;
	for (size_t i = 0; i + 3 < rgba.len; i += 4)
	{
		bgra.p[i] = rgba.p[i + 2];
		bgra.p[i + 1] = rgba.p[i + 1];
		bgra.p[i + 2] = rgba.p[i];
		bgra.p[i + 3] = rgba.p[i + 3];
	}
	dd_arena_init_growable(&out_arena, alloc, 16 * 1024);
	dd_memory_file_growable(&mf, &out_arena);
	writer = dd_memory_file_writer(&mf);
	status = lf_encode_png(&image, &none, alloc, NULL, &writer, NULL, NULL);
	IW_TEST_CHECK(status == DD_OK);
	if (status == DD_OK)
	{
		const dd_view_u8 data = dd_memory_file_bytes(&mf);
		out = iw_slice_u8_view(iw_test_copy(a, iw_view_u8_make(data.p, data.len)));
	}
	dd_arena_free(&out_arena);
	return out;
}

static void iw_test_put_entry(iw_writer* w, bool big, uint32_t tag, uint32_t type, uint32_t count, uint32_t value)
{
	iw_test_put16(w, tag, big);
	iw_test_put16(w, type, big);
	iw_test_put32(w, count, big);
	if (type == 3 && count == 1)
	{
		iw_test_put16(w, value, big);
		iw_test_put16(w, 0, big);
	}
	else
	{
		iw_test_put32(w, value, big);
	}
}

static iw_view_u8 iw_test_make_tiff(iw_arena* a, iw_view_u8 rgba, bool big)
{
	const uint32_t bits_offset = 8 + 2 + 11 * 12 + 4;
	const uint32_t pixels_offset = bits_offset + 6;
	const size_t pixels = rgba.len / 4;
	iw_view_u8 empty = {NULL, 0};
	iw_slice_u8 out = iw_test_zeroed(a, 256 + pixels * 3);
	iw_writer w;
	if (out.p == NULL) return empty;
	w = iw_writer_make(out);
	iw_write_u8(&w, big ? 'M' : 'I');
	iw_write_u8(&w, big ? 'M' : 'I');
	iw_test_put16(&w, 42, big);
	iw_test_put32(&w, 8, big);
	iw_test_put16(&w, 11, big);
	iw_test_put_entry(&w, big, 256, 4, 1, 3);
	iw_test_put_entry(&w, big, 257, 4, 1, 2);
	iw_test_put_entry(&w, big, 258, 3, 3, bits_offset);
	iw_test_put_entry(&w, big, 259, 3, 1, 1);
	iw_test_put_entry(&w, big, 262, 3, 1, 2);
	iw_test_put_entry(&w, big, 273, 4, 1, pixels_offset);
	iw_test_put_entry(&w, big, 274, 3, 1, 1);
	iw_test_put_entry(&w, big, 277, 3, 1, 3);
	iw_test_put_entry(&w, big, 278, 4, 1, 2);
	iw_test_put_entry(&w, big, 279, 4, 1, 18);
	iw_test_put_entry(&w, big, 284, 3, 1, 1);
	iw_test_put32(&w, 0, big);
	for (size_t i = 0; i < 3; ++i) iw_test_put16(&w, 8, big);
	for (size_t i = 0; i < pixels; ++i) iw_write_bytes(&w, iw_view_u8_make(rgba.p + i * 4, 3));
	if (w.failed) return empty;
	return iw_view_u8_make(out.p, w.pos);
}

/* A JPEG the test resources hold (RCDATA), read in place: the module's resource memory outlives the run. */
static iw_view_u8 iw_test_jpeg(uint32_t id)
{
	const HMODULE module = GetModuleHandleW(NULL);
	const HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
	const HGLOBAL data = found != NULL ? LoadResource(module, found) : NULL;
	const uint8_t* bytes = data != NULL ? (const uint8_t*)LockResource(data) : NULL;
	const DWORD length = found != NULL ? SizeofResource(module, found) : 0;
	iw_view_u8 view = {NULL, 0};
	IW_TEST_CHECK(bytes != NULL && length > 2);
	if (bytes != NULL && length > 2)
	{
		view.p = bytes;
		view.len = length;
	}
	return view;
}

/* ---- Decoding checks (CheckDecode and CheckRejected) -------------------------------------------------------- */

static void iw_test_check_decode(iw_view_u8 bytes, uint32_t width, uint32_t height, uint32_t bpp, iw_view_u8 expected,
                                 int32_t tolerance, bool thumbnail)
{
	const size_t pixels = (size_t)width * height;
	iw_dib dib = {0};
	bool loaded;
	IW_TEST_CHECK(bytes.len != 0);
	if (bytes.len == 0) return;
	loaded = iw_load_bytes(&dib, bytes, NULL, thumbnail);
	IW_TEST_CHECK(loaded);
	IW_TEST_CHECK(iw_dib_is_open(&dib));
	if (!loaded || !iw_dib_is_open(&dib))
	{
		iw_dib_close(&dib);
		return;
	}
	IW_TEST_CHECK_EQ(iw_dib_width(&dib), width);
	IW_TEST_CHECK_EQ(iw_dib_height(&dib), height);
	IW_TEST_CHECK_EQ(iw_dib_bpp(&dib), bpp);
	IW_TEST_CHECK_EQ(expected.len, pixels * 4);
	if (iw_dib_width(&dib) != width || iw_dib_height(&dib) != height || iw_dib_bpp(&dib) != bpp ||
	    expected.len != pixels * 4)
	{
		iw_dib_close(&dib);
		return;
	}
	for (uint32_t y = 0; y < height; ++y)
	{
		const uint8_t* row = iw_dib_row(&dib, y);
		for (uint32_t x = 0; x < width; ++x)
		{
			RGBQUAD pixel = {0};
			const uint8_t* want = expected.p + ((size_t)y * width + x) * 4;
			if (bpp == 8)
			{
				pixel = iw_dib_palette(&dib)[row[x]];
			}
			else
			{
				const size_t step = bpp / 8;
				pixel.rgbBlue = row[x * step];
				pixel.rgbGreen = row[x * step + 1];
				pixel.rgbRed = row[x * step + 2];
				pixel.rgbReserved = bpp == 32 ? row[x * 4 + 3] : 255;
			}
			IW_TEST_CHECK(iw_test_near(pixel.rgbRed, want[0], tolerance));
			IW_TEST_CHECK(iw_test_near(pixel.rgbGreen, want[1], tolerance));
			IW_TEST_CHECK(iw_test_near(pixel.rgbBlue, want[2], tolerance));
			IW_TEST_CHECK_EQ(pixel.rgbReserved, want[3]);
		}
	}
	iw_dib_close(&dib);
}

static void iw_test_check_rejected(iw_view_u8 bytes)
{
	iw_dib dib = {0};
	IW_TEST_CHECK(!iw_load_bytes(&dib, bytes, NULL, false));
	iw_dib_close(&dib);
}

/* ---- Fixed point (FixedPoint.h): the macros the old tests checked, as functions with the same arithmetic ---- */

static int32_t iw_test_int_to_fixed(int32_t x)
{
	return (int32_t)((int64_t)x * 65536);
}

static int32_t iw_test_double_to_fixed(double x)
{
	return (int32_t)(x * 65536.0 + 0.5);
}

static int32_t iw_test_fixed_to_int(int32_t x)
{
	return (int32_t)(x >> 16);
}

static double iw_test_fixed_to_double(int32_t x)
{
	return (double)x / 65536.0;
}

static int32_t iw_test_round_fixed_to_int(int32_t x)
{
	return (int32_t)(((int64_t)x + 0x8000) >> 16);
}

static int32_t iw_test_fixed_mul(int32_t x, int32_t y)
{
	return (int32_t)(((int64_t)x * (int64_t)y) >> 16);
}

static int32_t iw_test_fixed_mul_round(int32_t x, int32_t y)
{
	return (int32_t)((((int64_t)x * (int64_t)y) + 0x8000) >> 16);
}

static int32_t iw_test_fixed_div(int32_t x, int32_t y)
{
	return (int32_t)((((int64_t)x) * 65536) / (int64_t)y);
}

/* ---- The cases, in the order the old suite ran them ---------------------------------------------------------- */

/* The embedded help is written out as an unmarked copy: it holds the resource's bytes and no mark of the web. */
static void iw_test_help_embedded(void)
{
	wchar_t temp[MAX_PATH] = {0};
	wchar_t id[40] = {0};
	wchar_t folder[MAX_PATH + 64] = {0};
	GUID unique = {0};
	const DWORD length = GetTempPathW(ARRAYSIZE(temp), temp);
	const bool named = length != 0 && length < ARRAYSIZE(temp) && SUCCEEDED(CoCreateGuid(&unique)) &&
	                   StringFromGUID2(&unique, id, ARRAYSIZE(id)) != 0;
	IW_TEST_CHECK(named);
	if (!named) return;
	iw_test_wide_join(folder, ARRAYSIZE(folder), temp, id);
	const bool owned = CreateDirectoryW(folder, NULL) != 0;
	IW_TEST_CHECK(owned);
	if (!owned) return;

	wchar_t path[1024] = {0};
	wchar_t again[1024] = {0};
	wchar_t zone[1024] = {0};
	const HMODULE module = GetModuleHandleW(NULL);
	const HRSRC found = FindResourceW(module, L"IMAGEWALKER_HELP", RT_RCDATA);
	const HGLOBAL loaded = found != NULL ? LoadResource(module, found) : NULL;
	const uint8_t* resource = loaded != NULL ? (const uint8_t*)LockResource(loaded) : NULL;
	const DWORD resource_size = found != NULL ? SizeofResource(module, found) : 0;
	const bool ready = iw_help_prepare_in(folder, path, ARRAYSIZE(path));
	iw_slice_u8 written = {NULL, 0};
	iw_arena a;
	IW_TEST_CHECK(ready);
	if (!ready)
	{
		IW_TEST_CHECK(RemoveDirectoryW(folder));
		return;
	}
	iw_arena_init_growable(&a, 0);
	{
		const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
		                                NULL);
		LARGE_INTEGER size = {0};
		IW_TEST_CHECK(file != INVALID_HANDLE_VALUE);
		if (file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &size))
		{
			DWORD read = 0;
			written = iw_test_zeroed(&a, (size_t)size.QuadPart);
			IW_TEST_CHECK(written.p != NULL && ReadFile(file, written.p, (DWORD)written.len, &read, NULL) &&
			              read == written.len);
		}
		if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
	}
	IW_TEST_CHECK(written.len >= 4 && memcmp(written.p, "ITSF", 4) == 0);
	IW_TEST_CHECK(resource != NULL && written.len == resource_size && memcmp(written.p, resource, written.len) == 0);
	iw_test_wide_join(zone, ARRAYSIZE(zone), path, L":Zone.Identifier");
	IW_TEST_CHECK(GetFileAttributesW(zone) == INVALID_FILE_ATTRIBUTES);
	IW_TEST_CHECK(iw_help_prepare_in(folder, again, ARRAYSIZE(again)) && wcscmp(again, path) == 0);
	iw_arena_free(&a);
	IW_TEST_CHECK(DeleteFileW(path));
	IW_TEST_CHECK(RemoveDirectoryW(folder));
}

/* FloatingRectangle's intersection on RECTs, with the old suite's inputs written as rectd(x, y, width, height) beside
   each RECT: the shared area comes back, and only it; touching edges share nothing. */
static void iw_test_rect_intersection(void)
{
	const RECT first = iw_test_rect(0, 0, 10, 10);
	const RECT moved = iw_test_rect(5, 6, 15, 16);    /* rectd(5, 6, 10, 10) */
	const RECT shared = iw_test_rect(5, 6, 10, 10);   /* rectd(5, 6, 5, 4) */
	const RECT apart = iw_test_rect(12, 14, 15, 17);  /* rectd(12, 14, 3, 3) */
	const RECT touching = iw_test_rect(10, 2, 14, 6); /* rectd(10, 2, 4, 4) */
	const RECT negative = iw_test_rect(0, 0, -1, 4);  /* rectd(0, 0, -1, 4) */
	RECT result = {0};
	IW_TEST_CHECK(IntersectRect(&result, &first, &moved) != FALSE);
	IW_TEST_CHECK(EqualRect(&result, &shared) != FALSE);
	IW_TEST_CHECK(IntersectRect(&result, &first, &apart) == FALSE);
	IW_TEST_CHECK(IsRectEmpty(&result) != FALSE);
	IW_TEST_CHECK(result.right - result.left >= 0 && result.bottom - result.top >= 0);
	IW_TEST_CHECK(IntersectRect(&result, &first, &touching) == FALSE);
	IW_TEST_CHECK(IsRectEmpty(&result) != FALSE);
	IW_TEST_CHECK(IsRectEmpty(&negative) != FALSE);
}

/* CCursorAutoHide, as a plain state and the functions that drive it: hiding follows the idle time, and the pointer is
   hidden only over the window's own client area. No application code uses the class; the old suite alone did. */
typedef struct iw_test_cursor_hide
{
	bool hidden;
} iw_test_cursor_hide;

static DWORD iw_test_idle_ms(void)
{
	LASTINPUTINFO info = {sizeof(LASTINPUTINFO), 0};
	if (!GetLastInputInfo(&info)) return 0;
	return GetTickCount() - info.dwTime;
}

static bool iw_test_cursor_over(HWND window)
{
	POINT point;
	HWND under;
	if (!GetCursorPos(&point)) return false;
	under = WindowFromPoint(point);
	return under == window || IsChild(window, under);
}

static bool iw_test_hide_set(iw_test_cursor_hide* hide, HWND window, bool hidden)
{
	if (hide->hidden == hidden) return false;
	hide->hidden = hidden;
	if (IsWindow(window) && iw_test_cursor_over(window))
		SendMessageW(window, WM_SETCURSOR, (WPARAM)window, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
	return true;
}

static bool iw_test_hide_update(iw_test_cursor_hide* hide, HWND window, bool enabled, DWORD idle_delay)
{
	return iw_test_hide_set(hide, window, enabled && iw_test_idle_ms() >= idle_delay);
}

static bool iw_test_hide_show(iw_test_cursor_hide* hide, HWND window)
{
	return iw_test_hide_set(hide, window, false);
}

static bool iw_test_hide_on_set_cursor(const iw_test_cursor_hide* hide, HWND window, WPARAM wparam, LPARAM lparam)
{
	if (!hide->hidden || (HWND)wparam != window || LOWORD(lparam) != HTCLIENT) return false;
	SetCursor(NULL);
	return true;
}

static void iw_test_cursor_auto_hide(void)
{
	/* Never a real window, so nothing is sent and nothing outside this test can be affected. */
	const HWND hwnd = (HWND)(uintptr_t)0x1234;
	const WPARAM self = (WPARAM)hwnd;
	const LPARAM client = MAKELPARAM(HTCLIENT, WM_MOUSEMOVE);
	const LPARAM caption = MAKELPARAM(HTCAPTION, WM_MOUSEMOVE);
	/* An idle period no session can reach, so "not idle enough yet" is testable. */
	const DWORD never = 0xFFFFFFFF;
	iw_test_cursor_hide hide = {false};
	IW_TEST_CHECK(!hide.hidden);
	IW_TEST_CHECK(!iw_test_hide_on_set_cursor(&hide, hwnd, self, client));
	IW_TEST_CHECK(!iw_test_hide_update(&hide, hwnd, false, 0));
	IW_TEST_CHECK(!hide.hidden);
	IW_TEST_CHECK(!iw_test_hide_update(&hide, hwnd, true, never));
	IW_TEST_CHECK(!hide.hidden);
	IW_TEST_CHECK(iw_test_hide_update(&hide, hwnd, true, 0));
	IW_TEST_CHECK(hide.hidden);
	IW_TEST_CHECK(!iw_test_hide_update(&hide, hwnd, true, 0));
	/* Hidden, but only ever over our own client area. */
	IW_TEST_CHECK(iw_test_hide_on_set_cursor(&hide, hwnd, self, client));
	IW_TEST_CHECK(!iw_test_hide_on_set_cursor(&hide, hwnd, self, caption));
	IW_TEST_CHECK(!iw_test_hide_on_set_cursor(&hide, hwnd, 0, client));
	IW_TEST_CHECK(iw_test_hide_show(&hide, hwnd));
	IW_TEST_CHECK(!hide.hidden);
	IW_TEST_CHECK(!iw_test_hide_on_set_cursor(&hide, hwnd, self, client));
	/* Turning hiding off puts it back with nobody having to move the mouse. */
	IW_TEST_CHECK(iw_test_hide_update(&hide, hwnd, true, 0));
	IW_TEST_CHECK(iw_test_hide_update(&hide, hwnd, false, 0));
	IW_TEST_CHECK(!hide.hidden);
}

static void iw_test_app_paths(void)
{
	const wchar_t* stem = iw_app.paths.stem;
	const wchar_t* dir = iw_app.paths.dir;
	const size_t dir_len = wcslen(dir);
	IW_TEST_CHECK(stem[0] != L'\0');
	IW_TEST_CHECK(wcschr(stem, L'.') == NULL);
	IW_TEST_CHECK(wcschr(stem, L'\\') == NULL);
	IW_TEST_CHECK(dir_len != 0);
	IW_TEST_CHECK(dir_len != 0 && dir[dir_len - 1] == L'\\');
	IW_TEST_CHECK(iw_test_joins(iw_app.paths.ini, dir, stem, L".ini"));
	IW_TEST_CHECK(iw_test_joins(iw_app.paths.log, dir, stem, L".log"));
}

static void iw_test_ini_round_trip(void)
{
	static const char section[] = "TestScratch";
	static const uint8_t blob[] = {0x00, 0x01, 0x7F, 0x80, 0xFF};
	iw_arena a;
	iw_view_u8 readback = {NULL, 0};
	uint32_t dword = 0;
	bool flag = false;
	iw_arena_init_growable(&a, 0);
	iw_settings_put(section, "text", IW_STR("hello world"));
	IW_TEST_CHECK(iw_string_eq(iw_settings_get(&a, section, "text", IW_STR("")), IW_STR("hello world")));
	iw_settings_put_int(section, "dword", (int32_t)UINT32_C(0xDEADBEEF));
	IW_TEST_CHECK(iw_test_read_dword(&a, section, "dword", &dword));
	IW_TEST_CHECK_EQ(dword, UINT32_C(0xDEADBEEF));
	iw_settings_put_int(section, "negative", -12345);
	IW_TEST_CHECK_EQ(iw_settings_get_int(section, "negative", 0), -12345);
	iw_settings_put_int(section, "flag", 1);
	IW_TEST_CHECK(iw_test_read_bool(&a, section, "flag", &flag));
	IW_TEST_CHECK_EQ(flag, true);
	iw_settings_put_binary(section, "blob", iw_view_u8_make(blob, sizeof blob));
	IW_TEST_CHECK(iw_settings_get_binary(&a, section, "blob", &readback));
	IW_TEST_CHECK_EQ(readback.len, sizeof blob);
	IW_TEST_CHECK(readback.len != sizeof blob || memcmp(readback.p, blob, sizeof blob) == 0);
	iw_settings_delete_section(section);
	IW_TEST_CHECK(!iw_test_read_dword(&a, section, "dword", &dword));
	iw_arena_free(&a);
}

static void iw_test_ini_missing_or_empty(void)
{
	static const char section[] = "TestScratch";
	iw_arena a;
	iw_settings_delete_section(section);
	iw_arena_init_growable(&a, 0);
	IW_TEST_CHECK(iw_string_eq(iw_settings_get(&a, section, "absent", IW_STR("untouched")), IW_STR("untouched")));
	iw_settings_put(section, "present", IW_STR(""));
	IW_TEST_CHECK(iw_string_eq(iw_settings_get(&a, section, "present", IW_STR("untouched")), IW_STR("")));
	iw_settings_delete_section(section);
	iw_arena_free(&a);
}

/* IW::Ini::SectionPath: parent and child joined by a backslash; an empty side leaves the other one as it is. */
static iw_string iw_test_section_path(iw_arena* a, iw_string parent, iw_string child)
{
	const bool joined = parent.len != 0 && child.len != 0;
	const size_t len = parent.len + (joined ? (size_t)1 : 0) + child.len;
	const iw_slice_u8 storage = iw_arena_bytes(a, len + 1);
	iw_string_buf path;
	if (storage.p == NULL) return IW_STR("");
	path = iw_string_buf_make(storage);
	iw_string_buf_add(&path, parent);
	if (joined) iw_string_buf_add(&path, IW_STR("\\"));
	iw_string_buf_add(&path, child);
	return iw_string_buf_text(&path);
}

static void iw_test_ini_section_path(void)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	IW_TEST_CHECK(iw_string_eq(iw_test_section_path(&a, IW_STR(""), IW_STR("Toolbar")), IW_STR("Toolbar")));
	IW_TEST_CHECK(iw_string_eq(iw_test_section_path(&a, IW_STR("Settings"), IW_STR("")), IW_STR("Settings")));
	IW_TEST_CHECK(
		iw_string_eq(iw_test_section_path(&a, IW_STR("Settings"), IW_STR("Toolbar")), IW_STR("Settings\\Toolbar")));
	iw_arena_free(&a);
}

static void iw_test_work_queue_signals(void)
{
	iw_worker worker = {0};
	iw_job* warm = iw_job_acquire(IW_JOB_DIR_CHANGED, NULL, NULL);
	iw_job* first = iw_job_acquire(IW_JOB_DIR_CHANGED, NULL, NULL);
	iw_job* second = iw_job_acquire(IW_JOB_DIR_CHANGED, NULL, NULL);
	iw_job* taken;
	bool first_posted;
	bool second_posted;
	/* The lock and the wake event are made by the first job, so one job goes through first, leaving the queue empty. */
	IW_TEST_CHECK(iw_test_post(&worker, warm));
	taken = iw_worker_pop(&worker);
	IW_TEST_CHECK(taken == warm);
	if (taken != NULL) iw_job_release(taken);
	IW_TEST_CHECK_EQ(WaitForSingleObject(iw_worker_wake(&worker), 0), (DWORD)WAIT_TIMEOUT);
	IW_TEST_CHECK(iw_worker_pop(&worker) == NULL);
	first_posted = iw_test_post(&worker, first);
	second_posted = iw_test_post(&worker, second);
	IW_TEST_CHECK(first_posted && second_posted);
	if (first_posted && second_posted)
	{
		IW_TEST_CHECK_EQ(worker.count, (size_t)2);
		IW_TEST_CHECK_EQ(WaitForSingleObject(iw_worker_wake(&worker), 0), (DWORD)WAIT_OBJECT_0);
		taken = iw_worker_pop(&worker);
		IW_TEST_CHECK(taken == first);
		if (taken != NULL) iw_job_release(taken);
		IW_TEST_CHECK_EQ(WaitForSingleObject(iw_worker_wake(&worker), 0), (DWORD)WAIT_OBJECT_0);
		taken = iw_worker_pop(&worker);
		IW_TEST_CHECK(taken == second);
		if (taken != NULL) iw_job_release(taken);
		IW_TEST_CHECK_EQ(WaitForSingleObject(iw_worker_wake(&worker), 0), (DWORD)WAIT_TIMEOUT);
	}
	iw_worker_stop(&worker);
}

static void iw_test_work_queue_close(void)
{
	iw_worker worker = {0};
	iw_job* queued = iw_job_acquire(IW_JOB_DIR_CHANGED, NULL, NULL);
	iw_job* refused = iw_job_acquire(IW_JOB_DIR_CHANGED, NULL, NULL);
	IW_TEST_CHECK(iw_test_post(&worker, queued));
	iw_worker_close(&worker);
	IW_TEST_CHECK(iw_worker_stopping(&worker));
	IW_TEST_CHECK_EQ(worker.count, (size_t)0);
	IW_TEST_CHECK(!iw_test_post(&worker, refused));
	/* Take returns at once on a closed queue, and the event stays signalled for any other waiter. */
	IW_TEST_CHECK(iw_worker_take(&worker) == NULL);
	IW_TEST_CHECK_EQ(WaitForSingleObject(iw_worker_wake(&worker), 0), (DWORD)WAIT_OBJECT_0);
	iw_worker_stop(&worker);
}

static void iw_test_worker_thread(void)
{
	const HWND parent = iw_test_popup(240, 240);
	const bool pane = parent != NULL && iw_image_create(parent, iw_test_rect(0, 0, 180, 200), WS_CHILD);
	iw_worker worker = {0};
	LONG order = 0;
	iw_status status = {&order, order};
	iw_ui_drain();
	IW_TEST_CHECK(!iw_ui_pending());
	IW_TEST_CHECK(pane);
	if (pane)
	{
		iw_job* job = iw_test_scale_job(&iw_app.image.alive, &status, 4, 2);
		iw_dib_close(&iw_app.image.scaled);
		IW_TEST_CHECK(iw_worker_start(&worker));
		IW_TEST_CHECK(iw_test_post(&worker, job));
		IW_TEST_CHECK_EQ(WaitForSingleObject(iw_ui_handle(), 5000), (DWORD)WAIT_OBJECT_0);
		/* Worked: the job is back in the UI queue holding its 2 x 2 picture, and nothing has completed yet. */
		IW_TEST_CHECK(iw_app.jobs.done_count == (size_t)1 && iw_app.jobs.done[iw_app.jobs.done_head] == job);
		IW_TEST_CHECK(job != NULL && iw_dib_width(&job->dib) == 2u && iw_dib_height(&job->dib) == 2u);
		IW_TEST_CHECK(!iw_dib_is_open(&iw_app.image.scaled));
		iw_ui_drain();
		/* Completed once: the image pane took the picture, and the queue is empty. */
		IW_TEST_CHECK_EQ(iw_dib_width(&iw_app.image.scaled), 2u);
		IW_TEST_CHECK_EQ(iw_dib_height(&iw_app.image.scaled), 2u);
		IW_TEST_CHECK(!iw_ui_pending());
	}
	iw_worker_stop(&worker);
	if (parent != NULL) DestroyWindow(parent);
	iw_ui_drain();
}

/* The owner is the flag the job names: a job whose flag is clear is released without its completion. */
static void iw_test_dispatch_skips(void)
{
	const HWND parent = iw_test_popup(240, 240);
	const bool pane = parent != NULL && iw_image_create(parent, iw_test_rect(0, 0, 180, 200), WS_CHILD);
	bool gone = false;
	iw_job* ownerless;
	iw_job* orphan;
	iw_ui_drain();
	IW_TEST_CHECK(!iw_ui_pending());
	IW_TEST_CHECK(pane);
	iw_dib_close(&iw_app.image.scaled);
	ownerless = iw_test_scale_job(NULL, NULL, 4, 2);
	orphan = iw_test_scale_job(&gone, NULL, 4, 3);
	if (ownerless != NULL && orphan != NULL)
	{
		iw_job_work(ownerless);
		iw_ui_push(ownerless);
		iw_job_work(orphan);
		iw_ui_push(orphan);
		iw_ui_drain();
		/* The ownerless job completed, and the orphan's 3 x 3 picture never replaced its 2 x 2 one. */
		IW_TEST_CHECK_EQ(iw_dib_width(&iw_app.image.scaled), 2u);
		IW_TEST_CHECK_EQ(iw_dib_height(&iw_app.image.scaled), 2u);
		IW_TEST_CHECK_EQ(iw_app.jobs.done_count, (size_t)0);
	}
	else
	{
		if (ownerless != NULL) iw_job_release(ownerless);
		if (orphan != NULL) iw_job_release(orphan);
	}
	if (parent != NULL) DestroyWindow(parent);
	iw_ui_drain();
}

/* The failing job is a load of an empty file. Its decode fails and, as in the reference build, logs no error line: the
   C port has no exception to log, and an undecodable file is not an error of the job. */
static void iw_test_worker_failures(void)
{
	const HWND parent = iw_test_popup(240, 240);
	const bool pane = parent != NULL && iw_image_create(parent, iw_test_rect(0, 0, 180, 200), WS_CHILD);
	wchar_t path[MAX_PATH + 64] = {0};
	const HANDLE empty = iw_test_empty_file(path, ARRAYSIZE(path));
	iw_worker worker = {0};
	iw_job* failed;
	iw_job* next;
	int32_t errors = 0;
	iw_ui_drain();
	failed = iw_test_load_job(path);
	next = iw_test_scale_job(&iw_app.image.alive, NULL, 4, 2);
	IW_TEST_CHECK(pane);
	IW_TEST_CHECK(empty != INVALID_HANDLE_VALUE);
	IW_TEST_CHECK(failed != NULL && next != NULL);
	if (pane && empty != INVALID_HANDLE_VALUE && failed != NULL && next != NULL)
	{
		IW_TEST_CHECK(iw_dib_create(&iw_app.image.scaled, 2, 2, 24, false));
		errors = iw_log_error_count();
		IW_TEST_CHECK(iw_worker_start(&worker));
		IW_TEST_CHECK(iw_test_post(&worker, failed));
		IW_TEST_CHECK_EQ(WaitForSingleObject(iw_ui_handle(), 5000), (DWORD)WAIT_OBJECT_0);
		/* The failed job came back to the UI queue, and its failed decode logged no error line. */
		IW_TEST_CHECK(iw_app.jobs.done_count == (size_t)1 && iw_app.jobs.done[iw_app.jobs.done_head] == failed);
		IW_TEST_CHECK_EQ(iw_log_error_count(), errors);
		iw_ui_drain();
		/* Its completion ran: the pane gave up the picture it held. */
		IW_TEST_CHECK(!iw_dib_is_open(&iw_app.image.scaled));
		IW_TEST_CHECK(iw_test_post(&worker, next));
		IW_TEST_CHECK_EQ(WaitForSingleObject(iw_ui_handle(), 5000), (DWORD)WAIT_OBJECT_0);
		/* The worker kept going: the next job was worked, and it came back to the UI queue. */
		IW_TEST_CHECK(iw_app.jobs.done_count == (size_t)1 && iw_app.jobs.done[iw_app.jobs.done_head] == next);
		IW_TEST_CHECK(iw_dib_width(&next->dib) == 2u);
		iw_ui_drain();
		IW_TEST_CHECK_EQ(iw_dib_width(&iw_app.image.scaled), 2u);
	}
	else
	{
		if (failed != NULL) iw_job_release(failed);
		if (next != NULL) iw_job_release(next);
	}
	iw_worker_stop(&worker);
	if (empty != INVALID_HANDLE_VALUE) CloseHandle(empty);
	if (parent != NULL) DestroyWindow(parent);
	iw_ui_drain();
}

/* A failed job does not stop the drain: its decode fails without an error line, and the job after it still completes. */
static void iw_test_dispatch_failures(void)
{
	const HWND parent = iw_test_popup(240, 240);
	const bool pane = parent != NULL && iw_image_create(parent, iw_test_rect(0, 0, 180, 200), WS_CHILD);
	wchar_t path[MAX_PATH + 64] = {0};
	const HANDLE empty = iw_test_empty_file(path, ARRAYSIZE(path));
	iw_job* failed;
	iw_job* next;
	int32_t errors = 0;
	iw_ui_drain();
	failed = iw_test_load_job(path);
	next = iw_test_scale_job(&iw_app.image.alive, NULL, 4, 2);
	IW_TEST_CHECK(pane);
	IW_TEST_CHECK(empty != INVALID_HANDLE_VALUE);
	IW_TEST_CHECK(failed != NULL && next != NULL);
	if (pane && empty != INVALID_HANDLE_VALUE && failed != NULL && next != NULL)
	{
		iw_dib_close(&iw_app.image.scaled);
		errors = iw_log_error_count();
		iw_job_work(failed);
		iw_ui_push(failed);
		iw_job_work(next);
		iw_ui_push(next);
		iw_ui_drain();
		IW_TEST_CHECK_EQ(iw_dib_width(&iw_app.image.scaled), 2u);
		IW_TEST_CHECK_EQ(iw_app.jobs.done_count, (size_t)0);
		IW_TEST_CHECK_EQ(iw_log_error_count(), errors);
	}
	else
	{
		if (failed != NULL) iw_job_release(failed);
		if (next != NULL) iw_job_release(next);
	}
	if (empty != INVALID_HANDLE_VALUE) CloseHandle(empty);
	if (parent != NULL) DestroyWindow(parent);
	iw_ui_drain();
}

/* IW::ChannelAverage: a channel's sum over count samples, rounded when asked; an empty sum is 0 and nothing wraps. */
static uint8_t iw_test_channel_average(uint32_t sum, uint32_t count, bool round)
{
	uint64_t value;
	if (count == 0) return 0;
	value = ((uint64_t)sum + (round ? (uint64_t)(count / 2) : 0)) / count;
	return (uint8_t)(value > 255 ? 255 : value);
}

static void iw_test_channel_averages(void)
{
	static const uint32_t counts[] = {1, 2, 255, 65535, 16843009};
	for (uint32_t value = 0; value <= 255; ++value)
	{
		for (size_t i = 0; i < ARRAYSIZE(counts); ++i)
		{
			IW_TEST_CHECK_EQ((uint32_t)iw_test_channel_average(value * counts[i], counts[i], false), value);
			IW_TEST_CHECK_EQ((uint32_t)iw_test_channel_average(value * counts[i], counts[i], true), value);
		}
	}
	IW_TEST_CHECK_EQ((uint32_t)iw_test_channel_average(0, 0, false), 0u);
	IW_TEST_CHECK_EQ((uint32_t)iw_test_channel_average(255, 0, false), 0u);
	IW_TEST_CHECK_EQ((uint32_t)iw_test_channel_average(1, 2, false), 0u);
	IW_TEST_CHECK_EQ((uint32_t)iw_test_channel_average(1, 2, true), 1u);
	IW_TEST_CHECK_EQ((uint32_t)iw_test_channel_average(UINT32_C(0xffffffff), 16843009u, true), 255u);
	IW_TEST_CHECK_EQ((uint32_t)iw_test_channel_average(256, 1, false), 255u);
}

static void iw_test_startup_splash(void)
{
	iw_dib splash = {0};
	IW_TEST_CHECK(iw_dib_load_resource(&splash, IDR_SPLASH, (SIZE){0, 0}));
	if (iw_dib_is_open(&splash))
	{
		IW_TEST_CHECK(iw_dib_size(&splash).cx == 608 && iw_dib_size(&splash).cy == 200);
	}
	iw_dib_close(&splash);
}

static void iw_test_viewer_footer(void)
{
	const INITCOMMONCONTROLSEX controls = {sizeof(INITCOMMONCONTROLSEX), ICC_BAR_CLASSES};
	const HWND parent = iw_test_popup(960, 400);
	const UINT saved_dpi = iw_app.frame.dpi;
	HWND status = NULL;
	bool ready;
	IW_TEST_CHECK(InitCommonControlsEx(&controls));
	if (parent == NULL)
	{
		IW_TEST_CHECK(IsWindow(parent));
		return;
	}
	iw_app.frame.dpi = 96;
	status = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD, 0, 0, 900, 24, parent,
	                         (HMENU)(UINT_PTR)IW_ID_STATUS_BAR, GetModuleHandleW(NULL), NULL);
	ready = status != NULL && iw_image_create(parent, iw_test_rect(0, 0, 180, 200), WS_CHILD) &&
	        iw_image_create_footer(status);
	IW_TEST_CHECK(ready);
	if (ready)
	{
		const HWND zoom = GetDlgItem(status, IW_ID_IMAGE_ZOOM_TRACK);
		const HWND toolbar = GetDlgItem(status, IW_ID_IMAGE_TOOLBAR);
		const int32_t controls_end = iw_image_layout_footer(iw_test_rect(0, 0, 850, 24));
		RECT zoom_bounds = {0};
		RECT toolbar_bounds = {0};
		iw_scale_type before;
		int32_t small_end;
		GetWindowRect(zoom, &zoom_bounds);
		GetWindowRect(toolbar, &toolbar_bounds);
		MapWindowPoints(NULL, status, (POINT*)&zoom_bounds, 2);
		MapWindowPoints(NULL, status, (POINT*)&toolbar_bounds, 2);
		IW_TEST_CHECK(zoom_bounds.left < 12 && zoom_bounds.right > zoom_bounds.left &&
		              zoom_bounds.right <= toolbar_bounds.left && toolbar_bounds.right <= controls_end &&
		              controls_end < 400);
		IW_TEST_CHECK(iw_test_visible(zoom) && iw_test_visible(toolbar));
		IW_TEST_CHECK_EQ(iw_test_width(zoom_bounds), 176);
		iw_app.frame.dpi = 144;
		iw_image_set_dpi();
		iw_image_layout_footer(iw_test_rect(0, 0, 1275, 36));
		GetWindowRect(zoom, &zoom_bounds);
		IW_TEST_CHECK_EQ(iw_test_width(zoom_bounds), 264);
		iw_app.frame.dpi = 96;
		iw_image_set_dpi();
		before = iw_image_scale_type();
		SendMessageW(status, WM_HSCROLL, MAKEWPARAM(TB_ENDTRACK, 0), (LPARAM)zoom);
		IW_TEST_CHECK(iw_image_scale_type() == before);
		iw_image_set_fullscreen(true);
		IW_TEST_CHECK(iw_image_scale_type() == IW_SCALE_FIT);
		iw_image_command(ID_MODE_ACTUALSIZE);
		IW_TEST_CHECK(iw_image_scale_type() == IW_SCALE_NORMAL && iw_app.image.scale_set == 100);
		iw_image_set_fullscreen(false);
		IW_TEST_CHECK(iw_image_scale_type() == before);
		iw_image_layout_footer(iw_test_rect(0, 0, 330, 24));
		IW_TEST_CHECK(!iw_test_visible(zoom) && iw_test_visible(toolbar));
		small_end = iw_image_layout_footer(iw_test_rect(0, 0, 110, 24));
		IW_TEST_CHECK(!iw_test_visible(toolbar) && small_end == 0);

		{
			iw_preview_item item = {IW_STR("C:\\samples\\orange.png"), NULL, 2048, false, true};
			iw_preview_selection selection = {&item, 1, 1, 2048};
			iw_preview_selection none = {NULL, 0, 0, 0};
			iw_job* loaded;
			iw_image_show(&selection);
			loaded = iw_job_acquire(IW_JOB_LOAD, &iw_app.image.alive, NULL);
			IW_TEST_CHECK(loaded != NULL);
			if (loaded != NULL)
			{
				loaded->loaded = iw_dib_create(&loaded->dib, 120, 80, 24, false);
				IW_TEST_CHECK(loaded->loaded);
				if (loaded->loaded)
				{
					memset(loaded->dib.bits, 0, (size_t)loaded->dib.storage_width * 80);
					iw_image_on_loaded(loaded);
					IW_TEST_CHECK(iw_test_status_is(IW_STR("orange.png  120 x 80  24-bit RGB  2 KB")));
					iw_image_show(&none);
					IW_TEST_CHECK(iw_test_status_is(IW_STR("")));
				}
				iw_job_release(loaded);
			}
		}
	}
	DestroyWindow(parent);
	iw_ui_drain();
	iw_app.frame.dpi = saved_dpi;
}

static void iw_test_fit_fills(void)
{
	const HWND parent = iw_test_popup(240, 240);
	const bool ready = parent != NULL && iw_image_create(parent, iw_test_rect(0, 0, 180, 200), WS_CHILD);
	IW_TEST_CHECK(ready);
	if (ready)
	{
		iw_job* loaded;
		iw_image_set_fullscreen(true);
		iw_image_command(ID_MODE_ACTUALSIZE);
		loaded = iw_job_acquire(IW_JOB_LOAD, &iw_app.image.alive, NULL);
		IW_TEST_CHECK(loaded != NULL);
		if (loaded != NULL)
		{
			loaded->loaded = iw_dib_create(&loaded->dib, 640, 320, 24, false);
			IW_TEST_CHECK(loaded->loaded);
			if (loaded->loaded)
			{
				memset(loaded->dib.bits, 0, (size_t)loaded->dib.storage_width * 320);
				iw_image_on_loaded(loaded);
				IW_TEST_CHECK(iw_test_width(iw_view_rect(&iw_app.image.view)) < 180 &&
				              iw_test_height(iw_view_rect(&iw_app.image.view)) < 200);
				iw_app.frame.split_dragging = true;
				iw_image_command(ID_MODE_FITTOWINDOW);
				IW_TEST_CHECK(iw_test_width(iw_view_rect(&iw_app.image.view)) == 180 &&
				              iw_test_height(iw_view_rect(&iw_app.image.view)) == 200);
				IW_TEST_CHECK(iw_app.image.view.scroll_size.cx == 180 && iw_app.image.view.scroll_size.cy == 90);
				IW_TEST_CHECK(SetWindowPos(iw_app.image.view.hwnd, NULL, 0, 0, 200, 200,
				                           SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
				IW_TEST_CHECK_EQ(iw_app.image.size_scaled.cx, 200);
				bool queued = false;
				EnterCriticalSection(&iw_app.jobs.lock);
				for (size_t i = 0; i < IW_JOB_POOL; ++i)
				{
					const iw_job* slot = &iw_app.jobs.slots[i];
					if (slot->in_use && slot->kind == IW_JOB_SCALE && slot->alive == &iw_app.image.alive) queued = true;
				}
				LeaveCriticalSection(&iw_app.jobs.lock);
				IW_TEST_CHECK(!queued);
				iw_app.frame.split_dragging = false;
				iw_image_resize_finished();
				IW_TEST_CHECK_EQ(WaitForSingleObject(iw_ui_handle(), 5000), WAIT_OBJECT_0);
				iw_ui_drain();
				IW_TEST_CHECK_EQ(iw_dib_width(&iw_app.image.scaled), 200);
			}
			iw_job_release(loaded);
		}
		iw_image_set_fullscreen(false);
	}
	if (parent != NULL) DestroyWindow(parent);
	iw_ui_drain();
}

static WORD iw_test_accelerator(const ACCEL* entries, size_t count, WORD key, BYTE modifiers)
{
	for (size_t i = 0; i < count; ++i)
	{
		if (entries[i].key == key && (entries[i].fVirt & (FVIRTKEY | FCONTROL | FSHIFT | FALT)) == modifiers)
			return entries[i].cmd;
	}
	return 0;
}

static void iw_test_accelerators(void)
{
	const HACCEL table = LoadAcceleratorsA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(IDR_MAINFRAME));
	iw_arena a;
	ACCEL* entries = NULL;
	int32_t count = 0;
	iw_arena_init_growable(&a, 0);
	IW_TEST_CHECK(table != NULL);
	if (table != NULL)
	{
		count = CopyAcceleratorTableA(table, NULL, 0);
		entries = (ACCEL*)iw_arena_array(&a, (size_t)(count > 0 ? count : 0), sizeof(ACCEL), _Alignof(ACCEL));
		if (entries != NULL && count > 0) CopyAcceleratorTableA(table, entries, count);
		IW_TEST_CHECK(entries != NULL && count > 0);
	}
	if (entries != NULL && count > 0)
	{
		const size_t n = (size_t)count;
		IW_TEST_CHECK_EQ(iw_test_accelerator(entries, n, VK_RETURN, FVIRTKEY), ID_VIEW_ACTIVATE);
		IW_TEST_CHECK_EQ(iw_test_accelerator(entries, n, VK_SPACE, FVIRTKEY), ID_VIEW_NEXTIMAGE);
		IW_TEST_CHECK_EQ(iw_test_accelerator(entries, n, VK_SPACE, FVIRTKEY | FCONTROL | FSHIFT), ID_MODE_FULLSCREEN);
		IW_TEST_CHECK_EQ(iw_test_accelerator(entries, n, VK_F11, FVIRTKEY), ID_MODE_FULLSCREEN);
		IW_TEST_CHECK_EQ(iw_test_accelerator(entries, n, VK_LEFT, FVIRTKEY | FALT), ID_BROWSE_BACK);
	}
	iw_arena_free(&a);
}

typedef struct iw_test_startup
{
	const iw_item* accept;
	iw_item visits[4];
	size_t count;
} iw_test_startup;

static bool iw_test_startup_open(void* context, const iw_item* item)
{
	iw_test_startup* startup = (iw_test_startup*)context;
	if (startup->count < ARRAYSIZE(startup->visits)) startup->visits[startup->count] = iw_item_clone(item->pidl);
	startup->count += 1;
	return iw_item_same(item, startup->accept);
}

static void iw_test_startup_clear(iw_test_startup* startup)
{
	for (size_t i = 0; i < startup->count && i < ARRAYSIZE(startup->visits); ++i) iw_item_free(&startup->visits[i]);
	startup->count = 0;
}

static void iw_test_startup_folder(void)
{
	const HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	iw_item remembered = {NULL};
	iw_item pictures = {NULL};
	const bool drives = iw_item_open_special(&remembered, NULL, CSIDL_DRIVES);
	const bool pictures_open = iw_item_open_special(&pictures, NULL, CSIDL_MYPICTURES);
	IW_TEST_CHECK(drives);
	if (pictures_open && !iw_item_is_null(&remembered))
	{
		iw_test_startup startup = {0};
		iw_item none = {NULL};
		iw_item found;

		startup.accept = &pictures;
		found = iw_shell_startup_folder(NULL, &none, iw_test_startup_open, &startup);
		IW_TEST_CHECK(!iw_item_is_null(&found) && startup.count == 1 && iw_item_same(&startup.visits[0], &pictures));
		iw_item_free(&found);
		iw_test_startup_clear(&startup);

		found = iw_shell_startup_folder(NULL, &remembered, iw_test_startup_open, &startup);
		IW_TEST_CHECK(!iw_item_is_null(&found) && startup.count == 2 && iw_item_same(&startup.visits[0], &remembered) &&
		              iw_item_same(&startup.visits[1], &pictures));
		iw_item_free(&found);
		iw_test_startup_clear(&startup);

		startup.accept = &remembered;
		found = iw_shell_startup_folder(NULL, &remembered, iw_test_startup_open, &startup);
		IW_TEST_CHECK(!iw_item_is_null(&found) && startup.count == 1);
		iw_item_free(&found);
		iw_test_startup_clear(&startup);
	}
	iw_item_free(&pictures);
	iw_item_free(&remembered);
	if (SUCCEEDED(com)) CoUninitialize();
}

/* The items pane made here writes its folder to the ini on destroy, so the test restores the value it saved before. */
static void iw_test_address_edit(void)
{
	static const char folder_section[] = "Default";
	static const char folder_key[] = "Folder";
	iw_address_state address = {0};
	iw_arena a;
	iw_string saved_folder;
	wchar_t windows[MAX_PATH] = {0};
	wchar_t text[MAX_PATH + 16] = {0};
	wchar_t readback[MAX_PATH + 16] = {0};
	wchar_t sub[MAX_PATH + 16] = {0};
	const HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	const INITCOMMONCONTROLSEX controls = {sizeof(INITCOMMONCONTROLSEX), ICC_USEREX_CLASSES};
	const HWND parent = iw_test_popup(200, 80);
	const HWND items_parent = iw_test_popup(200, 200);
	const bool ready = parent != NULL && InitCommonControlsEx(&controls);
	HWND edit = NULL;
	bool items = false;
	int32_t baseline = 0;
	iw_arena_init_growable(&a, 0);
	saved_folder = iw_settings_get(&a, folder_section, folder_key, IW_STR(""));
	if (ready) iw_address_create(&address, parent, IW_ID_ADDRESS_COMBO);
	IW_TEST_CHECK(ready && IsWindow(address.combo));
	if (ready && IsWindow(address.combo))
	{
		const UINT length = GetWindowsDirectoryW(windows, ARRAYSIZE(windows));
		IW_TEST_CHECK(length > 0 && length < ARRAYSIZE(windows));
		if (length > 0 && length < ARRAYSIZE(windows))
		{
			MSG message = {0};
			iw_item current = {NULL};
			iw_test_wide_join(text, ARRAYSIZE(text), L"  \"", windows);
			iw_test_wide_cat(text, ARRAYSIZE(text), L"\"  ");
			items = items_parent != NULL && iw_items_create(items_parent, iw_test_rect(0, 0, 200, 200), WS_CHILD);
			IW_TEST_CHECK(items);
			iw_address_set(&address, IW_STR("Previous folder"), 0);
			edit = (HWND)SendMessageW(address.combo, CBEM_GETEDITCONTROL, 0, 0);
			IW_TEST_CHECK(IsWindow(edit));
			baseline = (int32_t)iw_app.items.history_count;
			SetWindowTextW(edit, text);
			message.hwnd = edit;
			message.message = WM_KEYDOWN;
			message.wParam = VK_RETURN;
			IW_TEST_CHECK(iw_address_handle_key(&address, &message, &current));
			IW_TEST_CHECK(iw_test_items_show(&a, windows));
			IW_TEST_CHECK_EQ((int32_t)iw_app.items.history_count, baseline + 1);

			iw_address_set(&address, iw_text_utf8_arena(&a, windows, wcslen(windows)), 0);
			SetWindowTextW(edit, L"Incomplete edit");
			message.wParam = VK_ESCAPE;
			iw_item_free(&current);
			current = iw_items_folder_item();
			IW_TEST_CHECK(iw_address_handle_key(&address, &message, &current));
			GetWindowTextW(edit, readback, ARRAYSIZE(readback));
			IW_TEST_CHECK(wcscmp(readback, windows) == 0 && (int32_t)iw_app.items.history_count == baseline + 1);

			SetWindowTextW(edit, L"System32");
			message.wParam = VK_RETURN;
			iw_item_free(&current);
			current = iw_items_folder_item();
			IW_TEST_CHECK(iw_address_handle_key(&address, &message, &current));
			iw_test_wide_join(sub, ARRAYSIZE(sub), windows, L"\\System32");
			IW_TEST_CHECK(iw_test_items_show(&a, sub));
			IW_TEST_CHECK_EQ((int32_t)iw_app.items.history_count, baseline + 2);

			SetWindowTextW(edit, L"..");
			iw_item_free(&current);
			current = iw_items_folder_item();
			IW_TEST_CHECK(iw_address_handle_key(&address, &message, &current));
			IW_TEST_CHECK(iw_test_items_show(&a, windows));
			IW_TEST_CHECK_EQ((int32_t)iw_app.items.history_count, baseline + 3);
			iw_item_free(&current);
		}
	}
	if (items_parent != NULL) DestroyWindow(items_parent);
	if (items) iw_settings_put(folder_section, folder_key, saved_folder);
	if (parent != NULL) DestroyWindow(parent);
	iw_ui_drain();
	iw_arena_free(&a);
	if (SUCCEEDED(com)) CoUninitialize();
}

static void iw_test_thumbnail_fitting(void)
{
	const RECT cell = iw_test_rect(IW_TEST_THUMB_X, IW_TEST_THUMB_Y, 2 * IW_TEST_THUMB_X, 2 * IW_TEST_THUMB_Y + 20);
	const RECT wide = iw_thumb_image_rect(cell, (SIZE){4096, 2048}, IW_IMAGE_EDGE);
	const RECT tall = iw_thumb_image_rect(cell, (SIZE){100, 400}, IW_IMAGE_EDGE);
	const RECT icon = iw_thumb_image_rect(cell, (SIZE){16, 20}, IW_IMAGE_EDGE);
	const RECT bounds_list[3] = {wide, tall, icon};
	IW_TEST_CHECK(iw_test_width(wide) == IW_IMAGE_EDGE && iw_test_height(wide) == IW_IMAGE_EDGE / 2);
	IW_TEST_CHECK(iw_test_width(tall) == IW_IMAGE_EDGE / 4 && iw_test_height(tall) == IW_IMAGE_EDGE);
	IW_TEST_CHECK(iw_test_width(icon) == 16 && iw_test_height(icon) == 20);
	for (size_t i = 0; i < ARRAYSIZE(bounds_list); ++i)
	{
		const RECT bounds = bounds_list[i];
		IW_TEST_CHECK(bounds.left >= cell.left && bounds.right <= cell.right);
		IW_TEST_CHECK(bounds.top >= cell.top && bounds.bottom < cell.top + IW_TEST_THUMB_Y);
		IW_TEST_CHECK(iw_test_abs(iw_test_center(bounds).x - iw_test_center(cell).x) <= 1);
	}
}

static void iw_test_thumbnail_grid(void)
{
	iw_thumb_grid grid = {0};
	POINT point;
	iw_grid_layout(&grid, 300, 11, 80, 20);
	IW_TEST_CHECK(grid.columns == 3 && iw_grid_cell(&grid, 0).left == 18 && iw_grid_cell(&grid, 2).right == 282);
	point = iw_test_center(iw_grid_cell(&grid, 4));
	IW_TEST_CHECK_EQ(iw_grid_hit(&grid, point, 11), 4);
	point.x = 17;
	point.y = 15;
	IW_TEST_CHECK_EQ(iw_grid_hit(&grid, point, 11), -1);
	point.x = 282;
	IW_TEST_CHECK_EQ(iw_grid_hit(&grid, point, 11), -1);
	point = iw_test_center(iw_grid_cell(&grid, 11));
	IW_TEST_CHECK_EQ(iw_grid_hit(&grid, point, 11), -1);

	iw_grid_layout(&grid, 375, 2, 128, 20);
	IW_TEST_CHECK(iw_test_abs(iw_grid_cell(&grid, 0).left - (375 - iw_grid_cell(&grid, 1).right)) <= 1);
	IW_TEST_CHECK_EQ(iw_grid_hit(&grid, iw_test_center(iw_grid_cell(&grid, 1)), 2), 1);

	iw_grid_layout(&grid, 94, 11, 256, 20);
	IW_TEST_CHECK(grid.columns == 1 && iw_test_width(iw_grid_cell(&grid, 0)) == 94);
	IW_TEST_CHECK_EQ(iw_grid_hit(&grid, iw_test_center(iw_grid_cell(&grid, 8)), 11), 8);
}

static void iw_test_thumbnail_grid_dpi(void)
{
	const UINT saved = iw_app.frame.dpi;
	const UINT dpis[] = {96, 120, 144};
	const int32_t edges[] = {128, 160, 192};
	const int32_t paddings[] = {8, 12, 12};
	for (size_t i = 0; i < ARRAYSIZE(dpis); ++i)
	{
		iw_app.frame.dpi = dpis[i];
		iw_thumb_grid grid;
		iw_grid_layout(&grid, 640, 5, iw_ui_px(128), 24);
		IW_TEST_CHECK_EQ(grid.edge, edges[i]);
		IW_TEST_CHECK_EQ(iw_grid_cell_width(&grid), edges[i] + paddings[i]);
		const RECT cell = iw_grid_cell(&grid, 0);
		const RECT image = iw_thumb_image_rect(cell, (SIZE){480, 240}, grid.edge);
		IW_TEST_CHECK_EQ(iw_test_width(image), edges[i]);
		IW_TEST_CHECK_EQ(iw_test_height(image), edges[i] / 2);
		iw_grid_layout(&grid, 140, 5, iw_ui_px(128), 24);
		IW_TEST_CHECK_EQ(grid.edge, i == 0 ? 128 : 140 - paddings[i]);
		IW_TEST_CHECK_EQ(iw_grid_hit(&grid, iw_test_center(iw_grid_cell(&grid, 3)), 5), 3);
	}
	iw_app.frame.dpi = saved;
}

static void iw_test_thumbnail_slider(void)
{
	const HWND window = iw_test_popup(420, 240);
	IW_TEST_CHECK(window != NULL);
	if (window == NULL) return;
	const UINT dpi = iw_app.frame.dpi;
	const iw_items_state saved = iw_app.items;
	iw_view_entry entries[100] = {0};
	iw_app.frame.dpi = 96;
	iw_app.items = (iw_items_state){.entries = entries, .entry_count = ARRAYSIZE(entries), .row_height = 18};
	iw_items_state* items = &iw_app.items;
	iw_view_init(&items->view, window);
	const int32_t smaller = 64;
	iw_items_set_thumbnail_size(80, false);
	const int32_t columns = items->grid.columns;
	const int32_t anchor = columns * 7;
	const LONG scroll = iw_grid_cell(&items->grid, anchor).top;
	items->view.scroll.y = scroll;
	iw_items_set_thumbnail_size(smaller, true);
	IW_TEST_CHECK(items->grid.columns != columns);
	IW_TEST_CHECK_EQ(items->view.scroll.y, iw_grid_cell(&items->grid, anchor).top);
	IW_TEST_CHECK_EQ(items->decode_size, 80);
	iw_items_set_thumbnail_size(80, true);
	IW_TEST_CHECK_EQ(items->view.scroll.y, scroll);
	iw_items_set_thumbnail_size(smaller, false);
	IW_TEST_CHECK_EQ(items->view.scroll.y, iw_grid_cell(&items->grid, anchor).top);
	IW_TEST_CHECK_EQ(items->decode_size, smaller);
	iw_app.items = saved;
	iw_app.frame.dpi = dpi;
	DestroyWindow(window);
}

static void iw_test_paint_buffer(void)
{
	iw_ddc paint = {0};
	HBITMAP buffer = NULL;
	const RECT dirty = iw_test_rect(10, 11, 20, 21);
	RECT logical = iw_test_rect(0, 0, 50, 50);
	POINT scroll;
	const bool created = iw_ddc_ensure(&paint, (SIZE){95, 70});
	IW_TEST_CHECK(created);
	if (!created)
	{
		iw_ddc_close(&paint);
		return;
	}
	PatBlt(paint.dc, 0, 0, 95, 70, BLACKNESS);
	buffer = paint.dib.hbitmap;
	IW_TEST_CHECK(iw_ddc_ensure(&paint, (SIZE){103, 78}));
	IW_TEST_CHECK(paint.dib.hbitmap == buffer);

	scroll.x = 7;
	scroll.y = 9;
	iw_ddc_set_mapping(&paint, scroll, dirty);
	iw_ddc_fill(&paint, logical, 0xff0000ffu);
	IW_TEST_CHECK_EQ(iw_dib_pixel(&paint.dib, 10, 11)[0], 255);
	IW_TEST_CHECK_EQ(iw_dib_pixel(&paint.dib, 9, 11)[0], 0);
	IW_TEST_CHECK_EQ(iw_dib_pixel(&paint.dib, 20, 11)[0], 0);

	FillRect(paint.dc, &logical, (HBRUSH)GetStockObject(WHITE_BRUSH));
	iw_ddc_fill(&paint, logical, 0x80000000u);
	IW_TEST_CHECK_EQ(iw_dib_pixel(&paint.dib, 10, 11)[2], 127);
	IW_TEST_CHECK_EQ(iw_dib_pixel(&paint.dib, 9, 11)[2], 0);
	IW_TEST_CHECK_EQ(iw_dib_pixel(&paint.dib, 20, 11)[2], 0);
	iw_ddc_close(&paint);
}

static void iw_test_version_resource(void)
{
	static const wchar_t* const fields[] = {L"FileDescription", L"ProductName", L"FileVersion", L"ProductVersion"};
	static const wchar_t* const names[] = {L"InternalName", L"OriginalFilename"};
	static const wchar_t* const names_expected[] = {L"imagewalker10", L"imagewalker10.exe"};
	DWORD ignored = 0;
	const DWORD size = GetFileVersionInfoSizeW(iw_app.paths.module, &ignored);
	iw_arena a;
	IW_TEST_CHECK(size > 0);
	if (size == 0) return;
	iw_arena_init_growable(&a, 0);
	{
		void* block = iw_arena_alloc(&a, size, _Alignof(DWORD));
		LPVOID value = NULL;
		UINT length = 0;
		BOOL queried;
		const VS_FIXEDFILEINFO* fixed;
		wchar_t title[64] = {0};
		wchar_t app_title[64] = {0};
		IW_TEST_CHECK(block != NULL);
		if (block == NULL) goto done;
		IW_TEST_CHECK(GetFileVersionInfoW(iw_app.paths.module, 0, size, block));
		queried = VerQueryValueW(block, L"\\", &value, &length);
		IW_TEST_CHECK(queried && (size_t)length >= sizeof(VS_FIXEDFILEINFO));
		if (!queried || (size_t)length < sizeof(VS_FIXEDFILEINFO)) goto done;
		fixed = (const VS_FIXEDFILEINFO*)value;
		IW_TEST_CHECK_EQ(fixed->dwFileVersionMS, (DWORD)MAKELONG(0, 1));
		IW_TEST_CHECK_EQ(fixed->dwFileVersionLS, (DWORD)0);
		IW_TEST_CHECK_EQ(fixed->dwProductVersionMS, fixed->dwFileVersionMS);
		IW_TEST_CHECK_EQ(fixed->dwProductVersionLS, fixed->dwFileVersionLS);

		IW_TEST_CHECK(LoadStringW(NULL, IDR_MAINFRAME, title, ARRAYSIZE(title)) > 0);
		IW_TEST_CHECK(wcscmp(title, L"ImageWalker 1.0") == 0);
		IW_TEST_CHECK(LoadStringW(NULL, IDS_APP_TITLE, app_title, ARRAYSIZE(app_title)) > 0);
		IW_TEST_CHECK(wcscmp(app_title, title) == 0);
		for (size_t i = 0; i < ARRAYSIZE(fields); ++i)
		{
			wchar_t query[96] = {0};
			const wchar_t* expected = i >= 2 ? L"1.0.0.0" : title;
			iw_test_wide_join(query, ARRAYSIZE(query), L"\\StringFileInfo\\040904b0\\", fields[i]);
			{
				const BOOL found = VerQueryValueW(block, query, &value, &length);
				IW_TEST_CHECK(found && length > 0);
				if (found && length > 0) IW_TEST_CHECK(wcscmp((const wchar_t*)value, expected) == 0);
			}
		}
		for (size_t i = 0; i < ARRAYSIZE(names); ++i)
		{
			wchar_t query[96] = {0};
			iw_test_wide_join(query, ARRAYSIZE(query), L"\\StringFileInfo\\040904b0\\", names[i]);
			{
				const BOOL found = VerQueryValueW(block, query, &value, &length);
				IW_TEST_CHECK(found && length > 0);
				if (found && length > 0) IW_TEST_CHECK(wcscmp((const wchar_t*)value, names_expected[i]) == 0);
			}
		}
	}
done:
	iw_arena_free(&a);
}

static void iw_test_fixed_point_converts(void)
{
	IW_TEST_CHECK_EQ(iw_test_int_to_fixed(1), 65536);
	IW_TEST_CHECK_EQ(iw_test_fixed_to_int(iw_test_int_to_fixed(37)), 37);
	IW_TEST_CHECK_EQ(iw_test_double_to_fixed(0.5), 32768);
	IW_TEST_CHECK(iw_test_fixed_to_double(iw_test_double_to_fixed(0.25)) == 0.25);
}

static void iw_test_native_packed_pixels(void)
{
	for (uint32_t value = 0; value <= 0xffffu; ++value)
	{
		const uint8_t pixel[4] = {(uint8_t)value, (uint8_t)(value >> 8), 0, 0};
		const lf_pixel_rows rows = {
			.width = 1,
			.height = 1,
			.storage = LF_DOCUMENT_STORAGE_BGR555,
			.stride = 4,
			.bottom_up = false,
			.pixels = {pixel, sizeof pixel},
		};
		uint32_t color = 0;
		const dd_slice_u32 out = {&color, 1};
		dd_error error;
		memset(&error, 0, sizeof error);
		IW_TEST_CHECK(lf_copy_bgra(&rows, out, 1, false, &error) == DD_OK);
		IW_TEST_CHECK_EQ((color >> 16) & 255, ((value >> 10) & 31u) << 3);
		IW_TEST_CHECK_EQ((color >> 8) & 255, ((value >> 5) & 31u) << 3);
		IW_TEST_CHECK_EQ(color & 255, (value & 31u) << 3);
	}
}

static void iw_test_three_byte_compositing(void)
{
	for (uint32_t alpha = 0; alpha < 256; ++alpha)
	{
		uint8_t destination[4] = {37, 111, 205, 0xCD};
		const uint8_t original[3] = {37, 111, 205};
		const uint32_t source = (alpha << 24) | 0x00807133u;
		iw_blend24(destination, source);
		for (uint32_t channel = 0; channel < 3; ++channel)
		{
			const uint32_t value = (source >> (channel * 8)) & 255u;
			const double blend = (double)(value * alpha + original[channel] * (255 - alpha)) / 255.0;
			const int32_t expected = (int32_t)(blend + 0.5);
			IW_TEST_CHECK_EQ(destination[channel], expected);
		}
		IW_TEST_CHECK_EQ(destination[3], 0xCD);
	}
}

static void iw_test_preview_scaling(void)
{
	iw_dib source = {0};
	iw_dib scaled = {0};
	const uint32_t pixels[2] = {0xffff0000u, 0x0000ff00u};
	if (!iw_dib_create(&source, 2, 1, 32, false))
	{
		IW_TEST_CHECK(iw_dib_is_open(&source));
		iw_dib_close(&source);
		return;
	}
	memcpy(iw_dib_row(&source, 0), pixels, sizeof pixels);
	for (LONG width = 1; width <= 3; width += 2)
	{
		IW_TEST_CHECK(iw_dib_scale_to(&source, (SIZE){width, 1}, NULL, &scaled));
		if (iw_dib_is_open(&scaled))
		{
			uint32_t pixel = 0;
			memcpy(&pixel, iw_dib_pixel(&scaled, (uint32_t)(width / 2), 0), sizeof pixel);
			IW_TEST_CHECK_EQ(pixel, 0x80ff0000u);
			IW_TEST_CHECK(iw_dib_original_size(&scaled).cx == 2 && iw_dib_original_size(&scaled).cy == 1);
		}
	}
	iw_dib_close(&scaled);
	iw_dib_close(&source);
}

static void iw_test_preview_bilinear_rounding(void)
{
	iw_dib source = {0};
	iw_dib scaled = {0};
	const uint32_t top[2] = {0xff0100ffu, 0xff000080u};
	const uint32_t bottom[2] = {0xff008040u, 0xff000000u};
	IW_TEST_CHECK(iw_dib_create(&source, 2, 2, 32, false));
	if (!iw_dib_is_open(&source)) return;
	memcpy(iw_dib_row(&source, 0), top, sizeof top);
	memcpy(iw_dib_row(&source, 1), bottom, sizeof bottom);
	IW_TEST_CHECK(iw_dib_scale_to(&source, (SIZE){3, 3}, NULL, &scaled));
	if (iw_dib_is_open(&scaled))
	{
		uint32_t pixel;
		memcpy(&pixel, iw_dib_pixel(&scaled, 1, 1), sizeof pixel);
		IW_TEST_CHECK_EQ(pixel, 0xff002070u);
		memcpy(&pixel, iw_dib_pixel(&scaled, 2, 0), sizeof pixel);
		IW_TEST_CHECK_EQ(pixel, top[1]);
	}
	iw_dib_close(&scaled);
	iw_dib_close(&source);
}

static void iw_test_placeholder_paint(void)
{
	iw_dib source = {0};
	iw_ddc paint = {0};
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	const uint32_t pixels[2] = {0xffff0000u, 0x0000ff00u};
	const bool created = iw_dib_create(&source, 2, 1, 32, false) && iw_ddc_create(&paint, 9, 1, 24);
	IW_TEST_CHECK(created);
	if (created)
	{
		memcpy(iw_dib_row(&source, 0), pixels, sizeof pixels);
		memset(iw_dib_row(&paint.dib, 0), 0, (size_t)paint.dib.storage_width);
		iw_ddc_set_mapping(&paint, (POINT){1, 0}, (RECT){5, 0, 8, 1});
		iw_ddc_draw_filtered(&paint, &source, (RECT){5, 0, 10, 1}, &scratch);
		const uint8_t* middle = iw_dib_pixel(&paint.dib, 6, 0);
		IW_TEST_CHECK(middle[0] == 0 && middle[1] == 0 && middle[2] == 128);
		IW_TEST_CHECK_EQ(iw_dib_pixel(&paint.dib, 4, 0)[2], 0);
	}
	iw_ddc_close(&paint);
	iw_dib_close(&source);
	iw_arena_free(&scratch);
}

static void iw_test_preview_mip(void)
{
	iw_dib source = {0};
	iw_dib scaled = {0};
	const uint32_t stripe[8] = {0xff000000u, 0xff000000u, 0xff000000u, 0xffffffffu, 0xffffffffu,
	                            0xff000000u, 0xff000000u, 0xff000000u};
	IW_TEST_CHECK(iw_dib_create(&source, 8, 1, 32, false));
	if (!iw_dib_is_open(&source)) return;
	memcpy(iw_dib_row(&source, 0), stripe, sizeof stripe);
	IW_TEST_CHECK(iw_dib_scale_to(&source, (SIZE){1, 1}, NULL, &scaled));
	if (iw_dib_is_open(&scaled))
	{
		uint32_t pixel;
		memcpy(&pixel, iw_dib_row(&scaled, 0), sizeof pixel);
		IW_TEST_CHECK_EQ(pixel, 0xff404040u);
		IW_TEST_CHECK_EQ(iw_dib_original_size(&scaled).cx, 8);
	}
	iw_dib_close(&scaled);
	iw_dib_close(&source);
}

static void iw_test_fixed_point_rounds(void)
{
	IW_TEST_CHECK_EQ(iw_test_round_fixed_to_int(iw_test_double_to_fixed(2.4)), 2);
	IW_TEST_CHECK_EQ(iw_test_round_fixed_to_int(iw_test_double_to_fixed(2.5)), 3);
	IW_TEST_CHECK_EQ(iw_test_round_fixed_to_int(iw_test_double_to_fixed(2.6)), 3);
}

static void iw_test_fixed_point_multiplies(void)
{
	int32_t product;
	int32_t quotient;
	IW_TEST_CHECK_EQ(iw_test_fixed_mul(iw_test_int_to_fixed(6), iw_test_int_to_fixed(7)), iw_test_int_to_fixed(42));
	IW_TEST_CHECK_EQ(iw_test_fixed_mul(iw_test_double_to_fixed(0.5), iw_test_int_to_fixed(9)),
	                 iw_test_double_to_fixed(4.5));

	product = iw_test_fixed_mul_round(iw_test_double_to_fixed(1.5), iw_test_double_to_fixed(1.5));
	IW_TEST_CHECK_EQ(product, iw_test_double_to_fixed(2.25));

	quotient = iw_test_fixed_div(iw_test_int_to_fixed(9), iw_test_int_to_fixed(2));
	IW_TEST_CHECK_EQ(quotient, iw_test_double_to_fixed(4.5));

	IW_TEST_CHECK_EQ(iw_test_fixed_mul(iw_test_int_to_fixed(4000), iw_test_int_to_fixed(4000)),
	                 iw_test_int_to_fixed(16000000));
}

static void iw_test_thumbnail_jobs_cancel(void)
{
	LONG order = 0;
	iw_status status = {&order, order};
	iw_job* job = iw_job_acquire(IW_JOB_THUMB, NULL, &status);
	IW_TEST_CHECK(job != NULL);
	if (job == NULL) return;
	IW_TEST_CHECK(!iw_status_stale(&job->status));
	InterlockedIncrement(&order);
	IW_TEST_CHECK(iw_status_stale(&job->status));
	iw_job_release(job);
}

static void iw_test_scale_job_owns_source(void)
{
	LONG order = 0;
	iw_status status = {&order, order};
	iw_dib dib = {0};
	iw_job* job;
	IW_TEST_CHECK(iw_dib_create(&dib, 4, 4, 24, false));
	if (!iw_dib_is_open(&dib)) return;
	iw_test_set_first(&dib, 0x5A);
	job = iw_job_acquire(IW_JOB_SCALE, NULL, &status);
	IW_TEST_CHECK(job != NULL);
	if (job != NULL)
	{
		iw_dib_copy(&job->source, &dib);
		job->size = (SIZE){2, 2};
	}
	IW_TEST_CHECK(iw_dib_create(&dib, 64, 64, 24, false));
	if (job != NULL)
	{
		IW_TEST_CHECK_EQ(iw_dib_width(&job->source), 4u);
		IW_TEST_CHECK_EQ(iw_dib_height(&job->source), 4u);
		IW_TEST_CHECK_EQ(iw_dib_row(&job->source, 0)[0], 0x5A);
		iw_job_release(job);
	}
	iw_dib_close(&dib);
}

static void iw_test_dib_copies(void)
{
	static const char info[] = "source image";
	iw_dib empty = {0};
	iw_dib copy = {0};
	iw_dib independent = {0};
	iw_dib_copy(&copy, &empty);
	IW_TEST_CHECK(!iw_dib_is_open(&copy));

	IW_TEST_CHECK(iw_dib_create(&copy, 4, 3, 24, false));
	iw_dib_copy(&copy, &empty);
	IW_TEST_CHECK(!iw_dib_is_open(&copy));

	IW_TEST_CHECK(iw_dib_create(&copy, 4, 3, 24, false));
	if (iw_dib_is_open(&copy))
	{
		iw_test_set_first(&copy, 0x5A);
		copy.size_original = (SIZE){400, 300};
		memcpy(copy.info_text.text, info, sizeof info - 1);
		copy.info_text.len = sizeof info - 1;
		iw_dib_copy(&copy, &copy);
		IW_TEST_CHECK(iw_dib_original_size(&copy).cx == 400 && iw_dib_original_size(&copy).cy == 300);
		IW_TEST_CHECK(copy.info_text.len == sizeof info - 1 && memcmp(copy.info_text.text, info, sizeof info - 1) == 0);
		IW_TEST_CHECK_EQ(iw_dib_row(&copy, 0)[0], 0x5A);

		iw_dib_copy(&independent, &copy);
		IW_TEST_CHECK(iw_dib_is_open(&independent));
		if (iw_dib_is_open(&independent))
		{
			IW_TEST_CHECK(iw_dib_original_size(&independent).cx == 400 && iw_dib_original_size(&independent).cy == 300);
			iw_test_set_first(&independent, 0xA5);
			IW_TEST_CHECK_EQ(iw_dib_row(&copy, 0)[0], 0x5A);
		}
	}
	iw_dib_close(&independent);
	iw_dib_close(&copy);
	iw_dib_close(&empty);
}

static void iw_test_dib_recreation(void)
{
	iw_dib dib = {0};
	IW_TEST_CHECK(iw_dib_create(&dib, 4, 3, 24, false));
	if (iw_dib_is_open(&dib))
	{
		IW_TEST_CHECK(dib.hbitmap == NULL);
		IW_TEST_CHECK(iw_dib_create(&dib, 4, 3, 24, true));
		if (iw_dib_is_open(&dib))
		{
			IW_TEST_CHECK(dib.hbitmap != NULL);
			IW_TEST_CHECK(iw_dib_create(&dib, 4, 3, 24, false));
			if (iw_dib_is_open(&dib)) IW_TEST_CHECK(dib.hbitmap == NULL);
		}
	}
	iw_dib_close(&dib);
}

static void iw_test_dib_rejects(void)
{
	static const uint32_t depths[] = {0, 2, 3, 7, 9, 15, 33};
	iw_dib dib = {0};
	for (size_t i = 0; i < ARRAYSIZE(depths); ++i)
	{
		IW_TEST_CHECK(!iw_dib_create(&dib, 4, 3, depths[i], false));
		IW_TEST_CHECK(!iw_dib_is_open(&dib));
	}
	IW_TEST_CHECK(!iw_dib_create(&dib, 0, 3, 24, false));
	IW_TEST_CHECK(!iw_dib_create(&dib, 4, 0, 24, false));
	IW_TEST_CHECK(!iw_dib_create(&dib, 0x80000000u, 1, 1, false));
	IW_TEST_CHECK(!iw_dib_create(&dib, 1, 0x80000000u, 1, false));
	IW_TEST_CHECK(!iw_dib_is_open(&dib));
	iw_dib_close(&dib);
}

/* The index slot a key starts from, as the listing's index places it (iw_folder_slot). */
static size_t iw_test_index_slot(uint32_t key, size_t mask)
{
	uint32_t h = key;
	h ^= h >> 16;
	h *= UINT32_C(0x85EBCA6B);
	h ^= h >> 13;
	return (size_t)h & mask;
}

/* Lists a thumb for item under key, at the first free slot from its own, the way the listing's index does. */
static void iw_test_list_add(iw_folder* listing, uint32_t key, const iw_item* item)
{
	const size_t mask = listing->index_capacity - 1;
	iw_thumb* thumb = &listing->thumbs[listing->count];
	size_t slot = iw_test_index_slot(key, mask);
	memset(thumb, 0, sizeof *thumb);
	thumb->key = key;
	thumb->pidl = item->pidl;
	thumb->pidl_size = iw_item_size(item);
	listing->count += 1;
	while (listing->index[slot] != 0) slot = (slot + 1) & mask;
	listing->index[slot] = (uint32_t)listing->count;
}

/* Two distinct items with equal hashes get distinct keys in a listing, and each keeps the key it was given. */
static void iw_test_hash_collisions(void)
{
	static const uint8_t first_bytes[] = {4, 0, 'A', 'b', 0, 0};
	static const uint8_t second_bytes[] = {4, 0, 'B', 'A', 0, 0};
	iw_item first = iw_item_clone((LPCITEMIDLIST)first_bytes);
	iw_item second = iw_item_clone((LPCITEMIDLIST)second_bytes);
	iw_arena a;
	iw_folder listing = {0};
	uint32_t first_key;
	uint32_t second_key;
	IW_TEST_CHECK(!iw_item_is_null(&first) && !iw_item_is_null(&second));
	IW_TEST_CHECK_EQ(iw_item_hash_key(&first), iw_item_hash_key(&second));
	iw_arena_init_growable(&a, 0);
	listing.thumbs = (iw_thumb*)iw_arena_array(&a, 2, sizeof(iw_thumb), _Alignof(iw_thumb));
	listing.capacity = 2;
	listing.index = (uint32_t*)iw_arena_array(&a, 16, sizeof(uint32_t), _Alignof(uint32_t));
	listing.index_capacity = 16;
	first_key = iw_folder_key_of(&listing, &first);
	iw_test_list_add(&listing, first_key, &first);
	second_key = iw_folder_key_of(&listing, &second);
	IW_TEST_CHECK(first_key != second_key);
	iw_test_list_add(&listing, second_key, &second);
	IW_TEST_CHECK_EQ(listing.count, (size_t)2);
	IW_TEST_CHECK_EQ(iw_folder_key_of(&listing, &first), first_key);
	IW_TEST_CHECK_EQ(iw_folder_key_of(&listing, &second), second_key);
	iw_arena_free(&a);
	iw_item_free(&first);
	iw_item_free(&second);
}

/* Selection tests: a selection is an Explorer-style focus, anchor and set. */
static void iw_test_selection_starts_empty(void)
{
	iw_arena a;
	iw_selection selection = {0};
	iw_arena_init_growable(&a, 0);
	iw_selection_reset(&selection, &a, 10);
	IW_TEST_CHECK_EQ(selection.size, 10);
	IW_TEST_CHECK_EQ(selection.selected, 0);
	IW_TEST_CHECK_EQ(selection.focus, -1);
	iw_arena_free(&a);
}

static void iw_test_selection_plain_click(void)
{
	iw_arena a;
	iw_selection selection = {0};
	iw_arena_init_growable(&a, 0);
	iw_selection_reset(&selection, &a, 10);
	iw_selection_click(&selection, 3, false, false);
	iw_selection_click(&selection, 7, false, false);
	IW_TEST_CHECK_EQ(selection.selected, 1);
	IW_TEST_CHECK(iw_selection_contains(&selection, 7));
	IW_TEST_CHECK(!iw_selection_contains(&selection, 3));
	IW_TEST_CHECK_EQ(selection.focus, 7);
	iw_arena_free(&a);
}

static void iw_test_selection_control_click(void)
{
	iw_arena a;
	iw_selection selection = {0};
	iw_arena_init_growable(&a, 0);
	iw_selection_reset(&selection, &a, 10);
	iw_selection_click(&selection, 2, false, false);
	iw_selection_click(&selection, 5, true, false);
	IW_TEST_CHECK_EQ(selection.selected, 2);
	IW_TEST_CHECK_EQ(selection.focus, 5);
	iw_selection_click(&selection, 5, true, false);
	IW_TEST_CHECK_EQ(selection.selected, 1);
	IW_TEST_CHECK(iw_selection_contains(&selection, 2));
	IW_TEST_CHECK_EQ(selection.focus, 5);
	iw_arena_free(&a);
}

static void iw_test_selection_shift_range(void)
{
	iw_arena a;
	iw_selection selection = {0};
	iw_arena_init_growable(&a, 0);
	iw_selection_reset(&selection, &a, 10);
	iw_selection_click(&selection, 2, false, false);
	iw_selection_click(&selection, 8, false, true);
	IW_TEST_CHECK_EQ(selection.selected, 7);
	iw_selection_click(&selection, 4, false, true);
	IW_TEST_CHECK_EQ(selection.selected, 3);
	IW_TEST_CHECK(iw_selection_contains(&selection, 2) && iw_selection_contains(&selection, 3) &&
	              iw_selection_contains(&selection, 4));
	IW_TEST_CHECK(!iw_selection_contains(&selection, 5));
	IW_TEST_CHECK_EQ(selection.focus, 4);
	iw_arena_free(&a);
}

static void iw_test_selection_select_all_and_invert(void)
{
	iw_arena a;
	iw_selection selection = {0};
	iw_arena_init_growable(&a, 0);
	iw_selection_reset(&selection, &a, 5);
	iw_selection_select_all(&selection);
	IW_TEST_CHECK_EQ(selection.selected, 5);
	iw_selection_invert(&selection);
	IW_TEST_CHECK_EQ(selection.selected, 0);
	iw_selection_click(&selection, 1, false, false);
	iw_selection_invert(&selection);
	IW_TEST_CHECK_EQ(selection.selected, 4);
	IW_TEST_CHECK(!iw_selection_contains(&selection, 1));
	iw_arena_free(&a);
}

static void iw_test_selection_marquee(void)
{
	iw_arena a;
	iw_selection selection;
	iw_arena_init_growable(&a, 1024);
	iw_selection_reset(&selection, &a, 5);
	iw_selection_click(&selection, 1, false, false);
	iw_selection_click(&selection, 3, true, false);
	iw_selection_band_begin(&selection);
	iw_selection_band_hit(&selection, 1, true, MK_CONTROL);
	iw_selection_band_hit(&selection, 2, true, MK_CONTROL);
	IW_TEST_CHECK(!iw_selection_contains(&selection, 1) && iw_selection_contains(&selection, 2));
	iw_selection_band_hit(&selection, 1, false, MK_CONTROL);
	IW_TEST_CHECK(iw_selection_contains(&selection, 1));
	iw_selection_band_end(&selection, -1, true);
	IW_TEST_CHECK_EQ(selection.selected, 2);
	IW_TEST_CHECK(iw_selection_contains(&selection, 1) && iw_selection_contains(&selection, 3));
	IW_TEST_CHECK(!iw_selection_contains(&selection, 2));
	IW_TEST_CHECK_EQ(selection.anchor, 3);
	iw_selection_band_begin(&selection);
	iw_selection_band_hit(&selection, 2, true, MK_SHIFT | MK_CONTROL);
	iw_selection_band_end(&selection, 2, false);
	IW_TEST_CHECK_EQ(selection.selected, 3);
	IW_TEST_CHECK_EQ(selection.focus, 2);
	IW_TEST_CHECK_EQ(selection.anchor, 2);
	iw_arena_free(&a);
}

static void iw_test_selection_ignores_out_of_range(void)
{
	iw_arena a;
	iw_selection selection = {0};
	iw_arena_init_growable(&a, 0);
	iw_selection_reset(&selection, &a, 3);
	iw_selection_click(&selection, -1, false, false);
	iw_selection_click(&selection, 3, false, false);
	IW_TEST_CHECK_EQ(selection.selected, 0);
	IW_TEST_CHECK_EQ(selection.focus, -1);
	IW_TEST_CHECK(!iw_selection_contains(&selection, 3));
	iw_arena_free(&a);
}

static void iw_test_bmp_loader(void)
{
	static const uint8_t indices_data[6] = {0, 1, 2, 3, 2, 1};
	const iw_view_u8 indices = iw_view_u8_make(indices_data, sizeof indices_data);
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	{
		const iw_slice_u8 rgba = iw_test_palette_pixels(&a, indices, false);
		for (size_t mode = 0; mode < 2; ++mode)
		{
			const bool indexed = mode != 0;
			const iw_view_u8 bytes = iw_test_make_bmp(&a, 3, 2, indices, indexed);
			const iw_slice_u8 bad_offset = iw_test_copy(&a, bytes);
			iw_test_check_decode(bytes, 3, 2, indexed ? 8 : 24, iw_slice_u8_view(rgba), 0, false);
			iw_test_check_decode(bytes, 3, 2, indexed ? 8 : 24, iw_slice_u8_view(rgba), 0, true);
			iw_test_check_rejected(iw_view_u8_sub(bytes, 0, 53));
			iw_test_check_rejected(iw_view_u8_sub(bytes, 0, bytes.len - 1));
			if (bad_offset.p != NULL)
			{
				memset(bad_offset.p + 10, 0xFF, 4);
				iw_test_check_rejected(iw_slice_u8_view(bad_offset));
			}
			iw_test_check_decode(bytes, 3, 2, indexed ? 8 : 24, iw_slice_u8_view(rgba), 0, false);
		}
	}
	iw_arena_free(&a);
}

static void iw_test_bmp_loader_thumbnail(void)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	{
		iw_slice_u8 indices = iw_test_zeroed(&a, 160 * 80);
		iw_slice_u8 thumbnail = iw_test_zeroed(&a, 80 * 40);
		if (indices.p != NULL && thumbnail.p != NULL)
		{
			for (uint32_t y = 0; y < 80; ++y)
			{
				for (uint32_t x = 0; x < 160; ++x) indices.p[y * 160 + x] = (uint8_t)((x / 80) + 2 * (y / 40));
			}
			for (uint32_t y = 0; y < 40; ++y)
			{
				for (uint32_t x = 0; x < 80; ++x) thumbnail.p[y * 80 + x] = (uint8_t)((x / 40) + 2 * (y / 20));
			}
			{
				const iw_view_u8 bytes = iw_test_make_bmp(&a, 160, 80, iw_slice_u8_view(indices), false);
				const iw_slice_u8 rgba = iw_test_palette_pixels(&a, iw_slice_u8_view(thumbnail), false);
				iw_test_check_decode(bytes, 80, 40, 32, iw_slice_u8_view(rgba), 0, true);
			}
		}
	}
	iw_arena_free(&a);
}

static void iw_test_thumbnail_averages_detail(void)
{
	iw_arena a;
	iw_dib thumb = {0};
	iw_arena_init_growable(&a, 0);
	iw_slice_u8 indices = iw_test_zeroed(&a, 160 * 2);
	IW_TEST_CHECK(indices.p != NULL);
	if (indices.p != NULL)
	{
		for (size_t i = 0; i < indices.len; ++i) indices.p[i] = (uint8_t)(i % 2);
		const iw_view_u8 bytes = iw_test_make_bmp(&a, 160, 2, iw_slice_u8_view(indices), false);
		IW_TEST_CHECK(iw_load_bytes(&thumb, bytes, NULL, true));
		if (iw_dib_is_open(&thumb))
		{
			const iw_slice_u8 rgba = iw_test_palette_pixels(&a, iw_view_u8_sub(iw_slice_u8_view(indices), 0, 2), false);
			IW_TEST_CHECK(rgba.len == 8);
			IW_TEST_CHECK(iw_dib_width(&thumb) == 80 && iw_dib_height(&thumb) == 1);
			if (rgba.len == 8)
			{
				const uint8_t* pixel = iw_dib_pixel(&thumb, 25, 0);
				for (size_t channel = 0; channel < 3; ++channel)
				{
					const size_t component = 2 - channel;
					IW_TEST_CHECK_EQ(pixel[channel], (rgba.p[component] + rgba.p[4 + component] + 1) / 2);
				}
			}
		}
	}
	iw_dib_close(&thumb);
	iw_arena_free(&a);
}

static void iw_test_large_png_thumbnail(void)
{
	enum
	{
		width = 2561,
		height = 1665
	};
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	iw_dib thumb = {0};
	const iw_slice_u8 rgba = iw_test_zeroed(&a, (size_t)width * height * 4);
	IW_TEST_CHECK(rgba.p != NULL);
	if (rgba.p != NULL)
	{
		for (uint32_t y = 0; y < height; ++y)
		{
			for (uint32_t x = 0; x < width; ++x)
			{
				uint8_t* pixel = rgba.p + ((size_t)y * width + x) * 4;
				const bool opaque = ((x ^ y) & 1) != 0;
				pixel[0] = opaque ? 255 : 0;
				pixel[2] = opaque ? 0 : 255;
				pixel[3] = opaque ? 255 : 0;
			}
		}
		const iw_view_u8 png = iw_test_make_png(&a, width, height, iw_slice_u8_view(rgba));
		IW_TEST_CHECK(iw_load_bytes(&thumb, png, NULL, true));
		IW_TEST_CHECK(iw_dib_original_size(&thumb).cx == width && iw_dib_original_size(&thumb).cy == height);
		IW_TEST_CHECK(iw_dib_width(&thumb) == 80 && iw_dib_height(&thumb) == 52);
		if (iw_dib_width(&thumb) == 80 && iw_dib_height(&thumb) == 52)
		{
			const uint8_t* pixel = iw_dib_pixel(&thumb, 40, 25);
			IW_TEST_CHECK(pixel[0] == 0 && pixel[1] == 0 && pixel[2] == 255 && pixel[3] == 128);
			pixel = iw_dib_pixel(&thumb, 79, 51);
			IW_TEST_CHECK(pixel[0] == 0 && pixel[1] == 0 && pixel[3] < 128);
		}
	}
	iw_dib_close(&thumb);
	iw_arena_free(&a);
}

static void iw_test_gif_loader(void)
{
	static const uint8_t indices_data[15] = {0, 1, 2, 3, 2, 1, 1, 3, 0, 2, 0, 3, 3, 1, 2};
	const iw_view_u8 indices = iw_view_u8_make(indices_data, sizeof indices_data);
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	{
		const iw_slice_u8 rgba = iw_test_palette_pixels(&a, indices, false);
		if (rgba.p != NULL)
		{
			for (size_t i = 0; i < sizeof indices_data; ++i)
			{
				if (indices_data[i] == 2) rgba.p[i * 4 + 3] = 0;
			}
		}
		for (size_t mode = 0; mode < 2; ++mode)
		{
			const bool interlaced = mode != 0;
			const iw_view_u8 bytes = iw_test_make_gif(&a, indices, interlaced);
			const iw_slice_u8 bad_version = iw_test_copy(&a, bytes);
			iw_test_check_decode(bytes, 3, 5, 8, iw_slice_u8_view(rgba), 0, false);
			iw_test_check_decode(bytes, 3, 5, 8, iw_slice_u8_view(rgba), 0, true);
			if (bad_version.p != NULL)
			{
				bad_version.p[3] = '0';
				iw_test_check_rejected(iw_slice_u8_view(bad_version));
			}
			iw_test_check_rejected(iw_view_u8_sub(bytes, 0, 12));
			iw_test_check_rejected(iw_view_u8_sub(bytes, 0, 20));
			iw_test_check_decode(bytes, 3, 5, 8, iw_slice_u8_view(rgba), 0, false);
		}
	}
	iw_arena_free(&a);
}

static void iw_test_gif_high_indices(void)
{
	static const uint8_t expected[8] = {255, 255, 255, 255, 254, 254, 254, 255};
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	iw_test_check_decode(iw_test_make_high_index_gif(&a), 2, 1, 8, iw_view_u8_make(expected, sizeof expected), 0,
	                     false);
	iw_arena_free(&a);
}

static void iw_test_pcx_loader(void)
{
	static const uint8_t indices_data[12] = {0, 0, 3, 3, 3, 3, 1, 1, 2, 2, 2, 3};
	const iw_view_u8 indices = iw_view_u8_make(indices_data, sizeof indices_data);
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	{
		const iw_slice_u8 rgba = iw_test_palette_pixels(&a, indices, false);
		const iw_view_u8 bytes = iw_test_make_pcx(&a, indices);
		const iw_slice_u8 zero_run = iw_test_copy(&a, bytes);
		const iw_slice_u8 bad_encoding = iw_test_copy(&a, bytes);
		const iw_slice_u8 too_large = iw_test_copy(&a, bytes);
		iw_test_check_decode(bytes, 4, 3, 8, iw_slice_u8_view(rgba), 0, false);
		iw_test_check_decode(bytes, 4, 3, 8, iw_slice_u8_view(rgba), 0, true);
		iw_test_check_rejected(iw_view_u8_sub(bytes, 0, 127));
		iw_test_check_rejected(iw_view_u8_sub(bytes, 0, bytes.len - 1));
		if (zero_run.p != NULL && bad_encoding.p != NULL && too_large.p != NULL)
		{
			zero_run.p[128] = 0xC0;
			iw_test_check_rejected(iw_slice_u8_view(zero_run));
			bad_encoding.p[2] = 0;
			iw_test_check_rejected(iw_slice_u8_view(bad_encoding));
			too_large.p[8] = 0xFF;
			too_large.p[10] = 0xFF;
			too_large.p[9] = 0x7F;
			too_large.p[11] = 0x7F;
			iw_test_check_rejected(iw_slice_u8_view(too_large));
		}
		iw_test_check_decode(bytes, 4, 3, 8, iw_slice_u8_view(rgba), 0, false);
	}
	iw_arena_free(&a);
}

static void iw_test_png_loader(void)
{
	static const uint8_t indices_data[6] = {0, 1, 2, 3, 2, 1};
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	{
		const iw_slice_u8 rgba = iw_test_palette_pixels(&a, iw_view_u8_make(indices_data, sizeof indices_data), true);
		const iw_view_u8 bytes = iw_test_make_png(&a, 3, 2, iw_slice_u8_view(rgba));
		IW_TEST_CHECK(bytes.len >= 33);
		if (bytes.len >= 33)
		{
			const iw_slice_u8 bad_crc = iw_test_copy(&a, bytes);
			iw_test_check_decode(bytes, 3, 2, 32, iw_slice_u8_view(rgba), 0, false);
			iw_test_check_decode(bytes, 3, 2, 32, iw_slice_u8_view(rgba), 0, true);
			iw_test_check_rejected(iw_view_u8_sub(bytes, 0, 8));
			iw_test_check_rejected(iw_view_u8_sub(bytes, 0, 32));
			if (bad_crc.p != NULL)
			{
				bad_crc.p[29] ^= 1;
				iw_test_check_rejected(iw_slice_u8_view(bad_crc));
			}
			iw_test_check_decode(bytes, 3, 2, 32, iw_slice_u8_view(rgba), 0, false);
		}
	}
	iw_arena_free(&a);
}

static void iw_test_tiff_loader(void)
{
	static const uint8_t indices_data[6] = {0, 1, 2, 3, 2, 1};
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	{
		const iw_slice_u8 rgba = iw_test_palette_pixels(&a, iw_view_u8_make(indices_data, sizeof indices_data), false);
		for (size_t mode = 0; mode < 2; ++mode)
		{
			const bool big = mode != 0;
			const iw_view_u8 bytes = iw_test_make_tiff(&a, iw_slice_u8_view(rgba), big);
			const iw_slice_u8 bad_strip = iw_test_copy(&a, bytes);
			iw_test_check_decode(bytes, 3, 2, 32, iw_slice_u8_view(rgba), 0, false);
			iw_test_check_decode(bytes, 3, 2, 32, iw_slice_u8_view(rgba), 0, true);
			iw_test_check_rejected(iw_view_u8_sub(bytes, 0, 7));
			iw_test_check_rejected(iw_view_u8_sub(bytes, 0, 8));
			if (bad_strip.p != NULL)
			{
				memset(bad_strip.p + 10 + 5 * 12 + 8, 0xFF, 4);
				iw_test_check_rejected(iw_slice_u8_view(bad_strip));
			}
			iw_test_check_decode(bytes, 3, 2, 32, iw_slice_u8_view(rgba), 0, false);
		}
	}
	iw_arena_free(&a);
}

static void iw_test_jpeg_loader(void)
{
	static const uint8_t soi_eoi[4] = {0xFF, 0xD8, 0xFF, 0xD9};
	static const uint8_t truncated_app0[6] = {0xFF, 0xD8, 0xFF, 0xE0, 0, 1};
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	for (size_t mode = 0; mode < 2; ++mode)
	{
		const bool grayscale = mode != 0;
		iw_slice_u8 rgba = iw_test_zeroed(&a, 16 * 16 * 4);
		iw_view_u8 bytes;
		if (rgba.p != NULL)
		{
			for (uint32_t y = 0; y < 16; ++y)
			{
				for (uint32_t x = 0; x < 16; ++x)
				{
					const uint32_t index = (x / 8) + 2 * (y / 8);
					uint8_t* p = rgba.p + (y * 16 + x) * 4;
					if (grayscale)
					{
						const uint8_t value = (uint8_t)(32 + index * 64);
						p[0] = value;
						p[1] = value;
						p[2] = value;
					}
					else
					{
						p[0] = loader_colors[index][0];
						p[1] = loader_colors[index][1];
						p[2] = loader_colors[index][2];
					}
					p[3] = 255;
				}
			}
		}
		bytes = iw_test_jpeg(grayscale ? ID_TEST_JPEG_GRAY : ID_TEST_JPEG_RGB);
		iw_test_check_decode(bytes, 16, 16, grayscale ? 8 : 24, iw_slice_u8_view(rgba), 3, false);
		iw_test_check_decode(bytes, 16, 16, grayscale ? 8 : 24, iw_slice_u8_view(rgba), 3, true);
		iw_test_check_rejected(iw_view_u8_make(soi_eoi, sizeof soi_eoi));
		iw_test_check_rejected(iw_view_u8_make(truncated_app0, sizeof truncated_app0));
		iw_test_check_decode(bytes, 16, 16, grayscale ? 8 : 24, iw_slice_u8_view(rgba), 3, false);
	}
	iw_arena_free(&a);
}

static void iw_test_image_loader_rejects(void)
{
	static const uint8_t bang[1] = {'B'};
	const iw_view_u8 empty = {NULL, 0};
	iw_arena a;
	iw_dib dib = {0};
	iw_arena_init_growable(&a, 0);
	IW_TEST_CHECK(!iw_load_bytes(&dib, empty, NULL, false));
	iw_test_check_rejected(iw_view_u8_make(bang, sizeof bang));
	{
		const iw_slice_u8 aa = iw_test_zeroed(&a, 16);
		if (aa.p != NULL)
		{
			memset(aa.p, 0xAA, aa.len);
			iw_test_check_rejected(iw_slice_u8_view(aa));
		}
	}
	iw_dib_close(&dib);
	iw_arena_free(&a);
}

static void iw_test_orientation_pixels(const iw_dib* stored, const iw_dib* upright, uint8_t orientation)
{
	/* For each orientation, the four display corners' positions in the stored raster (TL, TR, BL, BR). */
	static const uint8_t corners[][4] = {{0, 1, 2, 3}, {1, 0, 3, 2}, {3, 2, 1, 0}, {2, 3, 0, 1},
	                                     {0, 2, 1, 3}, {2, 0, 3, 1}, {3, 1, 2, 0}, {1, 3, 0, 2}};
	const uint32_t w = iw_dib_width(stored), h = iw_dib_height(stored);
	const SIZE original = iw_dib_original_size(stored);
	const bool swap = orientation >= 5;
	const uint32_t dw = swap ? h : w, dh = swap ? w : h;
	IW_TEST_CHECK_EQ(iw_dib_width(upright), dw);
	IW_TEST_CHECK_EQ(iw_dib_height(upright), dh);
	IW_TEST_CHECK_EQ(iw_dib_original_size(upright).cx, swap ? original.cy : original.cx);
	IW_TEST_CHECK_EQ(iw_dib_original_size(upright).cy, swap ? original.cx : original.cy);
	IW_TEST_CHECK_EQ(iw_dib_bpp(upright), iw_dib_bpp(stored));
	if (iw_dib_bpp(stored) < 24 || iw_dib_bpp(upright) < 24 || iw_dib_width(upright) != dw ||
	    iw_dib_height(upright) != dh)
		return;
	for (uint32_t i = 0; i < 4; ++i)
	{
		const uint8_t src = corners[orientation - 1][i];
		const uint8_t* before = iw_dib_pixel(stored, (src & 1) ? w - 1 : 0, (src & 2) ? h - 1 : 0);
		const uint8_t* after = iw_dib_pixel(upright, (i & 1) ? dw - 1 : 0, (i & 2) ? dh - 1 : 0);
		IW_TEST_CHECK(memcmp(before, after, 3) == 0);
	}
}

static void iw_test_jpeg_orientation(void)
{
	enum
	{
		orientation_byte = 2 + 28
	};
	static const uint8_t exif[] = {0xFF, 0xE1, 0,    34,   'E', 'x', 'i', 'f', 0, 0, 'I', 'I', 42, 0, 8, 0, 0, 0,
	                               1,    0,    0x12, 0x01, 3,   0,   1,   0,   0, 0, 1,   0,   0,  0, 0, 0, 0, 0};
	const iw_view_u8 jpeg = iw_test_jpeg(ID_TEST_JPEG_ORIENTATION);
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	if (jpeg.len != 0)
	{
		const iw_slice_u8 combined = iw_test_zeroed(&a, jpeg.len + sizeof exif);
		if (combined.p != NULL)
		{
			memcpy(combined.p, jpeg.p, 2);
			memcpy(combined.p + 2, exif, sizeof exif);
			memcpy(combined.p + 2 + sizeof exif, jpeg.p + 2, jpeg.len - 2);
			for (size_t mode = 0; mode < 2; ++mode)
			{
				iw_dib stored = {0};
				iw_dib dib = {0};
				const bool thumbnail = mode != 0;
				IW_TEST_CHECK(iw_load_bytes(&stored, jpeg, NULL, thumbnail));
				IW_TEST_CHECK_EQ(iw_dib_width(&stored), 32u);
				IW_TEST_CHECK_EQ(iw_dib_height(&stored), 16u);
				for (uint8_t orientation = 1; orientation <= 8; ++orientation)
				{
					combined.p[orientation_byte] = orientation;
					IW_TEST_CHECK(iw_load_bytes(&dib, iw_slice_u8_view(combined), NULL, thumbnail));
					iw_test_orientation_pixels(&stored, &dib, orientation);
				}
				iw_dib_close(&dib);
				iw_dib_close(&stored);
			}

			wchar_t path[MAX_PATH + 64] = {0};
			const HANDLE file = iw_test_empty_file(path, ARRAYSIZE(path));
			IW_TEST_CHECK(file != INVALID_HANDLE_VALUE);
			if (file != INVALID_HANDLE_VALUE)
			{
				iw_dib stored = {0}, upright = {0};
				const iw_string utf8 = iw_text_utf8_arena(&a, path, wcslen(path));
				DWORD written = 0;
				const LARGE_INTEGER start = {0};
				combined.p[orientation_byte] = 1;
				IW_TEST_CHECK(WriteFile(file, combined.p, (DWORD)combined.len, &written, NULL) &&
				              written == combined.len);
				IW_TEST_CHECK(iw_load_preview(&stored, utf8, NULL, (SIZE){16, 8}, false));
				IW_TEST_CHECK_EQ(stored.jpeg_scale, 2);
				combined.p[orientation_byte] = 6;
				IW_TEST_CHECK(SetFilePointerEx(file, start, NULL, FILE_BEGIN) &&
				              WriteFile(file, combined.p, (DWORD)combined.len, &written, NULL) &&
				              written == combined.len);
				IW_TEST_CHECK(iw_load_preview(&upright, utf8, NULL, (SIZE){8, 16}, false));
				IW_TEST_CHECK_EQ(upright.jpeg_scale, 2);
				iw_test_orientation_pixels(&stored, &upright, 6);
				iw_dib_close(&upright);
				iw_dib_close(&stored);
				CloseHandle(file);
			}
		}
	}
	iw_arena_free(&a);
}

static void iw_test_file_decode(void)
{
	wchar_t temp[MAX_PATH] = {0};
	wchar_t id[40] = {0};
	wchar_t path[MAX_PATH + 64] = {0};
	GUID unique = {0};
	iw_view_u8 bytes;
	const DWORD length = GetTempPathW(ARRAYSIZE(temp), temp);
	if (!length || length >= ARRAYSIZE(temp) || FAILED(CoCreateGuid(&unique)))
	{
		IW_TEST_CHECK(false);
		return;
	}
	StringFromGUID2(&unique, id, ARRAYSIZE(id));
	iw_test_wide_join(path, ARRAYSIZE(path), temp, id);
	iw_test_wide_cat(path, ARRAYSIZE(path), L".jpg");
	bytes = iw_test_jpeg(ID_TEST_JPEG_CMYK_LARGE);
	if (bytes.len == 0) return;
	{
		iw_arena a;
		const HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE | DELETE,
		                                FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, CREATE_NEW,
		                                FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
		DWORD written = 0;
		iw_arena_init_growable(&a, 0);
		IW_TEST_CHECK(file != INVALID_HANDLE_VALUE);
		if (file != INVALID_HANDLE_VALUE)
		{
			iw_dib dib = {0};
			const iw_string utf8 = iw_text_utf8_arena(&a, path, wcslen(path));
			iw_slice_u8 after = iw_test_zeroed(&a, bytes.len);
			DWORD read = 0;
			LARGE_INTEGER start = {0};
			IW_TEST_CHECK(WriteFile(file, bytes.p, (DWORD)bytes.len, &written, NULL) && written == bytes.len);
			IW_TEST_CHECK(FlushFileBuffers(file));
			IW_TEST_CHECK(iw_load_path(&dib, utf8, NULL, true, 64));
			if (iw_dib_is_open(&dib))
			{
				IW_TEST_CHECK(iw_dib_size(&dib).cx == 64 && iw_dib_size(&dib).cy == 64);
				IW_TEST_CHECK(iw_dib_original_size(&dib).cx == 96 && iw_dib_original_size(&dib).cy == 96);
			}
			iw_dib_close(&dib);
			IW_TEST_CHECK(iw_load_preview(&dib, utf8, NULL, (SIZE){14, 15}, true));
			if (iw_dib_is_open(&dib))
			{
				IW_TEST_CHECK(iw_dib_size(&dib).cx == 24 && iw_dib_size(&dib).cy == 24);
				IW_TEST_CHECK(iw_dib_original_size(&dib).cx == 96 && iw_dib_original_size(&dib).cy == 96);
				IW_TEST_CHECK_EQ(iw_dib_pixel(&dib, 0, 0)[3], 255);
				IW_TEST_CHECK_EQ(dib.jpeg_scale, 4);
			}
			const int32_t targets[] = {96, 48, 12, 13, 96};
			const uint32_t levels[] = {1, 2, 8, 4, 1};
			for (size_t i = 0; i < ARRAYSIZE(targets); ++i)
			{
				IW_TEST_CHECK(iw_load_preview(&dib, utf8, NULL, (SIZE){targets[i], targets[i]}, false));
				IW_TEST_CHECK_EQ(dib.jpeg_scale, levels[i]);
				IW_TEST_CHECK(iw_dib_width(&dib) == 96 / levels[i] && iw_dib_height(&dib) == 96 / levels[i]);
			}
			iw_dib_close(&dib);
			IW_TEST_CHECK(after.p != NULL && SetFilePointerEx(file, start, NULL, FILE_BEGIN) &&
			              ReadFile(file, after.p, (DWORD)after.len, &read, NULL) && read == bytes.len &&
			              memcmp(after.p, bytes.p, bytes.len) == 0);
		}
		if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
		iw_arena_free(&a);
	}
}

static void iw_test_screenshot(void)
{
	wchar_t temp[MAX_PATH] = {0};
	wchar_t capture[MAX_PATH + 32] = {0};
	iw_arena a;
	const DWORD length = GetTempPathW(ARRAYSIZE(temp), temp);
	if (!length || length >= ARRAYSIZE(temp))
	{
		IW_TEST_CHECK(false);
		return;
	}
	iw_test_wide_join(capture, ARRAYSIZE(capture), temp, L"capture.png");
	iw_arena_init_growable(&a, 0);
	{
		const iw_wslice path = {capture, wcslen(capture)};
		const iw_wslice saved = iw_publish_temporary_sibling(&a, path, L"iw10-test-");
		static const uint8_t first[3] = {1, 2, 3};
		static const uint8_t second[2] = {4, 5};
		IW_TEST_CHECK(saved.p != NULL && saved.len != 0);
		if (saved.p != NULL && saved.len != 0)
		{
			const bool created = iw_publish_write_new(&a, saved, iw_view_u8_make(first, sizeof first));
			IW_TEST_CHECK(created);
			if (created)
			{
				IW_TEST_CHECK(!iw_publish_write_new(&a, saved, iw_view_u8_make(second, sizeof second)));
				{
					const HANDLE file = CreateFileW(saved.p, GENERIC_READ | DELETE, 0, NULL, OPEN_EXISTING,
					                                FILE_FLAG_DELETE_ON_CLOSE, NULL);
					uint8_t bytes[4] = {0};
					DWORD read = 0;
					IW_TEST_CHECK(file != INVALID_HANDLE_VALUE && ReadFile(file, bytes, sizeof bytes, &read, NULL) &&
					              read == 3 && bytes[0] == 1 && bytes[1] == 2 && bytes[2] == 3);
					if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
				}
			}
		}
	}
	iw_arena_free(&a);
}

static void iw_test_name_order(iw_arena* a, iw_folder* listing)
{
	iw_thumb** order;
	iw_string_buf names;
	uint8_t text[256];
	IW_TEST_CHECK_EQ(listing->count, (size_t)3);
	if (listing->count != 3) return;
	order = (iw_thumb**)iw_arena_array(a, listing->count, sizeof(iw_thumb*), _Alignof(iw_thumb*));
	if (order == NULL) return;
	for (size_t i = 0; i < listing->count; ++i) order[i] = &listing->thumbs[i];
	for (size_t i = 1; i < listing->count; ++i)
	{
		for (size_t j = i; j > 0 && iw_thumb_compare_name(&listing->shell, order[j], order[j - 1]) < 0; --j)
		{
			iw_thumb* held = order[j];
			order[j] = order[j - 1];
			order[j - 1] = held;
		}
	}
	names = iw_string_buf_make(iw_slice_u8_make(text, sizeof text));
	for (size_t i = 0; i < listing->count; ++i)
	{
		iw_item item = iw_item_clone(order[i]->pidl);
		iw_string_buf_add(&names, iw_shell_folder_name(a, &listing->shell, &item, SHGDN_INFOLDER | SHGDN_FORPARSING));
		iw_string_buf_add(&names, IW_STR(";"));
		iw_item_free(&item);
	}
	IW_TEST_CHECK(iw_string_eq(iw_string_buf_text(&names), IW_STR("a.txt;b.txt;c.txt;")));
	IW_TEST_CHECK(iw_thumb_compare_name(&listing->shell, order[0], order[1]) < 0);
	IW_TEST_CHECK(iw_thumb_compare_name(&listing->shell, order[1], order[0]) > 0);
	IW_TEST_CHECK_EQ(iw_thumb_compare_name(&listing->shell, order[2], order[2]), 0);
}

static void iw_test_name_sort(void)
{
	static const wchar_t* const names[] = {L"b.txt", L"c.txt", L"a.txt"};
	wchar_t temp[MAX_PATH] = {0};
	wchar_t folder[MAX_PATH + 32] = {0};
	wchar_t file[MAX_PATH + 64] = {0};
	const HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	iw_arena a;
	IW_TEST_CHECK(GetTempPathW(ARRAYSIZE(temp), temp) != 0);
	iw_test_wide_join(folder, ARRAYSIZE(folder), temp, L"iw10-sort-");
	iw_test_wide_append_u32(folder, ARRAYSIZE(folder), GetCurrentProcessId());
	IW_TEST_CHECK(CreateDirectoryW(folder, NULL) != FALSE);
	for (size_t i = 0; i < ARRAYSIZE(names); ++i)
	{
		HANDLE handle;
		iw_test_child_path(file, ARRAYSIZE(file), folder, names[i]);
		handle = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
		IW_TEST_CHECK(handle != INVALID_HANDLE_VALUE);
		if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
	}
	iw_arena_init_growable(&a, 0);
	{
		iw_shell_folder desktop = iw_shell_desktop_folder();
		iw_item item = {NULL};
		const iw_wslice name = {folder, wcslen(folder)};
		const HRESULT hr = iw_shell_parse(&desktop, NULL, name, &item);
		IW_TEST_CHECK(SUCCEEDED(hr));
		if (SUCCEEDED(hr))
		{
			iw_folder listing = {0};
			const bool opened = iw_folder_open(&listing, NULL, &item);
			IW_TEST_CHECK(opened);
			if (opened) iw_test_name_order(&a, &listing);
			iw_folder_close(&listing);
		}
		iw_item_free(&item);
		iw_shell_folder_close(&desktop);
	}
	for (size_t i = 0; i < ARRAYSIZE(names); ++i)
	{
		iw_test_child_path(file, ARRAYSIZE(file), folder, names[i]);
		DeleteFileW(file);
	}
	IW_TEST_CHECK(RemoveDirectoryW(folder) != FALSE);
	iw_arena_free(&a);
	if (SUCCEEDED(com)) CoUninitialize();
}

static void iw_test_folder_refresh_thumbnail(void)
{
	wchar_t temp[MAX_PATH] = {0};
	wchar_t id[40] = {0};
	wchar_t folder[MAX_PATH + 40] = {0};
	wchar_t path[MAX_PATH + 64] = {0};
	GUID unique;
	const DWORD length = GetTempPathW(ARRAYSIZE(temp), temp);
	const bool named = length != 0 && length < ARRAYSIZE(temp) && SUCCEEDED(CoCreateGuid(&unique)) &&
	                   StringFromGUID2(&unique, id, ARRAYSIZE(id)) != 0;
	IW_TEST_CHECK(named);
	if (!named) return;
	iw_test_wide_join(folder, ARRAYSIZE(folder), temp, id);
	const bool created = CreateDirectoryW(folder, NULL) != FALSE;
	IW_TEST_CHECK(created);
	if (!created) return;
	iw_test_child_path(path, ARRAYSIZE(path), folder, L"sample.bmp");
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
	                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	const bool created_file = file != INVALID_HANDLE_VALUE;
	IW_TEST_CHECK(created_file);
	if (created_file) CloseHandle(file);
	const HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	IW_TEST_CHECK(SUCCEEDED(com));
	if (SUCCEEDED(com) && created_file)
	{
		iw_shell_folder desktop = iw_shell_desktop_folder();
		iw_item item = {NULL};
		iw_folder listing = {0};
		const bool opened = SUCCEEDED(iw_shell_parse(&desktop, NULL, (iw_wslice){folder, wcslen(folder)}, &item)) &&
		                    iw_folder_open(&listing, NULL, &item) && listing.count == 1;
		IW_TEST_CHECK(opened);
		if (opened)
		{
			const bool seeded = iw_dib_create(&listing.thumbs[0].dib, 2, 2, 24, false);
			IW_TEST_CHECK(seeded);
			if (seeded)
			{
				listing.thumbs[0].decoded_edge = 80;
				const bool unchanged = iw_folder_refresh(&listing) && listing.count == 1;
				IW_TEST_CHECK(unchanged && iw_dib_is_open(&listing.thumbs[0].dib) &&
				              listing.thumbs[0].decoded_edge == 80);
				const HANDLE update = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING,
				                                  FILE_ATTRIBUTE_NORMAL, NULL);
				DWORD written = 0;
				IW_TEST_CHECK(update != INVALID_HANDLE_VALUE && WriteFile(update, "x", 1, &written, NULL) &&
				              written == 1);
				if (update != INVALID_HANDLE_VALUE) CloseHandle(update);
				const bool changed = iw_folder_refresh(&listing) && listing.count == 1;
				IW_TEST_CHECK(changed && listing.thumbs[0].size_file == 1 && !iw_dib_is_open(&listing.thumbs[0].dib) &&
				              listing.thumbs[0].decoded_edge == 0);
			}
		}
		iw_folder_close(&listing);
		iw_item_free(&item);
		iw_shell_folder_close(&desktop);
	}
	if (SUCCEEDED(com)) CoUninitialize();
	if (created_file) IW_TEST_CHECK(DeleteFileW(path) != FALSE);
	IW_TEST_CHECK(RemoveDirectoryW(folder) != FALSE);
}

static void iw_test_jpeg_cmyk(void)
{
	static const uint8_t samples[4][4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 128}};
	static const uint32_t sizes[2] = {16, 96};
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	for (size_t size_index = 0; size_index < 2; ++size_index)
	{
		const uint32_t size = sizes[size_index];
		const iw_view_u8 bytes = iw_test_jpeg(size == 16 ? ID_TEST_JPEG_CMYK : ID_TEST_JPEG_CMYK_LARGE);
		for (size_t mode = 0; mode < 2; ++mode)
		{
			const bool thumbnail = mode != 0;
			const bool scaled = thumbnail && size > IW_IMAGE_EDGE;
			const uint32_t out = scaled ? IW_IMAGE_EDGE : size;
			const iw_slice_u8 rgba = iw_test_zeroed(&a, (size_t)out * out * 4);
			if (rgba.p != NULL)
			{
				size_t p = 0;
				for (uint32_t y = 0; y < out; ++y)
				{
					for (uint32_t x = 0; x < out; ++x)
					{
						const uint8_t* s = samples[(x / (out / 2)) + 2 * (y / (out / 2))];
						for (size_t channel = 0; channel < 3; ++channel)
							rgba.p[p++] = (uint8_t)(s[channel] * s[3] / 255);
						rgba.p[p++] = 255;
					}
				}
			}
			iw_test_check_decode(bytes, out, out, scaled ? 32 : 24, iw_slice_u8_view(rgba), 3, thumbnail);
		}
	}
	iw_arena_free(&a);
}

static void iw_test_exact_test_switch(void)
{
	IW_TEST_CHECK(iw_test_requested(L"/test"));
	IW_TEST_CHECK(iw_test_requested(L" \t-TEST\t "));
	IW_TEST_CHECK(!iw_test_requested(NULL));
	IW_TEST_CHECK(!iw_test_requested(L"-tes"));
	IW_TEST_CHECK(!iw_test_requested(L"-tests"));
	IW_TEST_CHECK(!iw_test_requested(L"-test photo.jpg"));
	IW_TEST_CHECK(!iw_test_requested(L"C:\\photos\\trip -test photos.jpg"));
	IW_TEST_CHECK(!iw_test_requested(L"\"C:\\photos\\trip -test photos.jpg\""));
}

/* The cases run in this order, as the original suite did. */
static const iw_test_case iw_test_cases[] = {
	{"OnlyTheStandaloneTestSwitchRunsTests", iw_test_exact_test_switch},
	{"HelpIsEmbeddedAndWrittenOutUnmarked", iw_test_help_embedded},
	{"FloatingRectangleIntersectionUsesOnlyTheSharedArea", iw_test_rect_intersection},
	{"CursorAutoHideStaysInsideItsOwnWindow", iw_test_cursor_auto_hide},
	{"AppPathsDeriveFromTheExecutable", iw_test_app_paths},
	{"IniRoundTripsEveryValueType", iw_test_ini_round_trip},
	{"IniDistinguishesMissingFromEmpty", iw_test_ini_missing_or_empty},
	{"IniSectionPathNests", iw_test_ini_section_path},
	{"WorkQueueSignalsWhileItHasItems", iw_test_work_queue_signals},
	{"WorkQueueCloseReleasesWaitersAndDropsItems", iw_test_work_queue_close},
	{"WorkerThreadRunsWorkThenHandsBackForCompletion", iw_test_worker_thread},
	{"DispatchQueueSkipsItemsWhoseOwnerHasGone", iw_test_dispatch_skips},
	{"WorkerExceptionsAreLoggedAndDoNotRetireTheWorker", iw_test_worker_failures},
	{"DispatchExceptionsAreLoggedAndDoNotDropLaterCompletions", iw_test_dispatch_failures},
	{"ChannelAveragesPreserveEveryByteAndNeverWrap", iw_test_channel_averages},
	{"StartupSplashDecodesFromTheExecutable", iw_test_startup_splash},
	{"ViewerFooterMakesRoomForStatusAtNarrowWidths", iw_test_viewer_footer},
	{"FitFillsThePaneAfterPannableZoom", iw_test_fit_fills},
	{"FullscreenAndNextPhotoHaveDifferentAccelerators", iw_test_accelerators},
	{"StartupFolderPrefersRememberedThenPictures", iw_test_startup_folder},
	{"AddressEditCommitsPastedFolderAndRestoresOnEscape", iw_test_address_edit},
	{"ThumbnailFittingKeepsPixelsInsideTheirOwnImageArea", iw_test_thumbnail_fitting},
	{"ThumbnailGridCentersOccupiedColumnsAndKeepsHitsCorrectWhenResized", iw_test_thumbnail_grid},
	{"ThumbnailGridUsesPhysicalPixelsAndFitsNarrowPanes", iw_test_thumbnail_grid_dpi},
	{"ThumbnailSliderKeepsItsAnchorAndDefersDecoding", iw_test_thumbnail_slider},
	{"PaintBufferIsReusedAndClipsScrolledPixels", iw_test_paint_buffer},
	{"VersionResourceNamesImageWalker10", iw_test_version_resource},
	{"FixedPointConvertsBothWays", iw_test_fixed_point_converts},
	{"NativePackedPixelsMaskEachFiveBitChannel", iw_test_native_packed_pixels},
	{"ThreeByteCompositingPreservesOpaquePixelsAndAlphaEndpoints", iw_test_three_byte_compositing},
	{"PreviewScalingKeepsTransparentColorsOutOfVisiblePixels", iw_test_preview_scaling},
	{"PreviewBilinearRoundsOnceAfterBothAxes", iw_test_preview_bilinear_rounding},
	{"PlaceholderIsSmoothedInsideItsPaintClip", iw_test_placeholder_paint},
	{"PreviewMipAveragesFineDetailWhenShrinking", iw_test_preview_mip},
	{"FixedPointRoundsToNearest", iw_test_fixed_point_rounds},
	{"FixedPointMultipliesAndDivides", iw_test_fixed_point_multiplies},
	{"ThumbnailJobsAreCancellable", iw_test_thumbnail_jobs_cancel},
	{"ScaleJobOwnsItsSource", iw_test_scale_job_owns_source},
	{"DibCopiesHandleEmptySourcesAndSelfAssignment", iw_test_dib_copies},
	{"DibRecreationHonorsBitmapStorageMode", iw_test_dib_recreation},
	{"DibRejectsUnsupportedPixelDepthsAndInvalidDimensions", iw_test_dib_rejects},
	{"ThumbnailHashCollisionsKeepDistinctShellItems", iw_test_hash_collisions},
	{"SelectionStartsEmptyAndUnfocused", iw_test_selection_starts_empty},
	{"SelectionPlainClickReplaces", iw_test_selection_plain_click},
	{"SelectionControlClickToggles", iw_test_selection_control_click},
	{"SelectionShiftRangeCanShrink", iw_test_selection_shift_range},
	{"SelectionSelectAllAndInvert", iw_test_selection_select_all_and_invert},
	{"SelectionMarqueeToggleAddAndCancel", iw_test_selection_marquee},
	{"SelectionIgnoresOutOfRange", iw_test_selection_ignores_out_of_range},
	{"BmpLoaderDecodesBottomUpRowsPaddingAndPalette", iw_test_bmp_loader},
	{"BmpLoaderThumbnailKeepsColorsAndAspectRatio", iw_test_bmp_loader_thumbnail},
	{"ThumbnailsAverageFineDetailInsteadOfSkippingIt", iw_test_thumbnail_averages_detail},
	{"LargePngThumbnailsAverageFineDetailAndTransparency", iw_test_large_png_thumbnail},
	{"GifLoaderDecodesInterlacedRowsAndTransparency", iw_test_gif_loader},
	{"GifLiteralAndStackOutputPreserveTheHighestByteIndices", iw_test_gif_high_indices},
	{"PcxLoaderDecodesRleAndHighPaletteIndices", iw_test_pcx_loader},
	{"PngLoaderPreservesRgbaRatherThanCompositingIt", iw_test_png_loader},
	{"TiffLoaderDecodesBothByteOrdersAndTopLeftRgb", iw_test_tiff_loader},
	{"JpegLoaderDecodesColorAndGrayscaleAndRecoversAfterBadHeader", iw_test_jpeg_loader},
	{"ImageLoaderRejectsEmptyAndUnknownSignatures", iw_test_image_loader_rejects},
	{"JpegLoaderHonorsExifOrientationAtFullAndReducedSizes", iw_test_jpeg_orientation},
	{"FileDecodeBoundsPreviewAndDoesNotChangeTheSource", iw_test_file_decode},
	{"ScreenshotKeepsAnOccupiedOutput", iw_test_screenshot},
	{"NameSortOrdersShellItemsAlphabetically", iw_test_name_sort},
	{"FolderRefreshKeepsOnlyUnchangedThumbnails", iw_test_folder_refresh_thumbnail},
	{"JpegLoaderConvertsAdobeCmykToRgb", iw_test_jpeg_cmyk},
};

/* ---- The runner (testrunner.h) ----------------------------------------------------------------------------- */

bool iw_test_requested(const wchar_t* command_line)
{
	if (command_line == NULL) return false;
	const wchar_t* p = command_line + wcsspn(command_line, L" \t");
	if ((*p != L'/' && *p != L'-') || _wcsnicmp(p + 1, L"test", 4) != 0) return false;
	p += 5;
	return p[wcsspn(p, L" \t")] == L'\0';
}

int32_t iw_test_run(iw_string app_name)
{
	const size_t count = ARRAYSIZE(iw_test_cases);
	iw_test_hooks hooks = {NULL, NULL};
	int32_t total = 0;
	int32_t failed = 0;
	_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
	_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
	_CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
	_CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
	iw_test_checks = 0;
	iw_test_failures = 0;
	/* The test run comes before the start-up that fills the paths and makes the work queues, so both are made here. */
	iw_paths_init();
	iw_test_write_header(app_name);
	if (!iw_jobs_init())
	{
		iw_test_write(IW_STR("FAIL: cannot create the work queues; no cases run.\r\n"));
		return 1;
	}
	iw_test_hooks_begin(&hooks);
	if (hooks.creation == NULL || hooks.positioning == NULL)
	{
		iw_test_hooks_end(&hooks);
		iw_test_write(IW_STR("FAIL: cannot isolate native test windows; no cases run.\r\n"));
		return 1;
	}
	for (size_t i = 0; i < count; ++i)
	{
		const int32_t before = iw_test_failures;
		++total;
		iw_test_write_name(iw_test_cases[i].name);
		iw_test_guarded(&iw_test_cases[i]);
		if (iw_test_failures == before)
		{
			iw_test_write(IW_STR(" ok\r\n"));
		}
		else
		{
			iw_test_write(IW_STR("\r\n"));
			iw_test_write_name(iw_test_cases[i].name);
			iw_test_write(IW_STR(" FAILED\r\n"));
			++failed;
		}
	}
	iw_test_write_totals(total, failed);
	iw_test_hooks_end(&hooks);
	return total > 0 ? failed : 1;
}
