// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Metadata blocks (EXIF, IPTC, XMP, ICC) and verbose metadata inspection (including
// Structure, Raw, and Media streams) matching Diffractor's metadata.h and ImageWalker's VerboseMetadata.h.

#ifndef IW3_METADATA_H
#define IW3_METADATA_H

#include "iw3_base.h"
#include "model_property.h"

#include "libfiles/types.h"
#include "libfiles/xmp.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- EXIF orientation block ---------------------------------------------------------------------------------- */

/* Minimal 26-byte little-endian TIFF stream carrying only IFD0 Orientation. */
typedef struct iw3_orientation_exif
{
	uint8_t bytes[26];
} iw3_orientation_exif;

static inline iw3_orientation_exif iw3_make_orientation_exif(dd_orientation orientation)
{
	iw3_orientation_exif block = {{0x49,
	                               0x49,
	                               0x2A,
	                               0x00,
	                               0x08,
	                               0x00,
	                               0x00,
	                               0x00,
	                               0x01,
	                               0x00,
	                               0x12,
	                               0x01,
	                               0x03,
	                               0x00,
	                               0x01,
	                               0x00,
	                               0x00,
	                               0x00,
	                               (uint8_t)orientation,
	                               0x00,
	                               0x00,
	                               0x00,
	                               0x00,
	                               0x00,
	                               0x00,
	                               0x00}};
	return block;
}

/* ---- EXIF, IPTC, XMP, ICC listing & helpers ------------------------------------------------------------------ */

/* The orientation an EXIF block gives, or DD_ORIENTATION_TOP_LEFT when it gives none. */
dd_orientation iw3_metadata_exif_orientation(dd_view_u8 cs);

/* Appends EXIF directory entries, MakerNote, Derived camera metrics, and Embedded thumbnail into out. */
dd_status iw3_metadata_exif_to_info(dd_view_u8 data, iw3_metadata_kv_list* out, dd_error* error);

/* Fixes orientation to upright and PixelX/YDimension in an "Exif\0\0"-prefixed block. Writes uint8_t into out. */
dd_status iw3_metadata_exif_fix_dims(dd_view_u8 cs, int32_t image_width, int32_t image_height, iw3_array* out);

/* Builds a fresh "Exif\0\0"-prefixed EXIF block from md. Writes uint8_t into out. */
dd_status iw3_metadata_exif_make(const iw3_item_metadata* md, iw3_array* out, dd_error* error);

/* Lists IPTC datasets into out. */
dd_status iw3_metadata_iptc_to_info(dd_view_u8 cs, iw3_metadata_kv_list* out, dd_error* error);

/* Resolves the sidecar XMP path for src_path (using xmp_name if non-empty, else src_path with ".xmp" extension). */
dd_string iw3_probe_xmp_path(dd_string src_path, dd_string xmp_name, dd_slice_u8 out);

/* Lists an XMP packet's properties into out. parsed (may be NULL) is false only when the packet could not be read. */
dd_status iw3_metadata_xmp_to_info(dd_view_u8 xmp, iw3_metadata_kv_list* out, bool* parsed, dd_error* error);

/* Lists an ICC profile into out, ending its summary with how ImageWalker shows its colours. */
dd_status iw3_metadata_icc_to_info(dd_view_u8 data, bool hdr, iw3_metadata_kv_list* out, dd_error* error);

/* ---- Verbose metadata inspection (VerboseMetadata.h) --------------------------------------------------------- */

typedef enum iw3_verbose_standard
{
	IW3_VERBOSE_MEDIA = 0,
	IW3_VERBOSE_RAW,
	IW3_VERBOSE_EXIF,
	IW3_VERBOSE_IPTC,
	IW3_VERBOSE_XMP,
	IW3_VERBOSE_ICC,
	IW3_VERBOSE_STRUCTURE
} iw3_verbose_standard;

typedef struct iw3_verbose_block
{
	iw3_verbose_standard standard;
	uint64_t bytes;
	bool parsed;
	iw3_array raw;             /* uint8_t */
	iw3_metadata_kv_list rows; /* iw3_metadata_kv */
} iw3_verbose_block;

typedef enum iw3_verbose_stream_kind
{
	IW3_VERBOSE_STREAM_VIDEO = 0,
	IW3_VERBOSE_STREAM_AUDIO,
	IW3_VERBOSE_STREAM_SUBTITLE,
	IW3_VERBOSE_STREAM_DATA
} iw3_verbose_stream_kind;

typedef struct iw3_verbose_stream
{
	int32_t index;
	iw3_verbose_stream_kind kind;
	char title[IW3_LINE_CAP];
	char codec[IW3_LINE_CAP];
	char fourcc[64];
	char format[IW3_LINE_CAP];
	int32_t audio_track_number;
	int32_t stream_id;
} iw3_verbose_stream;

typedef struct iw3_verbose_info
{
	iw3_array streams; /* iw3_verbose_stream */
	iw3_array blocks;  /* iw3_verbose_block */
	char video_codec[IW3_LINE_CAP];
	char pixel_format[IW3_LINE_CAP];
	char audio_codec[IW3_LINE_CAP];
	char audio_sample_type[128];
	int64_t bitrate;
	int32_t audio_sample_rate;
	int32_t audio_channels;
} iw3_verbose_info;

void iw3_verbose_info_init(iw3_verbose_info* info);
void iw3_verbose_info_free(iw3_verbose_info* info);
bool iw3_verbose_info_has_content(const iw3_verbose_info* info);

/* Short display name ("EXIF", "IPTC", "XMP", "ICC", "Structure", "Media", "Raw"). Static storage. */
dd_string iw3_verbose_standard_name(iw3_verbose_standard standard);

/* Section heading with byte size, value count and parse status. Writes into out and returns a view. */
dd_string iw3_verbose_format_block_title(const iw3_verbose_block* block, dd_slice_u8 out);

/* Reads all verbose blocks and stream descriptions for path. Safe to run on a worker thread. */
void iw3_verbose_inspect(dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen, iw3_verbose_info* out);

/* Formats raw bytes as offset, hex pairs and printable ASCII into out. */
dd_string iw3_format_hex_dump(dd_view_u8 bytes, dd_slice_u8 out);

/* Formats audio sample rate ("48 kHz"), channels ("Stereo", "5.1"), and bit rate ("1.5 Mbps"). */
dd_string iw3_verbose_format_sample_rate(int32_t sample_rate, dd_slice_u8 out);
dd_string iw3_verbose_format_channels(int32_t channels, dd_slice_u8 out);
dd_string iw3_verbose_format_bitrate(int64_t bits_per_second, dd_slice_u8 out);

/* Hook implemented by av_format.c (WP4) to populate FFmpeg streams and container tags into out. */
void iw3_av_inspect_media(dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen, iw3_verbose_info* out);

#ifdef __cplusplus
}
#endif

#endif
