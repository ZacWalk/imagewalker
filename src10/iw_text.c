#include "iw_app.h"

#include <inttypes.h>
#include <stdio.h>

void iw_text_clear(iw_text_buf* t)
{
	t->len = 0;
	t->truncated = false;
	t->text[0] = '\0';
}

/* The longest prefix of s, at most cap bytes, that ends on a character boundary. */
static size_t iw_text_cut(iw_string s, size_t cap)
{
	size_t n = cap;
	if (s.len <= cap) return s.len;
	while (n > 0 && (s.p[n] & 0xC0) == 0x80) --n;
	return n;
}

void iw_text_set(iw_text_buf* t, iw_string s)
{
	size_t n = iw_text_cut(s, IW_TEXT_CAP - 1);
	if (n != 0) memcpy(t->text, s.p, n);
	t->text[n] = '\0';
	t->len = n;
	t->truncated = n < s.len;
}

/* The UTF-8 length of the first units of w; false when they do not convert. */
static bool iw_text_utf8_length(const wchar_t* w, size_t units, size_t* bytes)
{
	int length;
	if (units == 0)
	{
		*bytes = 0;
		return true;
	}
	if (units > INT32_MAX) return false;
	length = WideCharToMultiByte(CP_UTF8, 0, w, (int)units, NULL, 0, NULL, NULL);
	if (length <= 0) return false;
	*bytes = (size_t)length;
	return true;
}

/* The most units of w that fit in cap UTF-8 bytes; a surrogate pair is never split. */
static size_t iw_text_units_within(const wchar_t* w, size_t units, size_t cap)
{
	size_t low = 0;
	size_t high = units;
	while (high - low > 1)
	{
		const size_t middle = low + (high - low) / 2;
		size_t bytes = 0;
		if (iw_text_utf8_length(w, middle, &bytes) && bytes <= cap) low = middle;
		else high = middle;
	}
	if (low > 0 && w[low - 1] >= 0xD800 && w[low - 1] <= 0xDBFF) --low;
	return low;
}

void iw_text_set_wide(iw_text_buf* t, const wchar_t* w, size_t len)
{
	size_t bytes = 0;
	bool truncated = false;
	if (len != 0 && !iw_text_utf8_length(w, len, &bytes))
	{
		iw_text_clear(t);
		return;
	}
	if (bytes > IW_TEXT_CAP - 1)
	{
		len = iw_text_units_within(w, len, IW_TEXT_CAP - 1);
		truncated = true;
		(void)iw_text_utf8_length(w, len, &bytes);
	}
	if (len != 0 && WideCharToMultiByte(CP_UTF8, 0, w, (int)len, t->text, (int)bytes, NULL, NULL) != (int)bytes)
	{
		iw_text_clear(t);
		return;
	}
	t->text[bytes] = '\0';
	t->len = bytes;
	t->truncated = truncated;
}

iw_string iw_text_view(const iw_text_buf* t)
{
	return iw_string_make((const uint8_t*)t->text, t->len);
}

/* The UTF-16 length of s; false when it does not convert. */
static bool iw_text_wide_length(iw_string s, size_t* units)
{
	int length;
	if (s.len == 0)
	{
		*units = 0;
		return true;
	}
	if (s.len > INT32_MAX) return false;
	length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)s.p, (int)s.len, NULL, 0);
	if (length <= 0) return false;
	*units = (size_t)length;
	return true;
}

size_t iw_text_wide_into(iw_string s, wchar_t* out, size_t cap)
{
	size_t units = 0;
	if (cap == 0) return 0;
	out[0] = L'\0';
	if (s.len == 0 || !iw_text_wide_length(s, &units) || units >= cap) return 0;
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)s.p, (int)s.len, out, (int)units) != (int)units)
	{
		out[0] = L'\0';
		return 0;
	}
	out[units] = L'\0';
	return units;
}

iw_wslice iw_text_wide_arena(iw_arena* a, iw_string s)
{
	iw_wslice result = {NULL, 0};
	size_t units = 0;
	wchar_t* p;
	if (!iw_text_wide_length(s, &units)) return result;
	p = (wchar_t*)iw_arena_array(a, units + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (p == NULL) return result;
	if (units != 0 &&
	    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)s.p, (int)s.len, p, (int)units) != (int)units)
		return result;
	p[units] = L'\0';
	result.p = p;
	result.len = units;
	return result;
}

iw_string iw_text_utf8_arena(iw_arena* a, const wchar_t* w, size_t len)
{
	iw_string result = {NULL, 0};
	size_t bytes = 0;
	uint8_t* p;
	if (!iw_text_utf8_length(w, len, &bytes)) return result;
	p = (uint8_t*)iw_arena_alloc_uninit(a, bytes + 1, 1);
	if (p == NULL) return result;
	if (len != 0 && WideCharToMultiByte(CP_UTF8, 0, w, (int)len, (char*)p, (int)bytes, NULL, NULL) != (int)bytes)
		return result;
	p[bytes] = 0;
	result.p = p;
	result.len = bytes;
	return result;
}

static uint8_t iw_text_ascii_lower(uint8_t c)
{
	return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + ('a' - 'A')) : c;
}

bool iw_text_equal_ci(iw_string a, iw_string b)
{
	if (a.len != b.len) return false;
	for (size_t i = 0; i < a.len; ++i)
	{
		if (iw_text_ascii_lower(a.p[i]) != iw_text_ascii_lower(b.p[i])) return false;
	}
	return true;
}

void iw_text_file_size(iw_text_buf* out, int64_t bytes)
{
	char text[64];
	if (bytes >= INT64_C(1024) * 1024 * 1024)
		snprintf(text, sizeof text, "%.1f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
	else if (bytes >= INT64_C(1024) * 1024) snprintf(text, sizeof text, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
	else snprintf(text, sizeof text, "%" PRId64 " KB", (bytes + 1023) / 1024);
	iw_text_set(out, iw_string_cstr(text));
}
