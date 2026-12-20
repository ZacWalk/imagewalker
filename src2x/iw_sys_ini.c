/* ImageWalker 2.0, 2.2 and 2.3 in C: the settings file, <exe stem>.ini, read and written through the Win32 profile API.

   The legacy inifile.h is the whole implementation: GetPrivateProfileStringW and WritePrivateProfileStringW do the
   reading and the writing, so the file's bytes, its case-insensitive section and key names and its line order come out
   exactly as the legacy's did. The first write creates the file with its byte order mark, which makes the profile API
   write UTF-16 from then on.

   Scratch text (a key's value, a section name, a number's digits) is made in one arena of this module, which each call
   gives back before it returns, so no call allocates in steady state. The module is used from the UI thread. */

#include "iw_sys.h"

#include <inttypes.h>
#include <string.h>
#include <wchar.h>

/* The longest value the profile API is asked for, in characters: the legacy's own limit. */
#define IW_INI_MAX_CHARS (1024 * 1024)
#define IW_INI_FIRST_CHARS 512

static struct
{
	iw_arena arena;
	bool ready;
	bool file_ensured;
} iw_ini_scratch;

static iw_arena* iw_ini_arena(void)
{
	if (!iw_ini_scratch.ready)
	{
		iw_arena_init_growable(&iw_ini_scratch.arena, 0);
		iw_ini_scratch.ready = true;
	}
	return &iw_ini_scratch.arena;
}

/* A NUL-terminated copy of s in a, or null when the arena refuses it. */
static const wchar_t* iw_ini_z(iw_arena* a, iw_wstring s)
{
	return iw_arena_wstring(a, s).p;
}

/* The file is created with its byte order mark the first time anything is written to it, as the legacy's EnsureFile did:
   a file that exists already is left as it is. */
static void iw_ini_ensure_file(const wchar_t* path)
{
	if (iw_ini_scratch.file_ensured) return;
	iw_ini_scratch.file_ensured = true;
	if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return;

	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return;
	static const uint8_t bom[2] = {0xFF, 0xFE};
	DWORD written = 0;
	WriteFile(file, bom, sizeof bom, &written, NULL);
	CloseHandle(file);
}

/* Whether the key exists, even with an empty value. The legacy's Exists: the profile API's default is a single \x01 that
   a present key never returns. */
static bool iw_ini_exists(const wchar_t* path, const wchar_t* section, const wchar_t* key)
{
	wchar_t value[4];
	return GetPrivateProfileStringW(section, key, L"\x01", value, 4, path) == 0 || value[0] != L'\x01';
}

/* The text of a key, in the scratch arena, which the caller restores. Returns false when the key is absent or the arena
   refuses the text; true for an empty value. */
static bool iw_ini_fetch(const wchar_t* path, iw_wstring section, iw_wstring key, iw_wstring* text)
{
	iw_arena* a = iw_ini_arena();
	const wchar_t* section_z = iw_ini_z(a, section);
	const wchar_t* key_z = iw_ini_z(a, key);
	if (section_z == NULL || key_z == NULL) return false;

	size_t capacity = IW_INI_FIRST_CHARS;
	for (;;)
	{
		wchar_t* buffer = (wchar_t*)iw_arena_alloc_uninit(a, capacity * sizeof(wchar_t), sizeof(wchar_t));
		if (buffer == NULL) return false;
		const DWORD length = GetPrivateProfileStringW(section_z, key_z, L"", buffer, (DWORD)capacity, path);
		/* The API signals truncation by filling the buffer bar one character. */
		if ((size_t)length + 1 < capacity)
		{
			*text = iw_wstring_make(buffer, length);
			return length != 0 || iw_ini_exists(path, section_z, key_z);
		}
		if (capacity >= IW_INI_MAX_CHARS) return false;
		capacity *= 2;
	}
}

static bool iw_is_ini_space(wchar_t c)
{
	return c == L' ' || c == L'\t' || c == L'\n' || c == L'\v' || c == L'\f' || c == L'\r';
}

/* _tcstol with base 10: leading white space, an optional sign, then the digits; junk reads as 0, and the value clamps to
   the 32-bit long's range. */
int32_t iw_parse_long(iw_wstring text)
{
	size_t i = 0;
	while (i < text.len && iw_is_ini_space(text.p[i])) ++i;
	bool negative = false;
	if (i < text.len && (text.p[i] == L'+' || text.p[i] == L'-'))
	{
		negative = text.p[i] == L'-';
		++i;
	}
	uint64_t value = 0;
	for (; i < text.len && text.p[i] >= L'0' && text.p[i] <= L'9'; ++i)
	{
		value = value * 10 + (uint64_t)(text.p[i] - L'0');
		if (value > (uint64_t)INT32_MAX + 1) value = (uint64_t)INT32_MAX + 1;
	}
	if (negative) return value > (uint64_t)INT32_MAX ? INT32_MIN : (int32_t)(-(int64_t)value);
	return value > (uint64_t)INT32_MAX ? INT32_MAX : (int32_t)value;
}

/* _tcstoul with base 10: as iw_parse_long, but unsigned: a minus sign negates the value, and the value clamps to the
   32-bit unsigned long's range. */
uint32_t iw_parse_ulong(iw_wstring text)
{
	size_t i = 0;
	while (i < text.len && iw_is_ini_space(text.p[i])) ++i;
	bool negative = false;
	if (i < text.len && (text.p[i] == L'+' || text.p[i] == L'-'))
	{
		negative = text.p[i] == L'-';
		++i;
	}
	uint64_t value = 0;
	for (; i < text.len && text.p[i] >= L'0' && text.p[i] <= L'9'; ++i)
	{
		value = value * 10 + (uint64_t)(text.p[i] - L'0');
		if (value > UINT32_MAX) value = (uint64_t)UINT32_MAX + 1;
	}
	if (value > UINT32_MAX) return UINT32_MAX;
	return negative ? (uint32_t)(0u - (uint32_t)value) : (uint32_t)value;
}

static int iw_ini_hex_digit(wchar_t c)
{
	if (c >= L'0' && c <= L'9') return c - L'0';
	if (c >= L'a' && c <= L'f') return c - L'a' + 10;
	if (c >= L'A' && c <= L'F') return c - L'A' + 10;
	return -1;
}

bool iw_ini_has_key(iw_wstring path, iw_wstring section, iw_wstring key)
{
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	const wchar_t* path_z = iw_ini_z(a, path);
	const wchar_t* section_z = iw_ini_z(a, section);
	const wchar_t* key_z = iw_ini_z(a, key);
	const bool found = path_z != NULL && section_z != NULL && key_z != NULL && iw_ini_exists(path_z, section_z, key_z);
	iw_arena_restore(a, mark);
	return found;
}

int32_t iw_ini_read_int(iw_wstring path, iw_wstring section, iw_wstring key, int32_t fallback)
{
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	const wchar_t* path_z = iw_ini_z(a, path);
	int32_t value = fallback;
	iw_wstring text;
	if (path_z != NULL && iw_ini_fetch(path_z, section, key, &text) && text.len != 0) value = iw_parse_long(text);
	iw_arena_restore(a, mark);
	return value;
}

uint32_t iw_ini_read_dword(iw_wstring path, iw_wstring section, iw_wstring key, uint32_t fallback)
{
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	const wchar_t* path_z = iw_ini_z(a, path);
	uint32_t value = fallback;
	iw_wstring text;
	if (path_z != NULL && iw_ini_fetch(path_z, section, key, &text) && text.len != 0) value = iw_parse_ulong(text);
	iw_arena_restore(a, mark);
	return value;
}

bool iw_ini_read_bool(iw_wstring path, iw_wstring section, iw_wstring key, bool fallback)
{
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	const wchar_t* path_z = iw_ini_z(a, path);
	bool value = fallback;
	iw_wstring text;
	if (path_z != NULL && iw_ini_fetch(path_z, section, key, &text) && text.len != 0) value = iw_parse_long(text) != 0;
	iw_arena_restore(a, mark);
	return value;
}

bool iw_ini_read_text(iw_arena* a, iw_wstring path, iw_wstring section, iw_wstring key, iw_wstring* text)
{
	iw_arena* scratch = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(scratch);
	const wchar_t* path_z = iw_ini_z(scratch, path);
	iw_wstring value = {NULL, 0};
	bool found = false;
	if (path_z != NULL && iw_ini_fetch(path_z, section, key, &value))
	{
		const iw_wstring copy = iw_arena_wstring(a, value);
		if (copy.p != NULL || value.len == 0)
		{
			*text = copy.p != NULL ? copy : iw_wstring_make(L"", 0);
			found = true;
		}
	}
	iw_arena_restore(scratch, mark);
	return found;
}

iw_wstring iw_ini_read_string(iw_arena* a, iw_wstring path, iw_wstring section, iw_wstring key, iw_wstring fallback)
{
	iw_wstring text = {NULL, 0};
	if (!iw_ini_read_text(a, path, section, key, &text) || text.len == 0) return fallback;
	return text;
}

bool iw_ini_read_binary(iw_wstring path, iw_wstring section, iw_wstring key, iw_slice_u8 out)
{
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	const wchar_t* path_z = iw_ini_z(a, path);
	bool ok = false;
	iw_wstring text;
	if (path_z != NULL && iw_ini_fetch(path_z, section, key, &text) && text.len != 0 && (text.len & 1) == 0 &&
	    text.len / 2 == out.len)
	{
		ok = true;
		for (size_t i = 0; ok && i < out.len; ++i)
		{
			const int high = iw_ini_hex_digit(text.p[2 * i]);
			const int low = iw_ini_hex_digit(text.p[2 * i + 1]);
			if (high < 0 || low < 0) ok = false;
			else out.p[i] = (uint8_t)((high << 4) | low);
		}
	}
	iw_arena_restore(a, mark);
	return ok;
}

/* Writes value (NUL terminated) under section and key, creating the file first when it does not exist. */
static void iw_ini_put(iw_wstring path, iw_wstring section, iw_wstring key, const wchar_t* value)
{
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	const wchar_t* path_z = iw_ini_z(a, path);
	const wchar_t* section_z = iw_ini_z(a, section);
	const wchar_t* key_z = iw_ini_z(a, key);
	if (path_z != NULL && section_z != NULL && key_z != NULL && value != NULL)
	{
		iw_ini_ensure_file(path_z);
		WritePrivateProfileStringW(section_z, key_z, value, path_z);
	}
	iw_arena_restore(a, mark);
}

void iw_ini_write_int(iw_wstring path, iw_wstring section, iw_wstring key, int32_t value)
{
	wchar_t text[24];
	swprintf_s(text, 24, L"%" PRId32, value);
	iw_ini_put(path, section, key, text);
}

void iw_ini_write_dword(iw_wstring path, iw_wstring section, iw_wstring key, uint32_t value)
{
	wchar_t text[24];
	swprintf_s(text, 24, L"%" PRIu32, value);
	iw_ini_put(path, section, key, text);
}

void iw_ini_write_bool(iw_wstring path, iw_wstring section, iw_wstring key, bool value)
{
	iw_ini_put(path, section, key, value ? L"1" : L"0");
}

void iw_ini_write_string(iw_wstring path, iw_wstring section, iw_wstring key, iw_wstring value)
{
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	const wchar_t* value_z = iw_ini_z(a, value);
	if (value_z != NULL) iw_ini_put(path, section, key, value_z);
	iw_arena_restore(a, mark);
}

void iw_ini_write_binary(iw_wstring path, iw_wstring section, iw_wstring key, iw_view_u8 value)
{
	static const wchar_t digits[] = L"0123456789abcdef";
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	size_t chars;
	if (iw_mul_size(value.len, 2, &chars) && iw_add_size(chars, 1, &chars))
	{
		wchar_t* text = (wchar_t*)iw_arena_alloc_uninit(a, chars * sizeof(wchar_t), sizeof(wchar_t));
		if (text != NULL)
		{
			for (size_t i = 0; i < value.len; ++i)
			{
				text[2 * i] = digits[value.p[i] >> 4];
				text[2 * i + 1] = digits[value.p[i] & 0x0F];
			}
			text[chars - 1] = 0;
			iw_ini_put(path, section, key, text);
		}
	}
	iw_arena_restore(a, mark);
}

void iw_ini_delete_section(iw_wstring path, iw_wstring section)
{
	iw_arena* a = iw_ini_arena();
	const iw_arena_mark mark = iw_arena_save(a);
	const wchar_t* path_z = iw_ini_z(a, path);
	const wchar_t* section_z = iw_ini_z(a, section);
	if (path_z != NULL && section_z != NULL) WritePrivateProfileStringW(section_z, NULL, NULL, path_z);
	iw_arena_restore(a, mark);
}

iw_wstring iw_ini_section_join(iw_arena* a, iw_wstring parent, iw_wstring child)
{
	if (parent.len == 0) return child;
	if (child.len == 0) return parent;
	iw_wstring empty = {NULL, 0};
	size_t total;
	if (!iw_add_size(parent.len, child.len + 1, &total)) return empty;
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, (total + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return empty;
	memcpy(p, parent.p, parent.len * sizeof(wchar_t));
	p[parent.len] = L'\\';
	memcpy(p + parent.len + 1, child.p, child.len * sizeof(wchar_t));
	p[total] = 0;
	return iw_wstring_make(p, total);
}
