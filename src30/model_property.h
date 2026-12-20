// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Item metadata record, metadata key-value rows for verbose listings, Windows difference
// detection, rename token expansion, and metadata formatting helpers.

#ifndef IW3_MODEL_PROPERTY_H
#define IW3_MODEL_PROPERTY_H

#include "iw3_base.h"
#include "model_dates.h"
#include "model_location.h"

#include <math.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Number pairs -------------------------------------------------------------------------------------------- */

typedef struct iw3_xy32
{
	int32_t x;
	int32_t y;
} iw3_xy32;

typedef struct iw3_xy16
{
	int16_t x;
	int16_t y;
} iw3_xy16;

static inline bool iw3_xy32_is_null(iw3_xy32 xy)
{
	return xy.x == 0 && xy.y == 0;
}

static inline bool iw3_xy16_is_null(iw3_xy16 xy)
{
	return xy.x == 0;
}

static inline iw3_xy16 iw3_number_pair(int32_t n, int32_t of)
{
	iw3_xy16 result;
	result.x = (int16_t)iw3_clamp_i32(n, 0, INT16_MAX);
	result.y = (int16_t)iw3_clamp_i32(of, 0, INT16_MAX);
	return result;
}

/* ---- HDR & picture flags ------------------------------------------------------------------------------------- */

typedef enum iw3_hdr_kind
{
	IW3_HDR_NONE = 0,
	IW3_HDR_PQ = 1,
	IW3_HDR_HLG = 2,
	IW3_HDR_GAIN_MAP = 3
} iw3_hdr_kind;

enum
{
	IW3_PICTURE_ANIMATED = 1u << 0,
	IW3_PICTURE_ALPHA = 1u << 1,
	IW3_PICTURE_GAIN_MAP = 1u << 2,
	IW3_PICTURE_VIDEO = 1u << 3
};

typedef enum iw3_audio_sample_t
{
	IW3_AUDIO_SAMPLE_NONE = 0,
	IW3_AUDIO_SAMPLE_UNSIGNED_8BIT = 8,
	IW3_AUDIO_SAMPLE_SIGNED_16BIT = 16,
	IW3_AUDIO_SAMPLE_SIGNED_24BIT = 24,
	IW3_AUDIO_SAMPLE_SIGNED_32BIT = 32,
	IW3_AUDIO_SAMPLE_SIGNED_64BIT = 64,
	IW3_AUDIO_SAMPLE_SIGNED_FLOAT = 32 | 1,
	IW3_AUDIO_SAMPLE_SIGNED_DOUBLE = 64 | 1,
	IW3_AUDIO_SAMPLE_UNSIGNED_PLANAR_8BIT = 8 | 2,
	IW3_AUDIO_SAMPLE_SIGNED_PLANAR_16BIT = 16 | 2,
	IW3_AUDIO_SAMPLE_SIGNED_PLANAR_32BIT = 32 | 2,
	IW3_AUDIO_SAMPLE_SIGNED_PLANAR_64BIT = 64 | 2,
	IW3_AUDIO_SAMPLE_PLANAR_FLOAT = 32 | 1 | 2,
	IW3_AUDIO_SAMPLE_PLANAR_DOUBLE = 64 | 1 | 2
} iw3_audio_sample_t;

/* ---- Metadata key-value rows --------------------------------------------------------------------------------- */

typedef enum iw3_metadata_detail_kind
{
	IW3_META_DETAIL_NONE = 0,
	IW3_META_DETAIL_TEXT,
	IW3_META_DETAIL_BINARY,
	IW3_META_DETAIL_NUMERIC,
	IW3_META_DETAIL_IMAGE
} iw3_metadata_detail_kind;

typedef struct iw3_metadata_kv
{
	dd_string key;
	dd_string value;
	dd_string shape;
	dd_string id;
	int32_t depth;
	bool container;
	bool open_by_default;
	bool prose;
	iw3_metadata_detail_kind detail_kind;
	union
	{
		dd_string text;
		struct
		{
			dd_view_u8 bytes;
			bool is_image;
		} binary;
		struct
		{
			dd_view_u16 values;
			int32_t columns;
		} numeric;
		const iw3_image* image; /* retained; released by iw3_metadata_kv_list_free */
	} detail;
} iw3_metadata_kv;

typedef struct iw3_metadata_kv_list
{
	iw3_array items; /* iw3_metadata_kv */
	dd_arena arena;  /* owns copied strings and binary/numeric payloads */
} iw3_metadata_kv_list;

void iw3_metadata_kv_list_init(iw3_metadata_kv_list* list);
void iw3_metadata_kv_list_free(iw3_metadata_kv_list* list);
void iw3_metadata_kv_list_clear(iw3_metadata_kv_list* list);

/* Appends a copy of row, copying its strings and detail bytes/values into list->arena and retaining
   row->detail.image if IW3_META_DETAIL_IMAGE. */
dd_status iw3_metadata_kv_list_add(iw3_metadata_kv_list* list, const iw3_metadata_kv* row);

/* ---- Item metadata ------------------------------------------------------------------------------------------- */

/* Plain fixed struct holding all item metadata. Every dd_string field is interned (iw3_intern); copied by value,
   owning nothing. */
typedef struct iw3_item_metadata
{
	uint64_t size;
	int64_t modified; /* sys time (UTC 100ns since 1601) */
	bool has_size;
	bool has_modified;

	iw3_xy16 disk;
	iw3_xy16 episode;
	iw3_xy16 track;

	dd_string album;
	dd_string album_artist;
	dd_string artist;
	dd_string audio_codec;
	dd_string audio_sample_type_text;
	dd_string bitrate_text;
	dd_string camera;
	dd_string camera_manufacturer;
	dd_string camera_model;
	dd_string comment;
	dd_string composer;
	dd_string copyright_creator;
	dd_string copyright_credit;
	dd_string copyright_url;
	dd_string copyright_notice;
	dd_string copyright_source;
	dd_string date_taken; /* EXIF "YYYY:MM:DD HH:MM:SS" */
	dd_string description;
	dd_string encoder;
	dd_string exposure_text;
	dd_string aperture_text;
	dd_string iso_text;
	dd_string focal_length_text;
	dd_string focal_length_35mm_text;
	dd_string genre;
	dd_string lens;
	dd_string location_place;
	dd_string location_city;
	dd_string location_country;
	dd_string location_state;
	dd_string performer;
	dd_string pixel_format;
	dd_string publisher;
	dd_string show;
	dd_string synopsis;
	dd_string title;
	dd_string video_codec;
	dd_string codec;
	dd_string media_error;
	dd_string keywords; /* space/semicolon-separated or joined */
	dd_string people;
	dd_string label;
	dd_string color_profile;
	dd_string color_mapping;
	dd_string hdr_transfer;
	dd_string retro_system;
	dd_string retro_game;
	dd_string retro_contents;

	dd_string windows_title;
	dd_string windows_comment;
	dd_string windows_subject;

	iw3_gps coordinate;
	iw3_date_pack dates;
	int64_t taken;    /* seconds from 1970 (camera clock) for ordering; 0 unknown */
	int64_t duration; /* 100ns units; 0 unknown */
	int64_t bitrate;  /* bits/sec */

	float exposure_time;
	float f_number;
	float focal_length;
	float frame_rate;

	uint32_t width;
	uint32_t height;
	uint32_t video_width;
	uint32_t video_height;
	uint32_t audio_sample_rate;
	uint16_t audio_channels;
	iw3_audio_sample_t audio_sample_type;
	uint16_t focal_length_35mm_equivalent;
	uint16_t iso_speed;
	int16_t rating; /* 1..5, 0 none, -1 rejected */
	bool has_rating;
	uint16_t year;
	uint16_t season;
	uint8_t bit_depth;
	uint8_t picture_flags;
	iw3_hdr_kind hdr;
	dd_orientation orientation;
	bool has_duration;
	bool has_video;
	bool has_audio;
} iw3_item_metadata;

/* Returns an initialized empty iw3_item_metadata (coordinate = iw3_gps_empty(), orientation = TOP_LEFT). */
iw3_item_metadata iw3_item_metadata_empty(void);

static inline ld_size iw3_item_metadata_dimensions(const iw3_item_metadata* md)
{
	ld_size s = {(int32_t)md->width, (int32_t)md->height};
	return s;
}

static inline ld_size iw3_item_metadata_displayed_dimensions(const iw3_item_metadata* md)
{
	if (dd_orientation_swaps_axes(md->orientation))
	{
		ld_size s = {(int32_t)md->height, (int32_t)md->width};
		return s;
	}
	ld_size s = {(int32_t)md->width, (int32_t)md->height};
	return s;
}

static inline int64_t iw3_item_metadata_created(const iw3_item_metadata* md)
{
	return iw3_date_pack_best(&md->dates);
}

static inline bool iw3_item_metadata_has_gps(const iw3_item_metadata* md)
{
	return iw3_gps_is_valid(md->coordinate);
}

static inline bool iw3_item_metadata_is_hdr(const iw3_item_metadata* md)
{
	return md->hdr != IW3_HDR_NONE;
}

static inline bool iw3_item_metadata_is_animated(const iw3_item_metadata* md)
{
	return (md->picture_flags & IW3_PICTURE_ANIMATED) != 0;
}

static inline bool iw3_item_metadata_has_alpha(const iw3_item_metadata* md)
{
	return (md->picture_flags & IW3_PICTURE_ALPHA) != 0;
}

/* ---- Windows differences ------------------------------------------------------------------------------------- */

typedef struct iw3_windows_difference
{
	dd_string name;
	dd_string id;
	dd_string text;
} iw3_windows_difference;

typedef struct iw3_windows_difference_slice
{
	iw3_windows_difference* p;
	size_t len;
} iw3_windows_difference_slice;

/* Fills out (up to out.len, at most 3) with Windows values differing from md's own title/description/comment;
   returns count written. */
size_t iw3_windows_differences(const iw3_item_metadata* md, iw3_windows_difference_slice out);

/* ---- Formatting helpers -------------------------------------------------------------------------------------- */

double iw3_closest_fstop(double fs);

static inline double iw3_aperture_to_fstop(double d)
{
	return exp(log(2.0) * d / 2.0);
}

dd_string iw3_format_f_num(double d, dd_slice_u8 out);
dd_string iw3_format_date(int64_t instant, dd_slice_u8 out);
dd_string iw3_format_duration(int32_t seconds, dd_slice_u8 out);
dd_string iw3_format_exposure(double d, dd_slice_u8 out);
dd_string iw3_format_focal_length(double d, int32_t film_equivalent, dd_slice_u8 out);
dd_string iw3_format_gps(double d, dd_slice_u8 out);
dd_string iw3_format_gps_pair(double lat, double lon, dd_slice_u8 out);
dd_string iw3_format_iso(int32_t i, dd_slice_u8 out);
dd_string iw3_format_audio_sample_rate(uint32_t v, dd_slice_u8 out);
dd_string iw3_format_audio_sample_type(iw3_audio_sample_t v);
dd_string iw3_format_audio_channels(int32_t v, dd_slice_u8 out);
dd_string iw3_format_magnitude(uint64_t bytes, dd_slice_u8 out);
dd_string iw3_format_streams(int32_t s, dd_slice_u8 out);
dd_string iw3_format_rating(int32_t i, dd_slice_u8 out);
dd_string iw3_format_bit_rate(int64_t br, dd_slice_u8 out);
dd_string iw3_format_bit_depth(int32_t v, dd_slice_u8 out);
dd_string iw3_format_frame_rate(double v, dd_slice_u8 out);

/* Expands a rename template into a bare name, without an extension. A run of '#' is the zero-padded sequence
   number; "{token}" is a metadata substitution and an unknown token is empty. Writes into out and returns a view. */
dd_string iw3_expand_tokens(dd_string template_text, const iw3_item_metadata* md, dd_string path, int32_t sequence,
                            dd_slice_u8 out);

#ifdef __cplusplus
}
#endif

#endif
