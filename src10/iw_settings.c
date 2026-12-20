#include "iw_app.h"

#include <inttypes.h>
#include <stdio.h>

#define IW_SETTINGS_CHUNK 4096
#define IW_SETTINGS_VALUE_CAP 131072 /* the largest buffer a value is read into */

/* The value of key in section as UTF-16 in tmp, or def when the key is absent. The buffer grows until the value fits,
   as the old reader did. */
static bool iw_settings_read(iw_arena* tmp, const char* section, const char* key, iw_string def, iw_wslice* out)
{
	const iw_wslice name = iw_text_wide_arena(tmp, iw_string_cstr(section));
	const iw_wslice id = iw_text_wide_arena(tmp, iw_string_cstr(key));
	const iw_wslice fallback = iw_text_wide_arena(tmp, def);
	size_t cap = 1024;
	wchar_t* buffer;
	if (name.p == NULL || id.p == NULL || fallback.p == NULL) return false;
	buffer = (wchar_t*)iw_arena_array(tmp, cap, sizeof(wchar_t), _Alignof(wchar_t));
	if (buffer == NULL) return false;
	for (;;)
	{
		const DWORD copied = GetPrivateProfileStringW(name.p, id.p, fallback.p, buffer, (DWORD)cap, iw_app.paths.ini);
		size_t old_cap;
		if ((size_t)copied + 1 < cap || cap >= IW_SETTINGS_VALUE_CAP) break;
		old_cap = cap;
		cap *= 2;
		buffer = (wchar_t*)iw_arena_grow(tmp, buffer, old_cap * sizeof(wchar_t), cap * sizeof(wchar_t),
		                                 _Alignof(wchar_t));
		if (buffer == NULL) return false;
	}
	out->p = buffer;
	out->len = wcslen(buffer);
	return true;
}

/* GetInt's parse, as _wtoi: leading white space, a sign, then digits, saturated to the int range. */
static int32_t iw_settings_parse_int(const wchar_t* text, size_t len)
{
	size_t i = 0;
	bool negative = false;
	int64_t magnitude = 0;
	while (i < len && (text[i] == L' ' || (text[i] >= L'\t' && text[i] <= L'\r'))) ++i;
	if (i < len && (text[i] == L'+' || text[i] == L'-'))
	{
		negative = text[i] == L'-';
		++i;
	}
	for (; i < len && text[i] >= L'0' && text[i] <= L'9'; ++i)
	{
		if (magnitude <= INT32_MAX) magnitude = magnitude * 10 + (text[i] - L'0');
	}
	if (negative) magnitude = -magnitude;
	if (magnitude > INT32_MAX) return INT32_MAX;
	if (magnitude < INT32_MIN) return INT32_MIN;
	return (int32_t)magnitude;
}

static int iw_settings_hex_digit(wchar_t ch)
{
	if (ch >= L'0' && ch <= L'9') return ch - L'0';
	if (ch >= L'a' && ch <= L'f') return ch - L'a' + 10;
	if (ch >= L'A' && ch <= L'F') return ch - L'A' + 10;
	return -1;
}

iw_string iw_settings_get(iw_arena* a, const char* section, const char* key, iw_string def)
{
	iw_arena tmp;
	iw_wslice value = {NULL, 0};
	iw_string result = {NULL, 0};
	iw_arena_init_growable(&tmp, IW_SETTINGS_CHUNK);
	if (iw_settings_read(&tmp, section, key, def, &value)) result = iw_text_utf8_arena(a, value.p, value.len);
	iw_arena_free(&tmp);
	if (result.p == NULL) result = iw_arena_string(a, def);
	return result;
}

int32_t iw_settings_get_int(const char* section, const char* key, int32_t def)
{
	iw_arena tmp;
	iw_wslice value = {NULL, 0};
	int32_t result = def;
	iw_arena_init_growable(&tmp, IW_SETTINGS_CHUNK);
	if (iw_settings_read(&tmp, section, key, IW_STR(""), &value) && value.len != 0)
		result = iw_settings_parse_int(value.p, value.len);
	iw_arena_free(&tmp);
	return result;
}

void iw_settings_put(const char* section, const char* key, iw_string value)
{
	if (iw_app.shot.request.enabled) return;
	iw_arena tmp;
	iw_wslice name;
	iw_wslice id;
	iw_wslice text;
	iw_arena_init_growable(&tmp, IW_SETTINGS_CHUNK);
	name = iw_text_wide_arena(&tmp, iw_string_cstr(section));
	id = iw_text_wide_arena(&tmp, iw_string_cstr(key));
	text = iw_text_wide_arena(&tmp, value);
	if (name.p != NULL && id.p != NULL && text.p != NULL)
		WritePrivateProfileStringW(name.p, id.p, text.p, iw_app.paths.ini);
	iw_arena_free(&tmp);
}

void iw_settings_put_int(const char* section, const char* key, int32_t value)
{
	char text[16];
	snprintf(text, sizeof text, "%" PRId32, value);
	iw_settings_put(section, key, iw_string_cstr(text));
}

bool iw_settings_get_binary(iw_arena* a, const char* section, const char* key, iw_view_u8* out)
{
	iw_arena tmp;
	iw_wslice text = {NULL, 0};
	bool ok = false;
	out->p = NULL;
	out->len = 0;
	iw_arena_init_growable(&tmp, IW_SETTINGS_CHUNK);
	if (iw_settings_read(&tmp, section, key, IW_STR(""), &text) && text.len != 0 && (text.len & 1) == 0)
	{
		uint8_t* bytes = (uint8_t*)iw_arena_alloc_uninit(a, text.len / 2, 1);
		if (bytes != NULL)
		{
			ok = true;
			for (size_t i = 0; i < text.len && ok; i += 2)
			{
				const int hi = iw_settings_hex_digit(text.p[i]);
				const int lo = iw_settings_hex_digit(text.p[i + 1]);
				if (hi < 0 || lo < 0) ok = false;
				else bytes[i / 2] = (uint8_t)((hi << 4) | lo);
			}
			if (ok)
			{
				out->p = bytes;
				out->len = text.len / 2;
			}
		}
	}
	iw_arena_free(&tmp);
	return ok;
}

void iw_settings_put_binary(const char* section, const char* key, iw_view_u8 bytes)
{
	if (iw_app.shot.request.enabled) return;
	static const wchar_t digits[] = L"0123456789ABCDEF";
	iw_arena tmp;
	iw_wslice name;
	iw_wslice id;
	wchar_t* hex;
	iw_arena_init_growable(&tmp, IW_SETTINGS_CHUNK);
	name = iw_text_wide_arena(&tmp, iw_string_cstr(section));
	id = iw_text_wide_arena(&tmp, iw_string_cstr(key));
	hex = (wchar_t*)iw_arena_array(&tmp, bytes.len * 2 + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (name.p != NULL && id.p != NULL && hex != NULL)
	{
		for (size_t i = 0; i < bytes.len; ++i)
		{
			hex[i * 2] = digits[bytes.p[i] >> 4];
			hex[i * 2 + 1] = digits[bytes.p[i] & 0x0F];
		}
		WritePrivateProfileStringW(name.p, id.p, hex, iw_app.paths.ini);
	}
	iw_arena_free(&tmp);
}

void iw_settings_delete_section(const char* section)
{
	if (iw_app.shot.request.enabled) return;
	iw_arena tmp;
	iw_wslice name;
	iw_arena_init_growable(&tmp, IW_SETTINGS_CHUNK);
	name = iw_text_wide_arena(&tmp, iw_string_cstr(section));
	if (name.p != NULL) WritePrivateProfileStringW(name.p, NULL, NULL, iw_app.paths.ini);
	iw_arena_free(&tmp);
}

/* Window placement is saved as named values: the layout of WINDOWPLACEMENT is not something to bake into the ini. */
void iw_settings_save_placement(const WINDOWPLACEMENT* placement, const char* section)
{
	iw_settings_put_int(section, "Left", placement->rcNormalPosition.left);
	iw_settings_put_int(section, "Top", placement->rcNormalPosition.top);
	iw_settings_put_int(section, "Right", placement->rcNormalPosition.right);
	iw_settings_put_int(section, "Bottom", placement->rcNormalPosition.bottom);
	iw_settings_put_int(section, "Show", (int32_t)placement->showCmd);
}

void iw_settings_save_window(HWND window)
{
	WINDOWPLACEMENT placement = {0};
	placement.length = sizeof(placement);
	if (GetWindowPlacement(window, &placement)) iw_settings_save_placement(&placement, "Window");
}

bool iw_settings_restore_placement(HWND window, const char* section)
{
	WINDOWPLACEMENT placement = {0};
	placement.length = sizeof(placement);
	placement.rcNormalPosition.left = iw_settings_get_int(section, "Left", -1);
	placement.rcNormalPosition.top = iw_settings_get_int(section, "Top", -1);
	placement.rcNormalPosition.right = iw_settings_get_int(section, "Right", -1);
	placement.rcNormalPosition.bottom = iw_settings_get_int(section, "Bottom", -1);
	placement.showCmd = (UINT)iw_settings_get_int(section, "Show", SW_SHOWNORMAL);

	if (placement.rcNormalPosition.right <= placement.rcNormalPosition.left ||
	    placement.rcNormalPosition.bottom <= placement.rcNormalPosition.top)
		return false;

	/* A saved position can land off-screen if the monitor layout changed. */
	if (MonitorFromRect(&placement.rcNormalPosition, MONITOR_DEFAULTTONULL) == NULL) return false;

	if (placement.showCmd == SW_SHOWMINIMIZED) placement.showCmd = SW_SHOWNORMAL;

	return SetWindowPlacement(window, &placement) != FALSE;
}
