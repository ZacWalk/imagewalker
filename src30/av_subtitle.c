// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Subtitles: reading ASS scripts and dialogue, placing and rasterising events for the picture as it is
// drawn, the event store a playing session keeps, sidecar pairing, and text subtitle cue parsing (SubRip,
// WebVTT, SubStation, SAMI, MPL2, MicroDVD).
// Sidecar pairing and cue parsers carry forward Subtitles.cpp.

#include "av_subtitle.h"
#include "app_util.h"
#include "files.h"

#include "libdesktop/draw/atlas.h"
#include "libdesktop/draw/color.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/draw/raster.h"
#include "libdesktop/draw/test_host.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/platform/backend.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/text/utf.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
	IW3_SUBTITLE_TICKS_PER_SECOND = 10000000,
	IW3_SUBTITLE_MILLISECOND = IW3_SUBTITLE_TICKS_PER_SECOND / 1000,
	IW3_SUBTITLE_MAX_LINES = 100000
};

static const int64_t IW3_SUBTITLE_LINE_FALLBACK = 5 * (int64_t)IW3_SUBTITLE_TICKS_PER_SECOND;
static const uint64_t IW3_SUBTITLE_LARGEST_FILE = UINT64_C(32) * 1024 * 1024;
static const double IW3_SUBTITLE_FILM_RATE = 24000.0 / 1001.0;

/* ---- String & number helpers --------------------------------------------------------------------------------- */

static size_t split_fields(dd_string s, char separator, dd_string* out, size_t max_fields)
{
	size_t count = 0;
	while (count + 1u < max_fields && s.len > 0)
	{
		const uint8_t* sep = (const uint8_t*)memchr(s.p, (int)separator, s.len);
		if (sep == NULL)
		{
			break;
		}
		const size_t at = (size_t)(sep - s.p);
		out[count++] = dd_string_make((const uint8_t*)s.p, at);
		s.p += at + 1u;
		s.len -= at + 1u;
	}
	out[count++] = s;
	return count;
}

static bool is_ascii_digit(uint8_t c)
{
	return c >= '0' && c <= '9';
}

static bool is_ascii_space(uint8_t c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int32_t subtitle_to_int(dd_string s, int32_t fallback)
{
	s = txt_str_trim(s);
	if (s.len == 0)
	{
		return fallback;
	}

	size_t i = 0;
	bool neg = false;
	if (s.p[i] == '+')
	{
		++i;
	}
	else if (s.p[i] == '-')
	{
		neg = true;
		++i;
	}

	if (i >= s.len || !is_ascii_digit(s.p[i]))
	{
		return fallback;
	}

	int64_t val = 0;
	while (i < s.len && is_ascii_digit(s.p[i]))
	{
		val = val * 10 + (int64_t)(s.p[i] - '0');
		if (val > INT32_MAX)
		{
			val = INT32_MAX;
			break;
		}
		++i;
	}
	return (int32_t)(neg ? -val : val);
}

static double subtitle_to_double(dd_string s, double fallback)
{
	s = txt_str_trim(s);
	if (s.len == 0 || s.len >= 64)
	{
		return fallback;
	}
	char buf[64];
	memcpy(buf, s.p, s.len);
	buf[s.len] = '\0';
	char* end = NULL;
	const double v = strtod(buf, &end);
	if (end == buf)
	{
		return fallback;
	}
	return v;
}

static bool parse_hex_u32(dd_string s, uint32_t* out)
{
	if (s.len == 0)
	{
		return false;
	}
	uint32_t val = 0;
	for (size_t i = 0; i < s.len; ++i)
	{
		const uint8_t c = s.p[i];
		uint32_t d = 0;
		if (c >= '0' && c <= '9')
		{
			d = (uint32_t)(c - '0');
		}
		else if (c >= 'a' && c <= 'f')
		{
			d = (uint32_t)(c - 'a' + 10);
		}
		else if (c >= 'A' && c <= 'F')
		{
			d = (uint32_t)(c - 'A' + 10);
		}
		else
		{
			return false;
		}
		val = (val << 4u) | d;
	}
	*out = val;
	return true;
}

static uint32_t ass_color(dd_string s, uint32_t fallback)
{
	s = txt_str_trim(s);
	while (s.len > 0 && (s.p[s.len - 1u] == '&' || s.p[s.len - 1u] == 'H' || s.p[s.len - 1u] == 'h'))
	{
		--s.len;
	}

	uint32_t value = 0;
	if (s.len >= 2u && s.p[0] == '&' && (s.p[1] == 'H' || s.p[1] == 'h'))
	{
		s.p += 2;
		s.len -= 2u;
		if (!parse_hex_u32(s, &value))
		{
			return fallback;
		}
	}
	else
	{
		if (s.len == 0 || (!is_ascii_digit(s.p[0]) && s.p[0] != '-'))
		{
			return fallback;
		}
		value = (uint32_t)subtitle_to_int(s, 0);
	}

	const uint32_t ass_alpha = value >> 24u;
	return (value & 0x00FFFFFFu) | ((255u - ass_alpha) << 24u);
}

static bool ass_bool(dd_string s)
{
	return subtitle_to_int(s, 0) != 0;
}

static int32_t legacy_alignment(int32_t a)
{
	const int32_t column = ((a - 1) & 3) + 1;
	if ((a & 4) != 0)
	{
		return column + 6;
	}
	if ((a & 8) != 0)
	{
		return column + 3;
	}
	return column;
}

static bool dd_starts(dd_string s, const char* prefix)
{
	const size_t plen = strlen(prefix);
	return s.len >= plen && memcmp(s.p, prefix, plen) == 0;
}

static bool dd_istarts(dd_string s, const char* prefix)
{
	const size_t plen = strlen(prefix);
	return s.len >= plen && iw3_text_ieq(dd_string_make((const uint8_t*)s.p, plen), iw3_cs(prefix));
}

static size_t dd_find_bytes(dd_string haystack, size_t start, const char* needle, size_t needle_len)
{
	if (needle_len == 0 || start + needle_len > haystack.len)
	{
		return SIZE_MAX;
	}
	for (size_t i = start; i + needle_len <= haystack.len; ++i)
	{
		if (memcmp(haystack.p + i, needle, needle_len) == 0)
		{
			return i;
		}
	}
	return SIZE_MAX;
}

static size_t dd_find_char(dd_string haystack, size_t start, uint8_t ch)
{
	if (start >= haystack.len)
	{
		return SIZE_MAX;
	}
	const uint8_t* p = (const uint8_t*)memchr(haystack.p + start, (int)ch, haystack.len - start);
	return p != NULL ? (size_t)(p - haystack.p) : SIZE_MAX;
}

/* ---- Styles & Script ----------------------------------------------------------------------------------------- */

iw3_subtitle_style iw3_subtitle_style_default(void)
{
	iw3_subtitle_style s;
	memset(&s, 0, sizeof(s));
	s.name = iw3_intern(iw3_cs("Default"));
	s.font = iw3_intern(iw3_cs("Arial"));
	s.size = 16.0;
	s.primary = 0xFFFFFFFFu;
	s.outline_color = 0xFF000000u;
	s.outline = 1.0;
	s.bold = false;
	s.italic = false;
	s.alignment = 2;
	s.margin_l = 10;
	s.margin_r = 10;
	s.margin_v = 10;
	return s;
}

void iw3_subtitle_script_init(iw3_subtitle_script* script)
{
	LD_CHECK(script != NULL);
	script->play_res_x = 384;
	script->play_res_y = 288;
	iw3_array_init(&script->styles, sizeof(iw3_subtitle_style));
}

void iw3_subtitle_script_free(iw3_subtitle_script* script)
{
	if (script != NULL)
	{
		iw3_array_free(&script->styles);
	}
}

dd_status iw3_subtitle_script_copy(iw3_subtitle_script* dst, const iw3_subtitle_script* src)
{
	LD_CHECK(dst != NULL);
	LD_CHECK(src != NULL);
	if (dst->styles.stride == 0)
	{
		iw3_array_init(&dst->styles, sizeof(iw3_subtitle_style));
	}
	const dd_status st = iw3_array_copy(&dst->styles, &src->styles);
	if (st == DD_OK)
	{
		dst->play_res_x = src->play_res_x;
		dst->play_res_y = src->play_res_y;
	}
	return st;
}

iw3_subtitle_style iw3_subtitle_script_style(const iw3_subtitle_script* script, dd_string name)
{
	if (script != NULL)
	{
		for (size_t i = 0; i < script->styles.count; ++i)
		{
			const iw3_subtitle_style* s = (const iw3_subtitle_style*)iw3_array_at(&script->styles, i);
			if (iw3_text_ieq(s->name, name))
			{
				return *s;
			}
		}
		for (size_t i = 0; i < script->styles.count; ++i)
		{
			const iw3_subtitle_style* s = (const iw3_subtitle_style*)iw3_array_at(&script->styles, i);
			if (iw3_text_ieq(s->name, iw3_cs("Default")))
			{
				return *s;
			}
		}
		if (script->styles.count > 0)
		{
			return *(const iw3_subtitle_style*)iw3_array_at(&script->styles, 0);
		}
	}
	return iw3_subtitle_style_default();
}

void iw3_parse_ass_header(dd_string header, iw3_subtitle_script* out)
{
	LD_CHECK(out != NULL);
	iw3_subtitle_script_free(out);
	iw3_subtitle_script_init(out);

	dd_string format[64];
	size_t format_count = 0;
	bool in_styles = false;
	bool legacy = false;

	size_t pos = 0;
	while (pos < header.len)
	{
		size_t end = pos;
		while (end < header.len && header.p[end] != '\n' && header.p[end] != '\r')
		{
			++end;
		}
		dd_string line = txt_str_trim(dd_string_make((const uint8_t*)(header.p + pos), end - pos));
		pos = end + 1u;

		if (line.len == 0)
		{
			continue;
		}

		if (line.p[0] == '[')
		{
			legacy = iw3_text_ieq(line, iw3_cs("[V4 Styles]"));
			in_styles = legacy || iw3_text_ieq(line, iw3_cs("[V4+ Styles]"));
			continue;
		}

		const uint8_t* colon_p = (const uint8_t*)memchr(line.p, ':', line.len);
		if (colon_p == NULL)
		{
			continue;
		}
		const size_t colon = (size_t)(colon_p - line.p);
		const dd_string key = txt_str_trim(dd_string_make((const uint8_t*)line.p, colon));
		const dd_string value = txt_str_trim(
			dd_string_make((const uint8_t*)(line.p + colon + 1u), line.len - colon - 1u));

		if (iw3_text_ieq(key, iw3_cs("PlayResX")))
		{
			out->play_res_x = iw3_max_i32(1, subtitle_to_int(value, 384));
		}
		else if (iw3_text_ieq(key, iw3_cs("PlayResY")))
		{
			out->play_res_y = iw3_max_i32(1, subtitle_to_int(value, 288));
		}
		else if (in_styles && iw3_text_ieq(key, iw3_cs("Format")))
		{
			format_count = split_fields(value, ',', format, 64);
			for (size_t i = 0; i < format_count; ++i)
			{
				format[i] = txt_str_trim(format[i]);
			}
		}
		else if (in_styles && iw3_text_ieq(key, iw3_cs("Style")))
		{
			iw3_subtitle_style style = iw3_subtitle_style_default();
			dd_string fields[64];
			const size_t max_f = format_count > 0 ? format_count : 1u;
			const size_t field_count = split_fields(value, ',', fields, max_f);

			for (size_t i = 0; i < field_count && i < format_count; ++i)
			{
				const dd_string name = format[i];
				const dd_string field = txt_str_trim(fields[i]);

				if (iw3_text_ieq(name, iw3_cs("Name")))
				{
					style.name = iw3_intern(field);
				}
				else if (iw3_text_ieq(name, iw3_cs("Fontname")))
				{
					style.font = iw3_intern(field);
				}
				else if (iw3_text_ieq(name, iw3_cs("Fontsize")))
				{
					const double sz = subtitle_to_double(field, 16.0);
					style.size = sz > 1.0 ? sz : 1.0;
				}
				else if (iw3_text_ieq(name, iw3_cs("PrimaryColour")))
				{
					style.primary = ass_color(field, style.primary);
				}
				else if (iw3_text_ieq(name, iw3_cs("OutlineColour")))
				{
					style.outline_color = ass_color(field, style.outline_color);
				}
				else if (iw3_text_ieq(name, iw3_cs("Bold")))
				{
					style.bold = ass_bool(field);
				}
				else if (iw3_text_ieq(name, iw3_cs("Italic")))
				{
					style.italic = ass_bool(field);
				}
				else if (iw3_text_ieq(name, iw3_cs("Outline")))
				{
					const double ol = subtitle_to_double(field, 1.0);
					style.outline = ol > 0.0 ? ol : 0.0;
				}
				else if (iw3_text_ieq(name, iw3_cs("Alignment")))
				{
					const int32_t a = subtitle_to_int(field, 2);
					if (legacy && a >= 1 && a <= 11)
					{
						style.alignment = legacy_alignment(a);
					}
					else if (!legacy && a >= 1 && a <= 9)
					{
						style.alignment = a;
					}
				}
				else if (iw3_text_ieq(name, iw3_cs("MarginL")))
				{
					style.margin_l = subtitle_to_int(field, 10);
				}
				else if (iw3_text_ieq(name, iw3_cs("MarginR")))
				{
					style.margin_r = subtitle_to_int(field, 10);
				}
				else if (iw3_text_ieq(name, iw3_cs("MarginV")))
				{
					style.margin_v = subtitle_to_int(field, 10);
				}
			}

			iw3_subtitle_style* dst = (iw3_subtitle_style*)iw3_array_push(&out->styles);
			if (dst != NULL)
			{
				*dst = style;
			}
		}
	}
}

iw3_ass_event_fields iw3_split_ass_event(dd_string ass)
{
	iw3_ass_event_fields result;
	memset(&result, 0, sizeof(result));

	dd_string fields[9];
	const size_t count = split_fields(ass, ',', fields, 9);
	if (count < 9)
	{
		result.text = ass;
		return result;
	}

	result.style = txt_str_trim(fields[2]);
	result.margin_l = subtitle_to_int(fields[4], 0);
	result.margin_r = subtitle_to_int(fields[5], 0);
	result.margin_v = subtitle_to_int(fields[6], 0);
	result.text = fields[8];
	return result;
}

/* ---- Dialogue text & runs ------------------------------------------------------------------------------------ */

void iw3_subtitle_text_init(iw3_subtitle_text* text)
{
	LD_CHECK(text != NULL);
	memset(text, 0, sizeof(*text));
	iw3_array_init(&text->runs, sizeof(iw3_subtitle_run));
	text->font = iw3_intern(iw3_cs("Arial"));
	text->size = 16.0;
	text->outline = 1.0;
	text->outline_color = 0xFF000000u;
	text->alignment = 2;
	text->margin_l = 10;
	text->margin_r = 10;
	text->margin_v = 10;
}

void iw3_subtitle_text_free(iw3_subtitle_text* text)
{
	if (text != NULL)
	{
		iw3_array_free(&text->runs);
	}
}

dd_status iw3_subtitle_text_copy(iw3_subtitle_text* dst, const iw3_subtitle_text* src)
{
	LD_CHECK(dst != NULL);
	LD_CHECK(src != NULL);
	if (dst->runs.stride == 0)
	{
		iw3_array_init(&dst->runs, sizeof(iw3_subtitle_run));
	}
	const dd_status st = iw3_array_copy(&dst->runs, &src->runs);
	if (st == DD_OK)
	{
		dst->font = src->font;
		dst->size = src->size;
		dst->outline = src->outline;
		dst->outline_color = src->outline_color;
		dst->alignment = src->alignment;
		dst->margin_l = src->margin_l;
		dst->margin_r = src->margin_r;
		dst->margin_v = src->margin_v;
		dst->has_position = src->has_position;
		dst->position = src->position;
	}
	return st;
}

dd_string iw3_subtitle_text_plain(const iw3_subtitle_text* text, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return iw3_string_empty();
	}
	out.p[0] = '\0';
	if (text == NULL)
	{
		return iw3_string_empty();
	}
	dd_string res = iw3_text_copy(out, iw3_string_empty());
	for (size_t i = 0; i < text->runs.count; ++i)
	{
		const iw3_subtitle_run* r = (const iw3_subtitle_run*)iw3_array_at(&text->runs, i);
		res = iw3_text_append(out, r->text);
	}
	return res;
}

static void flush_run(iw3_subtitle_text* result, const iw3_subtitle_run* current, const iw3_array* buf)
{
	if (buf->count == 0)
	{
		return;
	}
	const dd_string part = dd_string_make((const uint8_t*)buf->p, buf->count);
	if (result->runs.count > 0)
	{
		iw3_subtitle_run* last = (iw3_subtitle_run*)iw3_array_last(&result->runs);
		if (last->bold == current->bold && last->italic == current->italic && last->color == current->color)
		{
			const size_t total = last->text.len + part.len;
			const dd_allocator* alloc = iw3_alloc();
			uint8_t* combined = (uint8_t*)alloc->alloc(alloc->ctx, total);
			if (combined != NULL)
			{
				memcpy(combined, last->text.p, last->text.len);
				memcpy(combined + last->text.len, part.p, part.len);
				last->text = iw3_intern(dd_string_make((const uint8_t*)combined, total));
				alloc->free(alloc->ctx, combined, total);
			}
			return;
		}
	}

	iw3_subtitle_run* added = (iw3_subtitle_run*)iw3_array_push(&result->runs);
	if (added != NULL)
	{
		*added = *current;
		added->text = iw3_intern(part);
	}
}

static void apply_override(iw3_subtitle_text* result, iw3_subtitle_run* current, const iw3_subtitle_style* style,
                           bool* drawing, dd_string tag)
{
	if (dd_starts(tag, "pos("))
	{
		tag.p += 4;
		tag.len -= 4u;
		const uint8_t* close_p = (const uint8_t*)memchr(tag.p, ')', tag.len);
		const size_t inner_len = close_p != NULL ? (size_t)(close_p - tag.p) : tag.len;
		dd_string args[2];
		if (split_fields(dd_string_make((const uint8_t*)tag.p, inner_len), ',', args, 2) == 2u)
		{
			result->has_position = true;
			result->position.x = subtitle_to_double(args[0], 0.0);
			result->position.y = subtitle_to_double(args[1], 0.0);
		}
	}
	else if (dd_starts(tag, "an"))
	{
		tag.p += 2;
		tag.len -= 2u;
		const int32_t a = subtitle_to_int(tag, 0);
		if (a >= 1 && a <= 9)
		{
			result->alignment = a;
		}
	}
	else if (dd_starts(tag, "1a") || dd_starts(tag, "alpha"))
	{
		const size_t skip = dd_starts(tag, "1a") ? 2u : 5u;
		tag.p += skip;
		tag.len -= skip;
		dd_string digits = txt_str_trim(tag);
		while (digits.len > 0 && (digits.p[digits.len - 1u] == '&' || digits.p[digits.len - 1u] == 'H' ||
		                          digits.p[digits.len - 1u] == 'h'))
		{
			--digits.len;
		}
		if (digits.len >= 2u && digits.p[0] == '&' && (digits.p[1] == 'H' || digits.p[1] == 'h'))
		{
			digits.p += 2;
			digits.len -= 2u;
		}
		uint32_t v = 0;
		if (parse_hex_u32(digits, &v))
		{
			current->color = (current->color & 0x00FFFFFFu) | ((255u - (v & 0xFFu)) << 24u);
		}
	}
	else if (dd_starts(tag, "a"))
	{
		tag.p += 1;
		tag.len -= 1u;
		if (tag.len > 0 && is_ascii_digit(tag.p[0]))
		{
			const int32_t a = subtitle_to_int(tag, 0);
			if (a >= 1 && a <= 11)
			{
				result->alignment = legacy_alignment(a);
			}
		}
	}
	else if (dd_starts(tag, "1c") || dd_starts(tag, "c"))
	{
		const size_t skip = dd_starts(tag, "1c") ? 2u : 1u;
		tag.p += skip;
		tag.len -= skip;
		const uint32_t rgb = ass_color(tag, current->color) & 0x00FFFFFFu;
		current->color = (current->color & 0xFF000000u) | rgb;
	}
	else if (dd_starts(tag, "b"))
	{
		tag.p += 1;
		tag.len -= 1u;
		if (tag.len == 0)
		{
			current->bold = style->bold;
		}
		else if (is_ascii_digit(tag.p[0]))
		{
			current->bold = subtitle_to_int(tag, 0) != 0;
		}
	}
	else if (dd_starts(tag, "i"))
	{
		tag.p += 1;
		tag.len -= 1u;
		if (tag.len == 0)
		{
			current->italic = style->italic;
		}
		else if (is_ascii_digit(tag.p[0]))
		{
			current->italic = subtitle_to_int(tag, 0) != 0;
		}
	}
	else if (dd_starts(tag, "p"))
	{
		tag.p += 1;
		tag.len -= 1u;
		if (tag.len > 0 && is_ascii_digit(tag.p[0]))
		{
			*drawing = subtitle_to_int(tag, 0) != 0;
		}
	}
	else if (dd_starts(tag, "r"))
	{
		current->bold = style->bold;
		current->italic = style->italic;
		current->color = style->primary;
	}
}

void iw3_parse_ass_dialogue(dd_string text, const iw3_subtitle_style* style, iw3_subtitle_text* out)
{
	LD_CHECK(style != NULL);
	LD_CHECK(out != NULL);

	iw3_subtitle_text_free(out);
	iw3_subtitle_text_init(out);
	out->font = style->font;
	out->size = style->size;
	out->outline = style->outline;
	out->outline_color = style->outline_color;
	out->alignment = style->alignment;
	out->margin_l = style->margin_l;
	out->margin_r = style->margin_r;
	out->margin_v = style->margin_v;

	iw3_subtitle_run current;
	memset(&current, 0, sizeof(current));
	current.bold = style->bold;
	current.italic = style->italic;
	current.color = style->primary;
	bool drawing = false;

	iw3_array buf;
	iw3_array_init(&buf, 1);

	for (size_t i = 0; i < text.len;)
	{
		const uint8_t c = text.p[i];
		if (c == '{')
		{
			const uint8_t* close_p = (const uint8_t*)memchr(text.p + i + 1u, '}', text.len - i - 1u);
			if (close_p == NULL)
			{
				if (!drawing)
				{
					(void)iw3_array_append(&buf, dd_view_of(text.p + i, text.len - i));
				}
				break;
			}

			flush_run(out, &current, &buf);
			iw3_array_clear(&buf);

			const size_t close = (size_t)(close_p - text.p);
			const dd_string block = dd_string_make((const uint8_t*)(text.p + i + 1u), close - i - 1u);
			size_t at = 0;

			while (at < block.len)
			{
				const uint8_t* slash_p = (const uint8_t*)memchr(block.p + at, '\\', block.len - at);
				if (slash_p == NULL)
				{
					break;
				}
				const size_t slash = (size_t)(slash_p - block.p);
				size_t end = slash + 1u;
				int32_t depth = 0;

				while (end < block.len && (block.p[end] != '\\' || depth > 0))
				{
					if (block.p[end] == '(')
					{
						++depth;
					}
					else if (block.p[end] == ')')
					{
						--depth;
					}
					++end;
				}

				const dd_string tag = txt_str_trim(
					dd_string_make((const uint8_t*)(block.p + slash + 1u), end - slash - 1u));
				apply_override(out, &current, style, &drawing, tag);
				at = end;
			}

			i = close + 1u;
			continue;
		}

		if (c == '\\' && i + 1u < text.len)
		{
			const uint8_t next = text.p[i + 1u];
			if (next == 'N' || next == 'n')
			{
				if (!drawing)
				{
					uint8_t* ch = (uint8_t*)iw3_array_push(&buf);
					if (ch != NULL)
					{
						*ch = '\n';
					}
				}
				i += 2u;
				continue;
			}
			if (next == 'h')
			{
				if (!drawing)
				{
					const uint8_t nbsp[2] = {0xC2u, 0xA0u};
					(void)iw3_array_append(&buf, dd_view_of(nbsp, 2));
				}
				i += 2u;
				continue;
			}
		}

		if (!drawing)
		{
			uint8_t* ch = (uint8_t*)iw3_array_push(&buf);
			if (ch != NULL)
			{
				*ch = c;
			}
		}
		++i;
	}

	flush_run(out, &current, &buf);
	iw3_array_free(&buf);

	while (out->runs.count > 0)
	{
		iw3_subtitle_run* last = (iw3_subtitle_run*)iw3_array_last(&out->runs);
		size_t len = last->text.len;
		while (len > 0 && (last->text.p[len - 1u] == '\n' || last->text.p[len - 1u] == ' '))
		{
			--len;
		}
		if (len > 0)
		{
			last->text = iw3_intern(dd_string_make((const uint8_t*)last->text.p, len));
			break;
		}
		iw3_array_remove(&out->runs, out->runs.count - 1u);
	}
}

/* ---- Images & Bitmaps ---------------------------------------------------------------------------------------- */

void iw3_subtitle_image_init(iw3_subtitle_image* image)
{
	LD_CHECK(image != NULL);
	memset(image, 0, sizeof(*image));
	iw3_array_init(&image->indices, sizeof(uint8_t));
	iw3_array_init(&image->palette, sizeof(uint32_t));
}

void iw3_subtitle_image_free(iw3_subtitle_image* image)
{
	if (image != NULL)
	{
		iw3_array_free(&image->indices);
		iw3_array_free(&image->palette);
	}
}

dd_status iw3_subtitle_image_copy(iw3_subtitle_image* dst, const iw3_subtitle_image* src)
{
	LD_CHECK(dst != NULL);
	LD_CHECK(src != NULL);
	if (dst->indices.stride == 0)
	{
		iw3_array_init(&dst->indices, sizeof(uint8_t));
	}
	if (dst->palette.stride == 0)
	{
		iw3_array_init(&dst->palette, sizeof(uint32_t));
	}
	dd_status st = iw3_array_copy(&dst->indices, &src->indices);
	if (st == DD_OK)
	{
		st = iw3_array_copy(&dst->palette, &src->palette);
	}
	if (st == DD_OK)
	{
		dst->rect = src->rect;
	}
	return st;
}

iw3_image* iw3_subtitle_image_surface(const iw3_subtitle_image* image)
{
	if (image == NULL)
	{
		return NULL;
	}
	const int32_t w = image->rect.right - image->rect.left;
	const int32_t h = image->rect.bottom - image->rect.top;
	if (w <= 0 || h <= 0 || image->indices.count < (size_t)w * (size_t)h)
	{
		return NULL;
	}

	iw3_image* surface = iw3_image_create(DD_PIXEL_BGRA8, w, h);
	if (surface == NULL)
	{
		return NULL;
	}

	const uint32_t* pal = (const uint32_t*)(const void*)image->palette.p;
	for (int32_t y = 0; y < h; ++y)
	{
		uint8_t* const dst = surface->pixels.pixels + (size_t)y * (size_t)surface->pixels.stride;
		const uint8_t* const src = image->indices.p + (size_t)y * (size_t)w;

		for (int32_t x = 0; x < w; ++x)
		{
			const uint8_t index = src[x];
			const uint32_t c = index < image->palette.count ? pal[index] : 0u;
			uint8_t* const p = dst + (size_t)x * 4u;
			p[0] = (uint8_t)(c & 0xFFu);
			p[1] = (uint8_t)((c >> 8u) & 0xFFu);
			p[2] = (uint8_t)((c >> 16u) & 0xFFu);
			p[3] = (uint8_t)((c >> 24u) & 0xFFu);
		}
	}

	return surface;
}

void iw3_subtitle_bitmap_free(iw3_subtitle_bitmap* bitmap)
{
	if (bitmap != NULL)
	{
		iw3_image_release(bitmap->surface);
		bitmap->surface = NULL;
	}
}

void iw3_subtitle_event_init(iw3_subtitle_event* event)
{
	LD_CHECK(event != NULL);
	memset(event, 0, sizeof(*event));
	iw3_subtitle_text_init(&event->text);
	iw3_array_init(&event->images, sizeof(iw3_subtitle_image));
	iw3_array_init(&event->bitmaps, sizeof(iw3_subtitle_bitmap));
}

void iw3_subtitle_event_free(iw3_subtitle_event* event)
{
	if (event == NULL)
	{
		return;
	}
	iw3_subtitle_text_free(&event->text);
	for (size_t i = 0; i < event->images.count; ++i)
	{
		iw3_subtitle_image* img = (iw3_subtitle_image*)iw3_array_at(&event->images, i);
		iw3_subtitle_image_free(img);
	}
	iw3_array_free(&event->images);
	for (size_t i = 0; i < event->bitmaps.count; ++i)
	{
		iw3_subtitle_bitmap* bmp = (iw3_subtitle_bitmap*)iw3_array_at(&event->bitmaps, i);
		iw3_subtitle_bitmap_free(bmp);
	}
	iw3_array_free(&event->bitmaps);
}

static void clear_event_bitmaps(iw3_subtitle_event* event)
{
	for (size_t i = 0; i < event->bitmaps.count; ++i)
	{
		iw3_subtitle_bitmap* bmp = (iw3_subtitle_bitmap*)iw3_array_at(&event->bitmaps, i);
		iw3_subtitle_bitmap_free(bmp);
	}
	iw3_array_clear(&event->bitmaps);
}

/* ---- Placement & Rasterising --------------------------------------------------------------------------------- */

iw3_rectd iw3_place_subtitle(ld_size video, ld_size script_canvas, iw3_sized block, int32_t alignment, int32_t margin_l,
                             int32_t margin_r, int32_t margin_v, bool has_position, iw3_pointd position)
{
	const double sx = script_canvas.width > 0 ? (double)video.width / (double)script_canvas.width : 1.0;
	const double sy = script_canvas.height > 0 ? (double)video.height / (double)script_canvas.height : 1.0;
	const int32_t clamped_align = iw3_clamp_i32(alignment, 1, 9);
	const int32_t column = (clamped_align - 1) % 3;
	const int32_t row = (clamped_align - 1) / 3;

	double x = 0.0;
	double y = 0.0;

	if (has_position)
	{
		const double px = position.x * sx;
		const double py = position.y * sy;
		x = column == 0 ? px : (column == 1 ? px - block.width / 2.0 : px - block.width);
		y = row == 0 ? py - block.height : (row == 1 ? py - block.height / 2.0 : py);
	}
	else
	{
		const double left = (double)margin_l * sx;
		const double right = (double)video.width - (double)margin_r * sx;
		x = column == 0 ? left : (column == 1 ? (left + right - block.width) / 2.0 : right - block.width);
		y = row == 0 ? (double)video.height - (double)margin_v * sy - block.height
		             : (row == 1 ? ((double)video.height - block.height) / 2.0 : (double)margin_v * sy);
	}

	const double max_x = (double)video.width - block.width;
	const double max_y = (double)video.height - block.height;
	x = iw3_clamp_f64(x, 0.0, max_x > 0.0 ? max_x : 0.0);
	y = iw3_clamp_f64(y, 0.0, max_y > 0.0 ? max_y : 0.0);

	iw3_rectd r;
	r.x = x;
	r.y = y;
	r.width = block.width;
	r.height = block.height;
	return r;
}

static bool rectd_intersects(iw3_rectd a, iw3_rectd b)
{
	return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

void iw3_place_subtitles_on_picture(const iw3_array* shown, ld_size video, ld_rect picture, int32_t clear_above,
                                    double raise, int32_t gap, iw3_array* out_placements)
{
	LD_CHECK(out_placements != NULL);
	iw3_array_clear(out_placements);

	const int32_t pic_w = picture.right - picture.left;
	const int32_t pic_h = picture.bottom - picture.top;
	if (shown == NULL || video.width <= 0 || video.height <= 0 || pic_w <= 0 || pic_h <= 0)
	{
		return;
	}

	typedef struct placed_item
	{
		const iw3_subtitle_bitmap* bitmap;
		iw3_rectd bounds;
		bool lower;
	} placed_item;

	iw3_array layout;
	iw3_array_init(&layout, sizeof(placed_item));
	const double middle = (double)video.height / 2.0;

	for (size_t ei = 0; ei < shown->count; ++ei)
	{
		const iw3_subtitle_event* e = (const iw3_subtitle_event*)iw3_array_at(shown, ei);
		const size_t first = layout.count;

		for (size_t bi = 0; bi < e->bitmaps.count; ++bi)
		{
			const iw3_subtitle_bitmap* b = (const iw3_subtitle_bitmap*)iw3_array_at(&e->bitmaps, bi);
			if (b->surface != NULL)
			{
				placed_item* item = (placed_item*)iw3_array_push(&layout);
				if (item != NULL)
				{
					item->bitmap = b;
					item->bounds = b->bounds;
					item->lower = b->bounds.y + b->bounds.height / 2.0 >= middle;
				}
			}
		}

		for (size_t i = first; i < layout.count; ++i)
		{
			placed_item* p = (placed_item*)iw3_array_at(&layout, i);
			for (int32_t attempt = 0; attempt < 8; ++attempt)
			{
				const placed_item* hit = NULL;
				for (size_t j = 0; j < first; ++j)
				{
					const placed_item* earlier = (const placed_item*)iw3_array_at(&layout, j);
					if (rectd_intersects(earlier->bounds, p->bounds))
					{
						hit = earlier;
						break;
					}
				}
				if (hit == NULL)
				{
					break;
				}
				p->bounds.y = p->lower ? hit->bounds.y - p->bounds.height : hit->bounds.y + hit->bounds.height;
			}
		}
	}

	const double sx = (double)pic_w / (double)video.width;
	const double sy = (double)pic_h / (double)video.height;
	double lift = 0.0;

	if (clear_above > 0 && raise > 0.0)
	{
		double lowest = 0.0;
		for (size_t i = 0; i < layout.count; ++i)
		{
			const placed_item* p = (const placed_item*)iw3_array_at(&layout, i);
			if (p->lower)
			{
				const double bottom = (double)picture.top + (p->bounds.y + p->bounds.height) * sy;
				if (bottom > lowest)
				{
					lowest = bottom;
				}
			}
		}
		const double excess = lowest + (double)gap - (double)clear_above;
		if (excess > 0.0)
		{
			lift = excess * (raise < 1.0 ? raise : 1.0);
		}
	}

	for (size_t i = 0; i < layout.count; ++i)
	{
		const placed_item* p = (const placed_item*)iw3_array_at(&layout, i);
		const double vx = (double)picture.left + p->bounds.x * sx;
		const double vy = (double)picture.top + p->bounds.y * sy - (p->lower ? lift : 0.0);
		const double vw = p->bounds.width * sx;
		const double vh = p->bounds.height * sy;

		iw3_subtitle_placement* pl = (iw3_subtitle_placement*)iw3_array_push(out_placements);
		if (pl != NULL)
		{
			pl->bitmap = p->bitmap;
			pl->bounds.left = (int32_t)llround(vx);
			pl->bounds.top = (int32_t)llround(vy);
			pl->bounds.right = (int32_t)llround(vx + vw);
			pl->bounds.bottom = (int32_t)llround(vy + vh);
		}
	}

	iw3_array_free(&layout);
}

void iw3_render_subtitle_text(const iw3_subtitle_text* text, const iw3_subtitle_script* script, ld_size video,
                              iw3_array* out_bitmaps)
{
	LD_CHECK(out_bitmaps != NULL);
	if (text == NULL || script == NULL || text->runs.count == 0 || video.width <= 0 || video.height <= 0)
	{
		return;
	}

	const double sx = (double)video.width / (double)script->play_res_x;
	const double sy = (double)video.height / (double)script->play_res_y;
	const int32_t column = (iw3_clamp_i32(text->alignment, 1, 9) - 1) % 3;

	iw3_styled_text_spec spec;
	memset(&spec, 0, sizeof(spec));
	spec.runs = (const iw3_subtitle_run*)(const void*)text->runs.p;
	spec.run_count = text->runs.count;
	spec.font_family = text->font;
	spec.font_px = (float)(text->size * sy);
	spec.outline_px = (float)(text->outline * sy > 1.0 ? text->outline * sy : 1.0);
	spec.outline_color = text->outline_color;
	spec.alignment = column;
	spec.wrap_width = iw3_max_i32(1, (int32_t)((double)video.width - (double)(text->margin_l + text->margin_r) * sx));

	iw3_image* surface = iw3_render_styled_text(&spec);
	if (surface == NULL)
	{
		return;
	}

	iw3_sized block;
	block.width = (double)surface->pixels.width;
	block.height = (double)surface->pixels.height;
	ld_size canvas;
	canvas.width = script->play_res_x;
	canvas.height = script->play_res_y;

	iw3_subtitle_bitmap* bmp = (iw3_subtitle_bitmap*)iw3_array_push(out_bitmaps);
	if (bmp != NULL)
	{
		bmp->surface = surface;
		bmp->bounds = iw3_place_subtitle(video, canvas, block, text->alignment, text->margin_l, text->margin_r,
		                                 text->margin_v, text->has_position, text->position);
	}
	else
	{
		iw3_image_release(surface);
	}
}

void iw3_render_subtitle_images(const iw3_array* images, ld_size canvas, ld_size video, iw3_array* out_bitmaps)
{
	LD_CHECK(out_bitmaps != NULL);
	if (images == NULL || video.width <= 0 || video.height <= 0)
	{
		return;
	}

	const ld_size from = (canvas.width > 0 && canvas.height > 0) ? canvas : video;
	const double sx = (double)video.width / (double)from.width;
	const double sy = (double)video.height / (double)from.height;

	for (size_t i = 0; i < images->count; ++i)
	{
		const iw3_subtitle_image* image = (const iw3_subtitle_image*)iw3_array_at(images, i);
		iw3_image* surface = iw3_subtitle_image_surface(image);
		if (surface != NULL)
		{
			iw3_subtitle_bitmap* bmp = (iw3_subtitle_bitmap*)iw3_array_push(out_bitmaps);
			if (bmp != NULL)
			{
				bmp->surface = surface;
				bmp->bounds.x = (double)image->rect.left * sx;
				bmp->bounds.y = (double)image->rect.top * sy;
				bmp->bounds.width = (double)(image->rect.right - image->rect.left) * sx;
				bmp->bounds.height = (double)(image->rect.bottom - image->rect.top) * sy;
			}
			else
			{
				iw3_image_release(surface);
			}
		}
	}
}

/* ---- Event Store --------------------------------------------------------------------------------------------- */

void iw3_subtitle_events_init(iw3_subtitle_events* se)
{
	LD_CHECK(se != NULL);
	memset(se, 0, sizeof(*se));
	iw3_array_init(&se->events, sizeof(iw3_subtitle_event));
	iw3_subtitle_script_init(&se->script);
	se->next_id = 1u;
}

void iw3_subtitle_events_free(iw3_subtitle_events* se)
{
	if (se == NULL)
	{
		return;
	}
	for (size_t i = 0; i < se->events.count; ++i)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(&se->events, i);
		iw3_subtitle_event_free(e);
	}
	iw3_array_free(&se->events);
	iw3_subtitle_script_free(&se->script);
}

iw3_image* iw3_render_styled_text(const iw3_styled_text_spec* spec)
{
	if (spec == NULL || spec->runs == NULL || spec->run_count == 0)
	{
		return NULL;
	}

	const dd_allocator* alloc = iw3_alloc();
	dd_arena arena;
	dd_arena_init_growable(&arena, alloc, 0);

	size_t total_len = 0;
	for (size_t i = 0; i < spec->run_count; ++i)
	{
		total_len += spec->runs[i].text.len;
	}
	if (total_len == 0)
	{
		dd_arena_free(&arena);
		return NULL;
	}

	uint8_t* combined = (uint8_t*)dd_arena_alloc(&arena, total_len, 1);
	draw_text_run* druns = dd_arena_alloc(&arena, spec->run_count * sizeof(*druns), _Alignof(draw_text_run));
	draw_text_highlight* colours = dd_arena_alloc(&arena, spec->run_count * sizeof(*colours),
	                                              _Alignof(draw_text_highlight));
	if (combined == NULL || druns == NULL || colours == NULL)
	{
		dd_arena_free(&arena);
		return NULL;
	}

	draw_text_host host;
	memset(&host, 0, sizeof host);
	bool owns_native = pf_native_text_host(&host) == DD_OK;
	if (!owns_native)
	{
		host = draw_test_host();
	}

	draw_text_cache_config tcfg = {
		.fonts = 64,
		.entries = 64,
		.arena_bytes = 64u * 1024u,
		.scratch_glyphs = 4096,
		.scratch_lines = 256,
	};
	draw_text_cache* cache = NULL;
	draw_atlas_config acfg = {
		.initial_side = 512,
		.max_side = 1024,
		.colour_max_side = 0,
		.max_glyph_side = 256,
		.entries = 512,
	};
	draw_atlas* atlas = NULL;
	iw3_image* surface = NULL;

	if (draw_text_cache_create(&host, &tcfg, alloc, &cache) == DD_OK &&
	    draw_atlas_create(&host, &acfg, alloc, &atlas) == DD_OK)
	{
		const dd_string family = spec->font_family.len > 0 ? spec->font_family : iw3_cs("Arial");
		const float font_px = spec->font_px > 4.0f ? spec->font_px : 16.0f;
		size_t pos = 0;
		bool runs_ok = true;
		for (size_t i = 0; i < spec->run_count; ++i)
		{
			const iw3_subtitle_run* r = &spec->runs[i];
			if (r->text.len > 0 && r->text.p != NULL)
			{
				memcpy(combined + pos, r->text.p, r->text.len);
			}
			draw_font_desc desc = {
				.family = family,
				.size = font_px,
				.weight = r->bold ? 700 : 400,
				.italic = r->italic,
			};
			draw_font font = 0;
			if (draw_font_make(cache, &desc, &font) != DD_OK)
			{
				runs_ok = false;
				break;
			}
			druns[i].font = font;
			druns[i].begin = (uint32_t)pos;
			druns[i].end = (uint32_t)(pos + r->text.len);
			colours[i] = (draw_text_highlight){.offset = (uint32_t)pos,
			                                   .length = (uint32_t)r->text.len,
			                                   .colour = draw_color_from_color32(r->color)};
			pos += r->text.len;
		}

		const draw_text_style style = spec->alignment == 1 ? DRAW_TEXT_MULTILINE_CENTRE : DRAW_TEXT_MULTILINE;
		const int32_t wrap_w = spec->wrap_width > 0 ? spec->wrap_width : 1280;
		const draw_text_layout* layout = NULL;
		if (runs_ok &&
		    draw_text_layout_build_runs(cache, &arena, (draw_text_run_view){druns, spec->run_count}, style,
		                                dd_string_make(combined, total_len), wrap_w, 0, &layout) == DD_OK &&
		    layout != NULL && layout->extent.width > 0 && layout->extent.height > 0)
		{
			const int32_t pad = spec->outline_px > 0.0f ? (int32_t)ceilf(spec->outline_px) : 0;
			// Centred glyphs are positioned in the wrapping box, not in the cropped bitmap.
			const int32_t origin_x = style == DRAW_TEXT_MULTILINE_CENTRE ? pad - (wrap_w - layout->extent.width) / 2
			                                                             : pad;
			const int32_t w = layout->extent.width + pad * 2;
			const int32_t h = layout->extent.height + pad * 2;
			surface = iw3_image_create(DD_PIXEL_BGRA8, w, h);
			if (surface != NULL)
			{
				memset(surface->pixels.pixels, 0, (size_t)surface->pixels.stride * (size_t)h);
				draw_atlas_frame_begin(atlas);
				draw_list list;
				memset(&list, 0, sizeof list);
				draw_recorder rec = draw_list_begin(&list, &arena);

				if (pad > 0)
				{
					const draw_color outline = draw_color_from_color32(spec->outline_color);
					const int32_t offsets[4][2] = {{-pad, 0}, {pad, 0}, {0, -pad}, {0, pad}};
					for (size_t o = 0; o < 4; ++o)
					{
						draw_list_text(&rec, layout, (ld_point){origin_x + offsets[o][0], pad + offsets[o][1]}, outline,
						               (draw_highlight_view){NULL, 0});
					}
				}

				const draw_color fg = draw_color_from_color32(spec->runs[0].color);
				draw_list_text(&rec, layout, (ld_point){origin_x, pad}, fg,
				               (draw_highlight_view){colours, spec->run_count});

				if (draw_list_end(&rec) == DD_OK)
				{
					draw_frame frame;
					memset(&frame, 0, sizeof frame);
					frame.target = surface->pixels;
					frame.damage = (ld_rect){0, 0, w, h};
					frame.list = &list;
					frame.atlas = atlas;
					if (draw_raster(&frame, &arena, NULL) != DD_OK)
					{
						iw3_image_release(surface);
						surface = NULL;
					}
				}
				else
				{
					iw3_image_release(surface);
					surface = NULL;
				}
			}
		}
	}

	draw_atlas_destroy(atlas, alloc);
	draw_text_cache_destroy(cache, alloc);
	if (owns_native)
	{
		pf_native_text_host_free(&host);
	}
	dd_arena_free(&arena);
	return surface;
}

void iw3_subtitle_events_reset(iw3_subtitle_events* se, const iw3_subtitle_script* script, ld_size video)
{
	LD_CHECK(se != NULL);
	sys_mutex_lock_exclusive(&se->mutex);
	for (size_t i = 0; i < se->events.count; ++i)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(&se->events, i);
		iw3_subtitle_event_free(e);
	}
	iw3_array_clear(&se->events);
	if (script != NULL)
	{
		(void)iw3_subtitle_script_copy(&se->script, script);
	}
	else
	{
		iw3_subtitle_script_free(&se->script);
		iw3_subtitle_script_init(&se->script);
	}
	se->video = video;
	sys_mutex_unlock_exclusive(&se->mutex);
}

static bool same_subtitle_text_plain(const iw3_subtitle_text* a, const iw3_subtitle_text* b)
{
	if (a->runs.count != b->runs.count)
	{
		return false;
	}
	char buf_a[1024];
	char buf_b[1024];
	const dd_string pa = iw3_subtitle_text_plain(a, dd_slice_of((uint8_t*)buf_a, sizeof(buf_a)));
	const dd_string pb = iw3_subtitle_text_plain(b, dd_slice_of((uint8_t*)buf_b, sizeof(buf_b)));
	return dd_string_eq(pa, pb);
}

void iw3_subtitle_events_add(iw3_subtitle_events* se, iw3_subtitle_event* e)
{
	LD_CHECK(se != NULL);
	LD_CHECK(e != NULL);

	sys_mutex_lock_exclusive(&se->mutex);
	e->id = se->next_id++;

	for (size_t i = 0; i < se->events.count; ++i)
	{
		const iw3_subtitle_event* existing = (const iw3_subtitle_event*)iw3_array_at(&se->events, i);
		if (existing->gen == e->gen && fabs(existing->start - e->start) < 1e-6 && existing->has_text == e->has_text &&
		    (!e->has_text || same_subtitle_text_plain(&existing->text, &e->text)) &&
		    existing->images.count == e->images.count)
		{
			iw3_subtitle_event_free(e);
			sys_mutex_unlock_exclusive(&se->mutex);
			return;
		}
	}

	if (e->images.count > 0)
	{
		for (size_t i = 0; i < se->events.count; ++i)
		{
			iw3_subtitle_event* existing = (iw3_subtitle_event*)iw3_array_at(&se->events, i);
			if (existing->images.count == 0)
			{
				continue;
			}
			if (existing->start < e->start && existing->end > e->start)
			{
				existing->end = e->start;
			}
			else if (existing->start > e->start && existing->start < e->end)
			{
				e->end = existing->start;
			}
		}
	}

	size_t lo = 0;
	size_t hi = se->events.count;
	while (lo < hi)
	{
		const size_t mid = lo + (hi - lo) / 2u;
		const iw3_subtitle_event* cur = (const iw3_subtitle_event*)iw3_array_at(&se->events, mid);
		if (cur->start <= e->start)
		{
			lo = mid + 1u;
		}
		else
		{
			hi = mid;
		}
	}

	iw3_subtitle_event* slot = (iw3_subtitle_event*)iw3_array_insert(&se->events, lo);
	if (slot != NULL)
	{
		*slot = *e;
		memset(e, 0, sizeof(*e));
	}
	else
	{
		iw3_subtitle_event_free(e);
	}
	sys_mutex_unlock_exclusive(&se->mutex);
}

static int32_t cmp_event_start(void* ctx, const void* a, const void* b)
{
	(void)ctx;
	const iw3_subtitle_event* ea = (const iw3_subtitle_event*)a;
	const iw3_subtitle_event* eb = (const iw3_subtitle_event*)b;
	if (ea->start < eb->start)
	{
		return -1;
	}
	if (ea->start > eb->start)
	{
		return 1;
	}
	return 0;
}

void iw3_subtitle_events_add_all(iw3_subtitle_events* se, iw3_array* events)
{
	LD_CHECK(se != NULL);
	LD_CHECK(events != NULL);

	sys_mutex_lock_exclusive(&se->mutex);
	for (size_t i = 0; i < events->count; ++i)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(events, i);
		e->id = se->next_id++;
		iw3_subtitle_event* dst = (iw3_subtitle_event*)iw3_array_push(&se->events);
		if (dst != NULL)
		{
			*dst = *e;
		}
		else
		{
			iw3_subtitle_event_free(e);
		}
	}
	iw3_array_clear(events);
	(void)iw3_array_sort(&se->events, cmp_event_start, NULL);
	sys_mutex_unlock_exclusive(&se->mutex);
}

void iw3_subtitle_events_drop_older_than(iw3_subtitle_events* se, int32_t gen)
{
	LD_CHECK(se != NULL);
	sys_mutex_lock_exclusive(&se->mutex);
	size_t i = 0;
	while (i < se->events.count)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(&se->events, i);
		if (e->gen != 0 && e->gen < gen)
		{
			iw3_subtitle_event_free(e);
			iw3_array_remove(&se->events, i);
		}
		else
		{
			++i;
		}
	}
	sys_mutex_unlock_exclusive(&se->mutex);
}

void iw3_subtitle_events_set_layout(iw3_subtitle_events* se, ld_size video)
{
	LD_CHECK(se != NULL);
	sys_mutex_lock_exclusive(&se->mutex);
	if (se->video.width == video.width && se->video.height == video.height)
	{
		sys_mutex_unlock_exclusive(&se->mutex);
		return;
	}
	se->video = video;
	for (size_t i = 0; i < se->events.count; ++i)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(&se->events, i);
		clear_event_bitmaps(e);
	}
	sys_mutex_unlock_exclusive(&se->mutex);
}

ld_size iw3_subtitle_events_layout(iw3_subtitle_events* se)
{
	LD_CHECK(se != NULL);
	sys_mutex_lock_shared(&se->mutex);
	const ld_size v = se->video;
	sys_mutex_unlock_shared(&se->mutex);
	return v;
}

void iw3_subtitle_events_end_open(iw3_subtitle_events* se, double t)
{
	LD_CHECK(se != NULL);
	sys_mutex_lock_exclusive(&se->mutex);
	for (size_t i = 0; i < se->events.count; ++i)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(&se->events, i);
		if (e->images.count > 0 && e->start < t && e->end > t)
		{
			e->end = t;
		}
	}
	sys_mutex_unlock_exclusive(&se->mutex);
}

void iw3_subtitle_events_prepare(iw3_subtitle_events* se, double pos)
{
	LD_CHECK(se != NULL);
	const double ahead = 8.0;
	const double behind = 2.0;

	typedef struct prep_work
	{
		uint64_t id;
		bool has_text;
		iw3_subtitle_text text;
		iw3_array images;
		ld_size canvas;
		iw3_array bitmaps;
	} prep_work;

	iw3_array todo;
	iw3_array_init(&todo, sizeof(prep_work));
	iw3_subtitle_script script;
	iw3_subtitle_script_init(&script);
	ld_size video;
	memset(&video, 0, sizeof(video));

	sys_mutex_lock_exclusive(&se->mutex);
	(void)iw3_subtitle_script_copy(&script, &se->script);
	video = se->video;

	size_t i = 0;
	while (i < se->events.count)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(&se->events, i);
		const bool near = e->start <= pos + ahead && e->end >= pos - behind;

		if (!near)
		{
			clear_event_bitmaps(e);
		}
		else if (e->bitmaps.count == 0)
		{
			prep_work* w = (prep_work*)iw3_array_push(&todo);
			if (w != NULL)
			{
				w->id = e->id;
				w->has_text = e->has_text;
				iw3_subtitle_text_init(&w->text);
				if (e->has_text)
				{
					(void)iw3_subtitle_text_copy(&w->text, &e->text);
				}
				iw3_array_init(&w->images, sizeof(iw3_subtitle_image));
				for (size_t j = 0; j < e->images.count; ++j)
				{
					iw3_subtitle_image* dst_img = (iw3_subtitle_image*)iw3_array_push(&w->images);
					if (dst_img != NULL)
					{
						iw3_subtitle_image_init(dst_img);
						(void)iw3_subtitle_image_copy(dst_img, (const iw3_subtitle_image*)iw3_array_at(&e->images, j));
					}
				}
				w->canvas = e->canvas;
				iw3_array_init(&w->bitmaps, sizeof(iw3_subtitle_bitmap));
			}
		}

		if (e->gen != 0 && e->end < pos - 60.0)
		{
			iw3_subtitle_event_free(e);
			iw3_array_remove(&se->events, i);
		}
		else
		{
			++i;
		}
	}
	sys_mutex_unlock_exclusive(&se->mutex);

	if (todo.count > 0)
	{
		for (size_t k = 0; k < todo.count; ++k)
		{
			prep_work* w = (prep_work*)iw3_array_at(&todo, k);
			if (w->has_text)
			{
				iw3_render_subtitle_text(&w->text, &script, video, &w->bitmaps);
			}
			else
			{
				iw3_render_subtitle_images(&w->images, w->canvas, video, &w->bitmaps);
			}
		}

		sys_mutex_lock_exclusive(&se->mutex);
		if (se->video.width == video.width && se->video.height == video.height)
		{
			for (size_t k = 0; k < todo.count; ++k)
			{
				prep_work* w = (prep_work*)iw3_array_at(&todo, k);
				for (size_t ei = 0; ei < se->events.count; ++ei)
				{
					iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(&se->events, ei);
					if (e->id == w->id && e->bitmaps.count == 0)
					{
						e->bitmaps = w->bitmaps;
						iw3_array_init(&w->bitmaps, sizeof(iw3_subtitle_bitmap));
						break;
					}
				}
			}
		}
		sys_mutex_unlock_exclusive(&se->mutex);
	}

	for (size_t k = 0; k < todo.count; ++k)
	{
		prep_work* w = (prep_work*)iw3_array_at(&todo, k);
		iw3_subtitle_text_free(&w->text);
		for (size_t j = 0; j < w->images.count; ++j)
		{
			iw3_subtitle_image_free((iw3_subtitle_image*)iw3_array_at(&w->images, j));
		}
		iw3_array_free(&w->images);
		for (size_t j = 0; j < w->bitmaps.count; ++j)
		{
			iw3_subtitle_bitmap_free((iw3_subtitle_bitmap*)iw3_array_at(&w->bitmaps, j));
		}
		iw3_array_free(&w->bitmaps);
	}
	iw3_array_free(&todo);
	iw3_subtitle_script_free(&script);
}

void iw3_subtitle_events_at(iw3_subtitle_events* se, double pos, int32_t gen, bool forced_only, iw3_array* out_shown)
{
	LD_CHECK(se != NULL);
	LD_CHECK(out_shown != NULL);
	iw3_array_clear(out_shown);

	sys_mutex_lock_shared(&se->mutex);
	for (size_t i = 0; i < se->events.count; ++i)
	{
		const iw3_subtitle_event* e = (const iw3_subtitle_event*)iw3_array_at(&se->events, i);
		if (e->start > pos)
		{
			break;
		}
		if (pos >= e->end || e->bitmaps.count == 0)
		{
			continue;
		}
		if (e->gen != 0 && e->gen != gen)
		{
			continue;
		}
		if (forced_only && !e->forced)
		{
			continue;
		}

		iw3_subtitle_event* shown = (iw3_subtitle_event*)iw3_array_push(out_shown);
		if (shown != NULL)
		{
			iw3_subtitle_event_init(shown);
			shown->start = e->start;
			shown->end = e->end;
			shown->id = e->id;
			shown->forced = e->forced;
			for (size_t bi = 0; bi < e->bitmaps.count; ++bi)
			{
				const iw3_subtitle_bitmap* src_b = (const iw3_subtitle_bitmap*)iw3_array_at(&e->bitmaps, bi);
				iw3_subtitle_bitmap* dst_b = (iw3_subtitle_bitmap*)iw3_array_push(&shown->bitmaps);
				if (dst_b != NULL)
				{
					dst_b->surface = iw3_image_retain(src_b->surface);
					dst_b->bounds = src_b->bounds;
				}
			}
		}
	}
	sys_mutex_unlock_shared(&se->mutex);
}

static uint64_t combine_shown_key(uint64_t key, uint64_t id)
{
	return (key * UINT64_C(0x100000001B3)) ^ id;
}

uint64_t iw3_subtitle_events_shown_key(iw3_subtitle_events* se, double pos, int32_t gen, bool forced_only)
{
	LD_CHECK(se != NULL);
	uint64_t key = 0;
	sys_mutex_lock_shared(&se->mutex);
	for (size_t i = 0; i < se->events.count; ++i)
	{
		const iw3_subtitle_event* e = (const iw3_subtitle_event*)iw3_array_at(&se->events, i);
		if (e->start > pos)
		{
			break;
		}
		if (pos >= e->end || e->bitmaps.count == 0)
		{
			continue;
		}
		if (e->gen != 0 && e->gen != gen)
		{
			continue;
		}
		if (forced_only && !e->forced)
		{
			continue;
		}
		key = combine_shown_key(key, e->id);
	}
	sys_mutex_unlock_shared(&se->mutex);
	return key;
}

uint64_t iw3_subtitle_shown_key(const iw3_array* shown)
{
	uint64_t key = 0;
	if (shown != NULL)
	{
		for (size_t i = 0; i < shown->count; ++i)
		{
			const iw3_subtitle_event* e = (const iw3_subtitle_event*)iw3_array_at(shown, i);
			key = combine_shown_key(key, e->id);
		}
	}
	return key;
}

void iw3_end_replaced_pictures(iw3_array* events)
{
	LD_CHECK(events != NULL);
	(void)iw3_array_sort(events, cmp_event_start, NULL);

	iw3_subtitle_event* on_show = NULL;
	for (size_t i = 0; i < events->count; ++i)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(events, i);
		if (e->has_text)
		{
			continue;
		}
		if (on_show != NULL && on_show->end > e->start)
		{
			on_show->end = e->start;
		}
		on_show = e->images.count == 0 ? NULL : e;
	}

	size_t i = 0;
	while (i < events->count)
	{
		iw3_subtitle_event* e = (iw3_subtitle_event*)iw3_array_at(events, i);
		if (!e->has_text && e->images.count == 0)
		{
			iw3_subtitle_event_free(e);
			iw3_array_remove(events, i);
		}
		else
		{
			++i;
		}
	}
}

size_t iw3_subtitle_events_size(iw3_subtitle_events* se)
{
	LD_CHECK(se != NULL);
	sys_mutex_lock_shared(&se->mutex);
	const size_t n = se->events.count;
	sys_mutex_unlock_shared(&se->mutex);
	return n;
}

/* ---- Languages & Sidecars ------------------------------------------------------------------------------------ */

typedef struct language_names
{
	const char* iso1;
	const char* iso2b;
	const char* iso2t;
	const char* name;
} language_names;

static const language_names g_languages[] = {
	{"en", "eng", "eng", "English"},    {"de", "ger", "deu", "German"},     {"fr", "fre", "fra", "French"},
	{"es", "spa", "spa", "Spanish"},    {"it", "ita", "ita", "Italian"},    {"pt", "por", "por", "Portuguese"},
	{"nl", "dut", "nld", "Dutch"},      {"sv", "swe", "swe", "Swedish"},    {"da", "dan", "dan", "Danish"},
	{"no", "nor", "nor", "Norwegian"},  {"nb", "nob", "nob", "Bokmal"},     {"fi", "fin", "fin", "Finnish"},
	{"pl", "pol", "pol", "Polish"},     {"cs", "cze", "ces", "Czech"},      {"sk", "slo", "slk", "Slovak"},
	{"ru", "rus", "rus", "Russian"},    {"uk", "ukr", "ukr", "Ukrainian"},  {"hu", "hun", "hun", "Hungarian"},
	{"tr", "tur", "tur", "Turkish"},    {"el", "gre", "ell", "Greek"},      {"he", "heb", "heb", "Hebrew"},
	{"ar", "ara", "ara", "Arabic"},     {"hi", "hin", "hin", "Hindi"},      {"ja", "jpn", "jpn", "Japanese"},
	{"ko", "kor", "kor", "Korean"},     {"zh", "chi", "zho", "Chinese"},    {"th", "tha", "tha", "Thai"},
	{"vi", "vie", "vie", "Vietnamese"}, {"id", "ind", "ind", "Indonesian"}, {"ms", "may", "msa", "Malay"},
	{"ro", "rum", "ron", "Romanian"},   {"bg", "bul", "bul", "Bulgarian"},  {"hr", "hrv", "hrv", "Croatian"},
	{"sr", "srp", "srp", "Serbian"},    {"sl", "slv", "slv", "Slovenian"},  {"et", "est", "est", "Estonian"},
	{"lv", "lav", "lav", "Latvian"},    {"lt", "lit", "lit", "Lithuanian"}, {"is", "ice", "isl", "Icelandic"},
	{"ca", "cat", "cat", "Catalan"},    {"eu", "baq", "eus", "Basque"},     {"gl", "glg", "glg", "Galician"},
	{"fa", "per", "fas", "Persian"},    {"bn", "ben", "ben", "Bengali"},    {"ta", "tam", "tam", "Tamil"},
};

static dd_string primary_subtag(dd_string s)
{
	s = txt_str_trim(s);
	for (size_t i = 0; i < s.len; ++i)
	{
		if (s.p[i] == '-' || s.p[i] == '_')
		{
			return dd_string_make((const uint8_t*)s.p, i);
		}
	}
	return s;
}

static const language_names* find_language(dd_string s)
{
	const dd_string code = primary_subtag(s);
	if (code.len == 0)
	{
		return NULL;
	}
	const size_t count = sizeof(g_languages) / sizeof(g_languages[0]);
	for (size_t i = 0; i < count; ++i)
	{
		const language_names* l = &g_languages[i];
		if (iw3_text_ieq(code, iw3_cs(l->iso1)) || iw3_text_ieq(code, iw3_cs(l->iso2b)) ||
		    iw3_text_ieq(code, iw3_cs(l->iso2t)) || iw3_text_ieq(code, iw3_cs(l->name)))
		{
			return l;
		}
	}
	return NULL;
}

bool iw3_same_language(dd_string a, dd_string b)
{
	const language_names* la = find_language(a);
	const language_names* lb = find_language(b);
	if (la != NULL && lb != NULL)
	{
		return la == lb;
	}
	const dd_string pa = primary_subtag(a);
	return pa.len > 0 && iw3_text_ieq(pa, primary_subtag(b));
}

bool iw3_is_language_word(dd_string word)
{
	return find_language(word) != NULL;
}

static bool is_subtitle_word(dd_string word)
{
	return iw3_text_ieq(word, iw3_cs("forced")) || iw3_text_ieq(word, iw3_cs("sdh")) ||
	       iw3_text_ieq(word, iw3_cs("cc")) || find_language(word) != NULL;
}

static bool is_text_subtitle_ext(dd_string extension)
{
	if (extension.len > 0 && extension.p[0] == '.')
	{
		extension.p += 1;
		extension.len -= 1;
	}
	static const char* const exts[] = {"srt", "vtt", "ass", "ssa", "smi", "mpl2", "sub"};
	for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i)
	{
		if (iw3_text_ieq(extension, iw3_cs(exts[i])))
		{
			return true;
		}
	}
	return false;
}

bool iw3_is_subtitle_extension(dd_string extension)
{
	if (extension.len > 0 && extension.p[0] == '.')
	{
		extension.p += 1;
		extension.len -= 1;
	}
	static const char* const exts[] = {"srt", "vtt", "ass", "ssa", "smi", "sub", "idx", "sup", "mpl2"};
	for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i)
	{
		if (iw3_text_ieq(extension, iw3_cs(exts[i])))
		{
			return true;
		}
	}
	return false;
}

dd_string iw3_language_name(dd_string language, dd_slice_u8 out)
{
	const dd_string text = txt_str_trim(language);
	if (text.len == 0 || iw3_text_ieq(text, iw3_cs("und")))
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const language_names* found = find_language(text);
	if (found != NULL)
	{
		return iw3_text_copy(out, iw3_cs(found->name));
	}
	return iw3_text_copy(out, text);
}

dd_string iw3_subtitle_file_name(const iw3_subtitle_offer* file, dd_slice_u8 out)
{
	if (file == NULL)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	char lang_buf[128];
	dd_string name = iw3_language_name(file->language, dd_slice_of(lang_buf, sizeof(lang_buf)));
	if (file->forced)
	{
		name = iw3_text_append(dd_slice_of(lang_buf, sizeof(lang_buf)),
		                       name.len == 0 ? iw3_cs("Forced") : iw3_cs(", forced"));
	}
	const dd_string file_name = sys_path_file_name(file->choice.sidecar);
	if (name.len == 0)
	{
		return iw3_text_copy(out, file_name);
	}
	(void)iw3_text_copy(out, name);
	(void)iw3_text_append(out, iw3_cs(" \xC2\xB7 "));
	return iw3_text_append(out, file_name);
}

static dd_string strip_ext(dd_string name)
{
	const dd_string ext = sys_path_extension(name);
	return dd_string_make((const uint8_t*)name.p, name.len - ext.len);
}

iw3_sidecar_subtitle_name iw3_read_sidecar_subtitle_name(dd_string sidecar_name, dd_string video_name)
{
	iw3_sidecar_subtitle_name result;
	memset(&result, 0, sizeof(result));

	const dd_string stem = strip_ext(sidecar_name);
	const dd_string video_stem = strip_ext(video_name);
	if (stem.len < video_stem.len || !iw3_text_ieq(dd_string_make((const uint8_t*)stem.p, video_stem.len), video_stem))
	{
		return result;
	}

	const dd_string rest = dd_string_make((const uint8_t*)(stem.p + video_stem.len), stem.len - video_stem.len);
	size_t pos = 0;
	while (pos < rest.len)
	{
		while (pos < rest.len && (rest.p[pos] == '.' || rest.p[pos] == ' ' || rest.p[pos] == '_'))
		{
			++pos;
		}
		if (pos >= rest.len)
		{
			break;
		}
		size_t end = pos;
		while (end < rest.len && rest.p[end] != '.' && rest.p[end] != ' ' && rest.p[end] != '_')
		{
			++end;
		}
		const dd_string word = dd_string_make((const uint8_t*)(rest.p + pos), end - pos);
		if (iw3_text_ieq(word, iw3_cs("forced")))
		{
			result.forced = true;
		}
		else if (result.language.len == 0 && find_language(word) != NULL)
		{
			result.language = word;
		}
		pos = end;
	}

	return result;
}

static bool pick_offer(const iw3_array* offers, dd_string language, bool forced, iw3_subtitle_choice* out)
{
	for (size_t i = 0; i < offers->count; ++i)
	{
		const iw3_subtitle_offer* o = (const iw3_subtitle_offer*)iw3_array_at(offers, i);
		if (o->forced == forced && iw3_same_language(o->language, language))
		{
			*out = o->choice;
			return true;
		}
	}
	return false;
}

iw3_subtitle_choice iw3_choose_subtitles(const iw3_array* offers, iw3_subtitle_mode mode, dd_string preferred_language,
                                         dd_string audio_language)
{
	if (offers == NULL)
	{
		return iw3_subtitle_choice_none();
	}

	const dd_string pref = preferred_language.len > 0 ? preferred_language : iw3_cs("en");
	const dd_string spoken = txt_str_trim(audio_language);
	const bool speech_is_foreign = spoken.len > 0 && !iw3_text_ieq(spoken, iw3_cs("und")) &&
	                               !iw3_same_language(spoken, pref);
	const bool wanted = (mode == IW3_SUBTITLE_MODE_ALWAYS) || (mode == IW3_SUBTITLE_MODE_FOREIGN && speech_is_foreign);

	iw3_subtitle_choice picked;
	if (wanted)
	{
		if (pick_offer(offers, pref, false, &picked))
		{
			return picked;
		}
		if (offers->count == 1u)
		{
			const iw3_subtitle_offer* first = (const iw3_subtitle_offer*)iw3_array_at(offers, 0);
			if (first->language.len == 0 && !first->forced)
			{
				return first->choice;
			}
		}
	}

	if (pick_offer(offers, pref, true, &picked))
	{
		return picked;
	}

	return iw3_subtitle_choice_none();
}

void iw3_sidecar_subtitle_offers(dd_string video_path, dd_string sidecars, iw3_array* out_offers)
{
	LD_CHECK(out_offers != NULL);
	if (sidecars.len == 0)
	{
		return;
	}

	const dd_string video_name = sys_path_file_name(video_path);
	const dd_string video_folder = sys_path_folder(video_path);

	dd_string parts[128];
	size_t count = 0;
	for (size_t pos = 0; pos < sidecars.len;)
	{
		if (txt_str_is_separator(sidecars.p[pos]))
		{
			++pos;
			continue;
		}
		if (count == sizeof parts / sizeof parts[0])
		{
			iw3_log(iw3_cs("Subtitles"), iw3_cs("Too many sidecar names; ignoring the rest"));
			break;
		}
		const size_t start = pos++;
		while (pos < sidecars.len && !txt_str_is_separator(sidecars.p[pos]))
		{
			++pos;
		}
		parts[count++] = dd_string_make(sidecars.p + start, pos - start);
	}

	for (size_t i = 0; i < count; ++i)
	{
		const dd_string name = parts[i];
		const dd_string ext = sys_path_extension(name);
		if (!iw3_is_subtitle_extension(ext))
		{
			continue;
		}

		if (iw3_text_ieq(ext, iw3_cs(".sub")))
		{
			char idx_buf[IW3_NAME_CAP];
			const dd_string stem = dd_string_make((const uint8_t*)name.p, name.len - ext.len);
			dd_string idx_name = iw3_text_copy(dd_slice_of((uint8_t*)idx_buf, sizeof(idx_buf)), stem);
			idx_name = iw3_text_append(dd_slice_of((uint8_t*)idx_buf, sizeof(idx_buf)), iw3_cs(".idx"));

			bool has_idx = false;
			for (size_t j = 0; j < count; ++j)
			{
				if (iw3_text_ieq(parts[j], idx_name))
				{
					has_idx = true;
					break;
				}
			}
			if (has_idx)
			{
				continue;
			}
		}

		const iw3_sidecar_subtitle_name read = iw3_read_sidecar_subtitle_name(name, video_name);
		char path_buf[IW3_PATH_CAP];
		dd_string full_path = iw3_path_combine(video_folder, name, dd_slice_of((uint8_t*)path_buf, sizeof(path_buf)));
		if (full_path.len == 0)
		{
			full_path = name;
		}

		iw3_subtitle_offer* offer = (iw3_subtitle_offer*)iw3_array_push(out_offers);
		if (offer != NULL)
		{
			memset(offer, 0, sizeof(*offer));
			offer->choice.stream = -1;
			offer->choice.sidecar = iw3_intern(full_path);
			offer->language = iw3_intern(read.language);
			offer->forced = read.forced;
			offer->title = iw3_intern(name);
		}
	}
}

static int32_t cmp_offer_name(void* ctx, const void* a, const void* b)
{
	(void)ctx;
	const iw3_subtitle_offer* oa = (const iw3_subtitle_offer*)a;
	const iw3_subtitle_offer* ob = (const iw3_subtitle_offer*)b;
	return txt_natural_cmp(sys_path_file_name(oa->choice.sidecar), sys_path_file_name(ob->choice.sidecar));
}

void iw3_subtitle_files(dd_string video_path, dd_view_string names, iw3_array* out_offers)
{
	LD_CHECK(out_offers != NULL);
	iw3_array_clear(out_offers);

	const dd_string video_name = sys_path_file_name(video_path);
	const dd_string video_stem = strip_ext(video_name);
	const dd_string video_folder = sys_path_folder(video_path);

	iw3_array owners;
	iw3_array_init(&owners, sizeof(dd_string));
	for (size_t i = 0; i < names.len; ++i)
	{
		const dd_string fname = sys_path_file_name(names.p[i]);
		const iw3_item_kind kind = iw3_classify(fname, false);
		if (kind == IW3_ITEM_IMAGE || kind == IW3_ITEM_VIDEO)
		{
			dd_string* owner = (dd_string*)iw3_array_push(&owners);
			if (owner != NULL)
			{
				*owner = strip_ext(fname);
			}
		}
	}

	for (size_t i = 0; i < names.len; ++i)
	{
		const dd_string fname = sys_path_file_name(names.p[i]);
		const dd_string ext = sys_path_extension(fname);
		if (!iw3_is_subtitle_extension(ext))
		{
			continue;
		}

		const dd_string full_stem = strip_ext(fname);
		if (iw3_text_ieq(ext, iw3_cs(".sub")))
		{
			char idx_buf[IW3_NAME_CAP];
			(void)iw3_text_copy(dd_slice_of(idx_buf, sizeof(idx_buf)), full_stem);
			const dd_string idx_name = iw3_text_append(dd_slice_of(idx_buf, sizeof(idx_buf)), iw3_cs(".idx"));
			bool has_idx = false;
			for (size_t j = 0; j < names.len; ++j)
			{
				if (iw3_text_ieq(sys_path_file_name(names.p[j]), idx_name))
				{
					has_idx = true;
					break;
				}
			}
			if (has_idx)
			{
				continue;
			}
		}

		dd_string stem = full_stem;
		bool belongs = iw3_text_ieq(stem, video_stem);

		for (int32_t words = 0; words < 2 && !belongs; ++words)
		{
			bool is_owned = false;
			for (size_t oi = 0; oi < owners.count; ++oi)
			{
				const dd_string* ow = (const dd_string*)iw3_array_at(&owners, oi);
				if (iw3_text_ieq(*ow, stem))
				{
					is_owned = true;
					break;
				}
			}
			if (is_owned)
			{
				break;
			}

			size_t dot = SIZE_MAX;
			for (size_t k = stem.len; k > 0; --k)
			{
				if (stem.p[k - 1u] == '.')
				{
					dot = k - 1u;
					break;
				}
			}
			if (dot == SIZE_MAX ||
			    !is_subtitle_word(dd_string_make((const uint8_t*)(stem.p + dot + 1u), stem.len - dot - 1u)))
			{
				break;
			}
			stem.len = dot;
			belongs = iw3_text_ieq(stem, video_stem);
		}

		if (!belongs)
		{
			continue;
		}

		const iw3_sidecar_subtitle_name parsed = iw3_read_sidecar_subtitle_name(fname, video_name);
		char path_buf[IW3_PATH_CAP];
		dd_string full_path = fname;
		if (video_folder.len > 0)
		{
			const dd_string combined = iw3_path_combine(video_folder, fname,
			                                            dd_slice_of((uint8_t*)path_buf, sizeof(path_buf)));
			if (combined.len > 0)
			{
				full_path = combined;
			}
		}

		iw3_subtitle_offer* offer = (iw3_subtitle_offer*)iw3_array_push(out_offers);
		if (offer != NULL)
		{
			memset(offer, 0, sizeof(*offer));
			offer->choice.stream = -1;
			offer->choice.sidecar = iw3_intern(full_path);
			offer->language = iw3_intern(parsed.language);
			offer->forced = parsed.forced;
			offer->title = iw3_intern(fname);
		}
	}

	iw3_array_free(&owners);
	(void)iw3_array_sort(out_offers, cmp_offer_name, NULL);
}

void iw3_subtitle_files_in_folder(dd_string video_path, const iw3_cancel* cancel, uint32_t gen, iw3_array* out_offers)
{
	LD_CHECK(out_offers != NULL);
	iw3_array_clear(out_offers);

	if (cancel != NULL && iw3_cancelled(cancel, gen))
	{
		return;
	}

	const dd_string folder = sys_path_folder(video_path);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384u);
	dd_pack pack;
	memset(&pack, 0, sizeof(pack));
	pack.alloc = iw3_alloc();

	const dd_block* block = NULL;
	const dd_status st = sys_listing_list(folder.len > 0 ? folder : iw3_cs("."), false, &scratch, &pack, &block, NULL);
	if (st == DD_OK && block != NULL)
	{
		if (cancel == NULL || !iw3_cancelled(cancel, gen))
		{
			size_t count = 0;
			const sys_entry* entries = sys_listing_entries(block, &count);
			iw3_array names;
			iw3_array_init(&names, sizeof(dd_string));
			for (size_t i = 0; i < count; ++i)
			{
				if ((entries[i].flags & SYS_STATE_DIRECTORY) == 0)
				{
					dd_string* s = (dd_string*)iw3_array_push(&names);
					if (s != NULL)
					{
						*s = sys_listing_name(block, &entries[i]);
					}
				}
			}
			iw3_subtitle_files(video_path, dd_view_string_make((const dd_string*)names.p, names.count), out_offers);
			iw3_array_free(&names);
		}
		dd_block_free(block, iw3_alloc());
	}
	dd_arena_free(&scratch);
}

/* ---- Plain text cue parsing (SubRip, WebVTT, SubStation, SAMI, MPL2, MicroDVD) ----------------------------- */

static dd_string decode_subtitle_bytes(dd_view_u8 bytes, dd_arena* arena)
{
	if (bytes.len >= 3u && bytes.p[0] == 0xEFu && bytes.p[1] == 0xBBu && bytes.p[2] == 0xBFu)
	{
		return dd_string_make((const uint8_t*)(bytes.p + 3u), bytes.len - 3u);
	}

	const bool little = bytes.len >= 2u && bytes.p[0] == 0xFFu && bytes.p[1] == 0xFEu;
	const bool big = bytes.len >= 2u && bytes.p[0] == 0xFEu && bytes.p[1] == 0xFFu;
	if (little || big)
	{
		const size_t max_utf8 = bytes.len * 2u + 4u;
		dd_slice_u8 buf = dd_arena_bytes(arena, max_utf8);
		if (buf.p == NULL)
		{
			return iw3_string_empty();
		}
		size_t out_len = 0;
		for (size_t i = 2u; i + 1u < bytes.len; i += 2u)
		{
			uint32_t code = little ? ((uint32_t)bytes.p[i] | ((uint32_t)bytes.p[i + 1u] << 8u))
			                       : (((uint32_t)bytes.p[i] << 8u) | (uint32_t)bytes.p[i + 1u]);
			if (code >= 0xD800u && code < 0xDC00u && i + 3u < bytes.len)
			{
				const uint32_t low = little ? ((uint32_t)bytes.p[i + 2u] | ((uint32_t)bytes.p[i + 3u] << 8u))
				                            : (((uint32_t)bytes.p[i + 2u] << 8u) | (uint32_t)bytes.p[i + 3u]);
				if (low >= 0xDC00u && low < 0xE000u)
				{
					code = 0x10000u + ((code - 0xD800u) << 10u) + (low - 0xDC00u);
					i += 2u;
				}
			}
			if (code > 0x10FFFFu || (code >= 0xD800u && code < 0xE000u))
			{
				code = 0xFFFDu;
			}
			out_len += txt_utf8_encode(code, dd_slice_u8_make(buf.p + out_len, buf.len - out_len));
		}
		return dd_string_make(buf.p, out_len);
	}

	const dd_string raw = dd_string_make((const uint8_t*)bytes.p, bytes.len);
	if (txt_utf8_valid(raw))
	{
		return raw;
	}

	static const uint16_t high[32] = {
		0x20AC, 0x81,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
		0x2039, 0x0152, 0x8D,   0x017D, 0x8F,   0x90,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
		0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D,   0x017E, 0x0178,
	};
	dd_slice_u8 buf = dd_arena_bytes(arena, bytes.len * 3u + 1u);
	if (buf.p == NULL)
	{
		return raw;
	}
	size_t out_len = 0;
	for (size_t i = 0; i < bytes.len; ++i)
	{
		const uint8_t c = bytes.p[i];
		const uint32_t cp = c < 0x80u ? c : (c < 0xA0u ? high[c - 0x80u] : c);
		out_len += txt_utf8_encode(cp, dd_slice_u8_make(buf.p + out_len, buf.len - out_len));
	}
	return dd_string_make(buf.p, out_len);
}

static void split_lines(dd_string text, iw3_array* out_lines)
{
	size_t start = 0;
	for (size_t i = 0; i < text.len; ++i)
	{
		if (text.p[i] != '\n' && text.p[i] != '\r')
		{
			continue;
		}
		dd_string* line = (dd_string*)iw3_array_push(out_lines);
		if (line != NULL)
		{
			*line = dd_string_make((const uint8_t*)(text.p + start), i - start);
		}
		if (text.p[i] == '\r' && i + 1u < text.len && text.p[i + 1u] == '\n')
		{
			++i;
		}
		start = i + 1u;
	}
	if (start < text.len)
	{
		dd_string* line = (dd_string*)iw3_array_push(out_lines);
		if (line != NULL)
		{
			*line = dd_string_make((const uint8_t*)(text.p + start), text.len - start);
		}
	}
}

static bool parse_u64_strict(dd_string text, int64_t* out)
{
	if (text.len == 0 || text.len > 12u)
	{
		return false;
	}
	int64_t value = 0;
	for (size_t i = 0; i < text.len; ++i)
	{
		if (!is_ascii_digit(text.p[i]))
		{
			return false;
		}
		value = value * 10 + (int64_t)(text.p[i] - '0');
	}
	*out = value;
	return true;
}

static bool parse_cue_time(dd_string text, int64_t* out)
{
	text = txt_str_trim(text);
	int64_t parts[3] = {0, 0, 0};
	int32_t count = 0;
	size_t i = 0;

	for (;;)
	{
		const size_t begin = i;
		int64_t value = 0;
		while (i < text.len && is_ascii_digit(text.p[i]) && i - begin < 9u)
		{
			value = value * 10 + (int64_t)(text.p[i++] - '0');
		}
		if (i == begin || count == 3)
		{
			return false;
		}
		parts[count++] = value;
		if (i >= text.len || text.p[i] != ':')
		{
			break;
		}
		++i;
	}

	if (count < 2)
	{
		return false;
	}

	int64_t fraction = 0;
	if (i < text.len && (text.p[i] == '.' || text.p[i] == ','))
	{
		const size_t begin = ++i;
		for (int64_t scale = IW3_SUBTITLE_TICKS_PER_SECOND; i < text.len && is_ascii_digit(text.p[i]); ++i)
		{
			scale /= 10;
			fraction += (int64_t)(text.p[i] - '0') * scale;
		}
		if (i == begin)
		{
			return false;
		}
	}

	if (i != text.len)
	{
		return false;
	}

	const int64_t hours = count == 3 ? parts[0] : 0;
	*out = ((hours * 60 + parts[count - 2]) * 60 + parts[count - 1]) * (int64_t)IW3_SUBTITLE_TICKS_PER_SECOND +
	       fraction;
	return true;
}

typedef enum cue_markup
{
	CUE_MARKUP_HTML = 0,
	CUE_MARKUP_SAMI,
	CUE_MARKUP_SUBSTATION,
	CUE_MARKUP_MICRODVD,
	CUE_MARKUP_MPL2
} cue_markup;

static bool drawing_after(dd_string overrides, bool drawing)
{
	size_t at = dd_find_bytes(overrides, 0, "\\p", 2u);
	while (at != SIZE_MAX)
	{
		size_t i = at + 2u;
		int32_t scale = 0;
		bool digits = false;
		for (; i < overrides.len && is_ascii_digit(overrides.p[i]) && scale < 100; ++i)
		{
			digits = true;
			scale = scale * 10 + (int32_t)(overrides.p[i] - '0');
		}
		if (digits)
		{
			drawing = scale > 0;
		}
		at = dd_find_bytes(overrides, at + 2u, "\\p", 2u);
	}
	return drawing;
}

static size_t decode_html_reference(dd_string text, dd_slice_u8 out_utf8, size_t* out_len)
{
	*out_len = 0;
	const size_t end = dd_find_char(text, 0, ';');
	if (end == SIZE_MAX || end < 2u || end > 10u)
	{
		return 0;
	}
	const dd_string name = dd_string_make((const uint8_t*)(text.p + 1u), end - 1u);

	static const struct
	{
		const char* key;
		const char* val;
	} named[] = {
		{"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}, {"lrm", ""}, {"rlm", ""},
	};

	for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); ++i)
	{
		if (iw3_text_ieq(name, iw3_cs(named[i].key)))
		{
			const size_t vlen = strlen(named[i].val);
			if (vlen <= out_utf8.len && vlen > 0)
			{
				memcpy(out_utf8.p, named[i].val, vlen);
			}
			*out_len = vlen <= out_utf8.len ? vlen : 0;
			return end + 1u;
		}
	}

	if (name.p[0] != '#')
	{
		return 0;
	}
	const bool hex = name.len > 1u && (name.p[1] == 'x' || name.p[1] == 'X');
	const dd_string digits = dd_string_make((const uint8_t*)(name.p + (hex ? 2u : 1u)), name.len - (hex ? 2u : 1u));
	if (digits.len == 0)
	{
		return 0;
	}

	uint32_t code = 0;
	for (size_t i = 0; i < digits.len; ++i)
	{
		const uint8_t c = digits.p[i];
		int32_t v = -1;
		if (is_ascii_digit(c))
		{
			v = c - '0';
		}
		else if (hex && c >= 'a' && c <= 'f')
		{
			v = c - 'a' + 10;
		}
		else if (hex && c >= 'A' && c <= 'F')
		{
			v = c - 'A' + 10;
		}
		if (v < 0 || code > 0x10FFFFu)
		{
			return 0;
		}
		code = code * (hex ? 16u : 10u) + (uint32_t)v;
	}

	if (code > 0x10FFFFu || (code >= 0xD800u && code < 0xE000u))
	{
		code = 0xFFFDu;
	}
	*out_len = txt_utf8_encode(code, out_utf8);
	return end + 1u;
}

static dd_string plain_cue_text(dd_string text, cue_markup markup, dd_arena* arena)
{
	const bool html = markup == CUE_MARKUP_HTML || markup == CUE_MARKUP_SAMI;
	const bool bars = markup == CUE_MARKUP_MICRODVD || markup == CUE_MARKUP_MPL2;

	iw3_array buf;
	iw3_array_init(&buf, 1);
	(void)iw3_array_reserve(&buf, text.len);

	bool drawing = false;
	for (size_t i = 0; i < text.len; ++i)
	{
		const uint8_t c = text.p[i];
		if (c == '{' && markup != CUE_MARKUP_MPL2)
		{
			const size_t close = dd_find_char(text, i, '}');
			if (close != SIZE_MAX && (!html || (close > i + 1u && text.p[i + 1u] == '\\')))
			{
				if (markup == CUE_MARKUP_SUBSTATION)
				{
					drawing = drawing_after(dd_string_make((const uint8_t*)(text.p + i + 1u), close - i - 1u), drawing);
				}
				i = close;
				continue;
			}
		}
		if (drawing)
		{
			continue;
		}
		if (markup == CUE_MARKUP_SUBSTATION && c == '\\' && i + 1u < text.len)
		{
			const uint8_t next = text.p[i + 1u];
			if (next == 'N' || next == 'n' || next == 'h')
			{
				uint8_t* dst = (uint8_t*)iw3_array_push(&buf);
				if (dst != NULL)
				{
					*dst = next == 'h' ? ' ' : '\n';
				}
				++i;
				continue;
			}
		}
		if (html && c == '<')
		{
			const size_t close = dd_find_char(text, i, '>');
			if (close != SIZE_MAX)
			{
				const dd_string tag = txt_str_trim(dd_string_make((const uint8_t*)(text.p + i + 1u), close - i - 1u));
				if (iw3_text_ieq(tag, iw3_cs("br")) || iw3_text_ieq(tag, iw3_cs("br/")) ||
				    iw3_text_ieq(tag, iw3_cs("br /")))
				{
					uint8_t* dst = (uint8_t*)iw3_array_push(&buf);
					if (dst != NULL)
					{
						*dst = '\n';
					}
				}
				i = close;
				continue;
			}
		}
		if (html && c == '&')
		{
			uint8_t ref_buf[8];
			size_t ref_len = 0;
			const size_t consumed = decode_html_reference(dd_string_make((const uint8_t*)(text.p + i), text.len - i),
			                                              dd_slice_of(ref_buf, sizeof(ref_buf)), &ref_len);
			if (consumed > 0)
			{
				if (ref_len > 0)
				{
					(void)iw3_array_append(&buf, dd_view_of(ref_buf, ref_len));
				}
				i += consumed - 1u;
				continue;
			}
		}
		if (bars && c == '|')
		{
			uint8_t* dst = (uint8_t*)iw3_array_push(&buf);
			if (dst != NULL)
			{
				*dst = '\n';
			}
			continue;
		}
		if (markup == CUE_MARKUP_SAMI && (c == '\r' || c == '\n' || c == '\t'))
		{
			uint8_t* dst = (uint8_t*)iw3_array_push(&buf);
			if (dst != NULL)
			{
				*dst = ' ';
			}
			continue;
		}
		uint8_t* dst = (uint8_t*)iw3_array_push(&buf);
		if (dst != NULL)
		{
			*dst = c;
		}
	}

	iw3_array lines;
	iw3_array_init(&lines, sizeof(dd_string));
	split_lines(dd_string_make((const uint8_t*)buf.p, buf.count), &lines);

	iw3_array shown;
	iw3_array_init(&shown, 1);

	for (size_t i = 0; i < lines.count; ++i)
	{
		dd_string line = txt_str_trim(*(const dd_string*)iw3_array_at(&lines, i));
		if (bars && line.len > 0 && line.p[0] == '/')
		{
			line = txt_str_trim(dd_string_make((const uint8_t*)(line.p + 1u), line.len - 1u));
		}
		if (line.len == 0)
		{
			continue;
		}
		if (shown.count > 0)
		{
			uint8_t* nl = (uint8_t*)iw3_array_push(&shown);
			if (nl != NULL)
			{
				*nl = '\n';
			}
		}
		for (size_t j = 0; j < line.len; ++j)
		{
			const uint8_t ch = line.p[j];
			if (markup == CUE_MARKUP_SAMI && ch == ' ' && shown.count > 0 && shown.p[shown.count - 1u] == ' ')
			{
				continue;
			}
			uint8_t* dst = (uint8_t*)iw3_array_push(&shown);
			if (dst != NULL)
			{
				*dst = ch;
			}
		}
	}

	dd_string out = iw3_string_empty();
	if (shown.count > 0)
	{
		dd_slice_u8 copy = dd_arena_bytes(arena, shown.count);
		if (copy.p != NULL)
		{
			memcpy(copy.p, shown.p, shown.count);
			out = dd_string_make(copy.p, shown.count);
		}
	}

	iw3_array_free(&shown);
	iw3_array_free(&lines);
	iw3_array_free(&buf);
	return out;
}

static void add_cue_event(iw3_array* events, int64_t start, int64_t end, dd_string text)
{
	if (text.len == 0 || start < 0 || events->count >= IW3_SUBTITLE_MAX_LINES)
	{
		return;
	}
	iw3_media_subtitle_event* ev = (iw3_media_subtitle_event*)iw3_array_push(events);
	if (ev != NULL)
	{
		ev->start = start;
		ev->end = end > start ? end : start + IW3_SUBTITLE_LINE_FALLBACK;
		ev->text = iw3_intern(text);
	}
}

static void read_subrip_cues(dd_string text, iw3_array* events, dd_arena* arena)
{
	iw3_array lines;
	iw3_array_init(&lines, sizeof(dd_string));
	split_lines(text, &lines);

	iw3_array cue;
	iw3_array_init(&cue, 1);

	for (size_t i = 0; i < lines.count; ++i)
	{
		const dd_string line = *(const dd_string*)iw3_array_at(&lines, i);
		const size_t arrow = dd_find_bytes(line, 0, "-->", 3u);
		if (arrow == SIZE_MAX)
		{
			continue;
		}
		int64_t start = 0;
		int64_t end = 0;
		const bool has_start = parse_cue_time(dd_string_make((const uint8_t*)line.p, arrow), &start);
		dd_string after = txt_str_trim(dd_string_make((const uint8_t*)(line.p + arrow + 3u), line.len - arrow - 3u));
		size_t sp = 0;
		while (sp < after.len && after.p[sp] != ' ' && after.p[sp] != '\t')
		{
			++sp;
		}
		const bool has_end = parse_cue_time(dd_string_make((const uint8_t*)after.p, sp), &end);

		iw3_array_clear(&cue);
		size_t next = i + 1u;
		for (; next < lines.count; ++next)
		{
			const dd_string nl = *(const dd_string*)iw3_array_at(&lines, next);
			if (txt_str_trim(nl).len == 0)
			{
				break;
			}
			int64_t dummy = 0;
			if (next + 1u < lines.count && parse_u64_strict(txt_str_trim(nl), &dummy) &&
			    dd_find_bytes(*(const dd_string*)iw3_array_at(&lines, next + 1u), 0, "-->", 3u) != SIZE_MAX)
			{
				break;
			}
			if (cue.count > 0)
			{
				uint8_t* ch = (uint8_t*)iw3_array_push(&cue);
				if (ch != NULL)
				{
					*ch = '\n';
				}
			}
			(void)iw3_array_append(&cue, dd_view_of(nl.p, nl.len));
		}
		i = next - 1u;
		if (has_start && has_end)
		{
			add_cue_event(events, start, end,
			              plain_cue_text(dd_string_make((const uint8_t*)cue.p, cue.count), CUE_MARKUP_HTML, arena));
		}
	}

	iw3_array_free(&cue);
	iw3_array_free(&lines);
}

static bool is_vtt_block(dd_string line, const char* kind)
{
	const size_t klen = strlen(kind);
	if (line.len < klen || memcmp(line.p, kind, klen) != 0)
	{
		return false;
	}
	return line.len == klen || is_ascii_space(line.p[klen]);
}

static void read_webvtt_cues(dd_string text, iw3_array* events, dd_arena* arena)
{
	iw3_array lines;
	iw3_array_init(&lines, sizeof(dd_string));
	split_lines(text, &lines);

	iw3_array cue;
	iw3_array_init(&cue, 1);

	for (size_t i = 0; i < lines.count; ++i)
	{
		const dd_string line = txt_str_trim(*(const dd_string*)iw3_array_at(&lines, i));
		if (is_vtt_block(line, "NOTE") || is_vtt_block(line, "STYLE") || is_vtt_block(line, "REGION"))
		{
			while (i + 1u < lines.count && txt_str_trim(*(const dd_string*)iw3_array_at(&lines, i + 1u)).len > 0)
			{
				++i;
			}
			continue;
		}
		const size_t arrow = dd_find_bytes(line, 0, "-->", 3u);
		if (arrow == SIZE_MAX)
		{
			continue;
		}
		int64_t start = 0;
		int64_t end = 0;
		const bool has_start = parse_cue_time(dd_string_make((const uint8_t*)line.p, arrow), &start);
		dd_string after = txt_str_trim(dd_string_make((const uint8_t*)(line.p + arrow + 3u), line.len - arrow - 3u));
		size_t sp = 0;
		while (sp < after.len && after.p[sp] != ' ' && after.p[sp] != '\t')
		{
			++sp;
		}
		const bool has_end = parse_cue_time(dd_string_make((const uint8_t*)after.p, sp), &end);

		iw3_array_clear(&cue);
		for (; i + 1u < lines.count; ++i)
		{
			const dd_string nl = *(const dd_string*)iw3_array_at(&lines, i + 1u);
			if (txt_str_trim(nl).len == 0)
			{
				break;
			}
			if (cue.count > 0)
			{
				uint8_t* ch = (uint8_t*)iw3_array_push(&cue);
				if (ch != NULL)
				{
					*ch = '\n';
				}
			}
			(void)iw3_array_append(&cue, dd_view_of(nl.p, nl.len));
		}
		if (has_start && has_end)
		{
			add_cue_event(events, start, end,
			              plain_cue_text(dd_string_make((const uint8_t*)cue.p, cue.count), CUE_MARKUP_HTML, arena));
		}
	}

	iw3_array_free(&cue);
	iw3_array_free(&lines);
}

static void read_substation_cues(dd_string text, iw3_array* events, dd_arena* arena)
{
	iw3_array lines;
	iw3_array_init(&lines, sizeof(dd_string));
	split_lines(text, &lines);

	dd_string fields[64] = {
		DD_STR("layer"),   DD_STR("start"),   DD_STR("end"),     DD_STR("style"),  DD_STR("name"),
		DD_STR("marginl"), DD_STR("marginr"), DD_STR("marginv"), DD_STR("effect"), DD_STR("text"),
	};
	size_t field_count = 10u;
	bool in_events = false;

	for (size_t li = 0; li < lines.count; ++li)
	{
		const dd_string line = txt_str_trim(*(const dd_string*)iw3_array_at(&lines, li));
		if (line.len > 0 && line.p[0] == '[')
		{
			in_events = iw3_text_ieq(line, iw3_cs("[Events]"));
			continue;
		}
		if (!in_events)
		{
			continue;
		}
		if (dd_istarts(line, "Format:"))
		{
			field_count = split_fields(dd_string_make((const uint8_t*)(line.p + 7u), line.len - 7u), ',', fields, 64u);
			for (size_t i = 0; i < field_count; ++i)
			{
				fields[i] = txt_str_trim(fields[i]);
			}
			continue;
		}
		if (!dd_istarts(line, "Dialogue:") || field_count == 0)
		{
			continue;
		}
		dd_string values[64];
		const size_t vc = split_fields(dd_string_make((const uint8_t*)(line.p + 9u), line.len - 9u), ',', values,
		                               field_count);
		if (vc != field_count)
		{
			continue;
		}
		dd_string start_s = iw3_string_empty();
		dd_string end_s = iw3_string_empty();
		dd_string text_s = iw3_string_empty();
		for (size_t i = 0; i < field_count; ++i)
		{
			if (iw3_text_ieq(fields[i], iw3_cs("start")))
			{
				start_s = values[i];
			}
			else if (iw3_text_ieq(fields[i], iw3_cs("end")))
			{
				end_s = values[i];
			}
			else if (iw3_text_ieq(fields[i], iw3_cs("text")))
			{
				text_s = values[i];
			}
		}
		int64_t start = 0;
		int64_t end = 0;
		if (parse_cue_time(start_s, &start) && parse_cue_time(end_s, &end))
		{
			add_cue_event(events, start, end, plain_cue_text(text_s, CUE_MARKUP_SUBSTATION, arena));
		}
	}

	iw3_array_free(&lines);
}

static size_t find_ci_bytes(dd_string haystack, size_t start, const char* needle, size_t needle_len)
{
	if (needle_len == 0 || start + needle_len > haystack.len)
	{
		return SIZE_MAX;
	}
	const dd_string n = dd_string_make((const uint8_t*)needle, needle_len);
	for (size_t i = start; i + needle_len <= haystack.len; ++i)
	{
		if (iw3_text_ieq(dd_string_make((const uint8_t*)(haystack.p + i), needle_len), n))
		{
			return i;
		}
	}
	return SIZE_MAX;
}

static bool attribute_number(dd_string tag, const char* name, int64_t* out)
{
	const size_t nlen = strlen(name);
	size_t at = find_ci_bytes(tag, 0, name, nlen);
	while (at != SIZE_MAX)
	{
		dd_string rest = txt_str_trim(dd_string_make((const uint8_t*)(tag.p + at + nlen), tag.len - at - nlen));
		if (rest.len > 0 && rest.p[0] == '=')
		{
			rest = txt_str_trim(dd_string_make((const uint8_t*)(rest.p + 1u), rest.len - 1u));
			if (rest.len > 0 && (rest.p[0] == '"' || rest.p[0] == '\''))
			{
				rest.p += 1u;
				rest.len -= 1u;
			}
			size_t digits = 0;
			while (digits < rest.len && is_ascii_digit(rest.p[digits]))
			{
				++digits;
			}
			return parse_u64_strict(dd_string_make((const uint8_t*)rest.p, digits), out);
		}
		at = find_ci_bytes(tag, at + 1u, name, nlen);
	}
	return false;
}

typedef struct sami_sync
{
	int64_t start;
	dd_string text;
} sami_sync;

static int32_t cmp_sami_sync(void* ctx, const void* a, const void* b)
{
	(void)ctx;
	const sami_sync* sa = (const sami_sync*)a;
	const sami_sync* sb = (const sami_sync*)b;
	if (sa->start < sb->start)
	{
		return -1;
	}
	if (sa->start > sb->start)
	{
		return 1;
	}
	return 0;
}

static void read_sami_cues(dd_string text, iw3_array* events, dd_arena* arena)
{
	iw3_array syncs;
	iw3_array_init(&syncs, sizeof(sami_sync));

	size_t open = find_ci_bytes(text, 0, "<sync", 5u);
	while (open != SIZE_MAX && syncs.count < IW3_SUBTITLE_MAX_LINES)
	{
		const size_t close = dd_find_char(text, open, '>');
		if (close == SIZE_MAX)
		{
			break;
		}
		const size_t next = find_ci_bytes(text, close, "<sync", 5u);
		size_t body = next != SIZE_MAX ? next : find_ci_bytes(text, close, "</body", 6u);
		if (body == SIZE_MAX)
		{
			body = text.len;
		}
		int64_t start_ms = 0;
		if (attribute_number(dd_string_make((const uint8_t*)(text.p + open), close - open), "start", &start_ms))
		{
			sami_sync* s = (sami_sync*)iw3_array_push(&syncs);
			if (s != NULL)
			{
				s->start = start_ms * (int64_t)IW3_SUBTITLE_MILLISECOND;
				s->text = plain_cue_text(dd_string_make((const uint8_t*)(text.p + close + 1u), body - close - 1u),
				                         CUE_MARKUP_SAMI, arena);
			}
		}
		open = next;
	}

	(void)iw3_array_sort(&syncs, cmp_sami_sync, NULL);
	for (size_t k = 0; k < syncs.count; ++k)
	{
		const sami_sync* cur = (const sami_sync*)iw3_array_at(&syncs, k);
		const int64_t end = k + 1u < syncs.count ? ((const sami_sync*)iw3_array_at(&syncs, k + 1u))->start : 0;
		add_cue_event(events, cur->start, end, cur->text);
	}
	iw3_array_free(&syncs);
}

static size_t read_bracketed_times(dd_string line, uint8_t open, uint8_t close, int64_t times[2], bool has_times[2])
{
	size_t i = 0;
	for (size_t k = 0; k < 2u; ++k)
	{
		has_times[k] = false;
		times[k] = 0;
		if (i >= line.len || line.p[i] != open)
		{
			return SIZE_MAX;
		}
		const size_t end = dd_find_char(line, i, close);
		if (end == SIZE_MAX)
		{
			return SIZE_MAX;
		}
		const dd_string num = txt_str_trim(dd_string_make((const uint8_t*)(line.p + i + 1u), end - i - 1u));
		if (num.len > 0)
		{
			if (!parse_u64_strict(num, &times[k]))
			{
				return SIZE_MAX;
			}
			has_times[k] = true;
		}
		i = end + 1u;
	}
	return i;
}

static bool mpl2_cue_times(int64_t start_tenths, int64_t end_tenths, int64_t* out_start, int64_t* out_end)
{
	const int64_t ticks_per_tenth = IW3_SUBTITLE_TICKS_PER_SECOND / 10;
	const int64_t max_tenths = INT64_MAX / ticks_per_tenth;
	if (start_tenths > max_tenths || end_tenths > max_tenths)
	{
		return false;
	}
	const int64_t start = start_tenths * ticks_per_tenth;
	const int64_t end = end_tenths * ticks_per_tenth;
	if (end <= start && start > INT64_MAX - IW3_SUBTITLE_LINE_FALLBACK)
	{
		return false;
	}
	*out_start = start;
	*out_end = end;
	return true;
}

static void read_mpl2_cues(dd_string text, iw3_array* events, dd_arena* arena)
{
	iw3_array lines;
	iw3_array_init(&lines, sizeof(dd_string));
	split_lines(text, &lines);

	for (size_t i = 0; i < lines.count; ++i)
	{
		const dd_string line = txt_str_trim(*(const dd_string*)iw3_array_at(&lines, i));
		int64_t times[2];
		bool has_times[2];
		const size_t body = read_bracketed_times(line, '[', ']', times, has_times);
		int64_t start;
		int64_t end;
		if (body == SIZE_MAX || !has_times[0] || !mpl2_cue_times(times[0], has_times[1] ? times[1] : 0, &start, &end))
		{
			continue;
		}
		add_cue_event(events, start, end,
		              plain_cue_text(dd_string_make((const uint8_t*)(line.p + body), line.len - body), CUE_MARKUP_MPL2,
		                             arena));
	}

	iw3_array_free(&lines);
}

static void read_microdvd_cues(dd_string text, double rate, iw3_array* events, dd_arena* arena)
{
	iw3_array lines;
	iw3_array_init(&lines, sizeof(dd_string));
	split_lines(text, &lines);

	bool first = true;
	for (size_t i = 0; i < lines.count; ++i)
	{
		const dd_string line = txt_str_trim(*(const dd_string*)iw3_array_at(&lines, i));
		int64_t frames[2];
		bool has_frames[2];
		const size_t body = read_bracketed_times(line, '{', '}', frames, has_frames);
		if (body == SIZE_MAX || !has_frames[0])
		{
			continue;
		}
		if (first)
		{
			first = false;
			if (frames[0] <= 1 && (!has_frames[1] || frames[1] <= 1))
			{
				const dd_string given = txt_str_trim(dd_string_make((const uint8_t*)(line.p + body), line.len - body));
				if (given.len > 0 && given.len < 32u)
				{
					char buf[32];
					memcpy(buf, given.p, given.len);
					buf[given.len] = '\0';
					char* end = NULL;
					const double val = strtod(buf, &end);
					if (end == buf + given.len && val > 0.0 && val < 1000.0)
					{
						rate = val;
						continue;
					}
				}
			}
		}
		const double fps = rate > 0.0 ? rate : IW3_SUBTITLE_FILM_RATE;
		const int64_t start = (int64_t)llround((double)frames[0] * (double)IW3_SUBTITLE_TICKS_PER_SECOND / fps);
		const int64_t end = has_frames[1]
		                        ? (int64_t)llround((double)frames[1] * (double)IW3_SUBTITLE_TICKS_PER_SECOND / fps)
		                        : 0;
		add_cue_event(events, start, end,
		              plain_cue_text(dd_string_make((const uint8_t*)(line.p + body), line.len - body),
		                             CUE_MARKUP_MICRODVD, arena));
	}

	iw3_array_free(&lines);
}

static int32_t cmp_media_subtitle_event(void* ctx, const void* a, const void* b)
{
	(void)ctx;
	const iw3_media_subtitle_event* ea = (const iw3_media_subtitle_event*)a;
	const iw3_media_subtitle_event* eb = (const iw3_media_subtitle_event*)b;
	if (ea->start < eb->start)
	{
		return -1;
	}
	if (ea->start > eb->start)
	{
		return 1;
	}
	return 0;
}

void iw3_parse_subtitles(dd_view_u8 bytes, dd_string extension, double frame_rate, iw3_array* out_events)
{
	LD_CHECK(out_events != NULL);
	iw3_array_clear(out_events);

	if (extension.len > 0 && extension.p[0] == '.')
	{
		extension.p += 1;
		extension.len -= 1;
	}
	if (bytes.p == NULL || bytes.len == 0 || extension.len == 0)
	{
		return;
	}

	dd_arena arena;
	dd_arena_init_growable(&arena, iw3_alloc(), 16384u);
	const dd_string text = decode_subtitle_bytes(bytes, &arena);

	if (iw3_text_ieq(extension, iw3_cs("srt")))
	{
		read_subrip_cues(text, out_events, &arena);
	}
	else if (iw3_text_ieq(extension, iw3_cs("vtt")))
	{
		read_webvtt_cues(text, out_events, &arena);
	}
	else if (iw3_text_ieq(extension, iw3_cs("ass")) || iw3_text_ieq(extension, iw3_cs("ssa")))
	{
		read_substation_cues(text, out_events, &arena);
	}
	else if (iw3_text_ieq(extension, iw3_cs("smi")))
	{
		read_sami_cues(text, out_events, &arena);
	}
	else if (iw3_text_ieq(extension, iw3_cs("mpl2")))
	{
		read_mpl2_cues(text, out_events, &arena);
	}
	else if (iw3_text_ieq(extension, iw3_cs("sub")))
	{
		read_microdvd_cues(text, frame_rate, out_events, &arena);
	}

	(void)iw3_array_sort(out_events, cmp_media_subtitle_event, NULL);
	dd_arena_free(&arena);
}

void iw3_read_subtitle_file(dd_string path, double frame_rate, const iw3_cancel* cancel, uint32_t gen,
                            iw3_array* out_events)
{
	LD_CHECK(out_events != NULL);
	iw3_array_clear(out_events);

	const dd_string ext = sys_path_extension(path);
	if (!is_text_subtitle_ext(ext) || (cancel != NULL && iw3_cancelled(cancel, gen)))
	{
		return;
	}

	sys_file file;
	memset(&file, 0, sizeof(file));
	sys_open_mode mode;
	memset(&mode, 0, sizeof(mode));
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;
	mode.sequential = true;

	if (sys_file_open(path, mode, &file, NULL) != DD_OK)
	{
		return;
	}

	uint64_t size = 0;
	if (sys_file_size(&file, &size, NULL) == DD_OK && size > 0 && size <= IW3_SUBTITLE_LARGEST_FILE)
	{
		const dd_allocator* alloc = iw3_alloc();
		uint8_t* bytes = (uint8_t*)alloc->alloc(alloc->ctx, (size_t)size);
		if (bytes != NULL)
		{
			size_t got = 0;
			if (sys_file_read_at(&file, 0, dd_slice_of(bytes, (size_t)size), &got, NULL) == DD_OK &&
			    got == (size_t)size && (cancel == NULL || !iw3_cancelled(cancel, gen)))
			{
				iw3_parse_subtitles(dd_view_of(bytes, got), ext, frame_rate, out_events);
			}
			alloc->free(alloc->ctx, bytes, (size_t)size);
		}
	}

	sys_file_close(&file);
}
