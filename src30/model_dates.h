// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The date pack. Holds every date a media file carries, grouped by value with the tags
// each was read from, and resolves those to the three dates a user sees.

#ifndef IW3_MODEL_DATES_H
#define IW3_MODEL_DATES_H

#include "iw3_base.h"

#include "libdesktop/sys/time.h"
#include "libdesktop/text/date.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* One bit per tag a date can be read from. */
typedef uint64_t iw3_date_source;

static const iw3_date_source IW3_DATE_SOURCE_NONE = 0;

static const iw3_date_source IW3_DATE_SOURCE_EXIF_ORIGINAL = UINT64_C(1) << 0;
static const iw3_date_source IW3_DATE_SOURCE_XMP_EXIF_ORIGINAL = UINT64_C(1) << 1;
static const iw3_date_source IW3_DATE_SOURCE_IPTC_CREATED = UINT64_C(1) << 2;
static const iw3_date_source IW3_DATE_SOURCE_ID3_ORIGINAL_RELEASE = UINT64_C(1) << 3;
static const iw3_date_source IW3_DATE_SOURCE_PHOTOSHOP_CREATED = UINT64_C(1) << 4;
static const iw3_date_source IW3_DATE_SOURCE_SHELL_DATE_TAKEN = UINT64_C(1) << 5;

static const iw3_date_source IW3_DATE_SOURCE_EXIF_DIGITIZED = UINT64_C(1) << 6;
static const iw3_date_source IW3_DATE_SOURCE_XMP_EXIF_DIGITIZED = UINT64_C(1) << 7;
static const iw3_date_source IW3_DATE_SOURCE_IPTC_DIGITAL_CREATED = UINT64_C(1) << 8;
static const iw3_date_source IW3_DATE_SOURCE_XMP_CREATE = UINT64_C(1) << 9;
static const iw3_date_source IW3_DATE_SOURCE_CONTAINER_CREATED = UINT64_C(1) << 10;
static const iw3_date_source IW3_DATE_SOURCE_EMBEDDED_CREATED = UINT64_C(1) << 11;
static const iw3_date_source IW3_DATE_SOURCE_RIP_DATE = UINT64_C(1) << 12;
static const iw3_date_source IW3_DATE_SOURCE_FILE_CREATED = UINT64_C(1) << 13;

static const iw3_date_source IW3_DATE_SOURCE_EXIF_DATETIME = UINT64_C(1) << 14;
static const iw3_date_source IW3_DATE_SOURCE_XMP_MODIFY = UINT64_C(1) << 15;
static const iw3_date_source IW3_DATE_SOURCE_FILE_MODIFIED = UINT64_C(1) << 16;

static const iw3_date_source IW3_DATE_SOURCE_GPS_STAMP = UINT64_C(1) << 17;

static const iw3_date_source IW3_DATE_SOURCE_LEGACY_ORIGINAL = UINT64_C(1) << 18;
static const iw3_date_source IW3_DATE_SOURCE_LEGACY_CREATED = UINT64_C(1) << 19;
static const iw3_date_source IW3_DATE_SOURCE_LEGACY_MODIFIED = UINT64_C(1) << 20;

static const iw3_date_source IW3_DATE_SOURCE_FILE_NAME = UINT64_C(1) << 21;
static const iw3_date_source IW3_DATE_SOURCE_MEDIA_MANAGER = UINT64_C(1) << 22;

/* The three dates a user holds, plus the one kind of tag that answers none of them. */
typedef enum iw3_date_concept
{
	IW3_DATE_CONCEPT_ORIGINAL = 0,
	IW3_DATE_CONCEPT_CREATED,
	IW3_DATE_CONCEPT_MODIFIED,
	IW3_DATE_CONCEPT_REFERENCE
} iw3_date_concept;

typedef struct iw3_date_source_info
{
	iw3_date_source source;
	uint8_t kind;      /* iw3_date_concept */
	uint8_t authority; /* 1 is highest */
} iw3_date_source_info;

enum
{
	IW3_DATE_SOURCE_COUNT = 23,
	IW3_DATE_PACK_MAX_GROUPS = 4,
	IW3_DATE_PACK_NO_OFFSET = INT16_MIN,
	IW3_DATE_PACK_UTC_INSTANT = INT16_MIN + 1
};

extern const iw3_date_source_info iw3_date_sources[IW3_DATE_SOURCE_COUNT];

typedef struct iw3_date_pack
{
	int64_t values[IW3_DATE_PACK_MAX_GROUPS];
	uint64_t sources[IW3_DATE_PACK_MAX_GROUPS];
	int16_t offsets[IW3_DATE_PACK_MAX_GROUPS];
	uint64_t overflow;
	uint8_t count;
} iw3_date_pack;

/* Whether instant (100 ns since 1601-01-01) is a valid document date. */
bool iw3_date_is_valid(int64_t instant);

/* Resets the pack to empty. Writes self. */
static inline void iw3_date_pack_clear(iw3_date_pack* self)
{
	memset(self, 0, sizeof *self);
}

/* Whether the pack holds no groups. Reads self. */
static inline bool iw3_date_pack_is_empty(const iw3_date_pack* self)
{
	return self->count == 0;
}

/* Number of distinct date groups stored (0 to IW3_DATE_PACK_MAX_GROUPS). Reads self. */
static inline int32_t iw3_date_pack_group_count(const iw3_date_pack* self)
{
	return (int32_t)self->count;
}

/* The raw stored instant (100 ns since 1601-01-01) of group i. Reads self. */
static inline int64_t iw3_date_pack_group_value(const iw3_date_pack* self, int32_t i)
{
	LD_CHECK(i >= 0 && i < (int32_t)self->count);
	return self->values[i];
}

/* What group i reads as on a wall clock (100 ns since 1601-01-01). Reads self. */
int64_t iw3_date_pack_group_wall_clock(const iw3_date_pack* self, int32_t i);

/* Source bitmask for group i. Reads self. */
static inline iw3_date_source iw3_date_pack_group_sources(const iw3_date_pack* self, int32_t i)
{
	LD_CHECK(i >= 0 && i < (int32_t)self->count);
	return self->sources[i];
}

/* UTC offset in minutes, IW3_DATE_PACK_NO_OFFSET, or IW3_DATE_PACK_UTC_INSTANT for group i. Reads self. */
static inline int16_t iw3_date_pack_group_offset(const iw3_date_pack* self, int32_t i)
{
	LD_CHECK(i >= 0 && i < (int32_t)self->count);
	return self->offsets[i];
}

/* All source bits recorded in groups and overflow. Reads self. */
static inline iw3_date_source iw3_date_pack_all_sources(const iw3_date_pack* self)
{
	iw3_date_source result = self->overflow;
	for (uint8_t i = 0; i < self->count; ++i)
	{
		result |= self->sources[i];
	}
	return result;
}

/* Whether any bit of s is recorded in self. Reads self. */
static inline bool iw3_date_pack_has_source(const iw3_date_pack* self, iw3_date_source s)
{
	return (iw3_date_pack_all_sources(self) & s) != 0;
}

/* Returns a copy of self without source. Reads self. */
iw3_date_pack iw3_date_pack_without(const iw3_date_pack* self, iw3_date_source source);

/* Adds a reading (100 ns since 1601-01-01) from source with utc_offset_mins (or IW3_DATE_PACK_NO_OFFSET /
   IW3_DATE_PACK_UTC_INSTANT). Invalid dates and IW3_DATE_SOURCE_NONE are ignored. Writes self. */
void iw3_date_pack_add(iw3_date_pack* self, iw3_date_source source, int64_t value, int16_t utc_offset_mins);

/* Adds a UTC instant (100 ns since 1601-01-01) from source. Writes self. */
static inline void iw3_date_pack_add_utc(iw3_date_pack* self, iw3_date_source source, int64_t instant)
{
	iw3_date_pack_add(self, source, instant, IW3_DATE_PACK_UTC_INSTANT);
}

/* Resolves kind to a wall-clock instant (100 ns since 1601-01-01), or 0 if none. Reads self. */
int64_t iw3_date_pack_resolve(const iw3_date_pack* self, iw3_date_concept kind);

/* Which tag answered kind, or IW3_DATE_SOURCE_NONE if none. Reads self. */
iw3_date_source iw3_date_pack_resolved_source(const iw3_date_pack* self, iw3_date_concept kind);

static inline int64_t iw3_date_pack_original(const iw3_date_pack* self)
{
	return iw3_date_pack_resolve(self, IW3_DATE_CONCEPT_ORIGINAL);
}

static inline int64_t iw3_date_pack_created(const iw3_date_pack* self)
{
	return iw3_date_pack_resolve(self, IW3_DATE_CONCEPT_CREATED);
}

static inline int64_t iw3_date_pack_modified(const iw3_date_pack* self)
{
	return iw3_date_pack_resolve(self, IW3_DATE_CONCEPT_MODIFIED);
}

/* The single date shown where there is room for one: Original, else Created, else Modified (0 if none). Reads self. */
int64_t iw3_date_pack_best(const iw3_date_pack* self);

/* Exact equality of two packs. Reads lhs and rhs. */
bool iw3_date_pack_equal(const iw3_date_pack* lhs, const iw3_date_pack* rhs);

/* Parses a bare EXIF offset (+02:00) or ISO timestamp tail (Z or +hh:mm). Returns IW3_DATE_PACK_NO_OFFSET on failure. */
int16_t iw3_parse_utc_offset(dd_string str);

/* Parses EXIF sub-second digits into 100 ns intervals. */
uint64_t iw3_parse_sub_second_intervals(dd_string str);

/* The unlocalized standard tag name for s, or empty. Static storage. */
dd_string iw3_date_source_name(iw3_date_source s);

#ifdef __cplusplus
}
#endif

#endif
