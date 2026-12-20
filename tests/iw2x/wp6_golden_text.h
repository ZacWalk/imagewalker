/* WP6 golden text: the helpers the golden checks share. A golden is an ASCII text file that is read whole and split into lines and
   fields, with the bytes it holds kept as they are. These functions own no memory: a line or a field points into the text read. */

#ifndef WP6_GOLDEN_TEXT_H
#define WP6_GOLDEN_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <windows.h>

/* A run of bytes in a text: a line, or a field of one. */
typedef struct wp6_text
{
	const char* p;
	size_t len;
} wp6_text;

static inline bool wp6_text_is(wp6_text text, const char* s)
{
	const size_t n = strlen(s);
	return text.len == n && memcmp(text.p, s, n) == 0;
}

static inline bool wp6_text_equal(wp6_text a, wp6_text b)
{
	return a.len == b.len && (a.len == 0 || memcmp(a.p, b.p, a.len) == 0);
}

static inline bool wp6_text_starts(wp6_text text, const char* s)
{
	const size_t n = strlen(s);
	return text.len >= n && memcmp(text.p, s, n) == 0;
}

/* The text from offset at on. */
static inline wp6_text wp6_text_from(wp6_text text, size_t at)
{
	wp6_text rest;
	rest.p = text.p + at;
	rest.len = text.len - at;
	return rest;
}

/* The next line of text from *cursor, without its line end. False at the end of the text. */
static inline bool wp6_next_line(const char* text, size_t length, size_t* cursor, wp6_text* line)
{
	size_t end = *cursor;
	if (*cursor >= length) return false;
	while (end < length && text[end] != '\n') ++end;
	line->p = text + *cursor;
	line->len = end - *cursor;
	if (line->len > 0 && line->p[line->len - 1] == '\r') --line->len;
	*cursor = end < length ? end + 1 : length;
	return true;
}

/* Splits text at each separator into fields, empty ones kept, and returns how many there are. More than capacity fields
   return capacity + 1. */
static inline size_t wp6_split(wp6_text text, char separator, wp6_text* fields, size_t capacity)
{
	size_t count = 0;
	size_t start = 0;
	size_t i;
	for (i = 0; i <= text.len; ++i)
	{
		if (i == text.len || text.p[i] == separator)
		{
			if (count == capacity) return capacity + 1;
			fields[count].p = text.p + start;
			fields[count].len = i - start;
			++count;
			start = i + 1;
		}
	}
	return count;
}

/* The decimal number text is, with no sign. False for anything else. */
static inline bool wp6_u64(wp6_text text, uint64_t* value)
{
	size_t i;
	if (text.len == 0) return false;
	*value = 0;
	for (i = 0; i < text.len; ++i)
	{
		if (text.p[i] < '0' || text.p[i] > '9') return false;
		*value = *value * 10 + (uint64_t)(text.p[i] - '0');
	}
	return true;
}

/* The decimal number text is, with an optional minus sign. False for anything else. */
static inline bool wp6_i64(wp6_text text, int64_t* value)
{
	uint64_t magnitude = 0;
	const bool negative = text.len > 0 && text.p[0] == '-';
	if (!wp6_u64(negative ? wp6_text_from(text, 1) : text, &magnitude)) return false;
	*value = negative ? -(int64_t)magnitude : (int64_t)magnitude;
	return true;
}

/* Reads the whole file at path into text, NUL-terminated, and sets its length. False when it cannot be read or does not fit. */
static inline bool wp6_read_file(const wchar_t* path, char* text, size_t capacity, size_t* length)
{
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	LARGE_INTEGER size;
	DWORD read = 0;
	bool ok = false;

	if (file == INVALID_HANDLE_VALUE) return false;
	if (GetFileSizeEx(file, &size) && size.QuadPart >= 0 && (uint64_t)size.QuadPart < capacity)
	{
		ok = ReadFile(file, text, (DWORD)size.QuadPart, &read, NULL) != FALSE && read == (DWORD)size.QuadPart;
	}
	CloseHandle(file);
	text[ok ? read : 0] = 0;
	*length = ok ? read : 0;
	return ok;
}

#endif
