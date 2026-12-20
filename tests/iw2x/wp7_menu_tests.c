/* WP7 menu and toolbar checks: the frame's menu bar, its accelerator table and its main, print and edit toolbars, dumped in
   the format of the legacy hook that wrote the goldens (not in the repository: tests\golden\iw2x\README.md) and compared line by
   line with the legacy's dump, IW2X_GOLDEN_DIR/frame/menu-NN.txt. Three kinds of field are masked, because they show the
   frame's state when the dump is taken rather than its labels: a menu item's flags (enabled, checked, a separator's bits), a
   toolbar button's state, and a toolbar's window styles. The toolbars of WP8 to WP10 (IDs other than 100, 30006 and 30011)
   are skipped. */

#include "wp7_fixture.h"

#include "iw_menu.h"
#include "iw_toolbar.h"

#include <commctrl.h>
#include <string.h>

#define WP7_MAX_DEPTH 8
#define WP7_ACCELS 128
#define WP7_LINE_BYTES 512
#define WP7_CAPTION_CHARS 256

/* The dump's text, written as the hook writes it: an overflow is reported rather than cut. */
typedef struct wp7_out
{
	char* data;
	size_t used;
	size_t capacity;
	bool overflow;
} wp7_out;

static void wp7_put_bytes(wp7_out* out, const char* text, size_t count)
{
	if (out->overflow) return;
	if (count > out->capacity - out->used)
	{
		out->overflow = true;
		return;
	}
	memcpy(out->data + out->used, text, count);
	out->used += count;
}

static void wp7_put(wp7_out* out, const char* text)
{
	wp7_put_bytes(out, text, strlen(text));
}

/* Backslash, TAB, CR and LF as \\ \t \r \n; any other character below 0x20 or above 0x7e as \uxxxx, in lower case. */
static void wp7_put_escaped(wp7_out* out, const wchar_t* text, size_t count)
{
	size_t i;
	for (i = 0; i < count; ++i)
	{
		const wchar_t c = text[i];
		char escape[8];
		if (c == L'\\') wp7_put(out, "\\\\");
		else if (c == L'\t') wp7_put(out, "\\t");
		else if (c == L'\r') wp7_put(out, "\\r");
		else if (c == L'\n') wp7_put(out, "\\n");
		else if (c < 0x20 || c > 0x7e)
		{
			(void)snprintf(escape, sizeof escape, "\\u%04x", (unsigned)c);
			wp7_put(out, escape);
		}
		else
		{
			const char byte = (char)c;
			wp7_put_bytes(out, &byte, 1);
		}
	}
}

/* The items of a menu, depth first: "menu <path> <kind> <id> <flags> <text>", where the path is the item indices joined by
   dots, and the flags are fType|fState in hexadecimal. */
static void wp7_dump_menu(wp7_out* out, HMENU menu, const char* prefix, int depth)
{
	const int count = GetMenuItemCount(menu);
	int i;
	for (i = 0; i < count && !out->overflow; ++i)
	{
		char path[128];
		char line[WP7_LINE_BYTES];
		MENUITEMINFOW info;
		wchar_t text[512];
		int length;
		bool separator;
		bool popup;

		if (prefix[0] != '\0') (void)snprintf(path, sizeof path, "%s.%d", prefix, i);
		else (void)snprintf(path, sizeof path, "%d", i);
		memset(&info, 0, sizeof info);
		info.cbSize = sizeof info;
		info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU;
		if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &info))
		{
			(void)snprintf(line, sizeof line, "# error: GetMenuItemInfo failed at menu %s\n", path);
			wp7_put(out, line);
			continue;
		}
		length = GetMenuStringW(menu, (UINT)i, text, (int)(sizeof text / sizeof text[0]), MF_BYPOSITION);
		if (length < 0) length = 0;

		separator = (info.fType & MFT_SEPARATOR) != 0;
		popup = !separator && info.hSubMenu != NULL;
		(void)snprintf(line, sizeof line, "menu %s %s %lld %llx ", path,
		               separator ? "sep"
		               : popup   ? "popup"
		                         : "item",
		               separator || popup ? 0LL : (long long)info.wID, (unsigned long long)(info.fType | info.fState));
		wp7_put(out, line);
		wp7_put_escaped(out, text, (size_t)length);
		wp7_put(out, "\n");

		if (popup && depth + 1 < WP7_MAX_DEPTH) wp7_dump_menu(out, info.hSubMenu, path, depth + 1);
	}
}

/* The accelerator table in its order: "accel <index> <fVirt> <key> <command>", the flags and key in hexadecimal. */
static void wp7_dump_accelerators(wp7_out* out, HACCEL accel)
{
	ACCEL table[WP7_ACCELS];
	const int count = CopyAcceleratorTableW(accel, NULL, 0);
	int i;
	if (count > WP7_ACCELS)
	{
		wp7_put(out, "# error: more accelerators than the dump holds\n");
		return;
	}
	(void)CopyAcceleratorTableW(accel, table, count);
	for (i = 0; i < count; ++i)
	{
		char line[64];
		(void)snprintf(line, sizeof line, "accel %d %x %x %u\n", i, (unsigned)table[i].fVirt, (unsigned)table[i].key,
		               (unsigned)table[i].cmd);
		wp7_put(out, line);
	}
}

/* A toolbar: "toolbar <id> <style> <extended style> <extended toolbar style> <width>x<height> <buttons>", then a line per
   button: "button <id> <index> <command> <image> <state> <button style> <string index> <caption, or ->". */
static void wp7_dump_toolbar(wp7_out* out, HWND toolbar)
{
	const int id = GetDlgCtrlID(toolbar);
	const DWORD style = (DWORD)GetWindowLongW(toolbar, GWL_STYLE);
	const DWORD exstyle = (DWORD)GetWindowLongW(toolbar, GWL_EXSTYLE);
	const DWORD extended = (DWORD)SendMessageW(toolbar, TB_GETEXTENDEDSTYLE, 0, 0);
	const DWORD size = (DWORD)SendMessageW(toolbar, TB_GETBUTTONSIZE, 0, 0);
	const int count = (int)SendMessageW(toolbar, TB_BUTTONCOUNT, 0, 0);
	char line[WP7_LINE_BYTES];
	int i;

	(void)snprintf(line, sizeof line, "toolbar %d %lx %lx %lx %dx%d %d\n", id, (unsigned long)style,
	               (unsigned long)exstyle, (unsigned long)extended, (int)LOWORD(size), (int)HIWORD(size), count);
	wp7_put(out, line);
	for (i = 0; i < count && !out->overflow; ++i)
	{
		TBBUTTON button;
		wchar_t caption[WP7_CAPTION_CHARS];
		int caption_length;

		memset(&button, 0, sizeof button);
		if (!SendMessageW(toolbar, TB_GETBUTTON, (WPARAM)i, (LPARAM)&button))
		{
			(void)snprintf(line, sizeof line, "# error: TB_GETBUTTON failed at toolbar %d button %d\n", id, i);
			wp7_put(out, line);
			continue;
		}
		caption[0] = L'\0';
		caption_length = (int)SendMessageW(toolbar, TB_GETBUTTONTEXTW, (WPARAM)button.idCommand, (LPARAM)caption);
		if (caption_length > WP7_CAPTION_CHARS - 1) caption_length = WP7_CAPTION_CHARS - 1;

		(void)snprintf(line, sizeof line, "button %d %d %d %d %x %x %d ", id, i, (int)button.idCommand,
		               (int)button.iBitmap, (unsigned)button.fsState, (unsigned)button.fsStyle, (int)button.iString);
		wp7_put(out, line);
		if (caption_length > 0) wp7_put_escaped(out, caption, (size_t)caption_length);
		else wp7_put(out, "-");
		wp7_put(out, "\n");
	}
}

/* The frame's menu, accelerators and toolbars, in the order the legacy dump lists them: the toolbars by control ID. */
static void wp7_dump_frame(wp7_out* out)
{
	wp7_dump_menu(out, iw_menu_handle(), "", 0);
	wp7_dump_accelerators(out, iw_menu_accelerators());
	wp7_dump_toolbar(out, app.ui.toolbar_main);
	wp7_dump_toolbar(out, app.ui.toolbar_print);
	wp7_dump_toolbar(out, app.ui.toolbar_edit);
}

/* Whether a golden line is compared: the menu and accelerator lines, and the toolbars that WP7 owns. */
static bool wp7_compared_line(wp6_text line)
{
	wp6_text fields[3];
	uint64_t id = 0;
	if (line.len == 0 || line.p[0] == '#') return false;
	if (!wp6_text_starts(line, "toolbar ") && !wp6_text_starts(line, "button ")) return true;
	return wp6_split(line, ' ', fields, 3) >= 2 && wp6_u64(fields[1], &id) && (id == 100 || id == 30006 || id == 30011);
}

/* Whether field of a line is masked: a menu item's flags (field 4), a button's state (5), a toolbar's styles (2 to 4). */
static bool wp7_masked(wp6_text line, size_t field)
{
	if (wp6_text_starts(line, "menu ")) return field == 4;
	if (wp6_text_starts(line, "button ")) return field == 5;
	if (wp6_text_starts(line, "toolbar ")) return field >= 2 && field <= 4;
	return false;
}

/* Mask state and the native toolbar's default button width. Autosized captions use their own widths. */
static size_t wp7_mask(wp6_text line, char* out, size_t capacity)
{
	size_t start = 0;
	size_t field = 0;
	size_t n = 0;
	for (;;)
	{
		size_t end = start;
		while (end < line.len && line.p[end] != ' ') ++end;
		if (field == 5 && wp6_text_starts(line, "toolbar "))
		{
			const char* separator = memchr(line.p + start, 'x', end - start);
			uint64_t width = 0;
			if (separator == NULL || !wp6_u64((wp6_text){line.p + start, (size_t)(separator - (line.p + start))}, &width) ||
			    width == 0)
				return 0;
			start = (size_t)(separator - line.p);
		}
		if (wp7_masked(line, field))
		{
			if (n + 1 > capacity) return 0;
			out[n++] = '*';
		}
		else
		{
			if (end - start > capacity - n) return 0;
			memcpy(out + n, line.p + start, end - start);
			n += end - start;
		}
		if (end >= line.len) return n;
		if (n + 1 > capacity) return 0;
		out[n++] = ' ';
		start = end + 1;
		++field;
	}
}

static void wp7_menu_matches_legacy_dump(iw_check_ctx* ctx)
{
	static char golden[WP7_GOLDEN_BYTES];
	static char dump[WP7_GOLDEN_BYTES];
	size_t golden_length = 0;
	size_t gcursor = 0;
	size_t dcursor = 0;
	size_t compared = 0;
	wp7_out out;
	wp6_text golden_line;
	wp6_text dump_line;
	bool more_golden;
	bool more_dump;

	if (!wp7_golden_read("menu", golden, sizeof golden, &golden_length))
	{
		iw_test_fail(ctx, "menu golden could not be read from IW2X_GOLDEN_DIR/frame", __FILE__, __LINE__);
		return;
	}
	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}

	out.data = dump;
	out.used = 0;
	out.capacity = sizeof dump - 1;
	out.overflow = false;
	wp7_dump_frame(&out);
	dump[out.used] = '\0';
	IW_TEST_CHECK(ctx, !out.overflow);

	for (;;)
	{
		char expected[WP7_LINE_BYTES];
		char actual[WP7_LINE_BYTES];
		size_t expected_length;
		size_t actual_length;

		do
		{
			more_golden = wp6_next_line(golden, golden_length, &gcursor, &golden_line);
		} while (more_golden && !wp7_compared_line(golden_line));
		more_dump = wp6_next_line(dump, out.used, &dcursor, &dump_line);
		if (!more_golden || !more_dump) break;

		expected_length = wp7_mask(golden_line, expected, sizeof expected);
		actual_length = wp7_mask(dump_line, actual, sizeof actual);
		++compared;
		if (expected_length == 0 || actual_length != expected_length || memcmp(expected, actual, expected_length) != 0)
		{
			char message[2 * WP7_LINE_BYTES + 64];
			(void)snprintf(message, sizeof message, "line %zu: legacy \"%.*s\", frame \"%.*s\"", compared,
			               (int)golden_line.len, golden_line.p, (int)dump_line.len, dump_line.p);
			iw_test_fail(ctx, message, __FILE__, __LINE__);
		}
	}

	/* Both sides end together: the frame has no line left over, and the golden has no compared line left over. */
	IW_TEST_CHECK(ctx, !more_dump && !wp6_next_line(dump, out.used, &dcursor, &dump_line));
	IW_TEST_CHECK(ctx, !(more_golden && wp7_compared_line(golden_line)));
	IW_TEST_CHECK(ctx, compared > 150);

	iw_frame_destroy();
}

static const iw_test_case iw2x_wp7_menu_cases[] = {
	{"MenuAcceleratorsAndToolbarsMatchTheLegacyDump", wp7_menu_matches_legacy_dump},
};

const iw_test_suite iw2x_wp7_menu = IW_TEST_SUITE("menu", iw2x_wp7_menu_cases);
