/* ImageWalker 2.0, 2.2 and 2.3 in C: text for the Windows API.

   Windows text is UTF-16, so the program's strings are wchar_t (the SDK's WCHAR), with a length and no terminator, like
   iw_string. A NUL-terminated copy is made in an arena where a system call needs one. Case rules follow CString's:
   ordinal compares, and CharUpperBuffW for MakeUpper, so the case folding a user sees is the one the legacy releases
   used. Implementations are in iw_text.c, which calls the Windows SDK. */

#ifndef IW_TEXT_H
#define IW_TEXT_H

#include "iw_base.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw_wstring
{
	const wchar_t* p;
	size_t len;
} iw_wstring;

typedef struct iw_wslice
{
	wchar_t* p;
	size_t len;
} iw_wslice;

/* Text built into the caller's storage, NUL-terminated. Like iw_string_buf, what does not fit is cut. */
typedef struct iw_wbuf
{
	wchar_t* p;
	size_t len;
	size_t cap; /* the most text it holds: the storage less the terminator */
	bool truncated;
} iw_wbuf;

static inline iw_wstring iw_wstring_make(const wchar_t* p, size_t len)
{
	iw_wstring s;
	IW_CHECK(p != NULL || len == 0);
	s.p = p;
	s.len = len;
	return s;
}

/* A wide string literal as a value: IW_WSTR("x"). */
#define IW_WSTR(literal) iw_wstring_make(L"" literal, (sizeof(L"" literal) / sizeof(wchar_t)) - 1)
/* The same literal as the initialiser of a static object, where a call is not a constant: IW_WSTR_INIT("x") is
   {L"x", 1}. */
#define IW_WSTR_INIT(literal) {L"" literal, (sizeof(L"" literal) / sizeof(wchar_t)) - 1}

/* A NUL-terminated wide string, which may be null (empty). */
static inline iw_wstring iw_wstring_cstr(const wchar_t* s)
{
	iw_wstring r;
	r.p = s;
	r.len = s != NULL ? wcslen(s) : 0;
	return r;
}

static inline iw_wstring iw_wstring_sub(iw_wstring s, size_t off, size_t len)
{
	iw_wstring r;
	IW_CHECK(off <= s.len && len <= s.len - off);
	r.p = s.p != NULL ? s.p + off : NULL;
	r.len = len;
	return r;
}

/* Equal code unit by code unit: ordinal, as CString's operator== compares. */
static inline bool iw_wstring_eq(iw_wstring a, iw_wstring b)
{
	return a.len == b.len && (a.len == 0 || memcmp(a.p, b.p, a.len * sizeof(wchar_t)) == 0);
}

/* Equal ignoring case, as CompareStringOrdinal with NORM_IGNORECASE says. */
bool iw_wstring_eq_ci(iw_wstring a, iw_wstring b);
/* Upper-cases in place with CharUpperBuffW, as CString::MakeUpper does. */
void iw_wslice_upper(iw_wslice s);

iw_wbuf iw_wbuf_make(iw_wslice storage);
void iw_wbuf_add(iw_wbuf* b, iw_wstring s);
void iw_wbuf_add_u64(iw_wbuf* b, uint64_t value);
iw_wstring iw_wbuf_text(const iw_wbuf* b);

/* A copy of s in the arena, with a NUL after the text, which the length does not count. */
iw_wstring iw_arena_wstring(iw_arena* a, iw_wstring s);
/* UTF-8 to UTF-16 (MultiByteToWideChar, CP_UTF8) and back, into the arena. Bytes that are not UTF-8 become U+FFFD. The
   result is empty, with a->failed set, when the arena refuses it or the text is too long for the system call. */
iw_wstring iw_utf8_to_wide(iw_arena* a, iw_string s);
iw_string iw_wide_to_utf8(iw_arena* a, iw_wstring s);

#ifdef __cplusplus
}
#endif

#endif
