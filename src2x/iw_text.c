#include "iw_text.h"

#include <limits.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

bool iw_wstring_eq_ci(iw_wstring a, iw_wstring b)
{
	IW_CHECK(a.len <= INT_MAX && b.len <= INT_MAX);
	if (a.len == 0 || b.len == 0) return a.len == b.len;
	return CompareStringOrdinal(a.p, (int)a.len, b.p, (int)b.len, TRUE) == CSTR_EQUAL;
}

void iw_wslice_upper(iw_wslice s)
{
	IW_CHECK(s.len <= UINT32_MAX && (s.len == 0 || s.p != NULL));
	if (s.len != 0) CharUpperBuffW(s.p, (DWORD)s.len);
}

iw_wbuf iw_wbuf_make(iw_wslice storage)
{
	iw_wbuf b;
	b.p = storage.len != 0 ? storage.p : NULL; /* no room even for the terminator: nothing is ever written */
	b.len = 0;
	b.cap = storage.len != 0 ? storage.len - 1 : 0;
	b.truncated = false;
	if (b.p != NULL) b.p[0] = 0;
	return b;
}

void iw_wbuf_add(iw_wbuf* b, iw_wstring s)
{
	size_t take = s.len;
	if (take > b->cap - b->len)
	{
		take = b->cap - b->len;
		b->truncated = true;
	}
	if (take != 0) memcpy(b->p + b->len, s.p, take * sizeof(wchar_t));
	b->len += take;
	if (b->p != NULL) b->p[b->len] = 0;
}

void iw_wbuf_add_u64(iw_wbuf* b, uint64_t value)
{
	wchar_t digits[20];
	size_t n = 0;
	do
	{
		digits[sizeof digits / sizeof digits[0] - 1 - n] = (wchar_t)(L'0' + value % 10);
		value /= 10;
		++n;
	} while (value != 0);
	iw_wbuf_add(b, iw_wstring_make(digits + sizeof digits / sizeof digits[0] - n, n));
}

iw_wstring iw_wbuf_text(const iw_wbuf* b)
{
	return iw_wstring_make(b->p, b->len);
}

iw_wstring iw_arena_wstring(iw_arena* a, iw_wstring s)
{
	iw_wstring r = {NULL, 0};
	size_t chars, bytes;
	if (!iw_add_size(s.len, 1, &chars) || !iw_mul_size(chars, sizeof(wchar_t), &bytes))
	{
		a->failed = true;
		return r;
	}
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, bytes, sizeof(wchar_t));
	if (p == NULL) return r;
	if (s.len != 0) memcpy(p, s.p, s.len * sizeof(wchar_t));
	p[s.len] = 0;
	r.p = p;
	r.len = s.len;
	return r;
}

iw_wstring iw_utf8_to_wide(iw_arena* a, iw_string s)
{
	iw_wstring empty = {NULL, 0};
	if (s.len == 0) return empty;
	if (s.len > INT_MAX)
	{
		a->failed = true;
		return empty;
	}
	const int chars = MultiByteToWideChar(CP_UTF8, 0, (LPCCH)s.p, (int)s.len, NULL, 0);
	if (chars <= 0) return empty;
	size_t bytes;
	if (!iw_mul_size((size_t)chars + 1, sizeof(wchar_t), &bytes))
	{
		a->failed = true;
		return empty;
	}
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, bytes, sizeof(wchar_t));
	if (p == NULL) return empty;
	if (MultiByteToWideChar(CP_UTF8, 0, (LPCCH)s.p, (int)s.len, p, chars) != chars) return empty;
	p[chars] = 0;
	iw_wstring r = {p, (size_t)chars};
	return r;
}

iw_string iw_wide_to_utf8(iw_arena* a, iw_wstring s)
{
	iw_string empty = {NULL, 0};
	if (s.len == 0) return empty;
	if (s.len > INT_MAX)
	{
		a->failed = true;
		return empty;
	}
	const int bytes = WideCharToMultiByte(CP_UTF8, 0, s.p, (int)s.len, NULL, 0, NULL, NULL);
	if (bytes <= 0) return empty;
	uint8_t* p = (uint8_t*)iw_arena_alloc_uninit(a, (size_t)bytes + 1, 1);
	if (p == NULL) return empty;
	if (WideCharToMultiByte(CP_UTF8, 0, s.p, (int)s.len, (LPSTR)p, bytes, NULL, NULL) != bytes) return empty;
	p[bytes] = 0;
	iw_string r = {p, (size_t)bytes};
	return r;
}
