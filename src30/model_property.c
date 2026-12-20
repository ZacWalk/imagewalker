// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Item metadata helpers, metadata key-value lists, Windows difference detection, rename token
// expansion (Files.cpp), and metadata formatting.

#include "model_property.h"

#include "libdesktop/sys/path.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/text/date.h"
#include "libdesktop/text/strings.h"

#include <stdio.h>

/* ---- Metadata key-value list --------------------------------------------------------------------------------- */

static dd_string arena_dup_string(dd_arena* arena, dd_string s)
{
	if (s.len == 0 || s.p == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	uint8_t* p = (uint8_t*)dd_arena_alloc(arena, s.len + 1, 1);
	if (p == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	memcpy(p, s.p, s.len);
	p[s.len] = 0;
	return dd_string_make(p, s.len);
}

static dd_view_u8 arena_dup_bytes(dd_arena* arena, dd_view_u8 v)
{
	if (v.len == 0 || v.p == NULL)
	{
		return iw3_bytes_empty();
	}
	uint8_t* p = (uint8_t*)dd_arena_alloc(arena, v.len, 1);
	if (p == NULL)
	{
		return iw3_bytes_empty();
	}
	memcpy(p, v.p, v.len);
	return dd_view_u8_make(p, v.len);
}

static dd_view_u16 arena_dup_u16(dd_arena* arena, dd_view_u16 v)
{
	if (v.len == 0 || v.p == NULL)
	{
		dd_view_u16 empty = {NULL, 0};
		return empty;
	}
	size_t bytes = 0;
	if (!dd_mul_size(v.len, sizeof(uint16_t), &bytes))
	{
		dd_view_u16 empty = {NULL, 0};
		return empty;
	}
	uint16_t* p = (uint16_t*)dd_arena_alloc(arena, bytes, _Alignof(uint16_t));
	if (p == NULL)
	{
		dd_view_u16 empty = {NULL, 0};
		return empty;
	}
	memcpy(p, v.p, bytes);
	dd_view_u16 out = {p, v.len};
	return out;
}

void iw3_metadata_kv_list_init(iw3_metadata_kv_list* list)
{
	iw3_array_init(&list->items, sizeof(iw3_metadata_kv));
	dd_arena_init_growable(&list->arena, iw3_alloc(), 0);
}

static void release_kv_images(iw3_metadata_kv_list* list)
{
	for (size_t i = 0; i < list->items.count; ++i)
	{
		const iw3_metadata_kv* kv = (const iw3_metadata_kv*)iw3_array_at(&list->items, i);
		if (kv->detail_kind == IW3_META_DETAIL_IMAGE && kv->detail.image != NULL)
		{
			iw3_image_release(kv->detail.image);
		}
	}
}

void iw3_metadata_kv_list_free(iw3_metadata_kv_list* list)
{
	release_kv_images(list);
	iw3_array_free(&list->items);
	dd_arena_free(&list->arena);
}

void iw3_metadata_kv_list_clear(iw3_metadata_kv_list* list)
{
	release_kv_images(list);
	iw3_array_clear(&list->items);
	dd_arena_free(&list->arena);
	dd_arena_init_growable(&list->arena, iw3_alloc(), 0);
}

dd_status iw3_metadata_kv_list_add(iw3_metadata_kv_list* list, const iw3_metadata_kv* row)
{
	iw3_metadata_kv copy = *row;
	copy.key = arena_dup_string(&list->arena, row->key);
	copy.value = arena_dup_string(&list->arena, row->value);
	copy.shape = arena_dup_string(&list->arena, row->shape);
	copy.id = arena_dup_string(&list->arena, row->id);

	switch (row->detail_kind)
	{
	case IW3_META_DETAIL_NONE: break;
	case IW3_META_DETAIL_TEXT: copy.detail.text = arena_dup_string(&list->arena, row->detail.text); break;
	case IW3_META_DETAIL_BINARY:
		copy.detail.binary.bytes = arena_dup_bytes(&list->arena, row->detail.binary.bytes);
		break;
	case IW3_META_DETAIL_NUMERIC:
		copy.detail.numeric.values = arena_dup_u16(&list->arena, row->detail.numeric.values);
		break;
	case IW3_META_DETAIL_IMAGE:
		if (row->detail.image != NULL)
		{
			copy.detail.image = iw3_image_retain(row->detail.image);
		}
		break;
	}

	bool alloc_ok = (row->key.len == 0 || copy.key.p != NULL) && (row->value.len == 0 || copy.value.p != NULL) &&
	                (row->shape.len == 0 || copy.shape.p != NULL) && (row->id.len == 0 || copy.id.p != NULL);
	if (alloc_ok && row->detail_kind == IW3_META_DETAIL_TEXT && row->detail.text.len > 0 && copy.detail.text.p == NULL)
	{
		alloc_ok = false;
	}
	if (alloc_ok && row->detail_kind == IW3_META_DETAIL_BINARY && row->detail.binary.bytes.len > 0 &&
	    row->detail.binary.bytes.p != NULL && copy.detail.binary.bytes.p == NULL)
	{
		alloc_ok = false;
	}
	if (alloc_ok && row->detail_kind == IW3_META_DETAIL_NUMERIC && row->detail.numeric.values.len > 0 &&
	    row->detail.numeric.values.p != NULL && copy.detail.numeric.values.p == NULL)
	{
		alloc_ok = false;
	}
	if (!alloc_ok)
	{
		if (copy.detail_kind == IW3_META_DETAIL_IMAGE && copy.detail.image != NULL)
		{
			iw3_image_release(copy.detail.image);
		}
		return DD_NO_MEMORY;
	}

	if (iw3_array_append(&list->items, dd_view_u8_make((const uint8_t*)&copy, sizeof copy)) != DD_OK)
	{
		if (copy.detail_kind == IW3_META_DETAIL_IMAGE && copy.detail.image != NULL)
		{
			iw3_image_release(copy.detail.image);
		}
		return DD_NO_MEMORY;
	}

	return DD_OK;
}

/* ---- Item metadata ------------------------------------------------------------------------------------------- */

iw3_item_metadata iw3_item_metadata_empty(void)
{
	iw3_item_metadata md;
	memset(&md, 0, sizeof md);
	md.coordinate = iw3_gps_empty();
	md.orientation = DD_ORIENTATION_TOP_LEFT;
	return md;
}

/* ---- Windows differences ------------------------------------------------------------------------------------- */

static bool same_windows_text(dd_string a, dd_string b)
{
	a = txt_str_trim(a);
	b = txt_str_trim(b);
	size_t i = 0;
	size_t j = 0;

	for (;;)
	{
		while (i < a.len && a.p[i] == '\r')
		{
			++i;
		}
		while (j < b.len && b.p[j] == '\r')
		{
			++j;
		}
		if (i >= a.len || j >= b.len)
		{
			return i >= a.len && j >= b.len;
		}
		if (a.p[i] != b.p[j])
		{
			return false;
		}
		++i;
		++j;
	}
}

size_t iw3_windows_differences(const iw3_item_metadata* md, iw3_windows_difference_slice out)
{
	if (md == NULL || out.p == NULL || out.len == 0)
	{
		return 0;
	}

	const struct
	{
		dd_string name;
		dd_string id;
		dd_string windows;
		dd_string own;
	} candidates[3] = {
		{iw3_cs("Windows title"), iw3_cs("windows_title"), md->windows_title, md->title},
		{iw3_cs("Windows subject"), iw3_cs("windows_subject"), md->windows_subject, md->description},
		{iw3_cs("Windows comment"), iw3_cs("windows_comment"), md->windows_comment, md->comment},
	};

	size_t written = 0;
	for (size_t i = 0; i < 3 && written < out.len; ++i)
	{
		if (txt_str_trim(candidates[i].windows).len != 0 &&
		    !same_windows_text(candidates[i].windows, candidates[i].own))
		{
			out.p[written].name = candidates[i].name;
			out.p[written].id = candidates[i].id;
			out.p[written].text = candidates[i].windows;
			++written;
		}
	}
	return written;
}

/* ---- Formatting helpers -------------------------------------------------------------------------------------- */

double iw3_closest_fstop(double fs)
{
	static const double fstops[] = {0.7,  0.8,  0.9,  1.0,  1.1,  1.2,  1.4,  1.6,  1.8,  2.0, 2.2, 2.5,
	                                2.8,  3.2,  3.5,  4.0,  4.5,  5.0,  5.6,  6.3,  7.1,  8.0, 9.0, 10.0,
	                                11.0, 13.0, 14.0, 16.0, 18.0, 20.0, 22.0, 25.0, 29.0, 32.0};
	double best = fstops[0];
	double best_diff = fabs(fs - best);
	for (size_t i = 1; i < sizeof fstops / sizeof fstops[0]; ++i)
	{
		const double d = fabs(fs - fstops[i]);
		if (d < best_diff)
		{
			best_diff = d;
			best = fstops[i];
		}
	}
	return best;
}

static dd_string fmt_buf(dd_slice_u8 out, int n)
{
	if (out.p == NULL || out.len == 0 || n <= 0)
	{
		if (out.p != NULL && out.len > 0)
		{
			out.p[0] = 0;
		}
		return dd_string_make(NULL, 0);
	}
	const size_t len = (size_t)n < out.len ? (size_t)n : out.len - 1;
	out.p[len] = 0;
	return dd_string_make(out.p, len);
}

dd_string iw3_format_f_num(double d, dd_slice_u8 out)
{
	if (d <= 0.0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "f/%.1f", d));
}

dd_string iw3_format_date(int64_t instant, dd_slice_u8 out)
{
	if (!iw3_date_is_valid(instant) || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	const txt_date td = {(uint64_t)instant};
	const txt_day d = txt_date_to_day(td);
	if (d.hour != 0 || d.minute != 0 || d.second != 0)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "%04d-%02d-%02d %02d:%02d:%02d", d.year, d.month, d.day,
		                             d.hour, d.minute, d.second));
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%04d-%02d-%02d", d.year, d.month, d.day));
}

dd_string iw3_format_duration(int32_t seconds, dd_slice_u8 out)
{
	if (seconds <= 0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	const int32_t h = seconds / 3600;
	const int32_t m = (seconds % 3600) / 60;
	const int32_t s = seconds % 60;
	if (h > 0)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "%d:%02d:%02d", h, m, s));
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%d:%02d", m, s));
}

dd_string iw3_format_exposure(double d, dd_slice_u8 out)
{
	if (d <= 0.0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (d < 1.0)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "1/%.0f s", 1.0 / d));
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%.1f s", d));
}

dd_string iw3_format_focal_length(double d, int32_t film_equivalent, dd_slice_u8 out)
{
	if (d <= 0.0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (film_equivalent > 0)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "%.1f mm (%d mm)", d, film_equivalent));
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%.1f mm", d));
}

dd_string iw3_format_gps(double d, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%.6f", d));
}

dd_string iw3_format_gps_pair(double lat, double lon, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%.6f, %.6f", lat, lon));
}

dd_string iw3_format_iso(int32_t i, dd_slice_u8 out)
{
	if (i <= 0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "ISO %d", i));
}

dd_string iw3_format_audio_sample_rate(uint32_t v, dd_slice_u8 out)
{
	if (v == 0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (v % 1000u == 0)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "%u kHz", v / 1000u));
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%.1f kHz", (double)v / 1000.0));
}

dd_string iw3_format_audio_sample_type(iw3_audio_sample_t v)
{
	switch (v)
	{
	case IW3_AUDIO_SAMPLE_NONE: return dd_string_make(NULL, 0);
	case IW3_AUDIO_SAMPLE_UNSIGNED_8BIT:
	case IW3_AUDIO_SAMPLE_UNSIGNED_PLANAR_8BIT: return iw3_cs("8bit");
	case IW3_AUDIO_SAMPLE_SIGNED_16BIT:
	case IW3_AUDIO_SAMPLE_SIGNED_PLANAR_16BIT: return iw3_cs("16bit");
	case IW3_AUDIO_SAMPLE_SIGNED_24BIT: return iw3_cs("24bit");
	case IW3_AUDIO_SAMPLE_SIGNED_32BIT:
	case IW3_AUDIO_SAMPLE_SIGNED_PLANAR_32BIT: return iw3_cs("32bit");
	case IW3_AUDIO_SAMPLE_SIGNED_64BIT:
	case IW3_AUDIO_SAMPLE_SIGNED_PLANAR_64BIT: return iw3_cs("64bit");
	case IW3_AUDIO_SAMPLE_SIGNED_FLOAT:
	case IW3_AUDIO_SAMPLE_PLANAR_FLOAT: return iw3_cs("32bit float");
	case IW3_AUDIO_SAMPLE_SIGNED_DOUBLE:
	case IW3_AUDIO_SAMPLE_PLANAR_DOUBLE: return iw3_cs("64bit float");
	}
	return dd_string_make(NULL, 0);
}

dd_string iw3_format_audio_channels(int32_t v, dd_slice_u8 out)
{
	if (v <= 0)
	{
		return dd_string_make(NULL, 0);
	}
	switch (v)
	{
	case 1: return iw3_text_copy(out, iw3_cs("Mono"));
	case 2: return iw3_text_copy(out, iw3_cs("Stereo"));
	case 6: return iw3_text_copy(out, iw3_cs("5.1"));
	case 8: return iw3_text_copy(out, iw3_cs("7.1"));
	default: return fmt_buf(out, snprintf((char*)out.p, out.len, "%d ch", v));
	}
}

dd_string iw3_format_magnitude(uint64_t bytes, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (bytes < 1024u)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "%" PRIu64 " B", bytes));
	}
	if (bytes < UINT64_C(1024) * 1024u)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "%.1f KB", (double)bytes / 1024.0));
	}
	if (bytes < UINT64_C(1024) * 1024u * 1024u)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "%.1f MB", (double)bytes / (1024.0 * 1024.0)));
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0)));
}

dd_string iw3_format_streams(int32_t s, dd_slice_u8 out)
{
	if (s <= 0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%d", s));
}

dd_string iw3_format_rating(int32_t i, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (i < 0)
	{
		return iw3_text_copy(out, iw3_cs("Rejected"));
	}
	if (i == 0)
	{
		return iw3_text_copy(out, iw3_cs("Unrated"));
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%d", i));
}

dd_string iw3_format_bit_rate(int64_t br, dd_slice_u8 out)
{
	if (br <= 0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (br >= 1000000)
	{
		return fmt_buf(out, snprintf((char*)out.p, out.len, "%.1f Mbps", (double)br / 1000000.0));
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%" PRId64 " kbps", br / 1000));
}

dd_string iw3_format_bit_depth(int32_t v, dd_slice_u8 out)
{
	if (v <= 0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%d-bit", v));
}

dd_string iw3_format_frame_rate(double v, dd_slice_u8 out)
{
	if (v <= 0.0 || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	return fmt_buf(out, snprintf((char*)out.p, out.len, "%.2f fps", v));
}

/* ---- Rename token expansion ---------------------------------------------------------------------------------- */

typedef struct token_date
{
	int32_t year;
	int32_t month;
	int32_t day;
	int32_t hour;
	int32_t minute;
	int32_t second;
	bool known;
} token_date;

static int32_t parse_digits_at(dd_string text, size_t offset, size_t len)
{
	if (offset + len > text.len)
	{
		return -1;
	}
	int32_t val = 0;
	for (size_t i = 0; i < len; ++i)
	{
		const uint8_t ch = text.p[offset + i];
		if (ch < '0' || ch > '9')
		{
			return -1;
		}
		val = val * 10 + (int32_t)(ch - '0');
	}
	return val;
}

static token_date parse_exif_date_str(dd_string text)
{
	token_date result;
	memset(&result, 0, sizeof result);
	if (text.len < 19)
	{
		return result;
	}
	result.year = parse_digits_at(text, 0, 4);
	result.month = parse_digits_at(text, 5, 2);
	result.day = parse_digits_at(text, 8, 2);
	result.hour = parse_digits_at(text, 11, 2);
	result.minute = parse_digits_at(text, 14, 2);
	result.second = parse_digits_at(text, 17, 2);
	result.known = result.year > 0 && result.month > 0 && result.day > 0 && result.hour >= 0 && result.minute >= 0 &&
	               result.second >= 0;
	return result;
}

static dd_string token_month_name(int32_t month, bool short_form)
{
	return short_form ? txt_month_short_name(txt_words_english(), month, false)
	                  : txt_month_name(txt_words_english(), month, false);
}

static dd_string path_stem_view(dd_string path)
{
	const dd_string name = sys_path_file_name(path);
	const dd_string ext = sys_path_extension(name);
	if (ext.len > 0 && ext.len <= name.len)
	{
		return dd_string_make(name.p, name.len - ext.len);
	}
	return name;
}

static dd_string path_parent_name(dd_string path)
{
	const dd_string folder = sys_path_folder(path);
	return sys_path_file_name(folder);
}

static dd_string eval_token(dd_string token, const iw3_item_metadata* md, dd_string path, const token_date* date,
                            dd_slice_u8 scratch)
{
	if (iw3_text_ieq(token, iw3_cs("name")) || iw3_text_ieq(token, iw3_cs("file")) ||
	    iw3_text_ieq(token, iw3_cs("filename")))
	{
		return path_stem_view(path);
	}
	if (iw3_text_ieq(token, iw3_cs("ext")))
	{
		const dd_string ext = sys_path_extension(path);
		const size_t n = ext.len < scratch.len ? ext.len : scratch.len;
		for (size_t i = 0; i < n; ++i)
		{
			uint8_t c = ext.p[i];
			if (c >= 'A' && c <= 'Z')
			{
				c = (uint8_t)(c - 'A' + 'a');
			}
			scratch.p[i] = c;
		}
		return dd_string_make(scratch.p, n);
	}
	if (iw3_text_ieq(token, iw3_cs("folder"))) return path_parent_name(path);
	if (iw3_text_ieq(token, iw3_cs("camera"))) return md->camera;
	if (iw3_text_ieq(token, iw3_cs("camera.manufacturer"))) return md->camera_manufacturer;
	if (iw3_text_ieq(token, iw3_cs("lens"))) return md->lens;
	if (iw3_text_ieq(token, iw3_cs("iso"))) return md->iso_text;
	if (iw3_text_ieq(token, iw3_cs("aperture"))) return md->aperture_text;
	if (iw3_text_ieq(token, iw3_cs("exposure"))) return md->exposure_text;
	if (iw3_text_ieq(token, iw3_cs("focal-length"))) return md->focal_length_text;
	if (iw3_text_ieq(token, iw3_cs("title"))) return md->title;
	if (iw3_text_ieq(token, iw3_cs("rating")))
	{
		if (!md->has_rating) return dd_string_make(NULL, 0);
		return fmt_buf(scratch, snprintf((char*)scratch.p, scratch.len, "%d", (int32_t)md->rating));
	}
	if (iw3_text_ieq(token, iw3_cs("label"))) return md->label;
	if (iw3_text_ieq(token, iw3_cs("description"))) return md->description;
	if (iw3_text_ieq(token, iw3_cs("comment"))) return md->comment;
	if (iw3_text_ieq(token, iw3_cs("synopsis"))) return md->synopsis;
	if (iw3_text_ieq(token, iw3_cs("place")))
	{
		return md->location_city.len != 0 ? md->location_city : md->location_place;
	}
	if (iw3_text_ieq(token, iw3_cs("state"))) return md->location_state;
	if (iw3_text_ieq(token, iw3_cs("country"))) return md->location_country;
	if (iw3_text_ieq(token, iw3_cs("tags"))) return md->keywords;
	if (iw3_text_ieq(token, iw3_cs("artist")))
	{
		return md->album_artist.len != 0 ? md->album_artist : md->artist;
	}
	if (iw3_text_ieq(token, iw3_cs("album.artist"))) return md->album_artist;
	if (iw3_text_ieq(token, iw3_cs("album"))) return md->album;
	if (iw3_text_ieq(token, iw3_cs("genre"))) return md->genre;
	if (iw3_text_ieq(token, iw3_cs("composer"))) return md->composer;
	if (iw3_text_ieq(token, iw3_cs("performer"))) return md->performer;
	if (iw3_text_ieq(token, iw3_cs("publisher"))) return md->publisher;
	if (iw3_text_ieq(token, iw3_cs("encoder"))) return md->encoder;
	if (iw3_text_ieq(token, iw3_cs("show"))) return md->show;
	if (iw3_text_ieq(token, iw3_cs("season")))
	{
		if (md->season == 0) return dd_string_make(NULL, 0);
		return fmt_buf(scratch, snprintf((char*)scratch.p, scratch.len, "%02u", (uint32_t)md->season));
	}
	if (iw3_text_ieq(token, iw3_cs("episode")))
	{
		if (md->episode.x <= 0) return dd_string_make(NULL, 0);
		return fmt_buf(scratch, snprintf((char*)scratch.p, scratch.len, "%02d", (int32_t)md->episode.x));
	}
	if (iw3_text_ieq(token, iw3_cs("video.codec"))) return md->video_codec;
	if (iw3_text_ieq(token, iw3_cs("audio.codec"))) return md->audio_codec;
	if (iw3_text_ieq(token, iw3_cs("pixel.format"))) return md->pixel_format;
	if (iw3_text_ieq(token, iw3_cs("bitrate")))
	{
		return md->bitrate > 0 ? iw3_format_bit_rate(md->bitrate, scratch) : dd_string_make(NULL, 0);
	}
	if (iw3_text_ieq(token, iw3_cs("copyright.creator"))) return md->copyright_creator;
	if (iw3_text_ieq(token, iw3_cs("copyright.credit"))) return md->copyright_credit;
	if (iw3_text_ieq(token, iw3_cs("copyright.notice"))) return md->copyright_notice;
	if (iw3_text_ieq(token, iw3_cs("copyright.source"))) return md->copyright_source;
	if (iw3_text_ieq(token, iw3_cs("copyright.url"))) return md->copyright_url;

	if (!date->known)
	{
		return dd_string_make(NULL, 0);
	}
	if (iw3_text_ieq(token, iw3_cs("created")))
	{
		return fmt_buf(scratch,
		               snprintf((char*)scratch.p, scratch.len, "%04d-%02d-%02d", date->year, date->month, date->day));
	}
	if (iw3_text_ieq(token, iw3_cs("year")))
	{
		return fmt_buf(scratch, snprintf((char*)scratch.p, scratch.len, "%04d", date->year));
	}
	if (iw3_text_ieq(token, iw3_cs("month")))
	{
		return fmt_buf(scratch, snprintf((char*)scratch.p, scratch.len, "%02d", date->month));
	}
	if (iw3_text_ieq(token, iw3_cs("month.text"))) return token_month_name(date->month, false);
	if (iw3_text_ieq(token, iw3_cs("month.short"))) return token_month_name(date->month, true);
	if (iw3_text_ieq(token, iw3_cs("day")))
	{
		return fmt_buf(scratch, snprintf((char*)scratch.p, scratch.len, "%02d", date->day));
	}
	if (iw3_text_ieq(token, iw3_cs("time")))
	{
		return fmt_buf(scratch,
		               snprintf((char*)scratch.p, scratch.len, "%02d%02d%02d", date->hour, date->minute, date->second));
	}
	return dd_string_make(NULL, 0);
}

dd_string iw3_expand_tokens(dd_string template_text, const iw3_item_metadata* md, dd_string path, int32_t sequence,
                            dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	out.p[0] = 0;

	iw3_item_metadata empty_md;
	if (md == NULL)
	{
		empty_md = iw3_item_metadata_empty();
		md = &empty_md;
	}

	token_date date = parse_exif_date_str(md->date_taken);
	if (!date.known && md->has_modified)
	{
		int64_t local = md->modified;
		if (sys_utc_to_local(md->modified, &local) == DD_OK)
		{
			const txt_date td = {(uint64_t)local};
			const txt_day d = txt_date_to_day(td);
			if (!txt_day_is_empty(d))
			{
				date.year = d.year;
				date.month = d.month;
				date.day = d.day;
				date.hour = d.hour;
				date.minute = d.minute;
				date.second = d.second;
				date.known = true;
			}
		}
	}

	txt_str_out writer = txt_str_out_make(dd_slice_of(out.p, out.len - 1));
	char scratch_buf[256];
	const dd_slice_u8 scratch = dd_slice_of((uint8_t*)scratch_buf, sizeof scratch_buf);

	for (size_t index = 0; index < template_text.len;)
	{
		const uint8_t ch = template_text.p[index];
		if (ch == '#')
		{
			size_t width = 0;
			while (index + width < template_text.len && template_text.p[index + width] == '#')
			{
				++width;
			}
			char seq_buf[64];
			const int w = width > 32 ? 32 : (int)width;
			const int n = snprintf(seq_buf, sizeof seq_buf, "%0*d", w, sequence);
			if (n > 0)
			{
				txt_str_out_add(&writer, dd_string_make((const uint8_t*)seq_buf, (size_t)n));
			}
			index += width;
			continue;
		}
		if (ch == '{')
		{
			size_t close = index + 1;
			while (close < template_text.len && template_text.p[close] != '}')
			{
				++close;
			}
			if (close < template_text.len)
			{
				const dd_string tok = dd_string_make(template_text.p + index + 1, close - index - 1);
				const dd_string val = eval_token(tok, md, path, &date, scratch);
				txt_str_out_add(&writer, val);
				index = close + 1;
				continue;
			}
		}
		txt_str_out_byte(&writer, ch);
		++index;
	}

	const size_t final_len = writer.len < out.len - 1 ? writer.len : out.len - 1;
	out.p[final_len] = 0;
	return dd_string_make(out.p, final_len);
}
