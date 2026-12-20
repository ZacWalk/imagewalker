// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Metadata blocks (EXIF, IPTC, XMP, ICC) and verbose metadata inspection (Structure, Raw, Media).
// The verbose inspection carries forward VerboseMetadata.cpp.

#include "metadata.h"

#include "files.h"
#include "files_internal.h"

#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/date.h"
#include "libdesktop/text/strings.h"

#include "libfiles/decode.h"
#include "libfiles/exif.h"
#include "libfiles/exif_listing.h"
#include "libfiles/icc.h"
#include "libfiles/identify.h"
#include "libfiles/iptc.h"
#include "libfiles/media.h"
#include "libfiles/raw.h"
#include "libfiles/scan.h"
#include "libfiles/xmp.h"

#include <stdio.h>

enum
{
	IW3_MAX_HEX_DUMP_BYTES = 64 * 1024,
	IW3_MAX_RAW_XMP_BYTES = 256 * 1024,
	IW3_XMP_INLINE_VALUE_LIMIT = 200
};

/* ---- Small helpers ------------------------------------------------------------------------------------------- */

static bool string_contains(dd_string haystack, dd_string needle)
{
	if (needle.len == 0)
	{
		return true;
	}
	if (haystack.len < needle.len)
	{
		return false;
	}
	const size_t limit = haystack.len - needle.len;
	for (size_t i = 0; i <= limit; ++i)
	{
		if (memcmp(haystack.p + i, needle.p, needle.len) == 0)
		{
			return true;
		}
	}
	return false;
}

static bool is_junk(const uint8_t* p, size_t s)
{
	static const uint8_t junk_marker[4] = {0x12, 0xf8, 0x0f, 0x3b};
	return s >= 4 && memcmp(p, junk_marker, 4) == 0;
}

static bool is_binary_text(dd_string text)
{
	for (size_t i = 0; i < text.len; ++i)
	{
		const uint8_t u = text.p[i];
		if (u < 0x20 && u != '\t' && u != '\n' && u != '\r')
		{
			return true;
		}
		if (u == 0x7f)
		{
			return true;
		}
	}
	return false;
}

static dd_string vendor_blob_name(dd_view_u8 bytes)
{
	if (bytes.p == NULL || bytes.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (string_contains(dd_string_make(bytes.p, bytes.len), iw3_cs("JKJK")))
	{
		return iw3_cs("Samsung camera debug data");
	}
	return dd_string_make(NULL, 0);
}

/* ---- EXIF metadata ------------------------------------------------------------------------------------------- */

dd_orientation iw3_metadata_exif_orientation(dd_view_u8 cs)
{
	const lf_exif_summary summary = lf_summarize_exif(cs);
	return summary.has_orientation ? (dd_orientation)summary.orientation : DD_ORIENTATION_TOP_LEFT;
}

dd_status iw3_metadata_exif_fix_dims(dd_view_u8 cs, int32_t image_width, int32_t image_height, iw3_array* out)
{
	static const uint8_t exif_sig[6] = {0x45, 0x78, 0x69, 0x66, 0x00, 0x00};
	LD_CHECK(out != NULL);
	LD_CHECK(cs.len >= sizeof exif_sig && memcmp(cs.p, exif_sig, sizeof exif_sig) == 0);

	iw3_array_clear(out);
	const dd_status st = iw3_array_append(out, cs);
	if (st != DD_OK)
	{
		return st;
	}

	if (out->count <= sizeof exif_sig)
	{
		return DD_OK;
	}

	const uint32_t width = (uint32_t)image_width;
	const uint32_t height = (uint32_t)image_height;

	const lf_exif_number numbers[6] = {
		{LF_EXIF_DIRECTORY_PRIMARY, 0x0112, 1},
		{LF_EXIF_DIRECTORY_THUMBNAIL, 0x0112, 1},
		{LF_EXIF_DIRECTORY_EXIF, 0xa002, width},
		{LF_EXIF_DIRECTORY_EXIF, 0xa003, height},
		{LF_EXIF_DIRECTORY_INTEROPERABILITY, 0x1001, width},
		{LF_EXIF_DIRECTORY_INTEROPERABILITY, 0x1002, height},
	};

	const dd_slice_u8 tiff = dd_slice_of(out->p + sizeof exif_sig, out->count - sizeof exif_sig);
	const lf_exif_number_list list = {numbers, 6};
	(void)lf_set_exif_numbers(tiff, list);
	return DD_OK;
}

static dd_string exif_date_text(int64_t date_val, dd_slice_u8 out)
{
	const txt_date td = {(uint64_t)date_val};
	const txt_day d = txt_date_to_day(td);
	const int n = snprintf((char*)out.p, out.len, "%04d:%02d:%02d %02d:%02d:%02d", d.year, d.month, d.day, d.hour,
	                       d.minute, d.second);
	if (n <= 0 || (size_t)n >= out.len)
	{
		return dd_string_make(NULL, 0);
	}
	return dd_string_make(out.p, (size_t)n);
}

dd_status iw3_metadata_exif_make(const iw3_item_metadata* md, iw3_array* out, dd_error* error)
{
	static const uint8_t exif_sig[6] = {0x45, 0x78, 0x69, 0x66, 0x00, 0x00};
	LD_CHECK(md != NULL && out != NULL);

	lf_exif_fields f;
	memset(&f, 0, sizeof f);

	if (md->orientation != DD_ORIENTATION_NONE)
	{
		f.has_orientation = true;
		f.orientation = (uint16_t)md->orientation;
	}
	if (md->f_number != 0.0f)
	{
		f.has_f_number = true;
		f.f_number = (double)md->f_number;
	}
	if (md->exposure_time != 0.0f)
	{
		f.has_exposure_time = true;
		f.exposure_time = (double)md->exposure_time;
	}
	if (md->iso_speed != 0)
	{
		f.has_iso_speed = true;
		f.iso_speed = md->iso_speed;
	}
	if (md->focal_length != 0.0f)
	{
		f.has_focal_length = true;
		f.focal_length = (double)md->focal_length;
	}
	if (md->focal_length_35mm_equivalent != 0)
	{
		f.has_focal_length_35mm = true;
		f.focal_length_35mm = md->focal_length_35mm_equivalent;
	}

	if (md->camera_manufacturer.len != 0) f.camera_make = md->camera_manufacturer;
	if (md->camera_model.len != 0) f.camera_model = md->camera_model;
	if (md->artist.len != 0) f.artist = md->artist;
	if (md->lens.len != 0) f.lens = md->lens;
	if (md->copyright_notice.len != 0) f.copyright = md->copyright_notice;
	if (md->description.len != 0) f.description = md->description;
	if (md->comment.len != 0) f.comment = md->comment;

	char orig_buf[32];
	char mod_buf[32];
	char dig_buf[32];

	const int64_t original = iw3_date_pack_original(&md->dates);
	if (iw3_date_is_valid(original))
	{
		f.original = exif_date_text(original, dd_slice_of((uint8_t*)orig_buf, sizeof orig_buf));
	}
	const int64_t modified = iw3_date_pack_modified(&md->dates);
	if (iw3_date_is_valid(modified))
	{
		f.modified = exif_date_text(modified, dd_slice_of((uint8_t*)mod_buf, sizeof mod_buf));
	}
	const int64_t created = iw3_date_pack_created(&md->dates);
	if (iw3_date_is_valid(created))
	{
		f.digitized = exif_date_text(created, dd_slice_of((uint8_t*)dig_buf, sizeof dig_buf));
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);

	size_t tiff_size = 0;
	dd_status st = lf_make_exif(&f, &scratch, dd_slice_of(NULL, 0), &tiff_size, error);
	if (st != DD_OK && st != DD_TOO_SMALL)
	{
		dd_arena_free(&scratch);
		return st;
	}

	iw3_array_clear(out);
	st = iw3_array_reserve(out, sizeof exif_sig + tiff_size);
	if (st != DD_OK)
	{
		dd_arena_free(&scratch);
		return st;
	}

	st = iw3_array_append(out, dd_view_u8_make(exif_sig, sizeof exif_sig));
	if (st != DD_OK)
	{
		dd_arena_free(&scratch);
		return st;
	}

	const size_t base = out->count;
	out->count = base + tiff_size;
	size_t written = 0;
	st = lf_make_exif(&f, &scratch, dd_slice_of(out->p + base, tiff_size), &written, error);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		iw3_array_clear(out);
		return st;
	}
	out->count = base + written;
	return DD_OK;
}

static const char* directory_title(uint32_t ifd)
{
	switch (ifd)
	{
	case 0: return "Main image (IFD0)";
	case 1: return "Thumbnail (IFD1)";
	case 2: return "Exif";
	case 3: return "GPS";
	case 4: return "Interoperability";
	default: return "Other";
	}
}

static uint16_t read_u16(const uint8_t* q, bool little)
{
	return little ? (uint16_t)((uint16_t)q[0] | (uint16_t)((uint32_t)q[1] << 8u))
	              : (uint16_t)(((uint32_t)q[0] << 8u) | (uint16_t)q[1]);
}

static uint32_t read_u32(const uint8_t* q, bool little)
{
	return little ? ((uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24))
	              : (((uint32_t)q[0] << 24) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 8) | (uint32_t)q[3]);
}

static bool read_listed_number(const lf_exif_listing* listing, uint32_t tag, double* out)
{
	const lf_exif_listing_directory_list dirs = lf_exif_listing_directories(listing);
	for (size_t di = 0; di < dirs.len; ++di)
	{
		const lf_exif_listing_directory* directory = &dirs.p[di];
		if (directory->directory != (uint32_t)LF_EXIF_DIRECTORY_EXIF)
		{
			continue;
		}

		const lf_exif_listing_entry_list entries = lf_exif_directory_entries(listing, directory);
		for (size_t ei = 0; ei < entries.len; ++ei)
		{
			const lf_exif_listing_entry* e = &entries.p[ei];
			if (e->tag != tag)
			{
				continue;
			}
			const dd_view_u8 bytes = dd_block_bytes(&listing->block, e->bytes);
			if (bytes.len == 0 || e->count == 0)
			{
				return false;
			}

			size_t size = 0;
			switch (e->type)
			{
			case 3:
			case 8: size = 2; break;
			case 4:
			case 9: size = 4; break;
			case 5:
			case 10: size = 8; break;
			default: return false;
			}

			if (bytes.len < size)
			{
				return false;
			}

			const bool little = listing->little_endian != 0;
			const uint8_t* p = bytes.p;
			switch (e->type)
			{
			case 3: *out = (double)read_u16(p, little); return true;
			case 8: *out = (double)(int16_t)read_u16(p, little); return true;
			case 4: *out = (double)read_u32(p, little); return true;
			case 9: *out = (double)(int32_t)read_u32(p, little); return true;
			case 5:
			{
				const uint32_t den = read_u32(p + 4, little);
				if (den == 0) return false;
				*out = (double)read_u32(p, little) / (double)den;
				return true;
			}
			default:
			{
				const int32_t den = (int32_t)read_u32(p + 4, little);
				if (den == 0) return false;
				*out = (double)(int32_t)read_u32(p, little) / (double)den;
				return true;
			}
			}
		}
		return false;
	}
	return false;
}

typedef struct thumb_sink_state
{
	iw3_image* surface;
} thumb_sink_state;

static dd_image_slice thumb_sink_allocate(void* ctx, const lf_frame_info* frame)
{
	thumb_sink_state* self = (thumb_sink_state*)ctx;
	if (frame->width == 0 || frame->height == 0 || frame->width > 4096 || frame->height > 4096)
	{
		dd_image_slice empty;
		memset(&empty, 0, sizeof empty);
		return empty;
	}
	iw3_image* img = iw3_image_create(DD_PIXEL_BGRX8, (int32_t)frame->width, (int32_t)frame->height);
	if (img == NULL)
	{
		dd_image_slice empty;
		memset(&empty, 0, sizeof empty);
		return empty;
	}
	self->surface = img;
	return img->pixels;
}

static const iw3_image* decode_embedded_thumbnail(dd_view_u8 bytes)
{
	if (bytes.len < 16 || bytes.p == NULL)
	{
		return NULL;
	}
	dd_view_file vf;
	vf.bytes = bytes;
	const dd_file_reader reader = dd_view_file_reader(&vf);

	thumb_sink_state sink;
	sink.surface = NULL;

	lf_image_sink table;
	memset(&table, 0, sizeof table);
	table.ctx = &sink;
	table.allocate = thumb_sink_allocate;

	lf_decode_options options = lf_decode_options_default();
	options.target_width = 256;
	options.target_height = 256;
	options.fit_within_target = true;
	options.map_to_srgb = true;

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	lf_decode_outcome outcome;
	memset(&outcome, 0, sizeof outcome);
	dd_error err;
	memset(&err, 0, sizeof err);
	const dd_status st = lf_decode(&reader, &options, iw3_alloc(), &scratch, &table, &outcome, &err);
	dd_arena_free(&scratch);

	if (st != DD_OK || sink.surface == NULL)
	{
		iw3_image_release(sink.surface);
		return NULL;
	}
	return sink.surface;
}

static dd_status exif_listing_to_info(const lf_exif_listing* listing, iw3_metadata_kv_list* out)
{
	dd_status st = DD_OK;
	const lf_exif_listing_directory_list dirs = lf_exif_listing_directories(listing);
	for (size_t di = 0; di < dirs.len; ++di)
	{
		const lf_exif_listing_directory* directory = &dirs.p[di];
		const lf_exif_listing_entry_list entries = lf_exif_directory_entries(listing, directory);

		char key_buf[128];
		char id_buf[64];
		(void)snprintf(key_buf, sizeof key_buf, "%s (%zu)", directory_title(directory->directory), entries.len);
		(void)snprintf(id_buf, sizeof id_buf, "exif.ifd.%u", directory->directory);

		iw3_metadata_kv section;
		memset(&section, 0, sizeof section);
		section.key = iw3_cs(key_buf);
		section.container = true;
		section.id = iw3_cs(id_buf);
		section.open_by_default = directory->directory == (uint32_t)LF_EXIF_DIRECTORY_EXIF;
		st = iw3_metadata_kv_list_add(out, &section);
		if (st != DD_OK)
		{
			return st;
		}

		for (size_t ei = 0; ei < entries.len; ++ei)
		{
			const lf_exif_listing_entry* e = &entries.p[ei];
			const dd_string rendered = dd_block_string(&listing->block, e->value);
			const dd_view_u8 bytes = dd_block_bytes(&listing->block, e->bytes);
			const dd_string vendor = vendor_blob_name(bytes);
			const bool readable = vendor.len == 0 && (rendered.len != 0 || bytes.len <= 4) &&
			                      !is_junk(rendered.p, rendered.len) && !is_binary_text(rendered);

			char row_key[64];
			char row_val[128];
			char row_shape[64];
			char row_id[64];

			dd_string key_str;
			if (e->has_name != 0)
			{
				key_str = dd_block_string(&listing->block, e->name);
			}
			else
			{
				(void)snprintf(row_key, sizeof row_key, "Tag 0x%04x", e->tag);
				key_str = iw3_cs(row_key);
			}

			dd_string val_str;
			if (readable)
			{
				val_str = rendered;
			}
			else
			{
				const dd_string label = vendor.len != 0 ? vendor : iw3_cs("binary");
				(void)snprintf(row_val, sizeof row_val, "%.*s, %zu bytes", (int)label.len, (const char*)label.p,
				               bytes.len);
				val_str = iw3_cs(row_val);
			}

			const dd_string type_name = lf_exif_type_name((uint16_t)e->type);
			(void)snprintf(row_shape, sizeof row_shape, "%.*s x%u, 0x%04x", (int)type_name.len,
			               (const char*)type_name.p, e->count, e->tag);
			(void)snprintf(row_id, sizeof row_id, "exif.%u.%04x", directory->directory, e->tag);

			iw3_metadata_kv row;
			memset(&row, 0, sizeof row);
			row.key = key_str;
			row.value = val_str;
			row.depth = 1;
			row.shape = iw3_cs(row_shape);
			row.id = iw3_cs(row_id);

			if (e->tag == 0x02bc && bytes.len != 0) /* TIFF XMLPacket holds XMP. */
			{
				iw3_metadata_kv_list properties;
				iw3_metadata_kv_list_init(&properties);
				st = iw3_metadata_xmp_to_info(bytes, &properties, NULL, NULL);
				const bool has_properties = st == DD_OK && properties.items.count != 0;
				if (has_properties)
				{
					row.value = iw3_string_empty();
					row.container = true;
					row.open_by_default = true;
					st = iw3_metadata_kv_list_add(out, &row);
					for (size_t i = 0; i < properties.items.count && st == DD_OK; ++i)
					{
						iw3_metadata_kv property = *(const iw3_metadata_kv*)iw3_array_at(&properties.items, i);
						if (property.depth == 0) property.open_by_default = true;
						property.depth += row.depth + 1;
						st = iw3_metadata_kv_list_add(out, &property);
					}
				}
				iw3_metadata_kv_list_free(&properties);
				if (st != DD_OK && st != DD_MALFORMED) return st;
				if (has_properties) continue;
			}

			if (bytes.len != 0)
			{
				const size_t kept = iw3_min_size(bytes.len, IW3_MAX_HEX_DUMP_BYTES);
				row.detail_kind = IW3_META_DETAIL_BINARY;
				row.detail.binary.bytes = dd_view_u8_make(bytes.p, kept);
				row.detail.binary.is_image = false;
			}

			st = iw3_metadata_kv_list_add(out, &row);
			if (st != DD_OK)
			{
				return st;
			}
		}
	}

	const lf_exif_maker_note_value_list maker_notes = lf_exif_listing_maker_notes(listing);
	if (maker_notes.len != 0)
	{
		char title_buf[128];
		(void)snprintf(title_buf, sizeof title_buf, "MakerNote");

		for (size_t di = 0; di < dirs.len; ++di)
		{
			const lf_exif_listing_entry_list entries = lf_exif_directory_entries(listing, &dirs.p[di]);
			bool found_make = false;
			for (size_t ei = 0; ei < entries.len; ++ei)
			{
				if (entries.p[ei].tag == 0x010fu)
				{
					const dd_string trimmed = txt_str_trim(dd_block_string(&listing->block, entries.p[ei].value));
					if (trimmed.len != 0 && !is_binary_text(trimmed))
					{
						(void)snprintf(title_buf, sizeof title_buf, "MakerNote (%.*s)", (int)trimmed.len,
						               (const char*)trimmed.p);
					}
					found_make = true;
					break;
				}
			}
			if (found_make)
			{
				break;
			}
		}

		char sec_key[160];
		(void)snprintf(sec_key, sizeof sec_key, "%s (%zu)", title_buf, maker_notes.len);

		iw3_metadata_kv section;
		memset(&section, 0, sizeof section);
		section.key = iw3_cs(sec_key);
		section.container = true;
		section.id = iw3_cs("exif.mnote");
		st = iw3_metadata_kv_list_add(out, &section);
		if (st != DD_OK)
		{
			return st;
		}

		for (size_t mi = 0; mi < maker_notes.len; ++mi)
		{
			const lf_exif_maker_note_value* v = &maker_notes.p[mi];
			const dd_string rendered = dd_block_string(&listing->block, v->value);
			const bool readable = rendered.len != 0 && !is_junk(rendered.p, rendered.len) && !is_binary_text(rendered);

			char row_key[64];
			char row_shape[32];
			char row_id[48];

			dd_string key_str;
			if (v->has_name != 0)
			{
				key_str = dd_block_string(&listing->block, v->name);
			}
			else
			{
				(void)snprintf(row_key, sizeof row_key, "Tag 0x%04x", v->id);
				key_str = iw3_cs(row_key);
			}

			(void)snprintf(row_shape, sizeof row_shape, "0x%04x", v->id);
			(void)snprintf(row_id, sizeof row_id, "exif.mnote.%04x", v->id);

			iw3_metadata_kv row;
			memset(&row, 0, sizeof row);
			row.key = key_str;
			row.value = readable ? rendered : iw3_cs("binary");
			row.depth = 1;
			row.shape = iw3_cs(row_shape);
			row.id = iw3_cs(row_id);
			st = iw3_metadata_kv_list_add(out, &row);
			if (st != DD_OK)
			{
				return st;
			}
		}
	}

	/* Derived camera metrics, matching Diffractor's EXIF listing. */
	{
		double focal_length = 0.0;
		double focal_35 = 0.0;
		double f_number = 0.0;
		double exposure = 0.0;
		double pixel_x = 0.0;
		double pixel_y = 0.0;

		const bool has_focal = read_listed_number(listing, 0x920a, &focal_length) && focal_length > 0.0;
		const bool has_focal_35 = read_listed_number(listing, 0xa405, &focal_35) && focal_35 > 0.0;
		const bool has_f_number = read_listed_number(listing, 0x829d, &f_number) && f_number > 0.0;
		const bool has_exposure = read_listed_number(listing, 0x829a, &exposure) && exposure > 0.0;
		const bool has_pixels = read_listed_number(listing, 0xa002, &pixel_x) &&
		                        read_listed_number(listing, 0xa003, &pixel_y) && pixel_x > 0.0 && pixel_y > 0.0;

		const double crop = (has_focal && has_focal_35) ? focal_35 / focal_length : 0.0;
		const double coc = crop > 0.0 ? 0.03 / crop : 0.0;

		iw3_metadata_kv derived[6];
		char val_bufs[6][64];
		char id_bufs[6][48];
		size_t derived_count = 0;

		if (crop > 0.0)
		{
			memset(&derived[derived_count], 0, sizeof derived[0]);
			(void)snprintf(val_bufs[derived_count], sizeof val_bufs[0], "%.2fx", crop);
			derived[derived_count].key = iw3_cs("Crop factor");
			derived[derived_count].value = iw3_cs(val_bufs[derived_count]);
			derived[derived_count].shape = iw3_cs("focal.35 / focal");
			derived_count++;
		}
		if (has_focal_35)
		{
			const double fov = iw3_rad2deg(2.0 * atan(36.0 / (2.0 * focal_35)));
			memset(&derived[derived_count], 0, sizeof derived[0]);
			(void)snprintf(val_bufs[derived_count], sizeof val_bufs[0], "%.1f\xC2\xB0 horizontal", fov);
			derived[derived_count].key = iw3_cs("Field of view");
			derived[derived_count].value = iw3_cs(val_bufs[derived_count]);
			derived[derived_count].shape = iw3_cs("36mm / focal.35");
			derived_count++;
		}
		if (coc > 0.0)
		{
			memset(&derived[derived_count], 0, sizeof derived[0]);
			(void)snprintf(val_bufs[derived_count], sizeof val_bufs[0], "%.3f mm", coc);
			derived[derived_count].key = iw3_cs("Circle of confusion");
			derived[derived_count].value = iw3_cs(val_bufs[derived_count]);
			derived[derived_count].shape = iw3_cs("0.03mm / crop");
			derived_count++;
		}
		if (coc > 0.0 && has_f_number)
		{
			const double hyperfocal = (focal_length * focal_length) / (f_number * coc) + focal_length;
			memset(&derived[derived_count], 0, sizeof derived[0]);
			(void)snprintf(val_bufs[derived_count], sizeof val_bufs[0], "%.2f m", hyperfocal / 1000.0);
			derived[derived_count].key = iw3_cs("Hyperfocal distance");
			derived[derived_count].value = iw3_cs(val_bufs[derived_count]);
			derived[derived_count].shape = iw3_cs("focal2 / (fnumber x coc)");
			derived_count++;
		}
		if (has_f_number && has_exposure)
		{
			const double light_value = 2.0 * log2(f_number) - log2(exposure);
			memset(&derived[derived_count], 0, sizeof derived[0]);
			(void)snprintf(val_bufs[derived_count], sizeof val_bufs[0], "%.1f EV", light_value);
			derived[derived_count].key = iw3_cs("Light value");
			derived[derived_count].value = iw3_cs(val_bufs[derived_count]);
			derived[derived_count].shape = iw3_cs("aperture + shutter, ISO 100");
			derived_count++;
		}
		if (has_pixels)
		{
			const double megapixels = (pixel_x * pixel_y) / 1000000.0;
			memset(&derived[derived_count], 0, sizeof derived[0]);
			(void)snprintf(val_bufs[derived_count], sizeof val_bufs[0], "%.1f MP", megapixels);
			derived[derived_count].key = iw3_cs("Megapixels");
			derived[derived_count].value = iw3_cs(val_bufs[derived_count]);
			derived[derived_count].shape = iw3_cs("width x height");
			derived_count++;
		}

		if (derived_count != 0)
		{
			char sec_key[64];
			(void)snprintf(sec_key, sizeof sec_key, "Derived (%zu)", derived_count);
			iw3_metadata_kv section;
			memset(&section, 0, sizeof section);
			section.key = iw3_cs(sec_key);
			section.container = true;
			section.id = iw3_cs("exif.derived");
			st = iw3_metadata_kv_list_add(out, &section);
			if (st != DD_OK)
			{
				return st;
			}

			for (size_t i = 0; i < derived_count; ++i)
			{
				(void)snprintf(id_bufs[i], sizeof id_bufs[0], "exif.derived.%zu", i);
				derived[i].depth = 1;
				derived[i].id = iw3_cs(id_bufs[i]);
				st = iw3_metadata_kv_list_add(out, &derived[i]);
				if (st != DD_OK)
				{
					return st;
				}
			}
		}
	}

	{
		const dd_view_u8 thumbnail = dd_block_bytes(&listing->block, listing->thumbnail);
		if (thumbnail.len != 0)
		{
			char val_buf[64];
			(void)snprintf(val_buf, sizeof val_buf, "%zu bytes", thumbnail.len);

			iw3_metadata_kv row;
			memset(&row, 0, sizeof row);
			row.key = iw3_cs("Embedded thumbnail");
			row.value = iw3_cs(val_buf);
			row.id = iw3_cs("exif.thumbnail");
			row.shape = iw3_cs("binary");

			const iw3_image* thumb_surface = decode_embedded_thumbnail(thumbnail);
			if (thumb_surface != NULL)
			{
				row.detail_kind = IW3_META_DETAIL_IMAGE;
				row.detail.image = thumb_surface;
			}
			else
			{
				const size_t kept = iw3_min_size(thumbnail.len, IW3_MAX_HEX_DUMP_BYTES);
				row.detail_kind = IW3_META_DETAIL_BINARY;
				row.detail.binary.bytes = dd_view_u8_make(thumbnail.p, kept);
				row.detail.binary.is_image = false;
			}
			st = iw3_metadata_kv_list_add(out, &row);
			if (thumb_surface != NULL)
			{
				iw3_image_release(thumb_surface);
			}
		}
	}

	return st;
}

dd_status iw3_metadata_exif_to_info(dd_view_u8 data, iw3_metadata_kv_list* out, dd_error* error)
{
	LD_CHECK(out != NULL);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);

	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();

	const lf_exif_listing* listing = NULL;
	dd_status st = lf_list_exif(data, NULL, &scratch, &pack, &listing, error);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		return st;
	}

	st = exif_listing_to_info(listing, out);
	if (pack.allocated && listing != NULL)
	{
		dd_block_free(&listing->block, pack.alloc);
	}
	return st;
}

/* ---- IPTC metadata ------------------------------------------------------------------------------------------- */

dd_status iw3_metadata_iptc_to_info(dd_view_u8 cs, iw3_metadata_kv_list* out, dd_error* error)
{
	LD_CHECK(out != NULL);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);

	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();

	const lf_iptc_listing* listing = NULL;
	dd_status st = lf_list_iptc(cs, &scratch, &pack, &listing, error);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		return st;
	}

	const lf_iptc_listing_entry_list entries = lf_iptc_listing_entries(listing);
	for (size_t i = 0; i < entries.len; ++i)
	{
		char id_buf[32];
		(void)snprintf(id_buf, sizeof id_buf, "iptc.%zu", i);
		iw3_metadata_kv row;
		memset(&row, 0, sizeof row);
		row.key = dd_block_string(&listing->block, entries.p[i].title);
		row.value = dd_block_string(&listing->block, entries.p[i].value);
		row.id = iw3_cs(id_buf);
		st = iw3_metadata_kv_list_add(out, &row);
		if (st != DD_OK)
		{
			break;
		}
	}

	if (pack.allocated && listing != NULL)
	{
		dd_block_free(&listing->block, pack.alloc);
	}
	return st;
}

/* ---- XMP metadata -------------------------------------------------------------------------------------------- */

dd_string iw3_probe_xmp_path(dd_string src_path, dd_string xmp_name, dd_slice_u8 out)
{
	if (xmp_name.len != 0)
	{
		const dd_string folder = sys_path_folder(src_path);
		if (folder.len == 0)
		{
			return iw3_text_copy(out, xmp_name);
		}
		return iw3_path_combine(folder, xmp_name, out);
	}
	const dd_string ext = sys_path_extension(src_path);
	const size_t stem_len = src_path.len - ext.len;
	iw3_text_copy(out, dd_string_make(src_path.p, stem_len));
	return iw3_text_append(out, iw3_cs(".xmp"));
}

static dd_string xmp_schema_title(dd_string ns)
{
	if (dd_string_eq(ns, iw3_cs("http://purl.org/dc/elements/1.1/"))) return iw3_cs("Dublin Core");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/xap/1.0/"))) return iw3_cs("XMP Basic");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/xap/1.0/rights/"))) return iw3_cs("XMP Rights");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/xap/1.0/mm/"))) return iw3_cs("XMP Media Management");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/xap/1.0/sType/ResourceEvent#"))) return iw3_cs("Resource Event");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/xap/1.0/sType/ResourceRef#"))) return iw3_cs("Resource Reference");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/photoshop/1.0/"))) return iw3_cs("Photoshop");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/camera-raw-settings/1.0/"))) return iw3_cs("Camera Raw");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/exif/1.0/"))) return iw3_cs("Exif");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/exif/1.0/aux/"))) return iw3_cs("Exif Auxiliary");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/tiff/1.0/"))) return iw3_cs("TIFF");
	if (dd_string_eq(ns, iw3_cs("http://iptc.org/std/Iptc4xmpCore/1.0/xmlns/"))) return iw3_cs("IPTC Core");
	if (dd_string_eq(ns, iw3_cs("http://iptc.org/std/Iptc4xmpExt/2008-02-29/"))) return iw3_cs("IPTC Extension");
	if (dd_string_eq(ns, iw3_cs("http://ns.adobe.com/xmp/1.0/DynamicMedia/"))) return iw3_cs("Dynamic Media");
	if (dd_string_eq(ns, iw3_cs("http://ns.microsoft.com/photo/1.0/"))) return iw3_cs("Microsoft Photo");
	if (dd_string_eq(ns, iw3_cs("http://ns.google.com/photos/1.0/camera/"))) return iw3_cs("Google Camera");
	return dd_string_make(NULL, 0);
}

static int32_t xmp_path_depth(dd_string path)
{
	int32_t depth = 0;
	for (size_t i = 0; i < path.len; ++i)
	{
		if (path.p[i] == '/' || path.p[i] == '[')
		{
			++depth;
		}
	}
	return depth;
}

static dd_string xmp_shape(lf_xmp_option options, int32_t array_count, dd_slice_u8 out)
{
	out.p[0] = 0;
	if (lf_xmp_is_array(options))
	{
		const char* kind = "Bag";
		if (lf_xmp_is_alt_text(options)) kind = "Alt (language)";
		else if (lf_xmp_is_alternate(options)) kind = "Alt";
		else if (lf_xmp_is_ordered(options)) kind = "Seq";
		(void)snprintf((char*)out.p, out.len, "%s (%d)", kind, array_count);
	}
	else if (lf_xmp_is_struct(options))
	{
		iw3_text_copy(out, iw3_cs("Struct"));
	}
	if (lf_xmp_is_qualifier_node(options))
	{
		if (out.p[0] != 0)
		{
			iw3_text_append(out, iw3_cs(", "));
		}
		iw3_text_append(out, iw3_cs("qualifier"));
	}
	return iw3_text_of(dd_view_u8_make(out.p, out.len));
}

dd_status iw3_metadata_xmp_to_info(dd_view_u8 xmp, iw3_metadata_kv_list* out, bool* parsed, dd_error* error)
{
	LD_CHECK(out != NULL);
	if (parsed != NULL)
	{
		*parsed = false;
	}

	dd_string text = dd_string_make(xmp.p, xmp.len);
	if (text.len > sizeof IW3_XMP_SIGNATURE && memcmp(text.p, IW3_XMP_SIGNATURE, sizeof IW3_XMP_SIGNATURE) == 0)
	{
		text = dd_string_make(text.p + sizeof IW3_XMP_SIGNATURE, text.len - sizeof IW3_XMP_SIGNATURE);
	}
	const bool complete = string_contains(text, iw3_cs("</rdf:RDF>"));

	lf_xmp_meta* meta = NULL;
	dd_status st = lf_xmp_meta_create(iw3_alloc(), &meta);
	if (st != DD_OK)
	{
		return st;
	}

	if (!lf_xmp_meta_parse(meta, text))
	{
		const dd_error err = lf_xmp_meta_status(meta);
		if (error != NULL)
		{
			*error = err;
		}
		lf_xmp_meta_destroy(meta, iw3_alloc());
		return err.status != DD_OK ? err.status : DD_MALFORMED;
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();

	const lf_xmp_property_listing* listing = NULL;
	st = lf_xmp_list_properties(meta, &scratch, &pack, &listing, error);
	dd_arena_free(&scratch);
	if (st != DD_OK)
	{
		lf_xmp_meta_destroy(meta, iw3_alloc());
		return st;
	}

	const lf_xmp_property_info_list items = lf_xmp_property_listing_items(listing);
	char current_schema[512];
	current_schema[0] = 0;
	dd_string current_schema_str = dd_string_make(NULL, 0);
	const size_t initial_count = out->items.count;

	for (size_t i = 0; i < items.len; ++i)
	{
		const lf_xmp_property_info* node = &items.p[i];
		const dd_string schema = dd_block_string(&listing->block, node->schema);
		const dd_string path = dd_block_string(&listing->block, node->path);
		if (lf_xmp_is_schema(node->options) || path.len == 0)
		{
			continue;
		}

		if (!dd_string_eq(schema, current_schema_str))
		{
			current_schema_str = iw3_text_copy(dd_slice_of((uint8_t*)current_schema, sizeof current_schema), schema);
			const dd_string title = xmp_schema_title(schema);

			char sec_id[600];
			(void)snprintf(sec_id, sizeof sec_id, "xmp.ns.%.*s", (int)schema.len, (const char*)schema.p);

			iw3_metadata_kv section;
			memset(&section, 0, sizeof section);
			section.key = title.len != 0 ? title : schema;
			section.container = true;
			section.id = iw3_cs(sec_id);
			if (title.len != 0)
			{
				section.shape = schema;
			}
			st = iw3_metadata_kv_list_add(out, &section);
			if (st != DD_OK)
			{
				break;
			}
		}

		const bool is_container = lf_xmp_is_array(node->options) || lf_xmp_is_struct(node->options);
		const int32_t array_count = lf_xmp_is_array(node->options) ? lf_xmp_count_array_items(meta, schema, path) : 0;

		char row_id[600];
		(void)snprintf(row_id, sizeof row_id, "xmp.%.*s", (int)path.len, (const char*)path.p);

		char shape_buf[64];
		const dd_string shape = xmp_shape(node->options, array_count,
		                                  dd_slice_of((uint8_t*)shape_buf, sizeof shape_buf));
		const dd_string full_val = dd_block_string(&listing->block, node->value);

		iw3_metadata_kv row;
		memset(&row, 0, sizeof row);
		row.key = path;
		row.depth = xmp_path_depth(path) + 1;
		row.container = is_container;
		row.id = iw3_cs(row_id);
		row.shape = shape;

		if (full_val.len > IW3_XMP_INLINE_VALUE_LIMIT)
		{
			char trunc_buf[IW3_XMP_INLINE_VALUE_LIMIT + 8];
			const dd_string prefix = iw3_text_copy(dd_slice_of((uint8_t*)trunc_buf, IW3_XMP_INLINE_VALUE_LIMIT + 1),
			                                       full_val);
			memcpy(trunc_buf + prefix.len, "\xE2\x80\xA6", 3);
			trunc_buf[prefix.len + 3] = 0;
			row.value = dd_string_make((const uint8_t*)trunc_buf, prefix.len + 3);
			row.detail_kind = IW3_META_DETAIL_TEXT;
			row.detail.text = full_val;
		}
		else
		{
			row.value = full_val;
		}

		st = iw3_metadata_kv_list_add(out, &row);
		if (st != DD_OK)
		{
			break;
		}
	}

	if (st == DD_OK && parsed != NULL)
	{
		*parsed = (out->items.count > initial_count) || complete;
	}

	if (pack.allocated && listing != NULL)
	{
		dd_block_free(&listing->block, pack.alloc);
	}
	lf_xmp_meta_destroy(meta, iw3_alloc());
	return st;
}

/* ---- ICC colour profiles ------------------------------------------------------------------------------------- */

dd_status iw3_metadata_icc_to_info(dd_view_u8 data, bool hdr, iw3_metadata_kv_list* out, dd_error* error)
{
	LD_CHECK(out != NULL);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);

	dd_pack pack;
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw3_alloc();

	const lf_structure_listing* listing = NULL;
	dd_status st = lf_list_icc(data, &scratch, &pack, &listing, error);
	if (st != DD_OK)
	{
		dd_arena_free(&scratch);
		return st;
	}

	const lf_structure_row_list rows = lf_structure_listing_rows(listing);
	const size_t base_index = out->items.count;
	st = iw3_to_metadata_kv(&listing->block, rows, out);
	if (st == DD_OK)
	{
		size_t insert_at = out->items.count;
		bool found_summary = false;
		for (size_t i = base_index; i < out->items.count; ++i)
		{
			const iw3_metadata_kv* r = (const iw3_metadata_kv*)iw3_array_at(&out->items, i);
			if (!found_summary)
			{
				if (r->container && dd_string_eq(r->id, iw3_cs("icc.summary")))
				{
					found_summary = true;
				}
			}
			else if (r->container || r->depth < 1)
			{
				insert_at = i;
				break;
			}
		}

		if (found_summary)
		{
			dd_string shown = iw3_cs("without the profile");
			if (hdr)
			{
				shown = iw3_cs("by its HDR description, not the profile");
			}
			else
			{
				lf_srgb_mapping mapping = LF_SRGB_MAPPING_UNMAPPED;
				if (lf_icc_srgb_mapping(data, &scratch, &mapping) == DD_OK)
				{
					switch (mapping)
					{
					case LF_SRGB_MAPPING_MAPPED: shown = iw3_cs("mapped to sRGB"); break;
					case LF_SRGB_MAPPING_SRGB: shown = iw3_cs("as sRGB"); break;
					case LF_SRGB_MAPPING_UNMAPPED: shown = iw3_cs("without the profile"); break;
					}
				}
			}

			iw3_metadata_kv row;
			memset(&row, 0, sizeof row);
			row.key = iw3_cs("Shown");
			row.value = shown;
			row.depth = 1;
			st = iw3_metadata_kv_list_add(out, &row);
			if (st == DD_OK && insert_at < out->items.count - 1)
			{
				const iw3_metadata_kv inserted = *(const iw3_metadata_kv*)iw3_array_at(&out->items,
				                                                                       out->items.count - 1);
				uint8_t* p = out->items.p;
				const size_t stride = out->items.stride;
				memmove(p + (insert_at + 1) * stride, p + insert_at * stride,
				        (out->items.count - 1 - insert_at) * stride);
				memcpy(p + insert_at * stride, &inserted, stride);
			}
		}
	}

	dd_arena_free(&scratch);
	if (pack.allocated && listing != NULL)
	{
		dd_block_free(&listing->block, pack.alloc);
	}
	return st;
}

/* ---- Verbose metadata inspection ----------------------------------------------------------------------------- */

void iw3_verbose_info_init(iw3_verbose_info* info)
{
	memset(info, 0, sizeof *info);
	iw3_array_init(&info->streams, sizeof(iw3_verbose_stream));
	iw3_array_init(&info->blocks, sizeof(iw3_verbose_block));
}

void iw3_verbose_info_free(iw3_verbose_info* info)
{
	if (info == NULL)
	{
		return;
	}
	for (size_t i = 0; i < info->blocks.count; ++i)
	{
		iw3_verbose_block* b = (iw3_verbose_block*)iw3_array_at(&info->blocks, i);
		iw3_array_free(&b->raw);
		iw3_metadata_kv_list_free(&b->rows);
	}
	iw3_array_free(&info->blocks);
	iw3_array_free(&info->streams);
}

bool iw3_verbose_info_has_content(const iw3_verbose_info* info)
{
	if (info == NULL)
	{
		return false;
	}
	if (info->streams.count != 0)
	{
		return true;
	}
	for (size_t i = 0; i < info->blocks.count; ++i)
	{
		const iw3_verbose_block* b = (const iw3_verbose_block*)iw3_array_at(&info->blocks, i);
		if (b->rows.items.count != 0 || b->raw.count != 0 || !b->parsed)
		{
			return true;
		}
	}
	return false;
}

dd_string iw3_verbose_standard_name(iw3_verbose_standard standard)
{
	switch (standard)
	{
	case IW3_VERBOSE_MEDIA: return iw3_cs("Media");
	case IW3_VERBOSE_RAW: return iw3_cs("Raw");
	case IW3_VERBOSE_EXIF: return iw3_cs("EXIF");
	case IW3_VERBOSE_IPTC: return iw3_cs("IPTC");
	case IW3_VERBOSE_XMP: return iw3_cs("XMP");
	case IW3_VERBOSE_ICC: return iw3_cs("ICC");
	case IW3_VERBOSE_STRUCTURE: return iw3_cs("Structure");
	}
	return iw3_cs("Metadata");
}

dd_string iw3_verbose_format_block_title(const iw3_verbose_block* block, dd_slice_u8 out)
{
	if (block == NULL || out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	int32_t value_count = 0;
	for (size_t i = 0; i < block->rows.items.count; ++i)
	{
		const iw3_metadata_kv* r = (const iw3_metadata_kv*)iw3_array_at(&block->rows.items, i);
		if (!r->container)
		{
			++value_count;
		}
	}

	const dd_string name = iw3_verbose_standard_name(block->standard);
	char summary[128];
	summary[0] = 0;
	const dd_slice_u8 sum_slice = dd_slice_of((uint8_t*)summary, sizeof summary);

	if (block->bytes > 0)
	{
		char sz_buf[64];
		const dd_string sz = iw3_format_magnitude(block->bytes, dd_slice_of((uint8_t*)sz_buf, sizeof sz_buf));
		iw3_text_append(sum_slice, sz);
	}
	if (value_count > 0)
	{
		if (summary[0] != 0)
		{
			iw3_text_append(sum_slice, iw3_cs(", "));
		}
		char vc[32];
		(void)snprintf(vc, sizeof vc, "%d values", value_count);
		iw3_text_append(sum_slice, iw3_cs(vc));
	}
	if (!block->parsed)
	{
		if (summary[0] != 0)
		{
			iw3_text_append(sum_slice, iw3_cs(", "));
		}
		iw3_text_append(sum_slice, iw3_cs("not understood"));
	}

	if (summary[0] != 0)
	{
		const int n = snprintf((char*)out.p, out.len, "%.*s  (%s)", (int)name.len, (const char*)name.p, summary);
		if (n > 0)
		{
			const size_t len = (size_t)n < out.len ? (size_t)n : out.len - 1;
			out.p[len] = 0;
			return dd_string_make(out.p, len);
		}
	}
	return iw3_text_copy(out, name);
}

dd_string iw3_format_hex_dump(dd_view_u8 bytes, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	out.p[0] = 0;
	if (bytes.len == 0 || bytes.p == NULL)
	{
		return dd_string_make(out.p, 0);
	}

	const size_t per_line = 16;
	const size_t shown_max = 4096;
	const size_t shown = iw3_min_size(bytes.len, shown_max);
	txt_str_out writer = txt_str_out_make(dd_slice_of(out.p, out.len - 1));

	for (size_t offset = 0; offset < shown; offset += per_line)
	{
		if (offset != 0)
		{
			txt_str_out_byte(&writer, '\n');
		}
		char hdr[32];
		(void)snprintf(hdr, sizeof hdr, "%08zx  ", offset);
		txt_str_out_add(&writer, iw3_cs(hdr));

		for (size_t i = 0; i < per_line; ++i)
		{
			if (offset + i < shown)
			{
				char hex[4];
				(void)snprintf(hex, sizeof hex, "%02x ", (uint32_t)bytes.p[offset + i]);
				txt_str_out_add(&writer, iw3_cs(hex));
			}
			else
			{
				txt_str_out_add(&writer, iw3_cs("   "));
			}
			if (i == 7)
			{
				txt_str_out_byte(&writer, ' ');
			}
		}
		txt_str_out_byte(&writer, ' ');
		for (size_t i = 0; i < per_line && offset + i < shown; ++i)
		{
			const uint8_t b = bytes.p[offset + i];
			txt_str_out_byte(&writer, (b >= 0x20 && b < 0x7f) ? b : (uint8_t)'.');
		}
	}

	if (bytes.len > shown)
	{
		char tail[64];
		(void)snprintf(tail, sizeof tail, "\n... (%zu more bytes)", bytes.len - shown);
		txt_str_out_add(&writer, iw3_cs(tail));
	}

	const size_t final_len = writer.len < out.len - 1 ? writer.len : out.len - 1;
	out.p[final_len] = 0;
	return dd_string_make(out.p, final_len);
}

dd_string iw3_verbose_format_sample_rate(int32_t sample_rate, dd_slice_u8 out)
{
	if (sample_rate <= 0)
	{
		return dd_string_make(NULL, 0);
	}
	return iw3_format_audio_sample_rate((uint32_t)sample_rate, out);
}

dd_string iw3_verbose_format_channels(int32_t channels, dd_slice_u8 out)
{
	return iw3_format_audio_channels(channels, out);
}

dd_string iw3_verbose_format_bitrate(int64_t bits_per_second, dd_slice_u8 out)
{
	return iw3_format_bit_rate(bits_per_second, out);
}

static iw3_verbose_block* push_verbose_block(iw3_verbose_info* out, iw3_verbose_standard std_kind, uint64_t bytes,
                                             bool parsed)
{
	iw3_verbose_block* b = (iw3_verbose_block*)iw3_array_push(&out->blocks);
	if (b == NULL)
	{
		return NULL;
	}
	b->standard = std_kind;
	b->bytes = bytes;
	b->parsed = parsed;
	iw3_array_init(&b->raw, sizeof(uint8_t));
	iw3_metadata_kv_list_init(&b->rows);
	return b;
}

static void append_xmp_verbose_block(iw3_verbose_info* out, dd_view_u8 xmp)
{
	if (xmp.len == 0)
	{
		return;
	}
	iw3_verbose_block* b = push_verbose_block(out, IW3_VERBOSE_XMP, xmp.len, false);
	if (b == NULL)
	{
		return;
	}
	bool parsed = false;
	dd_error err;
	memset(&err, 0, sizeof err);
	(void)iw3_metadata_xmp_to_info(xmp, &b->rows, &parsed, &err);
	b->parsed = parsed;
	const size_t kept = iw3_min_size(xmp.len, IW3_MAX_RAW_XMP_BYTES);
	(void)iw3_array_append(&b->raw, dd_view_u8_make(xmp.p, kept));
}

void iw3_verbose_inspect(dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen, iw3_verbose_info* out)
{
	LD_CHECK(out != NULL);
	if (path.len == 0 || (cancel != NULL && iw3_cancelled(cancel, cancel_gen)))
	{
		return;
	}

	const iw3_item_kind kind = iw3_classify(path, false);

	if (kind == IW3_ITEM_VIDEO || kind == IW3_ITEM_AUDIO)
	{
		iw3_av_inspect_media(path, cancel, cancel_gen, out);

		sys_file f;
		memset(&f, 0, sizeof f);
		if (iw3_open_file_reader(path, &f))
		{
			const dd_file_reader reader = sys_file_reader(&f);
			dd_arena scratch;
			dd_arena_init_growable(&scratch, iw3_alloc(), 0);
			dd_pack pack;
			memset(&pack, 0, sizeof pack);
			pack.alloc = iw3_alloc();
			const lf_media_scan_result* media = NULL;
			lf_scan_options opts;
			memset(&opts, 0, sizeof opts);
			opts.intent = LF_SCAN_INTENT_INSPECT;
			dd_error err;
			memset(&err, 0, sizeof err);

			if (lf_scan_media(&reader, &opts, &scratch, &pack, &media, &err) == DD_OK && media != NULL)
			{
				const dd_view_u8 xmp = dd_block_bytes(&media->block, media->xmp);
				if (xmp.len != 0)
				{
					append_xmp_verbose_block(out, xmp);
				}
				const lf_structure_row_list structure = lf_media_scan_structure(media);
				if (structure.len != 0)
				{
					iw3_verbose_block* sb = push_verbose_block(out, IW3_VERBOSE_STRUCTURE, 0, true);
					if (sb != NULL)
					{
						(void)iw3_to_metadata_kv(&media->block, structure, &sb->rows);
					}
				}
			}

			if (pack.allocated && media != NULL)
			{
				dd_block_free(&media->block, pack.alloc);
			}
			dd_arena_free(&scratch);
			sys_file_close(&f);
		}
		return;
	}

	if (kind != IW3_ITEM_IMAGE)
	{
		return;
	}

	const dd_string ext = sys_path_extension(path);
	const bool looks_raw = iw3_is_raw_extension(ext);

	sys_file f;
	memset(&f, 0, sizeof f);
	if (!iw3_open_file_reader(path, &f))
	{
		return;
	}
	const dd_file_reader reader = sys_file_reader(&f);

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	dd_pack scan_pack;
	memset(&scan_pack, 0, sizeof scan_pack);
	scan_pack.alloc = iw3_alloc();

	lf_scan_options scan_opts;
	memset(&scan_opts, 0, sizeof scan_opts);
	scan_opts.intent = LF_SCAN_INTENT_INSPECT;

	const lf_scan_parts* scan = NULL;
	dd_error err;
	memset(&err, 0, sizeof err);
	const dd_status scan_st = lf_scan_pack(&reader, &scan_opts, &scratch, &scan_pack, &scan, &err);

	const dd_view_u8 exif = (scan_st == DD_OK && scan != NULL) ? lf_scan_parts_bytes(scan, LF_PART_EXIF)
	                                                           : iw3_bytes_empty();
	const dd_view_u8 iptc = (scan_st == DD_OK && scan != NULL) ? lf_scan_parts_bytes(scan, LF_PART_IPTC)
	                                                           : iw3_bytes_empty();
	const dd_view_u8 xmp = (scan_st == DD_OK && scan != NULL) ? lf_scan_parts_bytes(scan, LF_PART_XMP)
	                                                          : iw3_bytes_empty();
	const dd_view_u8 icc = (scan_st == DD_OK && scan != NULL) ? lf_scan_parts_bytes(scan, LF_PART_ICC)
	                                                          : iw3_bytes_empty();

	if (looks_raw)
	{
		dd_pack raw_pack;
		memset(&raw_pack, 0, sizeof raw_pack);
		raw_pack.alloc = iw3_alloc();
		const lf_raw_scan_result* raw = NULL;
		if (lf_scan_raw(&reader, path, LF_SCAN_INTENT_INSPECT, iw3_alloc(), &scratch, NULL, &raw_pack, &raw, &err) ==
		        DD_OK &&
		    raw != NULL && raw->success != 0)
		{
			const lf_structure_row_list listing = lf_raw_scan_listing(raw);
			if (listing.len != 0)
			{
				iw3_verbose_block* rb = push_verbose_block(out, IW3_VERBOSE_RAW, 0, true);
				if (rb != NULL)
				{
					(void)iw3_to_metadata_kv(&raw->block, listing, &rb->rows);
				}
			}
			const dd_view_u8 raw_xmp = dd_block_bytes(&raw->block, raw->xmp);
			if (raw_xmp.len != 0 && xmp.len == 0)
			{
				append_xmp_verbose_block(out, raw_xmp);
			}
		}
		if (raw_pack.allocated && raw != NULL)
		{
			dd_block_free(&raw->block, raw_pack.alloc);
		}
	}

	if (exif.len != 0)
	{
		iw3_verbose_block* eb = push_verbose_block(out, IW3_VERBOSE_EXIF, exif.len, false);
		if (eb != NULL)
		{
			(void)iw3_metadata_exif_to_info(exif, &eb->rows, &err);
			eb->parsed = eb->rows.items.count != 0;
		}
	}
	if (iptc.len != 0)
	{
		iw3_verbose_block* ib = push_verbose_block(out, IW3_VERBOSE_IPTC, iptc.len, false);
		if (ib != NULL)
		{
			(void)iw3_metadata_iptc_to_info(iptc, &ib->rows, &err);
			ib->parsed = ib->rows.items.count != 0;
		}
	}
	if (xmp.len != 0)
	{
		append_xmp_verbose_block(out, xmp);
	}
	if (icc.len != 0)
	{
		iw3_verbose_block* cb = push_verbose_block(out, IW3_VERBOSE_ICC, icc.len, false);
		if (cb != NULL)
		{
			const bool is_hdr = scan != NULL && lf_scan_has(&scan->record, LF_SCAN_HDR);
			(void)iw3_metadata_icc_to_info(icc, is_hdr, &cb->rows, &err);
			cb->parsed = cb->rows.items.count != 0;
		}
	}
	if (scan_st == DD_OK && scan != NULL)
	{
		const lf_structure_row_list structure = lf_scan_parts_structure(scan);
		if (structure.len != 0)
		{
			iw3_verbose_block* sb = push_verbose_block(out, IW3_VERBOSE_STRUCTURE, 0, true);
			if (sb != NULL)
			{
				(void)iw3_to_metadata_kv(&scan->block, structure, &sb->rows);
			}
		}
	}

	if (scan_pack.allocated && scan != NULL)
	{
		dd_block_free(&scan->block, scan_pack.alloc);
	}
	dd_arena_free(&scratch);
	sys_file_close(&f);
}
