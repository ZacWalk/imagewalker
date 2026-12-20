// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The date pack implementation: grouping, merging, precedence resolution, and tag name lookup.

#include "model_dates.h"

const iw3_date_source_info iw3_date_sources[IW3_DATE_SOURCE_COUNT] = {
	{UINT64_C(1) << 0, IW3_DATE_CONCEPT_ORIGINAL, 1},  /* IW3_DATE_SOURCE_EXIF_ORIGINAL */
	{UINT64_C(1) << 1, IW3_DATE_CONCEPT_ORIGINAL, 2},  /* IW3_DATE_SOURCE_XMP_EXIF_ORIGINAL */
	{UINT64_C(1) << 2, IW3_DATE_CONCEPT_ORIGINAL, 3},  /* IW3_DATE_SOURCE_IPTC_CREATED */
	{UINT64_C(1) << 3, IW3_DATE_CONCEPT_ORIGINAL, 4},  /* IW3_DATE_SOURCE_ID3_ORIGINAL_RELEASE */
	{UINT64_C(1) << 22, IW3_DATE_CONCEPT_ORIGINAL, 5}, /* IW3_DATE_SOURCE_MEDIA_MANAGER */
	{UINT64_C(1) << 21, IW3_DATE_CONCEPT_ORIGINAL, 6}, /* IW3_DATE_SOURCE_FILE_NAME */
	{UINT64_C(1) << 4, IW3_DATE_CONCEPT_ORIGINAL, 7},  /* IW3_DATE_SOURCE_PHOTOSHOP_CREATED */
	{UINT64_C(1) << 5, IW3_DATE_CONCEPT_ORIGINAL, 8},  /* IW3_DATE_SOURCE_SHELL_DATE_TAKEN */
	{UINT64_C(1) << 18, IW3_DATE_CONCEPT_ORIGINAL, 9}, /* IW3_DATE_SOURCE_LEGACY_ORIGINAL */

	{UINT64_C(1) << 6, IW3_DATE_CONCEPT_CREATED, 1},  /* IW3_DATE_SOURCE_EXIF_DIGITIZED */
	{UINT64_C(1) << 7, IW3_DATE_CONCEPT_CREATED, 2},  /* IW3_DATE_SOURCE_XMP_EXIF_DIGITIZED */
	{UINT64_C(1) << 8, IW3_DATE_CONCEPT_CREATED, 3},  /* IW3_DATE_SOURCE_IPTC_DIGITAL_CREATED */
	{UINT64_C(1) << 9, IW3_DATE_CONCEPT_CREATED, 4},  /* IW3_DATE_SOURCE_XMP_CREATE */
	{UINT64_C(1) << 10, IW3_DATE_CONCEPT_CREATED, 5}, /* IW3_DATE_SOURCE_CONTAINER_CREATED */
	{UINT64_C(1) << 11, IW3_DATE_CONCEPT_CREATED, 6}, /* IW3_DATE_SOURCE_EMBEDDED_CREATED */
	{UINT64_C(1) << 12, IW3_DATE_CONCEPT_CREATED, 7}, /* IW3_DATE_SOURCE_RIP_DATE */
	{UINT64_C(1) << 13, IW3_DATE_CONCEPT_CREATED, 8}, /* IW3_DATE_SOURCE_FILE_CREATED */
	{UINT64_C(1) << 19, IW3_DATE_CONCEPT_CREATED, 9}, /* IW3_DATE_SOURCE_LEGACY_CREATED */

	{UINT64_C(1) << 16, IW3_DATE_CONCEPT_MODIFIED, 1}, /* IW3_DATE_SOURCE_FILE_MODIFIED */
	{UINT64_C(1) << 14, IW3_DATE_CONCEPT_MODIFIED, 2}, /* IW3_DATE_SOURCE_EXIF_DATETIME */
	{UINT64_C(1) << 15, IW3_DATE_CONCEPT_MODIFIED, 3}, /* IW3_DATE_SOURCE_XMP_MODIFY */
	{UINT64_C(1) << 20, IW3_DATE_CONCEPT_MODIFIED, 4}, /* IW3_DATE_SOURCE_LEGACY_MODIFIED */

	{UINT64_C(1) << 17, IW3_DATE_CONCEPT_REFERENCE, 1}, /* IW3_DATE_SOURCE_GPS_STAMP */
};

bool iw3_date_is_valid(int64_t instant)
{
	if (instant <= 0)
	{
		return false;
	}
	const txt_date d = {(uint64_t)instant};
	return txt_date_is_valid(d, sys_utc_now());
}

static uint64_t whole_seconds(int64_t d)
{
	return d > 0 ? (uint64_t)d / TXT_DATE_INTERVALS_PER_SECOND : 0;
}

static bool is_second_aligned(int64_t d)
{
	return d >= 0 && ((uint64_t)d % TXT_DATE_INTERVALS_PER_SECOND) == 0;
}

static int64_t to_wall_clock(int64_t value, int16_t offset)
{
	if (offset == IW3_DATE_PACK_UTC_INSTANT)
	{
		int64_t local = value;
		if (sys_utc_to_local(value, &local) == DD_OK)
		{
			return local;
		}
	}
	return value;
}

static bool compatible_representation(int16_t left, int16_t right)
{
	return (left == IW3_DATE_PACK_UTC_INSTANT) == (right == IW3_DATE_PACK_UTC_INSTANT);
}

int64_t iw3_date_pack_group_wall_clock(const iw3_date_pack* self, int32_t i)
{
	LD_CHECK(i >= 0 && i < (int32_t)self->count);
	return to_wall_clock(self->values[i], self->offsets[i]);
}

iw3_date_pack iw3_date_pack_without(const iw3_date_pack* self, iw3_date_source source)
{
	iw3_date_pack result;
	iw3_date_pack_clear(&result);

	for (uint8_t i = 0; i < self->count; ++i)
	{
		const uint64_t remaining = self->sources[i] & ~source;
		if (remaining == 0)
		{
			continue;
		}

		result.values[result.count] = self->values[i];
		result.sources[result.count] = remaining;
		result.offsets[result.count] = self->offsets[i];
		++result.count;
	}

	result.overflow = self->overflow & ~source;
	return result;
}

void iw3_date_pack_add(iw3_date_pack* self, iw3_date_source source, int64_t value, int16_t utc_offset_mins)
{
	if (source == IW3_DATE_SOURCE_NONE || !iw3_date_is_valid(value))
	{
		return;
	}

	const int64_t wall_clock = to_wall_clock(value, utc_offset_mins);

	for (uint8_t i = 0; i < self->count; ++i)
	{
		if (whole_seconds(iw3_date_pack_group_wall_clock(self, (int32_t)i)) != whole_seconds(wall_clock))
		{
			continue;
		}
		if (!compatible_representation(self->offsets[i], utc_offset_mins))
		{
			continue;
		}

		self->sources[i] |= source;

		if (is_second_aligned(self->values[i]) && !is_second_aligned(value))
		{
			self->values[i] = value;
			self->offsets[i] = utc_offset_mins;
		}
		else if (self->offsets[i] == IW3_DATE_PACK_NO_OFFSET && utc_offset_mins != IW3_DATE_PACK_NO_OFFSET &&
		         utc_offset_mins != IW3_DATE_PACK_UTC_INSTANT)
		{
			self->offsets[i] = utc_offset_mins;
		}

		return;
	}

	if (self->count == IW3_DATE_PACK_MAX_GROUPS)
	{
		self->overflow |= source;
		return;
	}

	uint8_t pos = self->count;
	while (pos > 0 && self->values[pos - 1] > value)
	{
		self->values[pos] = self->values[pos - 1];
		self->sources[pos] = self->sources[pos - 1];
		self->offsets[pos] = self->offsets[pos - 1];
		--pos;
	}

	self->values[pos] = value;
	self->sources[pos] = source;
	self->offsets[pos] = utc_offset_mins;
	++self->count;
}

int64_t iw3_date_pack_resolve(const iw3_date_pack* self, iw3_date_concept kind)
{
	for (size_t s = 0; s < IW3_DATE_SOURCE_COUNT; ++s)
	{
		if ((iw3_date_concept)iw3_date_sources[s].kind != kind)
		{
			continue;
		}
		for (uint8_t i = 0; i < self->count; ++i)
		{
			if ((self->sources[i] & iw3_date_sources[s].source) != 0)
			{
				return iw3_date_pack_group_wall_clock(self, (int32_t)i);
			}
		}
	}
	return 0;
}

iw3_date_source iw3_date_pack_resolved_source(const iw3_date_pack* self, iw3_date_concept kind)
{
	for (size_t s = 0; s < IW3_DATE_SOURCE_COUNT; ++s)
	{
		if ((iw3_date_concept)iw3_date_sources[s].kind != kind)
		{
			continue;
		}
		for (uint8_t i = 0; i < self->count; ++i)
		{
			if ((self->sources[i] & iw3_date_sources[s].source) != 0)
			{
				return iw3_date_sources[s].source;
			}
		}
	}
	return IW3_DATE_SOURCE_NONE;
}

int64_t iw3_date_pack_best(const iw3_date_pack* self)
{
	const int64_t orig = iw3_date_pack_original(self);
	if (orig != 0)
	{
		return orig;
	}
	const int64_t cre = iw3_date_pack_created(self);
	if (cre != 0)
	{
		return cre;
	}
	return iw3_date_pack_modified(self);
}

bool iw3_date_pack_equal(const iw3_date_pack* lhs, const iw3_date_pack* rhs)
{
	if (lhs->count != rhs->count || lhs->overflow != rhs->overflow)
	{
		return false;
	}
	for (uint8_t i = 0; i < lhs->count; ++i)
	{
		if (lhs->values[i] != rhs->values[i] || lhs->sources[i] != rhs->sources[i] ||
		    lhs->offsets[i] != rhs->offsets[i])
		{
			return false;
		}
	}
	return true;
}

int16_t iw3_parse_utc_offset(dd_string str)
{
	if (str.len == 0 || str.p == NULL)
	{
		return IW3_DATE_PACK_NO_OFFSET;
	}

	size_t i = 0;
	while (i < str.len && str.p[i] != 'Z' && str.p[i] != 'z' && str.p[i] != '+' && str.p[i] != '-')
	{
		++i;
	}
	if (i >= str.len)
	{
		return IW3_DATE_PACK_NO_OFFSET;
	}
	if (str.p[i] == 'Z' || str.p[i] == 'z')
	{
		return 0;
	}

	const int32_t sign = str.p[i] == '-' ? -1 : 1;
	++i;
	if (i + 2 > str.len || str.p[i] < '0' || str.p[i] > '9' || str.p[i + 1] < '0' || str.p[i + 1] > '9')
	{
		return IW3_DATE_PACK_NO_OFFSET;
	}
	const int32_t hours = (str.p[i] - '0') * 10 + (str.p[i + 1] - '0');
	i += 2;

	int32_t mins = 0;
	if (i < str.len && str.p[i] == ':')
	{
		++i;
	}
	if (i + 2 <= str.len && str.p[i] >= '0' && str.p[i] <= '9' && str.p[i + 1] >= '0' && str.p[i + 1] <= '9')
	{
		mins = (str.p[i] - '0') * 10 + (str.p[i + 1] - '0');
	}

	if (hours > 14 || mins >= 60)
	{
		return IW3_DATE_PACK_NO_OFFSET;
	}
	return (int16_t)(sign * (hours * 60 + mins));
}

uint64_t iw3_parse_sub_second_intervals(dd_string str)
{
	uint64_t scale = TXT_DATE_INTERVALS_PER_SECOND / 10;
	uint64_t result = 0;
	for (size_t i = 0; i < str.len && scale > 0; ++i)
	{
		if (str.p[i] >= '0' && str.p[i] <= '9')
		{
			result += (uint64_t)(str.p[i] - '0') * scale;
			scale /= 10;
		}
	}
	return result;
}

dd_string iw3_date_source_name(iw3_date_source s)
{
	if (s == IW3_DATE_SOURCE_EXIF_ORIGINAL) return iw3_cs("Exif.Photo.DateTimeOriginal");
	if (s == IW3_DATE_SOURCE_XMP_EXIF_ORIGINAL) return iw3_cs("Xmp.exif.DateTimeOriginal");
	if (s == IW3_DATE_SOURCE_IPTC_CREATED) return iw3_cs("Iptc.Application2.DateCreated");
	if (s == IW3_DATE_SOURCE_ID3_ORIGINAL_RELEASE) return iw3_cs("ID3.OriginalRelease");
	if (s == IW3_DATE_SOURCE_PHOTOSHOP_CREATED) return iw3_cs("Xmp.photoshop.DateCreated");
	if (s == IW3_DATE_SOURCE_SHELL_DATE_TAKEN) return iw3_cs("Shell.DateTaken");
	if (s == IW3_DATE_SOURCE_EXIF_DIGITIZED) return iw3_cs("Exif.Photo.DateTimeDigitized");
	if (s == IW3_DATE_SOURCE_XMP_EXIF_DIGITIZED) return iw3_cs("Xmp.exif.DateTimeDigitized");
	if (s == IW3_DATE_SOURCE_IPTC_DIGITAL_CREATED) return iw3_cs("Iptc.Application2.DigitizationDate");
	if (s == IW3_DATE_SOURCE_XMP_CREATE) return iw3_cs("Xmp.xmp.CreateDate");
	if (s == IW3_DATE_SOURCE_CONTAINER_CREATED) return iw3_cs("Container.CreateDate");
	if (s == IW3_DATE_SOURCE_EMBEDDED_CREATED) return iw3_cs("Embedded.CreateDate");
	if (s == IW3_DATE_SOURCE_RIP_DATE) return iw3_cs("Audio.RipDate");
	if (s == IW3_DATE_SOURCE_FILE_CREATED) return iw3_cs("File.Created");
	if (s == IW3_DATE_SOURCE_EXIF_DATETIME) return iw3_cs("Exif.Image.DateTime");
	if (s == IW3_DATE_SOURCE_XMP_MODIFY) return iw3_cs("Xmp.xmp.ModifyDate");
	if (s == IW3_DATE_SOURCE_FILE_MODIFIED) return iw3_cs("File.Modified");
	if (s == IW3_DATE_SOURCE_GPS_STAMP) return iw3_cs("Exif.GPSInfo.GPSDateStamp");
	if (s == IW3_DATE_SOURCE_FILE_NAME) return iw3_cs("File.Name");
	if (s == IW3_DATE_SOURCE_MEDIA_MANAGER) return iw3_cs("Media.Nfo");
	return dd_string_make(NULL, 0);
}
