/* ImageWalker 2.0, 2.2 and 2.3 in C: the image pane's pure rules (WP9). The zoom's parse of a typed or stored scale, the scroll range
   and the centring of a picture, the collage's cell rectangles, and the comparison's aspect rule. They are functions of their
   arguments: no window, no state and no string table. The image pane (iw_image_pane.c) applies them, and the tests check them
   directly (tests\iw2x\wp9_pane_tests.c). */

#include "iw_image_pane.h"

#include "iw_image.h"

#include <stdint.h>
#include <wctype.h>

#define IW_PANE_ZOOM_MIN 1
#define IW_PANE_ZOOM_MAX 1000
#define IW_PANE_COMPARE_ASPECT 6

/* Whether needle occurs in haystack, ignoring case (the legacy StrStrI). An empty needle does not occur. */
static bool iw_pane_contains_text(iw_wstring haystack, iw_wstring needle)
{
	size_t start;

	if (needle.len == 0 || needle.len > haystack.len) return false;
	for (start = 0; start + needle.len <= haystack.len; ++start)
	{
		size_t i;
		bool same = true;

		for (i = 0; i < needle.len && same; ++i)
		{
			const wchar_t a = (wchar_t)towlower(haystack.p[start + i]);
			const wchar_t b = (wchar_t)towlower(needle.p[i]);

			same = a == b;
		}
		if (same) return true;
	}
	return false;
}

/* The C runtime's _ttoi on a text from the given position: leading white space, a sign and digits, 0 when there are none. */
static int32_t iw_pane_atoi(iw_wstring text, size_t from)
{
	int64_t value = 0;
	bool negative = false;
	size_t i = from;

	while (i < text.len && (text.p[i] == L' ' || text.p[i] == L'\t')) ++i;
	if (i < text.len && (text.p[i] == L'-' || text.p[i] == L'+'))
	{
		negative = text.p[i] == L'-';
		++i;
	}
	while (i < text.len && text.p[i] >= L'0' && text.p[i] <= L'9')
	{
		value = value * 10 + (text.p[i] - L'0');
		if (value > 0x7FFFFFFF) value = 0x7FFFFFFF;
		++i;
	}
	return (int32_t)(negative ? -value : value);
}

int32_t iw_pane_clamp(int32_t value, int32_t low, int32_t high)
{
	return value < low ? low : value > high ? high : value;
}

/* Parses a typed or stored scale (Scale::Parse): a word by case-insensitive substring, "n:m", or a leading integer. Returns true
   when the zoom changed. */
bool iw_zoom_parse_text(iw_zoom* zoom, iw_wstring text, iw_wstring fill, iw_wstring fit, iw_wstring up, iw_wstring down)
{
	const iw_zoom_mode old_mode = zoom->mode;
	const int32_t old_percent = zoom->percent;
	iw_zoom_mode mode = zoom->mode;
	int32_t percent = zoom->percent;
	size_t colon = text.len;
	size_t i;

	if (iw_pane_contains_text(text, fill))
	{
		mode = IW_ZOOM_FILL;
	}
	else if (iw_pane_contains_text(text, fit))
	{
		mode = IW_ZOOM_FIT;
	}
	else if (iw_pane_contains_text(text, up))
	{
		mode = IW_ZOOM_UP;
		percent = 100;
	}
	else if (iw_pane_contains_text(text, down))
	{
		mode = IW_ZOOM_DOWN;
		percent = 100;
	}
	else
	{
		for (i = 0; i < text.len; ++i)
		{
			if (text.p[i] == L':')
			{
				colon = i;
				break;
			}
		}
		if (colon < text.len)
		{
			const int32_t n = iw_pane_atoi(text, 0);
			int32_t d = iw_pane_atoi(text, colon + 1);
			int32_t scaled;

			if (d < 1) d = 1;
			scaled = iw_mul_div(n, 100, d);
			percent = iw_pane_clamp(scaled < 1 ? 1 : scaled, IW_PANE_ZOOM_MIN, IW_PANE_ZOOM_MAX);
		}
		else
		{
			percent = iw_pane_clamp(iw_pane_atoi(text, 0), IW_PANE_ZOOM_MIN, IW_PANE_ZOOM_MAX);
		}
		mode = IW_ZOOM_NORMAL;
	}

	zoom->mode = mode;
	zoom->percent = percent;
	return mode != old_mode || percent != old_percent;
}

/* ScrollTo's clamp: each axis within [0, canvas - client], and 0 when the canvas is not larger than the viewport. */
POINT iw_pane_clamp_scroll(POINT point, iw_size canvas, iw_size client)
{
	const int32_t max_x = canvas.cx - client.cx;
	const int32_t max_y = canvas.cy - client.cy;
	POINT out;

	out.x = iw_pane_clamp(point.x, 0, max_x > 0 ? max_x : 0);
	out.y = iw_pane_clamp(point.y, 0, max_y > 0 ? max_y : 0);
	return out;
}

void iw_pane_geometry_compute(const iw_zoom* zoom, iw_size image, RECT display, iw_size client, iw_size window, bool center,
                              POINT previous_scroll, iw_pane_geometry* out)
{
	const iw_size drawn = iw_zoom_size(zoom, image, client, window);
	const int32_t x = (display.left + display.right - drawn.cx) / 2;
	const int32_t y = (display.top + display.bottom - drawn.cy) / 2;
	POINT request = {0, 0};

	out->drawn = drawn;
	out->canvas.cx = display.left + drawn.cx;
	out->canvas.cy = display.top + drawn.cy;
	if (x < display.left)
	{
		out->origin.x = display.left;
		request.x = display.left - x;
	}
	else
	{
		out->origin.x = x;
	}
	if (y < display.top)
	{
		out->origin.y = display.top;
		request.y = display.top - y;
	}
	else
	{
		out->origin.y = y;
	}
	out->scroll = iw_pane_clamp_scroll(center ? request : previous_scroll, out->canvas, client);
}

/* A comparison needs the two pictures to have the same shape, within 6 percent (CompareAspectsMatch). */
bool iw_pane_aspects_match(iw_size a, iw_size b)
{
	int64_t a0;
	int64_t a1;
	int64_t difference;

	if (a.cx < 1 || a.cy < 1 || b.cx < 1 || b.cy < 1) return false;
	a0 = iw_mul_div(a.cx, 1000, a.cy);
	a1 = iw_mul_div(b.cx, 1000, b.cy);
	difference = a0 > a1 ? a0 - a1 : a1 - a0;
	return difference * 100 <= ((a0 + a1) / 2) * IW_PANE_COMPARE_ASPECT;
}

size_t iw_pane_layout_cells(const iw_size* dims, size_t count, RECT view, RECT* cells)
{
	iw_size fixed[IW_PANE_MAX_CELLS];
	size_t i;

	if (count > IW_PANE_MAX_CELLS) count = IW_PANE_MAX_CELLS;
	for (i = 0; i < count; ++i) fixed[i] = dims[i].cx > 0 && dims[i].cy > 0 ? dims[i] : (iw_size){4, 3};
	return iw_layout_collage(fixed, count, view, cells);
}
