// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Media decoding through FFmpeg, native tracker/SID WAV bridge, ImageWalker 3.0 local media
// probing, poster decoding, VideoReader, AudioReader, SoftwareDecoder, and unified Decoder with OS fallback.
// Bundled decoding, probing and poster fallback carry forward MediaDecode.cpp and Media.cpp.

#include "av_format_internal.h"

#include "app.h"
#include "app_text.h"
#include "av_pcm.h"
#include "av_sid.h"
#include "av_tracker.h"
#include "files.h"
#include "metadata.h"
#include "libdesktop/platform/app.h"
#include "libdesktop/platform/image.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/cpu.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/thread.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/number.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/text/utf.h"
#include "libdesktop/text/wildcard.h"
#include "libfiles/hdr.h"
#include "libfiles/media.h"
#include "libfiles/types.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static bool av_is_interlaced(const AVFrame* frame)
{
	return frame != NULL && (frame->flags & AV_FRAME_FLAG_INTERLACED) != 0;
}

enum
{
	IW3_MEDIA_HEADER_PROBE_BYTES = 16,
	IW3_ID3_FRONT_COVER = 3,
	IW3_AV_IO_BUFFER_SIZE = 256 * 1024
};

bool iw3_av_is_closing(void)
{
	return iw3_app_is_closing();
}

/* ---- Logging & codec enumeration ----------------------------------------------------------------------------- */

static void av_log_cb(void* avcl, int level, const char* format, va_list arg_list)
{
	(void)avcl;
	(void)level;
	(void)format;
	(void)arg_list;
}

void iw3_av_initialise(void)
{
	av_log_set_level(AV_LOG_WARNING);
	av_log_set_callback(av_log_cb);
}

dd_status iw3_av_supported_codecs(iw3_array* out)
{
	if (out == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}

	const AVCodec* codec = NULL;
	void* iter = NULL;

	while ((codec = av_codec_iterate(&iter)) != NULL)
	{
		if (!av_codec_is_decoder(codec))
		{
			continue;
		}

		iw3_av_codec_media_type media_type = IW3_AV_CODEC_OTHER;
		if (codec->type == AVMEDIA_TYPE_VIDEO)
		{
			media_type = IW3_AV_CODEC_VIDEO;
		}
		else if (codec->type == AVMEDIA_TYPE_AUDIO)
		{
			media_type = IW3_AV_CODEC_AUDIO;
		}
		else
		{
			continue;
		}

		iw3_av_codec_doc* doc = (iw3_av_codec_doc*)iw3_array_push(out);
		if (doc == NULL)
		{
			return DD_NO_MEMORY;
		}
		doc->name = codec->name != NULL ? iw3_intern(iw3_cs(codec->name)) : iw3_string_empty();
		doc->long_name = codec->long_name != NULL ? iw3_intern(iw3_cs(codec->long_name)) : iw3_string_empty();
		doc->media_type = media_type;
	}

	return DD_OK;
}

/* ---- Time & string helpers ----------------------------------------------------------------------------------- */

double iw3_av_calc_duration_q(int64_t t, AVRational base, int64_t start)
{
	if (t == AV_NOPTS_VALUE)
	{
		t = 0;
	}
	if (start != AV_NOPTS_VALUE)
	{
		t -= start;
	}
	if (base.den == 0)
	{
		return 0.0;
	}
	return (double)t * (double)base.num / (double)base.den;
}

static double calc_duration_q(int64_t t, AVRational base, int64_t start)
{
	return iw3_av_calc_duration_q(t, base, start);
}

static double calc_duration_tb(int64_t t, int64_t start)
{
	if (t == AV_NOPTS_VALUE)
	{
		t = 0;
	}
	if (start != AV_NOPTS_VALUE)
	{
		t -= start;
	}
	return (double)t / (double)AV_TIME_BASE;
}

static int32_t hex_char_to_int(char byte)
{
	if (byte >= '0' && byte <= '9')
	{
		return byte - '0';
	}
	if (byte >= 'a' && byte <= 'f')
	{
		return byte - 'a' + 10;
	}
	if (byte >= 'A' && byte <= 'F')
	{
		return byte - 'A' + 10;
	}
	return 0;
}

static const iw3_bytes* unescape_xmp(const char* sz)
{
	if (sz == NULL)
	{
		return iw3_bytes_make(dd_view_u8_make(NULL, 0));
	}

	const size_t len = strlen(sz);
	iw3_array buf;
	iw3_array_init(&buf, 1);
	if (iw3_array_reserve(&buf, len) != DD_OK)
	{
		return NULL;
	}

	for (size_t i = 0; i < len; ++i)
	{
		uint8_t c = (uint8_t)sz[i];
		if (c == '\\' && i + 3 < len && sz[i + 1] == 'x')
		{
			c = (uint8_t)((hex_char_to_int(sz[i + 2]) << 4) | hex_char_to_int(sz[i + 3]));
			i += 3;
		}
		uint8_t* p = (uint8_t*)iw3_array_push(&buf);
		if (p == NULL)
		{
			iw3_array_free(&buf);
			return NULL;
		}
		*p = c;
	}

	const iw3_bytes* result = iw3_bytes_make(iw3_array_bytes(&buf));
	iw3_array_free(&buf);
	return result;
}

/* ---- Decode budgets & still-image probing -------------------------------------------------------------------- */

int64_t iw3_av_codec_working_bytes_per_pixel(enum AVCodecID codec_id)
{
	if (codec_id == AV_CODEC_ID_MJPEG || codec_id == AV_CODEC_ID_MJPEGB || codec_id == AV_CODEC_ID_LJPEG)
	{
		return 10;
	}
	return 4;
}

int64_t iw3_av_codec_pixel_ceiling(enum AVCodecID codec_id)
{
	const int64_t max_bytes = iw3_render_max_decode_bytes();
	if (max_bytes <= 0)
	{
		return 0;
	}
	const int64_t px = max_bytes / iw3_av_codec_working_bytes_per_pixel(codec_id);
	return px > 1 ? px : 1;
}

static void set_probe_decode_ceiling(AVDictionary** opts, enum AVCodecID codec_id)
{
	const int64_t max_pixels = iw3_av_codec_pixel_ceiling(codec_id);
	if (max_pixels > 0)
	{
		av_dict_set_int(opts, "max_pixels", max_pixels, 0);
	}
}

AVDictionary** iw3_av_alloc_stream_probe_options(const AVFormatContext* fc)
{
	const int64_t max_bytes = iw3_render_max_decode_bytes();
	if (fc == NULL || fc->nb_streams == 0 || max_bytes <= 0)
	{
		return NULL;
	}

	AVDictionary** result = (AVDictionary**)av_calloc(fc->nb_streams, sizeof(AVDictionary*));
	if (result == NULL)
	{
		return NULL;
	}

	for (uint32_t i = 0; i < fc->nb_streams; ++i)
	{
		const AVStream* stream = fc->streams[i];
		if (stream != NULL && stream->codecpar != NULL)
		{
			set_probe_decode_ceiling(&result[i], stream->codecpar->codec_id);
		}
	}

	return result;
}

void iw3_av_free_stream_probe_options(AVDictionary*** opts, uint32_t count)
{
	if (opts == NULL || *opts == NULL)
	{
		return;
	}
	for (uint32_t i = 0; i < count; ++i)
	{
		av_dict_free(&(*opts)[i]);
	}
	av_freep((void*)opts);
}

bool iw3_av_reject_over_budget_codec_working(struct iw3_load_diagnostic* diagnostic, enum AVCodecID codec_id,
                                             ld_size source_dimensions, dd_string format)
{
	const int64_t max_bytes = iw3_render_max_decode_bytes();
	const int64_t bytes = (int64_t)source_dimensions.width * (int64_t)source_dimensions.height *
	                      iw3_av_codec_working_bytes_per_pixel(codec_id);
	if (bytes <= max_bytes)
	{
		return false;
	}
	if (diagnostic != NULL)
	{
		(void)iw3_reject_over_budget_source(diagnostic, source_dimensions, format, 4);
	}
	char msg[128];
	snprintf(msg, sizeof msg, "codec working storage %" PRId64 " bytes over %" PRId64 " budget", bytes, max_bytes);
	iw3_log(iw3_cs("av_format"), iw3_cs(msg));
	return true;
}

static bool frame_palette_uses_alpha(const AVFrame* frame)
{
	if (frame->data[0] == NULL || frame->data[1] == NULL || frame->width <= 0 || frame->height <= 0)
	{
		return false;
	}

	bool used[256];
	memset(used, 0, sizeof used);

	for (int32_t y = 0; y < frame->height; ++y)
	{
		const uint8_t* line = frame->data[0] + (ptrdiff_t)y * frame->linesize[0];
		for (int32_t x = 0; x < frame->width; ++x)
		{
			used[line[x]] = true;
		}
	}

	uint32_t palette[256];
	memcpy(palette, frame->data[1], sizeof palette);

	for (size_t index = 0; index < 256; ++index)
	{
		if (used[index] && ((palette[index] >> 24) & 0xffu) != 0xffu)
		{
			return true;
		}
	}

	return false;
}

static bool frame_packed_alpha_is_used(const AVFrame* frame, const AVPixFmtDescriptor* desc)
{
	if (desc->nb_components < 4 || frame->width <= 0 || frame->height <= 0)
	{
		return false;
	}

	const AVComponentDescriptor alpha = desc->comp[desc->nb_components - 1];
	if (alpha.depth != 8 || alpha.plane < 0 || alpha.plane >= 4 || frame->data[alpha.plane] == NULL)
	{
		return true;
	}

	bool all_zero = true;
	bool all_opaque = true;

	for (int32_t y = 0; y < frame->height; ++y)
	{
		const uint8_t* line = frame->data[alpha.plane] + (ptrdiff_t)y * frame->linesize[alpha.plane];
		for (int32_t x = 0; x < frame->width; ++x)
		{
			const uint8_t a = line[(size_t)x * (size_t)alpha.step + (size_t)alpha.offset];
			all_zero = all_zero && (a == 0);
			all_opaque = all_opaque && (a == 0xffu);
			if (!all_zero && !all_opaque)
			{
				return true;
			}
		}
	}

	return false;
}

bool iw3_av_frame_uses_alpha(const AVFrame* frame)
{
	const enum AVPixelFormat fmt = (enum AVPixelFormat)frame->format;
	const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(fmt);
	if (desc == NULL || (desc->flags & AV_PIX_FMT_FLAG_ALPHA) == 0)
	{
		return false;
	}
	if (fmt == AV_PIX_FMT_PAL8)
	{
		return frame_palette_uses_alpha(frame);
	}
	return frame_packed_alpha_is_used(frame, desc);
}

dd_string iw3_av_normalize_still_extension_hint(dd_string extension_hint, dd_slice_u8 out)
{
	if (extension_hint.len == 0 || extension_hint.p[0] == '.')
	{
		return iw3_text_copy(out, extension_hint);
	}
	(void)iw3_text_copy(out, iw3_cs("."));
	return iw3_text_append(out, extension_hint);
}

bool iw3_av_tga_declares_alpha(dd_view_u8 data, dd_string extension_hint)
{
	if (txt_icmp(extension_hint, iw3_cs(".tga")) != 0 || data.len < 18)
	{
		return true;
	}
	if (data.p[16] != 32)
	{
		return true;
	}
	return (data.p[17] & 0x0fu) != 0;
}

ld_size iw3_av_hinted_tga_dimensions(dd_view_u8 data, dd_string extension_hint)
{
	ld_size s = {0, 0};
	if (txt_icmp(extension_hint, iw3_cs(".tga")) != 0 || data.len < 18)
	{
		return s;
	}
	s.width = (int32_t)((uint32_t)data.p[12] | ((uint32_t)data.p[13] << 8));
	s.height = (int32_t)((uint32_t)data.p[14] | ((uint32_t)data.p[15] << 8));
	return s;
}

static ld_size hinted_bmp_dimensions(dd_view_u8 data, dd_string extension_hint)
{
	ld_size s = {0, 0};
	if (txt_icmp(extension_hint, iw3_cs(".bmp")) != 0 || data.len < 26 || data.p[0] != 'B' || data.p[1] != 'M')
	{
		return s;
	}
	const int32_t w = (int32_t)((uint32_t)data.p[18] | ((uint32_t)data.p[19] << 8) | ((uint32_t)data.p[20] << 16) |
	                            ((uint32_t)data.p[21] << 24));
	const int32_t h = (int32_t)((uint32_t)data.p[22] | ((uint32_t)data.p[23] << 8) | ((uint32_t)data.p[24] << 16) |
	                            ((uint32_t)data.p[25] << 24));
	s.width = w < 0 ? -w : w;
	s.height = h < 0 ? -h : h;
	return s;
}

bool iw3_av_reject_hinted_over_budget_still(struct iw3_load_diagnostic* diagnostic, dd_view_u8 data,
                                            dd_string extension_hint)
{
	const ld_size tga_dims = iw3_av_hinted_tga_dimensions(data, extension_hint);
	if (tga_dims.width > 0 && tga_dims.height > 0)
	{
		return iw3_reject_over_budget_source(diagnostic, tga_dims, iw3_cs("ffmpeg"), 4);
	}
	const ld_size bmp_dims = hinted_bmp_dimensions(data, extension_hint);
	if (bmp_dims.width > 0 && bmp_dims.height > 0)
	{
		return iw3_reject_over_budget_source(diagnostic, bmp_dims, iw3_cs("ffmpeg"), 4);
	}
	return false;
}

/* ---- Display matrix & DV recording time -------------------------------------------------------------------- */

typedef struct iw3_display_turn
{
	double rotation;
	bool mirrored;
} iw3_display_turn;

static iw3_display_turn turn_from_display_matrix(const uint8_t* data, size_t size)
{
	iw3_display_turn result = {0.0, false};
	if (data == NULL || size < 9 * sizeof(int32_t))
	{
		return result;
	}

	int32_t matrix[9];
	memcpy(matrix, data, sizeof matrix);

	result.mirrored = ((double)matrix[0] * (double)matrix[4] - (double)matrix[1] * (double)matrix[3]) < 0.0;
	if (result.mirrored)
	{
		matrix[0] = matrix[0] == INT32_MIN ? INT32_MAX : -matrix[0];
		matrix[1] = matrix[1] == INT32_MIN ? INT32_MAX : -matrix[1];
	}

	const double theta = -av_display_rotation_get(matrix);
	result.rotation = theta - 360.0 * floor(theta / 360.0 + 0.9 / 360.0);
	return result;
}

static iw3_display_turn get_display_turn(const AVStream* st)
{
	const AVPacketSideData* side_data = av_packet_side_data_get(st->codecpar->coded_side_data,
	                                                            st->codecpar->nb_coded_side_data,
	                                                            AV_PKT_DATA_DISPLAYMATRIX);
	if (side_data != NULL)
	{
		return turn_from_display_matrix(side_data->data, side_data->size);
	}
	iw3_display_turn empty = {0.0, false};
	return empty;
}

static const uint8_t* dv_find_vaux_pack(const uint8_t* frame, size_t frame_size, uint8_t pack_id, int32_t off_a,
                                        int32_t off_b)
{
	enum
	{
		DIF_SEQUENCE_SIZE = 12000
	};
	static const int32_t vaux_blocks[3] = {80 * 3, 80 * 4, 80 * 5};
	const int32_t packs[2] = {off_a, off_b};

	for (int32_t seq = 0; seq < 12; ++seq)
	{
		const int32_t seq_base = seq * DIF_SEQUENCE_SIZE;
		if ((size_t)seq_base >= frame_size)
		{
			break;
		}
		for (size_t b = 0; b < 3; ++b)
		{
			for (size_t p = 0; p < 2; ++p)
			{
				const int32_t offs = seq_base + vaux_blocks[b] + packs[p];
				if (offs >= 0 && (size_t)offs + 5 <= frame_size && frame[offs] == pack_id)
				{
					return &frame[offs];
				}
			}
		}
	}
	return NULL;
}

txt_date iw3_dv_extract_rec_datetime(dd_view_u8 frame)
{
	txt_date empty = {0};
	if (frame.p == NULL || frame.len == 0)
	{
		return empty;
	}

	const uint8_t* date_pack = dv_find_vaux_pack(frame.p, frame.len, 0x62u, 13, 58);
	if (date_pack == NULL)
	{
		return empty;
	}

	const int32_t day = ((date_pack[2] >> 4) & 0x03) * 10 + (date_pack[2] & 0x0f);
	const int32_t month = ((date_pack[3] >> 4) & 0x01) * 10 + (date_pack[3] & 0x0f);
	const int32_t year2 = ((date_pack[4] >> 4) & 0x0f) * 10 + (date_pack[4] & 0x0f);

	if (day < 1 || day > 31 || month < 1 || month > 12 || year2 > 99)
	{
		return empty;
	}

	const int32_t year = year2 < 75 ? 2000 + year2 : 1900 + year2;
	int32_t hour = 0;
	int32_t minute = 0;
	int32_t second = 0;

	const uint8_t* time_pack = dv_find_vaux_pack(frame.p, frame.len, 0x63u, 18, 63);
	if (time_pack != NULL)
	{
		second = ((time_pack[2] >> 4) & 0x07) * 10 + (time_pack[2] & 0x0f);
		minute = ((time_pack[3] >> 4) & 0x07) * 10 + (time_pack[3] & 0x0f);
		hour = ((time_pack[4] >> 4) & 0x03) * 10 + (time_pack[4] & 0x0f);
		if (hour > 23 || minute > 59 || second > 59)
		{
			hour = 0;
			minute = 0;
			second = 0;
		}
	}

	txt_day d = {year, month, day, hour, minute, second};
	return txt_date_from_day(d);
}

/* ---- Cover art & metadata helpers ---------------------------------------------------------------------------- */

static int32_t attached_picture_type(const AVStream* stream)
{
	static const char* const types[] = {
		"Other",
		"32x32 pixels 'file icon'",
		"Other file icon",
		"Cover (front)",
		"Cover (back)",
		"Leaflet page",
		"Media (e.g. label side of CD)",
		"Lead artist/lead performer/soloist",
		"Artist/performer",
		"Conductor",
		"Band/Orchestra",
		"Composer",
		"Lyricist/text writer",
		"Recording Location",
		"During recording",
		"During performance",
		"Movie/video screen capture",
		"A bright coloured fish",
		"Illustration",
		"Band/artist logotype",
		"Publisher/Studio logotype",
	};

	const AVDictionaryEntry* comment = stream->metadata != NULL ? av_dict_get(stream->metadata, "comment", NULL, 0)
	                                                            : NULL;
	if (comment == NULL || comment->value == NULL)
	{
		return -1;
	}
	const dd_string cv = iw3_cs(comment->value);
	for (size_t i = 0; i < sizeof types / sizeof types[0]; ++i)
	{
		if (dd_string_eq(cv, iw3_cs(types[i])))
		{
			return (int32_t)i;
		}
	}
	return -1;
}

static void cover_art_streams(const AVFormatContext* fc, iw3_array* out_streams)
{
	iw3_array_clear(out_streams);
	if (fc == NULL)
	{
		return;
	}
	for (uint32_t i = 0; i < fc->nb_streams; ++i)
	{
		const AVStream* stream = fc->streams[i];
		if (stream == NULL || (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0)
		{
			continue;
		}
		const int32_t type = attached_picture_type(stream);
		if (type == IW3_ID3_FRONT_COVER)
		{
			const AVStream** slot = (const AVStream**)iw3_array_insert(out_streams, 0);
			if (slot != NULL)
			{
				*slot = stream;
			}
		}
		else if (type < 0 || iw3_is_cover_art_picture_type(type))
		{
			const AVStream** slot = (const AVStream**)iw3_array_push(out_streams);
			if (slot != NULL)
			{
				*slot = stream;
			}
		}
	}
}

static const iw3_image* load_cover_art(const AVFormatContext* fc)
{
	iw3_array streams;
	iw3_array_init(&streams, sizeof(const AVStream*));
	cover_art_streams(fc, &streams);

	const iw3_image* result = NULL;
	for (size_t i = 0; i < streams.count; ++i)
	{
		const AVStream* stream = *(const AVStream**)iw3_array_at(&streams, i);
		const AVPacket packet = stream->attached_pic;
		if (packet.data != NULL && packet.size > 0)
		{
			result = iw3_load_image_file_bytes(dd_view_u8_make(packet.data, (size_t)packet.size));
			if (result != NULL)
			{
				break;
			}
		}
	}

	iw3_array_free(&streams);
	return result;
}

static txt_date read_dv_rec_datetime(AVFormatContext* fc, int32_t video_stream_index)
{
	txt_date result = {0};
	if (fc == NULL || video_stream_index < 0 || video_stream_index >= (int32_t)fc->nb_streams)
	{
		return result;
	}

	AVStream* stream = fc->streams[video_stream_index];
	const enum AVDiscard previous_discard = stream->discard;
	stream->discard = AVDISCARD_DEFAULT;

	av_seek_frame(fc, -1, 0, AVSEEK_FLAG_BACKWARD);

	AVPacket* pkt = av_packet_alloc();
	for (int32_t tries = 0; pkt != NULL && tries < 64 && av_read_frame(fc, pkt) >= 0; ++tries)
	{
		if (pkt->stream_index == video_stream_index && pkt->data != NULL && pkt->size >= 12000)
		{
			result = iw3_dv_extract_rec_datetime(dd_view_u8_make(pkt->data, (size_t)pkt->size));
			av_packet_unref(pkt);
			if (result.intervals != 0)
			{
				break;
			}
			continue;
		}
		av_packet_unref(pkt);
	}

	av_packet_free(&pkt);
	stream->discard = previous_discard;
	return result;
}

/* ---- Sample format & orientation conversion ------------------------------------------------------------------ */

enum AVSampleFormat iw3_av_to_sample_format(iw3_audio_sample_t sample_fmt)
{
	switch (sample_fmt)
	{
	case IW3_AUDIO_SAMPLE_NONE: return AV_SAMPLE_FMT_NONE;
	case IW3_AUDIO_SAMPLE_UNSIGNED_8BIT: return AV_SAMPLE_FMT_U8;
	case IW3_AUDIO_SAMPLE_SIGNED_16BIT: return AV_SAMPLE_FMT_S16;
	case IW3_AUDIO_SAMPLE_SIGNED_24BIT:
	case IW3_AUDIO_SAMPLE_SIGNED_32BIT: return AV_SAMPLE_FMT_S32;
	case IW3_AUDIO_SAMPLE_SIGNED_64BIT: return AV_SAMPLE_FMT_S64;
	case IW3_AUDIO_SAMPLE_SIGNED_FLOAT: return AV_SAMPLE_FMT_FLT;
	case IW3_AUDIO_SAMPLE_SIGNED_DOUBLE: return AV_SAMPLE_FMT_DBL;
	case IW3_AUDIO_SAMPLE_UNSIGNED_PLANAR_8BIT: return AV_SAMPLE_FMT_U8P;
	case IW3_AUDIO_SAMPLE_SIGNED_PLANAR_16BIT: return AV_SAMPLE_FMT_S16P;
	case IW3_AUDIO_SAMPLE_SIGNED_PLANAR_32BIT: return AV_SAMPLE_FMT_S32P;
	case IW3_AUDIO_SAMPLE_SIGNED_PLANAR_64BIT: return AV_SAMPLE_FMT_S64P;
	case IW3_AUDIO_SAMPLE_PLANAR_FLOAT: return AV_SAMPLE_FMT_FLTP;
	case IW3_AUDIO_SAMPLE_PLANAR_DOUBLE: return AV_SAMPLE_FMT_DBLP;
	}
	return AV_SAMPLE_FMT_NONE;
}

iw3_audio_sample_t iw3_av_from_sample_format(enum AVSampleFormat format)
{
	if (format == AV_SAMPLE_FMT_U8) return IW3_AUDIO_SAMPLE_UNSIGNED_8BIT;
	if (format == AV_SAMPLE_FMT_S16) return IW3_AUDIO_SAMPLE_SIGNED_16BIT;
	if (format == AV_SAMPLE_FMT_S32) return IW3_AUDIO_SAMPLE_SIGNED_32BIT;
	if (format == AV_SAMPLE_FMT_FLT) return IW3_AUDIO_SAMPLE_SIGNED_FLOAT;
	if (format == AV_SAMPLE_FMT_DBL) return IW3_AUDIO_SAMPLE_SIGNED_DOUBLE;
	if (format == AV_SAMPLE_FMT_U8P) return IW3_AUDIO_SAMPLE_UNSIGNED_PLANAR_8BIT;
	if (format == AV_SAMPLE_FMT_S16P) return IW3_AUDIO_SAMPLE_SIGNED_PLANAR_16BIT;
	if (format == AV_SAMPLE_FMT_S32P) return IW3_AUDIO_SAMPLE_SIGNED_PLANAR_32BIT;
	if (format == AV_SAMPLE_FMT_FLTP) return IW3_AUDIO_SAMPLE_PLANAR_FLOAT;
	if (format == AV_SAMPLE_FMT_DBLP) return IW3_AUDIO_SAMPLE_PLANAR_DOUBLE;
	if (format == AV_SAMPLE_FMT_S64) return IW3_AUDIO_SAMPLE_SIGNED_64BIT;
	if (format == AV_SAMPLE_FMT_S64P) return IW3_AUDIO_SAMPLE_SIGNED_PLANAR_64BIT;
	return IW3_AUDIO_SAMPLE_NONE;
}

static dd_orientation calc_orientation_impl(iw3_display_turn turn)
{
	const int32_t rr = (int32_t)llround(turn.rotation);
	const int32_t quarter = (rr == 90 || rr == 180 || rr == 270) ? rr : 0;
	return lf_orientation_from_turn(quarter, turn.mirrored);
}

static dd_string short_codec_name(const AVCodecParameters* codec)
{
	if (codec == NULL || codec->codec_id == AV_CODEC_ID_NONE)
	{
		return iw3_string_empty();
	}

	if (codec->codec_id == AV_CODEC_ID_MPEG1VIDEO) return iw3_intern(iw3_cs("mpeg1"));
	if (codec->codec_id == AV_CODEC_ID_MPEG2VIDEO) return iw3_intern(iw3_cs("mpeg2"));
	if (codec->codec_id == AV_CODEC_ID_DVVIDEO) return iw3_intern(iw3_cs("dv"));
	if (codec->codec_id == AV_CODEC_ID_PCM_ALAW) return iw3_intern(iw3_cs("alaw"));
	if (codec->codec_id == AV_CODEC_ID_PCM_MULAW) return iw3_intern(iw3_cs("mulaw"));

	const dd_string name = iw3_cs(avcodec_get_name(codec->codec_id));
	if (txt_str_starts(name, iw3_cs("pcm_")))
	{
		return iw3_intern(iw3_cs("pcm"));
	}
	return iw3_intern(name);
}

static dd_string own_pixel_format(int32_t format)
{
	const AVPixFmtDescriptor* desc = format == AV_PIX_FMT_NONE ? NULL : av_pix_fmt_desc_get((enum AVPixelFormat)format);
	if (desc == NULL)
	{
		return iw3_string_empty();
	}

	const bool alpha = (desc->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
	char buf[64];
	size_t used = 0;

	if ((desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BAYER)) != 0)
	{
		const int n = snprintf(buf, sizeof buf, "%s", alpha ? "rgba" : "rgb");
		used = n > 0 ? (size_t)n : 0;
	}
	else if (desc->nb_components <= 2)
	{
		const int n = snprintf(buf, sizeof buf, "%s", alpha ? "graya" : "gray");
		used = n > 0 ? (size_t)n : 0;
	}
	else
	{
		const int32_t w = desc->log2_chroma_w;
		const int32_t h = desc->log2_chroma_h;
		const char* chroma = NULL;
		if (w == 1 && h == 1)
		{
			chroma = "420";
		}
		else if (w == 1 && h == 0)
		{
			chroma = "422";
		}
		else if (w == 0 && h == 0)
		{
			chroma = "444";
		}
		else if (w == 2 && h == 0)
		{
			chroma = "411";
		}
		else if (w == 2 && h == 2)
		{
			chroma = "410";
		}
		else if (w == 0 && h == 1)
		{
			chroma = "440";
		}
		if (chroma == NULL)
		{
			return iw3_string_empty();
		}
		const int n = snprintf(buf, sizeof buf, "%s%s", alpha ? "yuva" : "yuv", chroma);
		used = n > 0 ? (size_t)n : 0;
	}

	if (desc->comp[0].depth > 8 && used < sizeof buf)
	{
		snprintf(buf + used, sizeof buf - used, " %dbit", desc->comp[0].depth);
	}

	return iw3_intern(iw3_cs(buf));
}

static iw3_audio_sample_t coded_sample_type(const AVCodecParameters* codec)
{
	const AVCodecDescriptor* desc = codec != NULL ? avcodec_descriptor_get(codec->codec_id) : NULL;
	if (desc == NULL || (desc->props & AV_CODEC_PROP_LOSSLESS) == 0 || (desc->props & AV_CODEC_PROP_LOSSY) != 0)
	{
		return IW3_AUDIO_SAMPLE_NONE;
	}

	int32_t bits = codec->bits_per_raw_sample;
	if (bits <= 0)
	{
		bits = av_get_bits_per_sample(codec->codec_id);
	}
	if (bits <= 0)
	{
		bits = codec->bits_per_coded_sample;
	}

	const enum AVCodecID id = codec->codec_id;
	const bool is_float = id == AV_CODEC_ID_PCM_F16LE || id == AV_CODEC_ID_PCM_F24LE || id == AV_CODEC_ID_PCM_F32BE ||
	                      id == AV_CODEC_ID_PCM_F32LE || id == AV_CODEC_ID_PCM_F64BE || id == AV_CODEC_ID_PCM_F64LE;
	return iw3_coded_sample_type((uint32_t)(bits > 0 ? bits : 0), is_float);
}

/* ---- Refcounted channel layout, tone map, packet, frame ------------------------------------------------------- */

static void channel_layout_release_cb(iw3_shared* s)
{
	struct iw3_channel_layout* cl = (struct iw3_channel_layout*)s;
	av_channel_layout_uninit(&cl->layout);
}

static struct iw3_channel_layout* alloc_channel_layout(void)
{
	return (struct iw3_channel_layout*)iw3_shared_alloc(sizeof(struct iw3_channel_layout), IW3_SHARED_CHANNEL_LAYOUT,
	                                                    channel_layout_release_cb);
}

const iw3_channel_layout* iw3_channel_layout_retain(const iw3_channel_layout* layout)
{
	return (const iw3_channel_layout*)iw3_shared_retain(layout != NULL ? &layout->shared : NULL);
}

void iw3_channel_layout_release(const iw3_channel_layout* layout)
{
	iw3_shared_release(layout != NULL ? &layout->shared : NULL);
}

const struct AVChannelLayout* iw3_channel_layout_handle(const iw3_channel_layout* layout)
{
	return layout != NULL ? &layout->layout : NULL;
}

const iw3_channel_layout* iw3_av_get_def_channel_layout(int32_t num_channels)
{
	struct iw3_channel_layout* dst = alloc_channel_layout();
	if (dst == NULL)
	{
		return NULL;
	}
	av_channel_layout_default(&dst->layout, num_channels);
	return dst;
}

static uint32_t popcount_u64(uint64_t x)
{
	uint32_t count = 0;
	while (x != 0)
	{
		x &= x - 1;
		++count;
	}
	return count;
}

static uint64_t highest_bit_u64(uint64_t x)
{
	uint64_t bit = UINT64_C(1) << 63;
	while (bit != 0 && (x & bit) == 0)
	{
		bit >>= 1;
	}
	return bit;
}

const iw3_channel_layout* iw3_av_get_channel_layout(uint64_t mask, int32_t channels)
{
	while (mask != 0 && (int32_t)popcount_u64(mask) > channels)
	{
		mask &= ~highest_bit_u64(mask);
	}

	struct iw3_channel_layout* dst = alloc_channel_layout();
	if (dst == NULL)
	{
		return NULL;
	}

	if (mask == 0 || (int32_t)popcount_u64(mask) != channels || av_channel_layout_from_mask(&dst->layout, mask) < 0)
	{
		av_channel_layout_default(&dst->layout, channels);
	}
	return dst;
}

const iw3_channel_layout* iw3_av_copy_channel_layout(const AVChannelLayout* src)
{
	if (src == NULL)
	{
		return NULL;
	}
	struct iw3_channel_layout* dst = alloc_channel_layout();
	if (dst == NULL)
	{
		return NULL;
	}
	if (av_channel_layout_copy(&dst->layout, src) < 0)
	{
		iw3_channel_layout_release(dst);
		return NULL;
	}
	return dst;
}

void iw3_audio_info_init(iw3_audio_info* info)
{
	memset(info, 0, sizeof *info);
}

void iw3_audio_info_free(iw3_audio_info* info)
{
	if (info == NULL)
	{
		return;
	}
	iw3_channel_layout_release(info->channel_layout);
	memset(info, 0, sizeof *info);
}

iw3_audio_info iw3_audio_info_copy(const iw3_audio_info* src)
{
	iw3_audio_info dst;
	iw3_audio_info_init(&dst);
	if (src != NULL)
	{
		dst.sample_rate = src->sample_rate;
		dst.sample_fmt = src->sample_fmt;
		dst.channel_layout = iw3_channel_layout_retain(src->channel_layout);
	}
	return dst;
}

bool iw3_audio_info_eq(const iw3_audio_info* lhs, const iw3_audio_info* rhs)
{
	if (lhs->sample_rate != rhs->sample_rate || lhs->sample_fmt != rhs->sample_fmt)
	{
		return false;
	}
	if (lhs->channel_layout == NULL && rhs->channel_layout == NULL)
	{
		return true;
	}
	if (lhs->channel_layout == NULL || rhs->channel_layout == NULL)
	{
		return false;
	}
	return av_channel_layout_compare(&lhs->channel_layout->layout, &rhs->channel_layout->layout) == 0;
}

uint32_t iw3_audio_info_channel_count(const iw3_audio_info* info)
{
	if (info == NULL || info->channel_layout == NULL)
	{
		return 0;
	}
	return (uint32_t)info->channel_layout->layout.nb_channels;
}

uint32_t iw3_audio_info_bytes_per_sample(const iw3_audio_info* info)
{
	if (info == NULL)
	{
		return 0;
	}
	const int32_t b = av_get_bytes_per_sample(iw3_av_to_sample_format(info->sample_fmt));
	return b > 0 ? (uint32_t)b : 0;
}

uint32_t iw3_audio_info_bytes_per_second(const iw3_audio_info* info)
{
	return iw3_audio_info_bytes_per_sample(info) * iw3_audio_info_channel_count(info) * info->sample_rate;
}

iw3_audio_info iw3_av_audio_info(pf_audio_format format)
{
	iw3_audio_info result;
	iw3_audio_info_init(&result);
	result.sample_rate = format.sample_rate;

	switch ((pf_sample_format)format.sample_format)
	{
	case PF_SAMPLE_F32: result.sample_fmt = IW3_AUDIO_SAMPLE_SIGNED_FLOAT; break;
	case PF_SAMPLE_S16: result.sample_fmt = IW3_AUDIO_SAMPLE_SIGNED_16BIT; break;
	case PF_SAMPLE_S32: result.sample_fmt = IW3_AUDIO_SAMPLE_SIGNED_32BIT; break;
	case PF_SAMPLE_NONE: result.sample_fmt = IW3_AUDIO_SAMPLE_NONE; break;
	}

	result.channel_layout = iw3_av_get_channel_layout(format.channel_mask, (int32_t)format.channels);
	return result;
}

/* ---- Audio buffer -------------------------------------------------------------------------------------------- */

void iw3_audio_buffer_init_empty(iw3_audio_buffer* self)
{
	memset(self, 0, sizeof *self);
	self->gen = -1;
}

void iw3_audio_buffer_init(iw3_audio_buffer* self, const iw3_audio_info* format_in)
{
	iw3_audio_info_free(&self->format);
	self->format = iw3_audio_info_copy(format_in);
	const uint32_t wanted = 4u * iw3_audio_info_bytes_per_second(&self->format);

	if (self->raw_data != NULL)
	{
		dd_free(self->alloc, self->raw_data, self->raw_size);
		self->raw_data = NULL;
		self->raw_size = 0;
		self->data = NULL;
	}

	const size_t total = (size_t)wanted + (size_t)IW3_AUDIO_BUFFER_PADDING + (size_t)IW3_AUDIO_BUFFER_ALIGNMENT;
	const dd_allocator* alloc = iw3_alloc();
	uint8_t* mem = (uint8_t*)dd_alloc(alloc, total);
	if (mem != NULL)
	{
		self->raw_data = mem;
		self->raw_size = total;
		self->alloc = alloc;
		const uintptr_t addr = (uintptr_t)mem;
		const uintptr_t aligned = (addr + (IW3_AUDIO_BUFFER_ALIGNMENT - 1u)) &
		                          ~(uintptr_t)(IW3_AUDIO_BUFFER_ALIGNMENT - 1u);
		self->data = (uint8_t*)aligned;
		self->size = wanted;
	}
	else
	{
		self->size = 0;
	}

	self->start_pos = 0;
	self->end_pos = 0;
}

void iw3_audio_buffer_free(iw3_audio_buffer* self)
{
	if (self == NULL)
	{
		return;
	}
	if (self->raw_data != NULL)
	{
		dd_free(self->alloc, self->raw_data, self->raw_size);
	}
	iw3_audio_info_free(&self->format);
	memset(self, 0, sizeof *self);
	self->gen = -1;
}

bool iw3_audio_buffer_is_empty(const iw3_audio_buffer* self)
{
	return self->start_pos == self->end_pos;
}

uint32_t iw3_audio_buffer_used_bytes(const iw3_audio_buffer* self)
{
	return self->end_pos - self->start_pos;
}

bool iw3_audio_buffer_should_fill(const iw3_audio_buffer* self)
{
	return iw3_audio_buffer_used_bytes(self) <= iw3_audio_info_bytes_per_second(&self->format);
}

dd_view_u8 iw3_audio_buffer_cdata(const iw3_audio_buffer* self)
{
	return dd_view_u8_make(self->data != NULL ? self->data + self->start_pos : NULL, iw3_audio_buffer_used_bytes(self));
}

void iw3_audio_buffer_write_to(iw3_audio_buffer* self, pf_audio_output* device)
{
	const size_t taken = pf_audio_output_write(device, iw3_audio_buffer_cdata(self));
	iw3_audio_buffer_remove(self, (uint32_t)taken);
}

uint32_t iw3_audio_buffer_avail_bytes(const iw3_audio_buffer* self)
{
	return self->size - self->end_pos;
}

uint32_t iw3_audio_buffer_bytes_per_sample(const iw3_audio_buffer* self)
{
	return iw3_audio_info_bytes_per_sample(&self->format);
}

uint32_t iw3_audio_buffer_bytes_per_second(const iw3_audio_buffer* self)
{
	return iw3_audio_info_bytes_per_second(&self->format);
}

int32_t iw3_audio_buffer_generation(const iw3_audio_buffer* self)
{
	return self->gen;
}

void iw3_audio_buffer_clear(iw3_audio_buffer* self)
{
	self->start_pos = 0;
	self->end_pos = 0;
	self->time = 0.0;
	if (self->data != NULL && self->size > 0)
	{
		memset(self->data, 0, self->size);
	}
}

void iw3_audio_buffer_remove(iw3_audio_buffer* self, uint32_t bytes_to_remove)
{
	LD_CHECK(bytes_to_remove <= iw3_audio_buffer_used_bytes(self));
	self->start_pos += bytes_to_remove;
	const uint32_t bps = iw3_audio_info_bytes_per_second(&self->format);
	if (bps > 0)
	{
		self->time += (double)bytes_to_remove / (double)bps;
	}
	if (self->start_pos == self->end_pos)
	{
		self->start_pos = 0;
		self->end_pos = 0;
	}
}

void iw3_audio_buffer_append(iw3_audio_buffer* self, dd_view_u8 data_in, double time_in, int32_t generation_in)
{
	const uint32_t bytes_in = (uint32_t)data_in.len;
	if (generation_in != self->gen)
	{
		if (bytes_in <= self->size && self->data != NULL)
		{
			if (bytes_in > 0)
			{
				memcpy(self->data, data_in.p, bytes_in);
			}
			self->start_pos = 0;
			self->end_pos = bytes_in;
			self->time = time_in;
			self->gen = generation_in;
		}
	}
	else
	{
		const uint32_t original_used_bytes = iw3_audio_buffer_used_bytes(self);
		if (bytes_in > iw3_audio_buffer_avail_bytes(self) && self->start_pos > 0 && self->data != NULL)
		{
			if (original_used_bytes > 0)
			{
				memmove(self->data, self->data + self->start_pos, original_used_bytes);
			}
			self->start_pos = 0;
			self->end_pos = original_used_bytes;
		}
		if (bytes_in <= iw3_audio_buffer_avail_bytes(self) && self->data != NULL)
		{
			if (bytes_in > 0)
			{
				memcpy(self->data + self->end_pos, data_in.p, bytes_in);
			}
			self->end_pos += bytes_in;
			const uint32_t bps = iw3_audio_info_bytes_per_second(&self->format);
			self->time = bps > 0 ? time_in - (double)original_used_bytes / (double)bps : time_in;
		}
	}
}

void iw3_audio_buffer_append_blank_second(iw3_audio_buffer* self)
{
	const uint32_t blank_bytes = iw3_audio_info_bytes_per_second(&self->format);
	if (blank_bytes > iw3_audio_buffer_avail_bytes(self) && self->start_pos > 0 && self->data != NULL)
	{
		const uint32_t bytes = iw3_audio_buffer_used_bytes(self);
		if (bytes > 0)
		{
			memmove(self->data, self->data + self->start_pos, bytes);
		}
		self->start_pos = 0;
		self->end_pos = bytes;
	}
	if (blank_bytes <= iw3_audio_buffer_avail_bytes(self) && self->data != NULL)
	{
		memset(self->data + self->end_pos, 0, blank_bytes);
		self->end_pos += blank_bytes;
	}
}

static uint32_t audio_buffer_frame_bytes(const iw3_audio_buffer* self)
{
	return iw3_audio_info_channel_count(&self->format) * iw3_audio_info_bytes_per_sample(&self->format);
}

static uint32_t audio_buffer_ramp_frames(const iw3_audio_buffer* self, double seconds)
{
	const uint32_t bps = iw3_audio_info_bytes_per_second(&self->format);
	const uint32_t fb = audio_buffer_frame_bytes(self);
	if (bps == 0 || fb == 0 || seconds <= 0.0 || iw3_audio_buffer_is_empty(self))
	{
		return 0;
	}
	const uint32_t used = iw3_audio_buffer_used_bytes(self);
	const uint32_t wanted = (uint32_t)(seconds * (double)bps);
	return (used < wanted ? used : wanted) / fb;
}

static void audio_buffer_apply_ramp(const iw3_audio_buffer* self, uint8_t* p, uint32_t frames, float from, float to)
{
	const uint32_t channels = iw3_audio_info_channel_count(&self->format);
	const uint32_t fb = audio_buffer_frame_bytes(self);
	const float step = (to - from) / (float)frames;

	for (uint32_t f = 0; f < frames; ++f)
	{
		const float gain = from + step * (float)(f + 1);
		for (uint32_t ch = 0; ch < channels; ++ch)
		{
			if (self->format.sample_fmt == IW3_AUDIO_SAMPLE_SIGNED_FLOAT)
			{
				float v;
				memcpy(&v, p + ch * sizeof(float), sizeof(float));
				v *= gain;
				memcpy(p + ch * sizeof(float), &v, sizeof(float));
			}
			else if (self->format.sample_fmt == IW3_AUDIO_SAMPLE_SIGNED_16BIT)
			{
				int16_t v;
				memcpy(&v, p + ch * sizeof(int16_t), sizeof(int16_t));
				v = (int16_t)((float)v * gain);
				memcpy(p + ch * sizeof(int16_t), &v, sizeof(int16_t));
			}
			else if (self->format.sample_fmt == IW3_AUDIO_SAMPLE_SIGNED_32BIT)
			{
				int32_t v;
				memcpy(&v, p + ch * sizeof(int32_t), sizeof(int32_t));
				v = (int32_t)((float)v * gain);
				memcpy(p + ch * sizeof(int32_t), &v, sizeof(int32_t));
			}
		}
		p += fb;
	}
}

void iw3_audio_buffer_apply_fade_out(iw3_audio_buffer* self, double seconds)
{
	const uint32_t frames = audio_buffer_ramp_frames(self, seconds);
	if (frames > 0 && self->data != NULL)
	{
		audio_buffer_apply_ramp(self, self->data + self->end_pos - frames * audio_buffer_frame_bytes(self), frames,
		                        1.0f, 0.0f);
	}
}

void iw3_audio_buffer_apply_fade_in(iw3_audio_buffer* self, double seconds)
{
	const uint32_t frames = audio_buffer_ramp_frames(self, seconds);
	if (frames > 0 && self->data != NULL)
	{
		audio_buffer_apply_ramp(self, self->data + self->start_pos, frames, 0.0f, 1.0f);
	}
}

double iw3_audio_buffer_end_time(const iw3_audio_buffer* self)
{
	const uint32_t bps = iw3_audio_info_bytes_per_second(&self->format);
	return bps > 0 ? self->time + (double)iw3_audio_buffer_used_bytes(self) / (double)bps : self->time;
}

double iw3_audio_buffer_start_time(const iw3_audio_buffer* self)
{
	return self->time;
}

double iw3_audio_buffer_seconds(const iw3_audio_buffer* self)
{
	const uint32_t bps = iw3_audio_info_bytes_per_second(&self->format);
	return bps > 0 ? (double)iw3_audio_buffer_used_bytes(self) / (double)bps : 0.0;
}

/* ---- Hardware decode crash guard & packet/frame wrappers ----------------------------------------------------- */

static uint32_t g_hw_decode_sessions = 0;

static void hold_decode_guard(bool* held, bool active)
{
	if (*held == active || pf_settings() == NULL)
	{
		return;
	}
	*held = active;
	const uint32_t previous = sys_atomic_add_u32(&g_hw_decode_sessions, active ? 1u : UINT32_MAX);
	if (previous == (active ? 0u : 1u) && !sys_guard_set(pf_settings(), SYS_GUARD_HW_VIDEO_DECODE, active))
	{
		iw3_log(iw3_cs("hardware video"), iw3_cs("could not update the video recovery marker"));
	}
}

int32_t iw3_av_try_send_packet(AVCodecContext* avctx, const AVPacket* avpkt)
{
	return avcodec_send_packet(avctx, avpkt);
}

int32_t iw3_av_hw_surface_format(const AVFrame* frame)
{
	const AVHWFramesContext* frames = (frame != NULL && frame->hw_frames_ctx != NULL)
	                                      ? (const AVHWFramesContext*)frame->hw_frames_ctx->data
	                                      : NULL;
	return frames != NULL ? (int32_t)frames->sw_format : (int32_t)AV_PIX_FMT_NONE;
}

const iw3_tone_map_lut* iw3_tone_map_lut_retain(const iw3_tone_map_lut* lut)
{
	return (const iw3_tone_map_lut*)iw3_shared_retain(lut != NULL ? &lut->shared : NULL);
}

void iw3_tone_map_lut_release(const iw3_tone_map_lut* lut)
{
	iw3_shared_release(lut != NULL ? &lut->shared : NULL);
}

draw_tone_map iw3_tone_map_lut_view(const iw3_tone_map_lut* lut)
{
	draw_tone_map m;
	if (lut == NULL)
	{
		m.size = 0;
		m.samples = dd_view_u16_make(NULL, 0);
		return m;
	}
	m.size = lut->size;
	m.samples = dd_view_u16_make((const uint16_t*)lut->rgba.p, lut->rgba.count);
	return m;
}

static void av_packet_release_cb(iw3_shared* s)
{
	struct iw3_av_packet* p = (struct iw3_av_packet*)s;
	av_packet_free(&p->pkt);
}

iw3_av_packet* iw3_av_packet_create(void)
{
	struct iw3_av_packet* p = (struct iw3_av_packet*)iw3_shared_alloc(sizeof(struct iw3_av_packet),
	                                                                  IW3_SHARED_AV_PACKET, av_packet_release_cb);
	if (p == NULL)
	{
		return NULL;
	}
	p->pkt = av_packet_alloc();
	if (p->pkt == NULL)
	{
		iw3_shared_release(&p->shared);
		return NULL;
	}
	return p;
}

const iw3_av_packet* iw3_av_packet_retain(const iw3_av_packet* p)
{
	return (const iw3_av_packet*)iw3_shared_retain(p != NULL ? &p->shared : NULL);
}

void iw3_av_packet_release(const iw3_av_packet* p)
{
	iw3_shared_release(p != NULL ? &p->shared : NULL);
}

bool iw3_av_packet_is_empty(const iw3_av_packet* p)
{
	return p == NULL || p->pkt == NULL || p->pkt->data == NULL;
}

int32_t iw3_av_packet_stream_index(const iw3_av_packet* p)
{
	return (p != NULL && p->pkt != NULL) ? p->pkt->stream_index : -1;
}

void iw3_av_packet_set_stream_index(iw3_av_packet* p, int32_t stream_index)
{
	if (p != NULL && p->pkt != NULL)
	{
		p->pkt->stream_index = stream_index;
	}
}

bool iw3_av_packet_is_eof(const iw3_av_packet* p)
{
	return p != NULL ? p->eof : false;
}

void iw3_av_packet_set_eof(iw3_av_packet* p, bool eof)
{
	if (p != NULL)
	{
		p->eof = eof;
	}
}

int32_t iw3_av_packet_seek_ver(const iw3_av_packet* p)
{
	return p != NULL ? p->seek_ver : 0;
}

void iw3_av_packet_set_seek_ver(iw3_av_packet* p, int32_t seek_ver)
{
	if (p != NULL)
	{
		p->seek_ver = seek_ver;
	}
}

size_t iw3_av_packet_queued_bytes(const iw3_av_packet* p)
{
	return (p != NULL && p->pkt != NULL && p->pkt->size > 0) ? (size_t)p->pkt->size : 0;
}

struct AVPacket* iw3_av_packet_handle(iw3_av_packet* p)
{
	return p != NULL ? p->pkt : NULL;
}

static void av_frame_release_cb(iw3_shared* s)
{
	struct iw3_av_frame* f = (struct iw3_av_frame*)s;
	av_frame_free(&f->frm);
	iw3_image_release(f->surface);
	iw3_tone_map_lut_release(f->tone_map);
}

iw3_av_frame* iw3_av_frame_create(void)
{
	struct iw3_av_frame* f = (struct iw3_av_frame*)iw3_shared_alloc(sizeof(struct iw3_av_frame), IW3_SHARED_AV_FRAME,
	                                                                av_frame_release_cb);
	if (f == NULL)
	{
		return NULL;
	}
	f->orientation = DD_ORIENTATION_TOP_LEFT;
	f->frm = av_frame_alloc();
	if (f->frm == NULL)
	{
		iw3_shared_release(&f->shared);
		return NULL;
	}
	return f;
}

iw3_av_frame* iw3_av_frame_copy(const iw3_av_frame* other)
{
	if (other == NULL)
	{
		return NULL;
	}
	iw3_av_frame* f = iw3_av_frame_create();
	if (f == NULL)
	{
		return NULL;
	}
	if (other->frm != NULL && av_frame_ref(f->frm, other->frm) < 0)
	{
		iw3_av_frame_release(f);
		return NULL;
	}
	f->gen = other->gen;
	f->time = other->time;
	f->orientation = other->orientation;
	f->eof = other->eof;
	f->surface = iw3_image_retain(other->surface);
	f->tone_map = iw3_tone_map_lut_retain(other->tone_map);
	f->matrix = other->matrix;
	f->siting = other->siting;
	return f;
}

const iw3_av_frame* iw3_av_frame_retain(const iw3_av_frame* f)
{
	return (const iw3_av_frame*)iw3_shared_retain(f != NULL ? &f->shared : NULL);
}

void iw3_av_frame_release(const iw3_av_frame* f)
{
	iw3_shared_release(f != NULL ? &f->shared : NULL);
}

bool iw3_av_frame_is_empty(const iw3_av_frame* f)
{
	if (f == NULL)
	{
		return false;
	}
	if (f->surface != NULL)
	{
		return f->surface->pixels.width <= 0 || f->surface->pixels.height <= 0;
	}
	return f->frm == NULL || f->frm->width == 0 || f->frm->height == 0 || f->frm->data[0] == NULL;
}

double iw3_av_frame_time(const iw3_av_frame* f)
{
	return f != NULL ? f->time : 0.0;
}

int32_t iw3_av_frame_seek_gen(const iw3_av_frame* f)
{
	return f != NULL ? f->gen : -1;
}

void iw3_av_frame_set_gen(iw3_av_frame* f, int32_t gen)
{
	if (f != NULL)
	{
		f->gen = gen;
	}
}

bool iw3_av_frame_is_eof(const iw3_av_frame* f)
{
	return f != NULL ? f->eof : false;
}

void iw3_av_frame_set_eof(iw3_av_frame* f, bool eof)
{
	if (f != NULL)
	{
		f->eof = eof;
	}
}

double iw3_av_audio_frame_duration(const iw3_av_frame* f)
{
	if (f == NULL || f->frm == NULL || f->frm->sample_rate <= 0)
	{
		return 0.0;
	}
	return (double)f->frm->nb_samples / (double)f->frm->sample_rate;
}

size_t iw3_av_frame_queued_bytes(const iw3_av_frame* f)
{
	if (f == NULL)
	{
		return 0;
	}
	if (f->surface != NULL)
	{
		size_t stride = 0;
		size_t size = 0;
		if (dd_image_layout(f->surface->pixels.format, f->surface->pixels.width, f->surface->pixels.height, &stride,
		                    &size))
		{
			return size;
		}
		return 0;
	}
	if (f->frm == NULL)
	{
		return 0;
	}

	const AVFrame* frm = f->frm;
	if (frm->hw_frames_ctx != NULL)
	{
		const AVHWFramesContext* ctx = (const AVHWFramesContext*)frm->hw_frames_ctx->data;
		const int32_t bytes = av_image_get_buffer_size(ctx->sw_format, ctx->width, ctx->height, 1);
		return bytes > 0 ? (size_t)bytes : 0;
	}

	size_t result = 0;
	for (size_t i = 0; i < AV_NUM_DATA_POINTERS; ++i)
	{
		if (frm->buf[i] != NULL)
		{
			result += frm->buf[i]->size;
		}
	}
	for (int32_t i = 0; i < frm->nb_extended_buf; ++i)
	{
		if (frm->extended_buf[i] != NULL)
		{
			result += frm->extended_buf[i]->size;
		}
	}
	return result;
}

const iw3_image* iw3_av_frame_surface(const iw3_av_frame* f)
{
	return f != NULL ? f->surface : NULL;
}

dd_image_view iw3_av_frame_image_view(const iw3_av_frame* f)
{
	dd_image_view v;
	memset(&v, 0, sizeof v);
	if (f == NULL || f->surface == NULL)
	{
		return v;
	}
	v = iw3_image_view(f->surface);
	v.matrix = f->matrix;
	v.siting = f->siting;
	return v;
}

iw3_av_video_picture iw3_av_frame_picture(const iw3_av_frame* f)
{
	iw3_av_video_picture result;
	memset(&result, 0, sizeof result);
	if (f == NULL || f->frm == NULL)
	{
		return result;
	}
	const AVFrame* frm = f->frm;
	result.width = frm->width;
	result.height = frm->height;
	result.orientation = f->orientation;
	iw3_av_frame_color_space(frm, &result.matrix, &result.limited_range);
	result.siting = iw3_av_chroma_siting(frm->chroma_location);
	result.tone_map = f->tone_map;

	if (frm->format == AV_PIX_FMT_D3D11 && frm->hw_frames_ctx != NULL)
	{
		result.texture = frm->data[0];
		result.index = (uintptr_t)frm->data[1];
		iw3_av_platform_decode_lock((const AVHWFramesContext*)frm->hw_frames_ctx->data, &result);
	}
	return result;
}

/* ---- CPU video format fallback latch ------------------------------------------------------------------------- */

static uint32_t g_cpu_video_formats[AV_PIX_FMT_NB + 1];

static uint32_t* cpu_video_format_slot(int32_t surface_format)
{
	const int32_t idx = (surface_format >= 0 && surface_format < AV_PIX_FMT_NB) ? surface_format : AV_PIX_FMT_NB;
	return &g_cpu_video_formats[idx];
}

bool iw3_av_is_cpu_video_format(int32_t surface_format)
{
	return sys_atomic_load_u32(cpu_video_format_slot(surface_format)) != 0u;
}

void iw3_av_request_cpu_video_frames(int32_t surface_format)
{
	if (sys_atomic_exchange_u32(cpu_video_format_slot(surface_format), 1u) == 0u)
	{
		const char* name = av_get_pix_fmt_name((enum AVPixelFormat)surface_format);
		char msg[128];
		snprintf(msg, sizeof msg, "%s hardware frames will be downloaded on the decode thread",
		         name != NULL ? name : "unnamed");
		iw3_log(iw3_cs("iw3_av_request_cpu_video_frames"), iw3_cs(msg));
	}
}

void iw3_av_frame_request_cpu_frames(const iw3_av_frame* f)
{
	if (f != NULL && f->frm != NULL)
	{
		iw3_av_request_cpu_video_frames(iw3_av_hw_surface_format(f->frm));
	}
}

/* ---- Queues -------------------------------------------------------------------------------------------------- */

void iw3_av_packet_queue_init(iw3_av_queue* q)
{
	memset(q, 0, sizeof *q);
	iw3_array_init(&q->items, sizeof(const iw3_av_packet*));
	q->is_frame_queue = false;
}

void iw3_av_frame_queue_init(iw3_av_queue* q)
{
	memset(q, 0, sizeof *q);
	iw3_array_init(&q->items, sizeof(const iw3_av_frame*));
	q->is_frame_queue = true;
}

void iw3_av_queue_clear(iw3_av_queue* q)
{
	sys_mutex_lock_exclusive(&q->mutex);
	for (size_t i = 0; i < q->items.count; ++i)
	{
		if (q->is_frame_queue)
		{
			const iw3_av_frame* f = *(const iw3_av_frame**)iw3_array_at(&q->items, i);
			iw3_av_frame_release(f);
		}
		else
		{
			const iw3_av_packet* p = *(const iw3_av_packet**)iw3_array_at(&q->items, i);
			iw3_av_packet_release(p);
		}
	}
	iw3_array_clear(&q->items);
	q->bytes = 0;
	sys_mutex_unlock_exclusive(&q->mutex);
}

void iw3_av_queue_free(iw3_av_queue* q)
{
	if (q == NULL)
	{
		return;
	}
	iw3_av_queue_clear(q);
	iw3_array_free(&q->items);
}

dd_status iw3_av_queue_push_packet(iw3_av_queue* q, const iw3_av_packet* packet)
{
	sys_mutex_lock_exclusive(&q->mutex);
	const iw3_av_packet** slot = (const iw3_av_packet**)iw3_array_push(&q->items);
	if (slot == NULL)
	{
		sys_mutex_unlock_exclusive(&q->mutex);
		return DD_NO_MEMORY;
	}
	*slot = iw3_av_packet_retain(packet);
	q->bytes += iw3_av_packet_queued_bytes(packet);
	sys_mutex_unlock_exclusive(&q->mutex);
	return DD_OK;
}

dd_status iw3_av_queue_push_frame(iw3_av_queue* q, const iw3_av_frame* frame)
{
	sys_mutex_lock_exclusive(&q->mutex);
	const iw3_av_frame** slot = (const iw3_av_frame**)iw3_array_push(&q->items);
	if (slot == NULL)
	{
		sys_mutex_unlock_exclusive(&q->mutex);
		return DD_NO_MEMORY;
	}
	*slot = iw3_av_frame_retain(frame);
	q->bytes += iw3_av_frame_queued_bytes(frame);
	sys_mutex_unlock_exclusive(&q->mutex);
	return DD_OK;
}

double iw3_av_queue_front_time(iw3_av_queue* q)
{
	sys_mutex_lock_shared(&q->mutex);
	double t = 0.0;
	if (q->is_frame_queue && q->items.count > 0)
	{
		const iw3_av_frame* f = *(const iw3_av_frame**)iw3_array_at(&q->items, 0);
		t = iw3_av_frame_time(f);
	}
	sys_mutex_unlock_shared(&q->mutex);
	return t;
}

bool iw3_av_queue_pop_packet(iw3_av_queue* q, const iw3_av_packet** out)
{
	sys_mutex_lock_exclusive(&q->mutex);
	if (q->items.count == 0)
	{
		sys_mutex_unlock_exclusive(&q->mutex);
		return false;
	}
	const iw3_av_packet* p = *(const iw3_av_packet**)iw3_array_at(&q->items, 0);
	iw3_array_remove(&q->items, 0);
	const size_t bytes = iw3_av_packet_queued_bytes(p);
	q->bytes -= bytes < q->bytes ? bytes : q->bytes;
	*out = p;
	sys_mutex_unlock_exclusive(&q->mutex);
	return true;
}

bool iw3_av_queue_pop_frame(iw3_av_queue* q, const iw3_av_frame** out)
{
	sys_mutex_lock_exclusive(&q->mutex);
	if (q->items.count == 0)
	{
		sys_mutex_unlock_exclusive(&q->mutex);
		return false;
	}
	const iw3_av_frame* f = *(const iw3_av_frame**)iw3_array_at(&q->items, 0);
	iw3_array_remove(&q->items, 0);
	const size_t bytes = iw3_av_frame_queued_bytes(f);
	q->bytes -= bytes < q->bytes ? bytes : q->bytes;
	*out = f;
	sys_mutex_unlock_exclusive(&q->mutex);
	return true;
}

bool iw3_av_queue_is_empty(iw3_av_queue* q)
{
	sys_mutex_lock_shared(&q->mutex);
	const bool empty = q->items.count == 0;
	sys_mutex_unlock_shared(&q->mutex);
	return empty;
}

bool iw3_av_queue_should_receive(iw3_av_queue* q)
{
	sys_mutex_lock_shared(&q->mutex);
	bool res = false;
	if (q->items.count < IW3_AV_READ_AHEAD_MAX_FRAMES)
	{
		res = q->items.count < IW3_AV_READ_AHEAD_MIN_FRAMES || q->bytes < (size_t)IW3_AV_READ_AHEAD_BYTES;
	}
	sys_mutex_unlock_shared(&q->mutex);
	return res;
}

bool iw3_av_queue_is_full(iw3_av_queue* q)
{
	sys_mutex_lock_shared(&q->mutex);
	const bool full = q->items.count >= IW3_AV_QUEUE_HARD_MAX_QUEUED || q->bytes >= (size_t)IW3_AV_QUEUE_HARD_MAX_BYTES;
	sys_mutex_unlock_shared(&q->mutex);
	return full;
}

/* ---- PTS correction & frame choice --------------------------------------------------------------------------- */

void iw3_av_pts_correction_init(iw3_av_pts_correction* self)
{
	iw3_av_pts_correction_clear(self);
}

void iw3_av_pts_correction_clear(iw3_av_pts_correction* self)
{
	self->last_output = AV_NOPTS_VALUE;
	self->frame_interval = 0;
}

int64_t iw3_av_pts_correction_guess(iw3_av_pts_correction* self, int64_t best_effort, int64_t pts, int64_t dts,
                                    int64_t duration)
{
	int64_t result = best_effort;
	if (result == AV_NOPTS_VALUE)
	{
		result = pts;
	}
	if (result == AV_NOPTS_VALUE)
	{
		result = dts;
	}

	if (result != AV_NOPTS_VALUE && self->last_output != AV_NOPTS_VALUE && result > self->last_output)
	{
		const int64_t observed = result - self->last_output;
		self->frame_interval = (self->frame_interval > 0 && self->frame_interval < observed) ? self->frame_interval
		                                                                                     : observed;
	}

	const int64_t step = duration > 0 ? duration : (self->frame_interval > 0 ? self->frame_interval : 1);

	if (result == AV_NOPTS_VALUE)
	{
		result = self->last_output == AV_NOPTS_VALUE ? 0 : self->last_output + step;
	}
	else if (self->last_output != AV_NOPTS_VALUE && result <= self->last_output)
	{
		result = self->last_output + step;
	}

	self->last_output = result;
	return result;
}

bool iw3_av_nearest_frame_choice_consider(iw3_av_nearest_frame_choice* self, double time, double wanted_time,
                                          double tolerance)
{
	const double dist = fabs(time - wanted_time);
	const bool improved = dist < self->best_dist;

	if (improved)
	{
		self->best_dist = dist;
		self->best_time = time;
		self->found = true;
	}

	if (time >= wanted_time || (self->found && self->best_dist <= tolerance))
	{
		self->reached = true;
	}

	return improved;
}

bool iw3_should_use_kept_sequential_frame(double kept_time, double decoded_time, double target_time)
{
	return fabs(kept_time - decoded_time) > 1e-9 && fabs(kept_time - target_time) <= fabs(decoded_time - target_time);
}

/* ---- Colour & siting ----------------------------------------------------------------------------------------- */

iw3_av_matrix iw3_av_video_matrix(int32_t matrix, int32_t primaries, int32_t transfer, ld_size size)
{
	iw3_av_matrix result;
	if (matrix != AVCOL_SPC_UNSPECIFIED && matrix != AVCOL_SPC_RESERVED)
	{
		result.code = matrix;
		result.assumed = false;
		return result;
	}

	const bool bt2020 = primaries == AVCOL_PRI_BT2020 || transfer == AVCOL_TRC_SMPTE2084 ||
	                    transfer == AVCOL_TRC_ARIB_STD_B67 || transfer == AVCOL_TRC_BT2020_10 ||
	                    transfer == AVCOL_TRC_BT2020_12;

	if (bt2020)
	{
		result.code = AVCOL_SPC_BT2020_NCL;
		result.assumed = true;
		return result;
	}
	if (size.width >= 1280 || size.height > 576)
	{
		result.code = AVCOL_SPC_BT709;
		result.assumed = true;
		return result;
	}
	result.code = AVCOL_SPC_BT470BG;
	result.assumed = true;
	return result;
}

void iw3_av_frame_color_space(const AVFrame* frame, dd_yuv_matrix* out_matrix, bool* out_limited_range)
{
	const bool full_range = frame->color_range == AVCOL_RANGE_JPEG;
	if (out_limited_range != NULL)
	{
		*out_limited_range = !full_range;
	}
	if (out_matrix != NULL)
	{
		const ld_size sz = {frame->width, frame->height};
		switch (iw3_av_video_matrix(frame->colorspace, frame->color_primaries, frame->color_trc, sz).code)
		{
		case AVCOL_SPC_BT709: *out_matrix = DD_YUV_BT709; break;
		case AVCOL_SPC_BT2020_NCL:
		case AVCOL_SPC_BT2020_CL: *out_matrix = DD_YUV_BT2020; break;
		case AVCOL_SPC_BT470BG:
		case AVCOL_SPC_SMPTE170M:
		case AVCOL_SPC_SMPTE240M:
		default: *out_matrix = DD_YUV_BT601; break;
		}
	}
}

dd_chroma_siting iw3_av_chroma_siting(int32_t chroma_location)
{
	switch (chroma_location)
	{
	case AVCHROMA_LOC_CENTER: return DD_CHROMA_CENTRE;
	case AVCHROMA_LOC_TOPLEFT: return DD_CHROMA_TOP_LEFT;
	case AVCHROMA_LOC_TOP: return DD_CHROMA_TOP;
	case AVCHROMA_LOC_BOTTOMLEFT: return DD_CHROMA_BOTTOM_LEFT;
	case AVCHROMA_LOC_BOTTOM: return DD_CHROMA_BOTTOM;
	default: return DD_CHROMA_LEFT;
	}
}

static const char* matrix_name(int32_t code)
{
	switch (code)
	{
	case AVCOL_SPC_BT709: return "BT.709";
	case AVCOL_SPC_FCC: return "FCC";
	case AVCOL_SPC_BT470BG:
	case AVCOL_SPC_SMPTE170M: return "BT.601";
	case AVCOL_SPC_SMPTE240M: return "SMPTE 240M";
	case AVCOL_SPC_YCGCO: return "YCgCo";
	case AVCOL_SPC_BT2020_NCL: return "BT.2020";
	case AVCOL_SPC_BT2020_CL: return "BT.2020 constant luminance";
	case AVCOL_SPC_ICTCP: return "ICtCp";
	default: return NULL;
	}
}

dd_string iw3_av_colour_text(const iw3_av_stream_info* stream, dd_slice_u8 out)
{
	if (stream == NULL || stream->type != IW3_AV_STREAM_VIDEO || stream->color_matrix == AVCOL_SPC_RGB)
	{
		return iw3_string_empty();
	}

	const iw3_av_matrix matrix = iw3_av_video_matrix(stream->color_matrix, stream->color_primaries,
	                                                 stream->color_transfer, stream->coded_size);
	if (matrix.assumed && (stream->coded_size.width <= 0 || stream->coded_size.height <= 0))
	{
		return iw3_string_empty();
	}

	const char* name = matrix_name(matrix.code);
	char buf[128];
	if (name != NULL)
	{
		snprintf(buf, sizeof buf, "%s%s%s", name, (stream->has_full_range && stream->full_range) ? " full range" : "",
		         matrix.assumed ? " (assumed)" : "");
	}
	else
	{
		snprintf(buf, sizeof buf, "matrix %" PRId32 "%s%s", matrix.code,
		         (stream->has_full_range && stream->full_range) ? " full range" : "",
		         matrix.assumed ? " (assumed)" : "");
	}
	return iw3_text_copy(out, iw3_cs(buf));
}

dd_string iw3_av_scan_text(const iw3_av_stream_info* stream)
{
	if (stream == NULL)
	{
		return iw3_string_empty();
	}
	switch (stream->scan)
	{
	case IW3_AV_SCAN_INTERLACED: return iw3_cs("interlaced");
	case IW3_AV_SCAN_TOP_FIELD_FIRST: return iw3_cs("interlaced, top field first");
	case IW3_AV_SCAN_BOTTOM_FIELD_FIRST: return iw3_cs("interlaced, bottom field first");
	case IW3_AV_SCAN_UNKNOWN:
	case IW3_AV_SCAN_PROGRESSIVE: return iw3_string_empty();
	}
	return iw3_string_empty();
}

/* ---- Stream & media info lifecycle --------------------------------------------------------------------------- */

void iw3_av_stream_info_init(iw3_av_stream_info* s)
{
	memset(s, 0, sizeof *s);
	s->type = IW3_AV_STREAM_DATA;
	s->color_primaries = 2;
	s->color_transfer = 2;
	s->color_matrix = 2;
	iw3_metadata_kv_list_init(&s->metadata);
}

void iw3_av_stream_info_free(iw3_av_stream_info* s)
{
	if (s == NULL)
	{
		return;
	}
	iw3_metadata_kv_list_free(&s->metadata);
	memset(s, 0, sizeof *s);
}

dd_status iw3_av_stream_info_copy(iw3_av_stream_info* dst, const iw3_av_stream_info* src)
{
	iw3_av_stream_info_init(dst);
	*dst = *src;
	iw3_metadata_kv_list_init(&dst->metadata);
	for (size_t i = 0; i < src->metadata.items.count; ++i)
	{
		const iw3_metadata_kv* row = (const iw3_metadata_kv*)iw3_array_at(&src->metadata.items, i);
		const dd_status st = iw3_metadata_kv_list_add(&dst->metadata, row);
		if (st != DD_OK)
		{
			iw3_av_stream_info_free(dst);
			return st;
		}
	}
	return DD_OK;
}

void iw3_metadata_block_init(iw3_metadata_block* b, iw3_metadata_standard standard)
{
	memset(b, 0, sizeof *b);
	b->standard = standard;
	b->parsed = true;
	iw3_metadata_kv_list_init(&b->values);
}

void iw3_metadata_block_free(iw3_metadata_block* b)
{
	if (b == NULL)
	{
		return;
	}
	iw3_metadata_kv_list_free(&b->values);
	iw3_bytes_release(b->raw);
	memset(b, 0, sizeof *b);
}

dd_status iw3_metadata_block_copy(iw3_metadata_block* dst, const iw3_metadata_block* src)
{
	iw3_metadata_block_init(dst, src->standard);
	dst->bytes = src->bytes;
	dst->parsed = src->parsed;
	dst->raw = (const iw3_bytes*)iw3_shared_retain(src->raw != NULL ? &src->raw->shared : NULL);
	for (size_t i = 0; i < src->values.items.count; ++i)
	{
		const iw3_metadata_kv* row = (const iw3_metadata_kv*)iw3_array_at(&src->values.items, i);
		const dd_status st = iw3_metadata_kv_list_add(&dst->values, row);
		if (st != DD_OK)
		{
			iw3_metadata_block_free(dst);
			return st;
		}
	}
	return DD_OK;
}

void iw3_av_media_info_init(iw3_av_media_info* info)
{
	memset(info, 0, sizeof *info);
	iw3_array_init(&info->streams, sizeof(iw3_av_stream_info));
	iw3_array_init(&info->metadata, sizeof(iw3_metadata_block));
	info->display_orientation = DD_ORIENTATION_TOP_LEFT;
}

void iw3_av_media_info_free(iw3_av_media_info* info)
{
	if (info == NULL)
	{
		return;
	}
	for (size_t i = 0; i < info->streams.count; ++i)
	{
		iw3_av_stream_info_free((iw3_av_stream_info*)iw3_array_at(&info->streams, i));
	}
	iw3_array_free(&info->streams);
	for (size_t i = 0; i < info->metadata.count; ++i)
	{
		iw3_metadata_block_free((iw3_metadata_block*)iw3_array_at(&info->metadata, i));
	}
	iw3_array_free(&info->metadata);
	iw3_image_release(info->cover_art);
	memset(info, 0, sizeof *info);
}

void iw3_av_media_info_set_tracker_metadata(iw3_av_media_info* info, dd_string title, dd_string artist,
                                            dd_string tracker, dd_string message, dd_string date, dd_string type)
{
	if (info == NULL)
	{
		return;
	}
	iw3_metadata_block block;
	iw3_metadata_block_init(&block, IW3_METADATA_MEDIA);

	const struct
	{
		const char* k;
		dd_string v;
	} rows[] = {
		{"title", title},     {"artist", artist}, {"tracker", tracker},
		{"message", message}, {"date", date},     {"type", type},
	};
	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
	{
		if (rows[i].v.len > 0)
		{
			iw3_metadata_kv kv;
			memset(&kv, 0, sizeof(kv));
			kv.key = iw3_cs(rows[i].k);
			kv.value = iw3_intern(rows[i].v);
			(void)iw3_metadata_kv_list_add(&block.values, &kv);
		}
	}

	iw3_metadata_block* slot = (iw3_metadata_block*)iw3_array_push(&info->metadata);
	if (slot != NULL)
	{
		*slot = block;
	}
	else
	{
		iw3_metadata_block_free(&block);
	}
}

/* ---- Format decoder ------------------------------------------------------------------------------------------ */

static bool decoder_io_should_stop(const iw3_av_format_decoder* self)
{
	return iw3_app_is_closing() || (self->io_abandon != NULL && iw3_cancelled(self->io_abandon, self->io_abandon_gen));
}

static int decoder_read_io(void* opaque, uint8_t* buf, int buf_size)
{
	LD_CHECK(buf_size > 0);
	iw3_av_format_decoder* decoder = (iw3_av_format_decoder*)opaque;
	if (decoder_io_should_stop(decoder) || decoder->reader.read_at == NULL)
	{
		return AVERROR_EXIT;
	}
	size_t got = 0;
	const dd_status st = decoder->reader.read_at(decoder->reader.ctx, decoder->reader_pos,
	                                             dd_slice_u8_make(buf, (size_t)buf_size), &got);
	if (st != DD_OK || got == 0)
	{
		return AVERROR_EOF;
	}
	decoder->reader_pos += got;
	return (int)got;
}

static int decoder_interrupt_io(void* opaque)
{
	return decoder_io_should_stop((const iw3_av_format_decoder*)opaque) ? 1 : 0;
}

static int64_t decoder_seek_io(void* opaque, int64_t offset, int whence)
{
	iw3_av_format_decoder* decoder = (iw3_av_format_decoder*)opaque;
	const int seek_whence = whence & ~AVSEEK_FORCE;
	const uint64_t size = decoder->reader.size != NULL ? decoder->reader.size(decoder->reader.ctx) : 0;

	if (seek_whence == AVSEEK_SIZE)
	{
		return (int64_t)size;
	}
	int64_t target = 0;
	if (seek_whence == SEEK_SET)
	{
		target = offset;
	}
	else if (seek_whence == SEEK_CUR)
	{
		target = (int64_t)decoder->reader_pos + offset;
	}
	else if (seek_whence == SEEK_END)
	{
		target = (int64_t)size + offset;
	}
	else
	{
		LD_CHECK(false);
	}

	if (target < 0)
	{
		return -1;
	}
	decoder->reader_pos = (uint64_t)target;
	return target;
}

static void clear_sequential_frame_bracket(iw3_av_format_decoder* self)
{
	self->sequential_time = -1.0;
	iw3_av_frame_release(self->sequential_prev);
	self->sequential_prev = NULL;
	iw3_av_frame_release(self->sequential_next);
	self->sequential_next = NULL;
}

static void close_format_context(AVFormatContext** fc_ptr)
{
	if (fc_ptr == NULL || *fc_ptr == NULL)
	{
		return;
	}
	AVFormatContext* fc = *fc_ptr;
	AVIOContext* pb = fc->pb;
	avformat_close_input(&fc);
	*fc_ptr = NULL;
	if (pb != NULL)
	{
		av_freep(&pb->buffer);
		avio_context_free(&pb);
	}
}

iw3_av_format_decoder* iw3_av_format_decoder_create(void)
{
	iw3_av_format_decoder* self = (iw3_av_format_decoder*)dd_alloc(iw3_alloc(), sizeof(iw3_av_format_decoder));
	if (self == NULL)
	{
		return NULL;
	}
	memset(self, 0, sizeof *self);
	iw3_av_pts_correction_init(&self->pts_vid);
	iw3_av_pts_correction_init(&self->pts_aud);
	iw3_subtitle_script_init(&self->subtitle_script);
	iw3_array_init(&self->streams, sizeof(iw3_av_stream_info));
	self->subtitle_stream_index = -1;
	self->video_stream_index = -1;
	self->audio_stream_index = -1;
	self->orientation = (uint32_t)DD_ORIENTATION_TOP_LEFT;
	self->sequential_time = -1.0;
	self->field_history_gen = -1;
	return self;
}

void iw3_av_format_decoder_close(iw3_av_format_decoder* self)
{
	if (self == NULL)
	{
		return;
	}

	avcodec_free_context(&self->video_context);
	avcodec_free_context(&self->audio_context);
	avcodec_free_context(&self->subtitle_context);
	self->subtitle_stream_index = -1;
	memset(&self->subtitle_base, 0, sizeof self->subtitle_base);
	iw3_subtitle_script_free(&self->subtitle_script);
	iw3_subtitle_script_init(&self->subtitle_script);
	memset(&self->subtitle_canvas, 0, sizeof self->subtitle_canvas);
	self->subtitle_forced = false;
	av_buffer_unref(&self->hw_device_ctx);

	hold_decode_guard(&self->hw_decode_guard_held, false);

	iw3_av_pts_correction_clear(&self->pts_vid);
	iw3_av_pts_correction_clear(&self->pts_aud);
	clear_sequential_frame_bracket(self);
	iw3_av_frame_release(self->field_history);
	self->field_history = NULL;
	self->field_history_gen = -1;

	close_format_context(&self->format_context);

	iw3_av_scaler_destroy(self->scaler);
	self->scaler = NULL;
	iw3_av_scaler_destroy(self->presentation_scaler);
	self->presentation_scaler = NULL;

	if (self->owned_rendered_stream != NULL)
	{
		iw3_rendered_audio_stream_destroy(self->owned_rendered_stream);
		self->owned_rendered_stream = NULL;
	}
	if (self->has_owned_file)
	{
		sys_file_close(&self->owned_file);
		self->has_owned_file = false;
	}
	memset(&self->reader, 0, sizeof self->reader);
	self->reader_pos = 0;

	if (self->media_scan != NULL)
	{
		dd_block_free(&self->media_scan->block, iw3_alloc());
		self->media_scan = NULL;
	}

	self->path = iw3_string_empty();
	self->eof = false;
	self->has_video = false;
	self->has_audio = false;
	self->has_multiple_audio_streams = false;
	self->video_stream_index = -1;
	self->audio_stream_index = -1;
	self->bitrate = 0;

	for (size_t i = 0; i < self->streams.count; ++i)
	{
		iw3_av_stream_info_free((iw3_av_stream_info*)iw3_array_at(&self->streams, i));
	}
	iw3_array_clear(&self->streams);

	iw3_image_release(self->cover_art);
	self->cover_art = NULL;

	self->start_time = 0.0;
	self->end_time = 0.0;
	sys_atomic_store_u32(&self->orientation, (uint32_t)DD_ORIENTATION_TOP_LEFT);
	memset(&self->video_base, 0, sizeof self->video_base);
	memset(&self->audio_base, 0, sizeof self->audio_base);
	memset(&self->video_stream_aspect_ratio, 0, sizeof self->video_stream_aspect_ratio);
	self->video_start_time = 0;
	self->audio_start_time = 0;
	self->time_origin = 0;
	self->io_abandon = NULL;
	self->io_abandon_gen = 0;
}

void iw3_av_format_decoder_destroy(iw3_av_format_decoder* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_av_format_decoder_close(self);
	iw3_subtitle_script_free(&self->subtitle_script);
	iw3_array_free(&self->streams);
	dd_free(iw3_alloc(), self, sizeof(iw3_av_format_decoder));
}

static bool has_header_codec_parameters(const AVFormatContext* fc)
{
	if (fc == NULL || fc->nb_streams == 0 || (fc->ctx_flags & AVFMTCTX_NOHEADER) != 0)
	{
		return false;
	}

	int32_t described_streams = 0;
	for (uint32_t i = 0; i < fc->nb_streams; ++i)
	{
		const AVStream* stream = fc->streams[i];
		if (stream == NULL || stream->codecpar == NULL)
		{
			return false;
		}
		const AVCodecParameters* codec = stream->codecpar;
		if (codec->codec_type == AVMEDIA_TYPE_VIDEO)
		{
			if (codec->codec_id == AV_CODEC_ID_NONE || codec->width <= 0 || codec->height <= 0)
			{
				return false;
			}
			++described_streams;
		}
		else if (codec->codec_type == AVMEDIA_TYPE_AUDIO)
		{
			if (codec->codec_id == AV_CODEC_ID_NONE || codec->sample_rate <= 0 || codec->ch_layout.nb_channels <= 0)
			{
				return false;
			}
			++described_streams;
		}
	}
	return described_streams > 0;
}

static bool has_presentable_stream(const AVFormatContext* fc)
{
	if (fc == NULL)
	{
		return false;
	}
	for (uint32_t i = 0; i < fc->nb_streams; ++i)
	{
		const AVStream* stream = fc->streams[i];
		if (stream == NULL || stream->codecpar == NULL || stream->codecpar->codec_id == AV_CODEC_ID_NONE)
		{
			continue;
		}
		const AVCodecParameters* codec = stream->codecpar;
		if (codec->codec_type == AVMEDIA_TYPE_VIDEO && codec->width > 0 && codec->height > 0)
		{
			return true;
		}
		if (codec->codec_type == AVMEDIA_TYPE_AUDIO && codec->sample_rate > 0 && codec->ch_layout.nb_channels > 0)
		{
			return true;
		}
		if (codec->codec_type == AVMEDIA_TYPE_SUBTITLE)
		{
			return true;
		}
	}
	return false;
}

bool iw3_av_format_decoder_open_path(iw3_av_format_decoder* self, dd_string path, iw3_media_intent intent)
{
	if (self == NULL || path.len == 0)
	{
		return false;
	}
	iw3_av_format_decoder_close(self);

	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;

	if (sys_file_open(path, mode, &self->owned_file, NULL) != DD_OK)
	{
		return false;
	}
	self->has_owned_file = true;
	const dd_file_reader reader = sys_file_reader(&self->owned_file);
	return iw3_av_format_decoder_open_reader(self, reader, NULL, path, intent);
}

bool iw3_av_format_decoder_open_reader(iw3_av_format_decoder* self, dd_file_reader reader,
                                       struct iw3_rendered_audio_stream* rendered_stream, dd_string path,
                                       iw3_media_intent intent)
{
	if (self == NULL || reader.read_at == NULL)
	{
		if (rendered_stream != NULL)
		{
			iw3_rendered_audio_stream_destroy(rendered_stream);
		}
		return false;
	}

	if (!self->has_owned_file)
	{
		iw3_av_format_decoder_close(self);
	}

	const dd_string ext = sys_path_extension(path);
	if (!iw3_is_rendered_audio_stream(reader.ctx) && (iw3_retro_is_rendered(path) || iw3_is_tracker_extension(ext)))
	{
		iw3_rendered_audio_stream* stream = iw3_retro_is_rendered(path) ? iw3_retro_rendered_stream(path, NULL, 0)
		                                                                : NULL;
		if (stream == NULL && iw3_is_tracker_extension(ext))
		{
			iw3_tracker_tune_render* tr = iw3_tracker_tune_render_create(path, &reader);
			if (tr != NULL)
			{
				stream = iw3_open_tracker_audio_stream(tr);
				iw3_tracker_tune_render_release(tr);
			}
		}
		if (stream == NULL)
		{
			if (rendered_stream != NULL)
			{
				iw3_rendered_audio_stream_destroy(rendered_stream);
			}
			return false;
		}
		const dd_file_reader stream_reader = iw3_rendered_audio_stream_reader(stream);
		if (rendered_stream != NULL)
		{
			iw3_rendered_audio_stream_destroy(rendered_stream);
		}
		return iw3_av_format_decoder_open_reader(self, stream_reader, stream, path, intent);
	}

	self->owned_rendered_stream = rendered_stream;
	self->reader = reader;
	self->reader_pos = 0;

	if (!iw3_is_rendered_audio_stream(reader.ctx) && iw3_has_media_header_rule(ext))
	{
		uint8_t header[IW3_MEDIA_HEADER_PROBE_BYTES];
		size_t header_read = 0;
		(void)reader.read_at(reader.ctx, 0, dd_slice_of(header, sizeof header), &header_read);
		if (!iw3_media_header_matches(ext, dd_view_u8_make(header, header_read)))
		{
			iw3_av_format_decoder_close(self);
			return false;
		}
	}

	if (intent == IW3_MEDIA_INTENT_PLAYBACK && !iw3_is_rendered_audio_stream(reader.ctx))
	{
		const lf_media_scan_result* scan = iw3_scan_media_reader(reader, LF_SCAN_INTENT_INSPECT, false);
		if (scan != NULL && scan->success)
		{
			self->media_scan = scan;
		}
		else if (scan != NULL)
		{
			dd_block_free(&scan->block, iw3_alloc());
		}
	}

	uint8_t* io_buffer = (uint8_t*)av_mallocz(IW3_AV_IO_BUFFER_SIZE + 16);
	AVFormatContext* fc = io_buffer != NULL ? avformat_alloc_context() : NULL;
	AVIOContext* pb = fc != NULL ? avio_alloc_context(io_buffer, IW3_AV_IO_BUFFER_SIZE, 0, self, decoder_read_io, NULL,
	                                                  decoder_seek_io)
	                             : NULL;

	if (pb == NULL)
	{
		if (fc != NULL)
		{
			avformat_free_context(fc);
		}
		av_freep(&io_buffer);
		iw3_log(iw3_cs("iw3_av_format_decoder_open_reader"), iw3_cs("could not allocate the format context"));
		iw3_av_format_decoder_close(self);
		return false;
	}

	fc->pb = pb;
	fc->flags |= AVFMT_FLAG_GENPTS;
	fc->interrupt_callback.callback = decoder_interrupt_io;
	fc->interrupt_callback.opaque = self;

	AVDictionary* opts = NULL;
	if (av_dict_set(&opts, "protocol_whitelist", "none", 0) < 0)
	{
		avformat_free_context(fc);
		av_freep(&pb->buffer);
		avio_context_free(&pb);
		iw3_av_format_decoder_close(self);
		return false;
	}
	av_dict_set_int(&opts, "export_xmp", 1, 0);
	if (iw3_is_rendered_audio_stream(reader.ctx))
	{
		av_dict_set_int(&opts, "max_size", IW3_RENDERED_AUDIO_PACKET_BYTES, 0);
	}

	char path_z[IW3_PATH_CAP];
	(void)iw3_text_copy(dd_slice_of(path_z, sizeof path_z), path);

	if (avformat_open_input(&fc, path_z, NULL, &opts) != 0)
	{
		av_dict_free(&opts);
		av_freep(&pb->buffer);
		avio_context_free(&pb);
		iw3_av_format_decoder_close(self);
		return false;
	}
	av_dict_free(&opts);

	self->format_context = fc;
	self->path = iw3_intern(path);

	const uint32_t opts_stream_count = fc->nb_streams;
	AVDictionary** stream_opts = iw3_av_alloc_stream_probe_options(fc);

	if (intent == IW3_MEDIA_INTENT_METADATA)
	{
		if (stream_opts != NULL)
		{
			for (uint32_t i = 0; i < opts_stream_count; ++i)
			{
				const AVStream* stream = fc->streams[i];
				if (stream != NULL && stream->codecpar != NULL && stream->codecpar->codec_id == AV_CODEC_ID_H264)
				{
					av_dict_set(&stream_opts[i], "skip_frame", "nokey", 0);
				}
			}
		}
		if (has_header_codec_parameters(fc))
		{
			fc->probesize = IW3_AV_IO_BUFFER_SIZE * 2;
			fc->max_analyze_duration = AV_TIME_BASE;
		}
	}

	avformat_find_stream_info(fc, stream_opts);
	iw3_av_free_stream_probe_options(&stream_opts, opts_stream_count);

	if (!has_presentable_stream(fc))
	{
		iw3_log(iw3_cs("iw3_av_format_decoder_open_reader"), iw3_cs("no media stream"));
		iw3_av_format_decoder_close(self);
		return false;
	}

	self->bitrate = fc->bit_rate;
	if (self->cover_art == NULL)
	{
		self->cover_art = load_cover_art(fc);
	}

	int32_t audio_stream_count = 0;
	for (int32_t i = 0; i < (int32_t)fc->nb_streams; ++i)
	{
		const AVStream* stream = fc->streams[i];
		if (stream == NULL)
		{
			continue;
		}
		iw3_av_stream_info* s = (iw3_av_stream_info*)iw3_array_push(&self->streams);
		if (s == NULL)
		{
			iw3_av_format_decoder_close(self);
			return false;
		}
		iw3_av_stream_info_init(s);
		s->index = i;

		const AVDictionaryEntry* tag = NULL;
		while (stream->metadata != NULL &&
		       (tag = av_dict_get(stream->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)) != NULL)
		{
			const dd_string key = iw3_cs(tag->key);
			const dd_string val = iw3_intern(iw3_cs(tag->value));
			if (txt_icmp(key, iw3_cs("title")) == 0)
			{
				s->title = val;
			}
			if (txt_icmp(key, iw3_cs("codec")) == 0)
			{
				s->codec = val;
			}
			if (txt_icmp(key, iw3_cs("FourCC")) == 0)
			{
				s->fourcc = val;
			}
			if (txt_icmp(key, iw3_cs("language")) == 0)
			{
				s->language = val;
			}
			iw3_metadata_kv row;
			memset(&row, 0, sizeof row);
			row.key = key;
			row.value = val;
			(void)iw3_metadata_kv_list_add(&s->metadata, &row);
		}

		s->is_commentary = (stream->disposition & AV_DISPOSITION_COMMENT) != 0;
		s->is_audio_description = (stream->disposition & AV_DISPOSITION_VISUAL_IMPAIRED) != 0;
		s->is_forced = (stream->disposition & AV_DISPOSITION_FORCED) != 0;
		s->rotation = (int32_t)llround(get_display_turn(stream).rotation);

		const AVCodecParameters* codec = stream->codecpar;
		if (codec != NULL)
		{
			if (s->fourcc.len == 0 && codec->codec_tag != 0)
			{
				char name[AV_FOURCC_MAX_STRING_SIZE];
				s->fourcc = iw3_intern(iw3_cs(av_fourcc_make_string(name, codec->codec_tag)));
			}

			if (codec->codec_type == AVMEDIA_TYPE_VIDEO)
			{
				s->pixel_format = own_pixel_format(codec->format);
				const char* profile = avcodec_profile_name(codec->codec_id, codec->profile);
				if (profile != NULL)
				{
					s->profile = iw3_intern(iw3_cs(profile));
				}
				const AVPixFmtDescriptor* desc = codec->format == AV_PIX_FMT_NONE
				                                     ? NULL
				                                     : av_pix_fmt_desc_get((enum AVPixelFormat)codec->format);
				if (desc != NULL)
				{
					s->bit_depth = desc->comp[0].depth;
					if ((desc->flags & AV_PIX_FMT_FLAG_RGB) != 0 || desc->nb_components < 3)
					{
						s->color_matrix = AVCOL_SPC_RGB;
					}
				}
				if (codec->color_trc == AVCOL_TRC_SMPTE2084)
				{
					s->hdr_transfer = iw3_intern(iw3_cs("PQ"));
				}
				else if (codec->color_trc == AVCOL_TRC_ARIB_STD_B67)
				{
					s->hdr_transfer = iw3_intern(iw3_cs("HLG"));
				}
				s->color_primaries = codec->color_primaries;
				s->color_transfer = codec->color_trc;
				if (s->color_matrix != AVCOL_SPC_RGB)
				{
					s->color_matrix = codec->color_space;
				}
				if (codec->color_range != AVCOL_RANGE_UNSPECIFIED)
				{
					s->has_full_range = true;
					s->full_range = codec->color_range == AVCOL_RANGE_JPEG;
				}
				s->coded_size.width = codec->width;
				s->coded_size.height = codec->height;

				switch (codec->field_order)
				{
				case AV_FIELD_PROGRESSIVE: s->scan = IW3_AV_SCAN_PROGRESSIVE; break;
				case AV_FIELD_TT:
				case AV_FIELD_BT: s->scan = IW3_AV_SCAN_TOP_FIELD_FIRST; break;
				case AV_FIELD_BB:
				case AV_FIELD_TB: s->scan = IW3_AV_SCAN_BOTTOM_FIELD_FIRST; break;
				case AV_FIELD_UNKNOWN:
				default: break;
				}
			}
			else if (codec->codec_type == AVMEDIA_TYPE_AUDIO)
			{
				s->audio_sample_rate = codec->sample_rate;
				s->audio_channels = codec->ch_layout.nb_channels;
				s->audio_sample_type = coded_sample_type(codec);
			}

			const dd_string codec_name = iw3_intern(iw3_cs(avcodec_get_name(codec->codec_id)));
			if (s->codec.len == 0)
			{
				s->codec = short_codec_name(codec);
			}
			iw3_metadata_kv crow;
			memset(&crow, 0, sizeof crow);
			crow.key = iw3_cs("codec");
			crow.value = codec_name;
			(void)iw3_metadata_kv_list_add(&s->metadata, &crow);

			if (codec->codec_tag != 0)
			{
				char name[AV_FOURCC_MAX_STRING_SIZE];
				iw3_metadata_kv frow;
				memset(&frow, 0, sizeof frow);
				frow.key = iw3_cs("fourcc");
				frow.value = iw3_cs(av_fourcc_make_string(name, codec->codec_tag));
				(void)iw3_metadata_kv_list_add(&s->metadata, &frow);
			}

			if (codec->codec_type == AVMEDIA_TYPE_SUBTITLE)
			{
				s->type = IW3_AV_STREAM_SUBTITLE;
			}
			else if (codec->codec_type == AVMEDIA_TYPE_VIDEO)
			{
				s->type = IW3_AV_STREAM_VIDEO;
			}
			else if (codec->codec_type == AVMEDIA_TYPE_AUDIO)
			{
				s->type = IW3_AV_STREAM_AUDIO;
				audio_stream_count += 1;
			}
			else
			{
				s->type = IW3_AV_STREAM_DATA;
			}
		}
	}

	self->has_multiple_audio_streams = audio_stream_count > 1;
	return true;
}

/* ---- Hardware decode device & stream initialization ---------------------------------------------------------- */

static enum AVPixelFormat get_hw_format(AVCodecContext* ctx, const enum AVPixelFormat* pix_fmts)
{
	(void)ctx;
	const enum AVPixelFormat wanted = iw3_av_platform_hw_decode_target().pix_fmt;
	const enum AVPixelFormat* p = pix_fmts;

	for (; *p != AV_PIX_FMT_NONE; ++p)
	{
		if (*p == wanted)
		{
			return *p;
		}
	}

	const enum AVPixelFormat software = p > pix_fmts ? *(p - 1) : AV_PIX_FMT_NONE;
	const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(software);
	if (desc != NULL && (desc->flags & AV_PIX_FMT_FLAG_HWACCEL) == 0)
	{
		char msg[128];
		snprintf(msg, sizeof msg, "hardware decode refused - decoding %s in software", desc->name);
		iw3_log(iw3_cs("get_hw_format"), iw3_cs(msg));
		return software;
	}

	iw3_log(iw3_cs("get_hw_format"), iw3_cs("Failed to get hardware surface format"));
	return AV_PIX_FMT_NONE;
}

static const AVCodecHWConfig* find_hw_config(const AVCodec* codec, iw3_av_hw_decode_target target)
{
	for (int32_t i = 0;; ++i)
	{
		const AVCodecHWConfig* config = avcodec_get_hw_config(codec, i);
		if (config == NULL)
		{
			return NULL;
		}
		if ((config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) != 0 && config->pix_fmt == target.pix_fmt &&
		    (int32_t)config->device_type == target.device_type)
		{
			return config;
		}
	}
}

static AVBufferRef* acquire_hw_decode_device(int32_t device_type)
{
	static sys_mutex mutex;
	static AVBufferRef* shared = NULL;

	sys_mutex_lock_exclusive(&mutex);
	if (shared != NULL && !iw3_av_platform_hw_device_usable(shared))
	{
		iw3_log(iw3_cs("acquire_hw_decode_device"), iw3_cs("hardware decode device was removed - creating another"));
		av_buffer_unref(&shared);
	}
	if (shared == NULL)
	{
		shared = iw3_av_platform_create_hw_device(device_type);
	}
	AVBufferRef* result = shared != NULL ? av_buffer_ref(shared) : NULL;
	sys_mutex_unlock_exclusive(&mutex);
	return result;
}

typedef struct iw3_hw_decode_choice
{
	const AVCodec* codec;
	AVBufferRef* device;
} iw3_hw_decode_choice;

static iw3_hw_decode_choice choose_hw_decode(const AVCodecParameters* par, const AVCodec* software_codec)
{
	iw3_hw_decode_choice empty = {NULL, NULL};
	const iw3_av_hw_decode_target target = iw3_av_platform_hw_decode_target();
	if (par == NULL || !iw3_av_hw_decode_target_is_available(target))
	{
		return empty;
	}

	const enum AVPixelFormat format = (enum AVPixelFormat)par->format;
	if (!iw3_av_hw_decode_eligible(par->codec_id, format))
	{
		return empty;
	}

	const AVCodec* codec = par->codec_id == AV_CODEC_ID_AV1 ? avcodec_find_decoder_by_name("av1") : software_codec;
	if (codec == NULL || find_hw_config(codec, target) == NULL)
	{
		return empty;
	}

	AVBufferRef* device = acquire_hw_decode_device(target.device_type);
	if (device == NULL)
	{
		return empty;
	}

	const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(format);
	const int32_t bit_depth = desc != NULL ? desc->comp[0].depth : 8;

	if (!iw3_av_platform_hw_decode_supported(device, par->codec_id, bit_depth, par->width, par->height))
	{
		char msg[160];
		snprintf(msg, sizeof msg,
		         "no %s %" PRId32 "-bit hardware decoder at %" PRId32 " x %" PRId32 " - decoding in software",
		         avcodec_get_name(par->codec_id), bit_depth, par->width, par->height);
		iw3_log(iw3_cs("choose_hw_decode"), iw3_cs(msg));
		av_buffer_unref(&device);
		return empty;
	}

	iw3_hw_decode_choice choice = {codec, device};
	return choice;
}

static size_t decoded_frame_bytes(const AVCodecParameters* par)
{
	if (par == NULL || par->width <= 0 || par->height <= 0)
	{
		return 0;
	}
	const enum AVPixelFormat format = (enum AVPixelFormat)par->format;
	const int32_t bytes = format == AV_PIX_FMT_NONE ? 0 : av_image_get_buffer_size(format, par->width, par->height, 1);
	if (bytes > 0)
	{
		return (size_t)bytes;
	}
	return (size_t)par->width * (size_t)par->height * 3 / 2;
}

enum
{
	IW3_HW_FRAMES_HELD_OUTSIDE_QUEUE = 4
};

static size_t hw_surface_bytes(const AVCodecParameters* par)
{
	if (par == NULL || par->width <= 0 || par->height <= 0)
	{
		return 0;
	}
	const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get((enum AVPixelFormat)par->format);
	const size_t bytes_per_sample = (desc != NULL && desc->comp[0].depth > 8) ? 2 : 1;
	return (size_t)par->width * (size_t)par->height * 3 * bytes_per_sample / 2;
}

static int32_t get_stream_type(const AVFormatContext* ctx, int32_t stream_num)
{
	if (ctx != NULL && stream_num >= 0 && stream_num < (int32_t)ctx->nb_streams)
	{
		const AVStream* stream = ctx->streams[stream_num];
		if (stream != NULL && stream->codecpar != NULL)
		{
			return stream->codecpar->codec_type;
		}
	}
	return AVMEDIA_TYPE_UNKNOWN;
}

void iw3_av_format_decoder_init_streams(iw3_av_format_decoder* self, int32_t video_track, int32_t audio_track,
                                        bool can_use_hw, bool video_only, bool can_use_threads)
{
	if (self == NULL || self->format_context == NULL)
	{
		return;
	}
	AVFormatContext* fc = self->format_context;
	const AVStream* video_stream = NULL;
	const AVStream* audio_stream = NULL;

	if (get_stream_type(fc, video_track) != AVMEDIA_TYPE_VIDEO)
	{
		video_track = -1;
	}
	if (get_stream_type(fc, audio_track) != AVMEDIA_TYPE_AUDIO)
	{
		audio_track = -1;
	}

	const AVCodec* video_codec = NULL;
	int32_t video_stream_index = av_find_best_stream(fc, AVMEDIA_TYPE_VIDEO, video_track, -1, &video_codec, 0);

	if (video_stream_index >= 0 && video_track < 0 &&
	    (fc->streams[video_stream_index]->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0)
	{
		iw3_array art;
		iw3_array_init(&art, sizeof(const AVStream*));
		cover_art_streams(fc, &art);
		if (art.count == 0)
		{
			video_stream_index = -1;
			video_codec = NULL;
		}
		else
		{
			const AVStream* front = *(const AVStream**)iw3_array_at(&art, 0);
			video_stream_index = front->index;
			video_codec = avcodec_find_decoder(front->codecpar->codec_id);
		}
		iw3_array_free(&art);
	}

	if (video_stream_index >= 0)
	{
		video_stream = fc->streams[video_stream_index];
		if (video_stream != NULL && video_stream->codecpar != NULL)
		{
			const ld_size vdims = {video_stream->codecpar->width, video_stream->codecpar->height};
			if (iw3_reject_over_budget_source(NULL, vdims, iw3_cs("ffmpeg video"), 4))
			{
				video_stream = NULL;
			}
		}

		if (video_stream != NULL && video_stream->codecpar != NULL && video_codec != NULL)
		{
			const AVCodecParameters* par = video_stream->codecpar;
			const bool is_cover_art = (video_stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
			iw3_hw_decode_choice hw = {NULL, NULL};
			if (can_use_hw && !is_cover_art)
			{
				hw = choose_hw_decode(par, video_codec);
			}
			if (hw.device != NULL)
			{
				video_codec = hw.codec;
			}

			AVCodecContext* vc = avcodec_alloc_context3(video_codec);
			if (vc == NULL)
			{
				av_buffer_unref(&hw.device);
			}
			else
			{
				avcodec_parameters_to_context(vc, par);
				vc->workaround_bugs = FF_BUG_AUTODETECT;

				if (hw.device != NULL)
				{
					self->hw_device_ctx = hw.device;
					vc->get_format = get_hw_format;
					vc->extra_hw_frames = (int32_t)(iw3_av_read_ahead_frames(hw_surface_bytes(par)) +
					                                IW3_HW_FRAMES_HELD_OUTSIDE_QUEUE);
					vc->thread_count = 1;
					vc->hw_device_ctx = av_buffer_ref(self->hw_device_ctx);
				}
				else
				{
					const int32_t caps = video_codec->capabilities;
					const bool threads = (caps & (AV_CODEC_CAP_FRAME_THREADS | AV_CODEC_CAP_SLICE_THREADS |
					                              AV_CODEC_CAP_OTHER_THREADS)) != 0;
					vc->thread_count = (threads && can_use_threads && !is_cover_art)
					                       ? iw3_av_video_decode_threads((caps & AV_CODEC_CAP_FRAME_THREADS) != 0,
					                                                     decoded_frame_bytes(par), sys_cpu_count())
					                       : 1;
					vc->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
				}

				vc->pkt_timebase = video_stream->time_base;
				vc->framerate = av_guess_frame_rate(fc, fc->streams[video_stream_index], NULL);

				const int64_t max_pixels = iw3_av_codec_pixel_ceiling(video_codec->id);
				if (max_pixels > 0)
				{
					vc->max_pixels = max_pixels;
				}

				if (avcodec_open2(vc, video_codec, NULL) == 0)
				{
					self->has_video = true;
					self->video_base.num = video_stream->time_base.num;
					self->video_base.den = video_stream->time_base.den;
					self->video_stream_index = video_stream_index;
					self->video_context = vc;
					self->video_stream_aspect_ratio.num = video_stream->sample_aspect_ratio.num;
					self->video_stream_aspect_ratio.den = video_stream->sample_aspect_ratio.den;
					sys_atomic_store_u32(&self->orientation,
					                     (uint32_t)calc_orientation_impl(get_display_turn(video_stream)));
				}
				else
				{
					avcodec_free_context(&vc);
					video_stream = NULL;
				}

				if (self->has_video && self->hw_device_ctx != NULL && !self->hw_decode_guard_held)
				{
					hold_decode_guard(&self->hw_decode_guard_held, true);
					iw3_log(iw3_cs("iw3_av_format_decoder_init_streams"), iw3_cs("hardware video decode active"));
				}
			}
		}
	}

	if (!video_only)
	{
		const AVCodec* aud_decoder = NULL;
		const int32_t aud_stream = av_find_best_stream(fc, AVMEDIA_TYPE_AUDIO, audio_track, video_stream_index,
		                                               &aud_decoder, 0);

		if (aud_stream >= 0)
		{
			audio_stream = fc->streams[aud_stream];
			if (audio_stream != NULL && audio_stream->codecpar != NULL && aud_decoder != NULL)
			{
				AVCodecContext* ac = avcodec_alloc_context3(aud_decoder);
				if (ac != NULL)
				{
					avcodec_parameters_to_context(ac, audio_stream->codecpar);
					ac->workaround_bugs = FF_BUG_AUTODETECT;
					ac->request_sample_fmt = AV_SAMPLE_FMT_S16;
					ac->pkt_timebase = audio_stream->time_base;

					if (avcodec_open2(ac, aud_decoder, NULL) == 0)
					{
						self->has_audio = true;
						self->audio_base.num = audio_stream->time_base.num;
						self->audio_base.den = audio_stream->time_base.den;
						self->audio_stream_index = aud_stream;
						self->audio_context = ac;
					}
					else
					{
						avcodec_free_context(&ac);
						audio_stream = NULL;
					}
				}
			}
		}
	}

	for (size_t i = 0; i < self->streams.count; ++i)
	{
		iw3_av_stream_info* st = (iw3_av_stream_info*)iw3_array_at(&self->streams, i);
		st->is_playing = st->index == self->audio_stream_index || st->index == self->video_stream_index;
	}

	for (uint32_t i = 0; i < fc->nb_streams; ++i)
	{
		const int32_t index = (int32_t)i;
		if (fc->streams[i] != NULL && index != self->video_stream_index && index != self->audio_stream_index)
		{
			fc->streams[i]->discard = AVDISCARD_ALL;
		}
	}

	int64_t origin = INT64_MAX;
	if (video_stream != NULL && video_stream->start_time != AV_NOPTS_VALUE)
	{
		const int64_t t = av_rescale_q(video_stream->start_time, video_stream->time_base, AV_TIME_BASE_Q);
		if (t < origin)
		{
			origin = t;
		}
	}
	if (audio_stream != NULL && audio_stream->start_time != AV_NOPTS_VALUE)
	{
		const int64_t t = av_rescale_q(audio_stream->start_time, audio_stream->time_base, AV_TIME_BASE_Q);
		if (t < origin)
		{
			origin = t;
		}
	}
	if (origin == INT64_MAX)
	{
		origin = fc->start_time != AV_NOPTS_VALUE ? fc->start_time : 0;
	}
	if (origin < 0)
	{
		origin = 0;
	}

	self->time_origin = origin;
	self->video_start_time = video_stream != NULL ? av_rescale_q(origin, AV_TIME_BASE_Q, video_stream->time_base) : 0;
	self->audio_start_time = audio_stream != NULL ? av_rescale_q(origin, AV_TIME_BASE_Q, audio_stream->time_base) : 0;

	double end_time_context = 0.0;
	double end_time_video = 0.0;
	double end_time_audio = 0.0;
	if (fc->duration != AV_NOPTS_VALUE)
	{
		end_time_context = calc_duration_tb(fc->duration, AV_NOPTS_VALUE);
	}
	if (video_stream != NULL && video_stream->duration != AV_NOPTS_VALUE)
	{
		end_time_video = calc_duration_q(video_stream->duration, video_stream->time_base, AV_NOPTS_VALUE);
	}
	if (audio_stream != NULL && audio_stream->duration != AV_NOPTS_VALUE)
	{
		end_time_audio = calc_duration_q(audio_stream->duration, audio_stream->time_base, AV_NOPTS_VALUE);
	}

	double max_end = end_time_context > end_time_video ? end_time_context : end_time_video;
	if (end_time_audio > max_end)
	{
		max_end = end_time_audio;
	}
	self->start_time = 0.0;
	self->end_time = self->start_time + max_end;
}

iw3_audio_resampler* iw3_av_format_decoder_make_audio_resampler(const iw3_av_format_decoder* self)
{
	iw3_audio_info info = iw3_av_format_decoder_audio_info(self);
	iw3_audio_resampler* r = iw3_audio_resampler_create(&info);
	iw3_audio_info_free(&info);
	return r;
}

dd_string iw3_av_format_decoder_path(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->path : iw3_string_empty();
}

bool iw3_av_format_decoder_seek(const iw3_av_format_decoder* self_const, double wanted)
{
	iw3_av_format_decoder* self = (iw3_av_format_decoder*)(uintptr_t)self_const;
	if (self == NULL)
	{
		return false;
	}
	clear_sequential_frame_bracket(self);

	AVFormatContext* fc = self->format_context;
	if (fc == NULL)
	{
		return false;
	}

	const int64_t target = (int64_t)(wanted * (double)AV_TIME_BASE) + self->time_origin;
	const int64_t file_min = INT64_MIN;
	const int64_t end_ts = (int64_t)(self->end_time * (double)AV_TIME_BASE) + self->time_origin;
	const int64_t file_max = target > end_ts ? target : end_ts;

	int32_t ret = avformat_seek_file(fc, -1, file_min, target, target, 0);
	if (ret < 0)
	{
		ret = avformat_seek_file(fc, -1, file_min, target, file_max, 0);
	}

	self->eof = ret == AVERROR_EOF;
	return ret >= 0;
}

const iw3_av_packet* iw3_av_format_decoder_read_packet(const iw3_av_format_decoder* self_const)
{
	iw3_av_format_decoder* self = (iw3_av_format_decoder*)(uintptr_t)self_const;
	if (self == NULL || self->format_context == NULL || self->eof)
	{
		return NULL;
	}

	iw3_av_packet* result = iw3_av_packet_create();
	if (result == NULL)
	{
		return NULL;
	}

	const int32_t ret = av_read_frame(self->format_context, result->pkt);
	if (ret == AVERROR_EOF)
	{
		self->eof = true;
		result->eof = true;
		return result;
	}
	if (ret != 0)
	{
		iw3_av_packet_release(result);
		return NULL;
	}
	return result;
}

/* ---- Metadata extraction & info ------------------------------------------------------------------------------ */

static void populate_properties(const AVFormatContext* ctx, struct iw3_file_scan_result* result, bool with_tags)
{
	if (ctx == NULL)
	{
		return;
	}
	result->nb_streams = ctx->nb_streams;
	result->duration = (int32_t)llround(calc_duration_tb(ctx->duration, AV_NOPTS_VALUE));

	const bool is_mov = ctx->iformat != NULL && txt_str_starts(iw3_cs(ctx->iformat->name), iw3_cs("mov"));
	const AVDictionaryEntry* tag = NULL;

	while (with_tags && (tag = av_dict_get(ctx->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)) != NULL)
	{
		const dd_string key = iw3_cs(tag->key);
		if (txt_icmp(key, iw3_cs("xmp")) == 0 || txt_icmp(key, iw3_cs("id3v2_priv.XMP")) == 0)
		{
			iw3_bytes_release(result->xmp_packet);
			result->xmp_packet = unescape_xmp(tag->value);
		}
		else if (is_mov && txt_icmp(key, iw3_cs("rating")) == 0)
		{
			iw3_metadata_kv row;
			memset(&row, 0, sizeof row);
			row.key = iw3_cs("itunes_advisory");
			row.value = iw3_cs(tag->value);
			(void)iw3_metadata_kv_list_add(&result->ffmpeg_metadata, &row);
		}
		else
		{
			iw3_metadata_kv row;
			memset(&row, 0, sizeof row);
			row.key = key;
			row.value = iw3_cs(tag->value);
			(void)iw3_metadata_kv_list_add(&result->ffmpeg_metadata, &row);
		}
	}
}

static void populate_audio_properties(const AVStream* s, struct iw3_file_scan_result* result)
{
	const AVCodecParameters* codec = s->codecpar;
	if (codec != NULL && codec->codec_type == AVMEDIA_TYPE_AUDIO)
	{
		const dd_string name = short_codec_name(codec);
		if (name.len != 0)
		{
			result->audio_codec = name;
		}
		result->audio_sample_rate = (uint32_t)codec->sample_rate;
		result->audio_channels = (uint16_t)codec->ch_layout.nb_channels;
		result->audio_sample_type = coded_sample_type(codec);
	}
}

static void populate_video_properties(const AVStream* s, struct iw3_file_scan_result* result)
{
	const AVCodecParameters* codec = s->codecpar;
	if (codec != NULL && codec->codec_type == AVMEDIA_TYPE_VIDEO)
	{
		const dd_string name = short_codec_name(codec);
		if (name.len != 0)
		{
			result->video_codec = name;
		}
		result->width = (uint32_t)codec->width;
		result->height = (uint32_t)codec->height;

		AVRational sar = codec->sample_aspect_ratio;
		if (sar.num == 0 || sar.den == 0 || sar.num == sar.den)
		{
			sar = s->sample_aspect_ratio;
		}
		if (sar.num > 0 && sar.den > 0 && sar.num != sar.den && codec->width > 0 && codec->height > 0)
		{
			const int64_t w = (int64_t)codec->width;
			result->height = (uint32_t)iw3_mul_div(w, (int64_t)sar.den * (int64_t)codec->height, (int64_t)sar.num * w);
		}

		const dd_string pf = own_pixel_format(codec->format);
		if (pf.len != 0)
		{
			result->pixel_format = pf;
		}

		const AVPixFmtDescriptor* desc = codec->format == AV_PIX_FMT_NONE
		                                     ? NULL
		                                     : av_pix_fmt_desc_get((enum AVPixelFormat)codec->format);
		if (desc != NULL)
		{
			result->picture.bit_depth = (uint32_t)iw3_clamp_i32(desc->comp[0].depth, 0, 255);
			result->picture.alpha = (desc->flags & AV_PIX_FMT_FLAG_ALPHA) != 0 ? 1u : 0u;
		}

		if (codec->color_primaries > AVCOL_PRI_RESERVED0 && codec->color_primaries <= 0xFF)
		{
			result->colour_primaries = (uint8_t)codec->color_primaries;
		}
		if (codec->color_trc > AVCOL_TRC_RESERVED0 && codec->color_trc <= 0xFF)
		{
			result->colour_transfer = (uint8_t)codec->color_trc;
		}

		const AVRational rate = (s->avg_frame_rate.num > 0 && s->avg_frame_rate.den > 0) ? s->avg_frame_rate
		                                                                                 : s->r_frame_rate;
		if (rate.num > 0 && rate.den > 0)
		{
			result->frame_rate = (float)av_q2d(rate);
		}

		result->orientation = calc_orientation_impl(get_display_turn(s));
	}
}

void iw3_av_format_decoder_extract_metadata(const iw3_av_format_decoder* self, struct iw3_file_scan_result* sr,
                                            bool with_tags)
{
	if (self == NULL || sr == NULL)
	{
		return;
	}
	const AVFormatContext* fc = self->format_context;
	if (fc != NULL)
	{
		populate_properties(fc, sr, with_tags);
		const AVStream* audio_stream = NULL;
		const AVStream* video_stream = NULL;

		if (sr->cover_art == NULL)
		{
			sr->cover_art = load_cover_art(fc);
		}

		for (uint32_t i = 0; i < fc->nb_streams; ++i)
		{
			const AVStream* stream = fc->streams[i];
			if (stream == NULL || stream->codecpar == NULL)
			{
				continue;
			}
			const bool is_cover_art = (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
			const enum AVMediaType ct = stream->codecpar->codec_type;
			if (ct == AVMEDIA_TYPE_VIDEO && !is_cover_art && video_stream == NULL)
			{
				video_stream = stream;
			}
			if (ct == AVMEDIA_TYPE_AUDIO && audio_stream == NULL)
			{
				audio_stream = stream;
			}
		}

		if (audio_stream != NULL)
		{
			populate_audio_properties(audio_stream, sr);
		}
		if (video_stream != NULL)
		{
			populate_video_properties(video_stream, sr);
		}

		if (video_stream != NULL && video_stream->codecpar != NULL &&
		    video_stream->codecpar->codec_id == AV_CODEC_ID_DVVIDEO)
		{
			const txt_date dv_date = read_dv_rec_datetime(self->format_context, video_stream->index);
			if (dv_date.intervals != 0)
			{
				int64_t utc = 0;
				if (sys_local_to_utc((int64_t)dv_date.intervals, &utc) == DD_OK)
				{
					sr->created_utc = utc;
				}
			}
		}

		if (fc->bit_rate > 0)
		{
			char br_buf[64];
			sr->bitrate = iw3_intern(iw3_format_bit_rate(fc->bit_rate, dd_slice_of(br_buf, sizeof br_buf)));
		}

		if (fc->duration != AV_NOPTS_VALUE)
		{
			sr->duration = (int32_t)llround(calc_duration_tb(fc->duration, AV_NOPTS_VALUE));
		}

		if (self->video_context != NULL)
		{
			sr->orientation = iw3_av_format_decoder_orientation(self);
		}
	}

	if (iw3_is_rendered_audio_stream(self->reader.ctx))
	{
		iw3_av_media_info native;
		iw3_av_media_info_init(&native);
		iw3_av_format_decoder_info(self, &native);
		sr->audio_codec = native.audio_codec;
		sr->bitrate = iw3_string_empty();
		if (with_tags)
		{
			for (size_t i = 0; i < native.metadata.count; ++i)
			{
				const iw3_metadata_block* block = (const iw3_metadata_block*)iw3_array_at(&native.metadata, i);
				if (block->standard == IW3_METADATA_FFMPEG || block->standard == IW3_METADATA_MEDIA)
				{
					for (size_t j = 0; j < block->values.items.count; ++j)
					{
						const iw3_metadata_kv* row = (const iw3_metadata_kv*)iw3_array_at(&block->values.items, j);
						(void)iw3_metadata_kv_list_add(&sr->ffmpeg_metadata, row);
					}
				}
			}
		}
		iw3_av_media_info_free(&native);
	}
}

int64_t iw3_av_format_decoder_bitrate(const iw3_av_format_decoder* self)
{
	return (self != NULL && self->format_context != NULL) ? self->format_context->bit_rate : 0;
}

const iw3_image* iw3_av_format_decoder_cover_art(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->cover_art : NULL;
}

void iw3_av_format_decoder_info(const iw3_av_format_decoder* self, iw3_av_media_info* out)
{
	if (out == NULL)
	{
		return;
	}
	iw3_av_media_info_init(out);
	if (self == NULL)
	{
		return;
	}

	const iw3_video_info vid_info = iw3_av_format_decoder_video_information(self);
	for (size_t i = 0; i < self->streams.count; ++i)
	{
		const iw3_av_stream_info* src = (const iw3_av_stream_info*)iw3_array_at(&self->streams, i);
		iw3_av_stream_info* dst = (iw3_av_stream_info*)iw3_array_push(&out->streams);
		if (dst != NULL)
		{
			(void)iw3_av_stream_info_copy(dst, src);
		}
	}

	out->has_multiple_audio_streams = self->has_multiple_audio_streams;
	out->has_audio = self->has_audio;
	out->has_video = self->has_video;
	out->bitrate = self->bitrate;
	out->start = self->start_time;
	out->end = self->end_time;
	out->cover_art = iw3_image_retain(self->cover_art);
	out->render_dimensions = vid_info.render_dimensions;
	out->display_dimensions = vid_info.display_dimensions;
	out->display_orientation = iw3_av_format_decoder_orientation(self);
	out->video_frame_rate = iw3_av_format_decoder_video_frame_rate(self);

	const AVFormatContext* ctx = self->format_context;
	if (ctx != NULL)
	{
		iw3_metadata_block ff_block;
		iw3_metadata_block_init(&ff_block, IW3_METADATA_FFMPEG);
		const AVDictionaryEntry* tag = NULL;

		while ((tag = av_dict_get(ctx->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)) != NULL)
		{
			const dd_string key = iw3_cs(tag->key);
			if (txt_icmp(key, iw3_cs("id3v2_priv.XMP")) == 0 || txt_icmp(key, iw3_cs("xmp")) == 0)
			{
				const iw3_bytes* packet = unescape_xmp(tag->value);
				if (packet != NULL)
				{
					iw3_metadata_block xmp_block;
					iw3_metadata_block_init(&xmp_block, IW3_METADATA_XMP);
					xmp_block.bytes = packet->len;
					(void)iw3_metadata_xmp_to_info(iw3_bytes_view(packet), &xmp_block.values, &xmp_block.parsed, NULL);
					enum
					{
						MAX_RAW_XMP = 256 * 1024
					};
					const size_t raw_len = packet->len < MAX_RAW_XMP ? packet->len : MAX_RAW_XMP;
					xmp_block.raw = iw3_bytes_make(dd_view_u8_make(iw3_bytes_view(packet).p, raw_len));
					iw3_metadata_block* slot = (iw3_metadata_block*)iw3_array_push(&out->metadata);
					if (slot != NULL)
					{
						*slot = xmp_block;
					}
					else
					{
						iw3_metadata_block_free(&xmp_block);
					}
					iw3_bytes_release(packet);
				}
			}
			else
			{
				iw3_metadata_kv row;
				memset(&row, 0, sizeof row);
				row.key = key;
				row.value = iw3_cs(tag->value);
				(void)iw3_metadata_kv_list_add(&ff_block.values, &row);
			}
		}

		iw3_metadata_block* ff_slot = (iw3_metadata_block*)iw3_array_push(&out->metadata);
		if (ff_slot != NULL)
		{
			*ff_slot = ff_block;
		}
		else
		{
			iw3_metadata_block_free(&ff_block);
		}

		bool video_properties_set = false;
		for (uint32_t i = 0; i < ctx->nb_streams; ++i)
		{
			const AVStream* stream = ctx->streams[i];
			const AVCodecParameters* codec = stream->codecpar;
			if (codec == NULL)
			{
				continue;
			}
			if (codec->codec_type == AVMEDIA_TYPE_VIDEO && (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0 &&
			    !video_properties_set)
			{
				video_properties_set = true;
				const dd_string name = short_codec_name(codec);
				if (name.len != 0)
				{
					out->video_codec = name;
				}
				const dd_string fmt = own_pixel_format(codec->format);
				if (fmt.len != 0)
				{
					out->pixel_format = fmt;
				}
			}
			else if (codec->codec_type == AVMEDIA_TYPE_AUDIO)
			{
				const dd_string name = short_codec_name(codec);
				if (name.len != 0)
				{
					out->audio_codec = name;
				}
				out->audio_sample_rate = codec->sample_rate;
				out->audio_channels = codec->ch_layout.nb_channels;
				out->audio_sample_type = coded_sample_type(codec);
			}
		}

		if (self->media_scan != NULL)
		{
			iw3_array stream_ids;
			iw3_array_init(&stream_ids, sizeof(uint64_t));
			if (iw3_array_reserve(&stream_ids, out->streams.count) == DD_OK)
			{
				for (size_t i = 0; i < out->streams.count; ++i)
				{
					const iw3_av_stream_info* row = (const iw3_av_stream_info*)iw3_array_at(&out->streams, i);
					const AVStream* st = (row->index >= 0 && row->index < (int32_t)ctx->nb_streams)
					                         ? ctx->streams[row->index]
					                         : NULL;
					uint64_t* id_slot = (uint64_t*)iw3_array_push(&stream_ids);
					if (id_slot != NULL)
					{
						*id_slot = st != NULL ? (uint64_t)st->id : UINT64_MAX;
					}
				}
				const dd_view_u64 ids_view = dd_view_u64_make((const uint64_t*)stream_ids.p, stream_ids.count);
				iw3_overlay_media_scan(self->media_scan, out, ids_view);
			}
			iw3_array_free(&stream_ids);
		}
	}

	iw3_describe_rendered_audio_stream(self->reader.ctx, out);
}

/* ---- Subtitles (embedded FFmpeg streams) --------------------------------------------------------------------- */

static void script_of_codec(const AVCodecContext* c, iw3_subtitle_script* out)
{
	iw3_subtitle_script_free(out);
	iw3_subtitle_script_init(out);
	if (c != NULL && c->subtitle_header != NULL && c->subtitle_header_size > 0)
	{
		iw3_parse_ass_header(dd_string_make(c->subtitle_header, (size_t)c->subtitle_header_size), out);
	}
}

static AVCodecContext* open_subtitle_decoder(const AVStream* stream)
{
	if (stream == NULL || stream->codecpar == NULL || stream->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE)
	{
		return NULL;
	}
	const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
	if (codec == NULL)
	{
		return NULL;
	}
	AVCodecContext* c = avcodec_alloc_context3(codec);
	if (c == NULL)
	{
		return NULL;
	}
	if (avcodec_parameters_to_context(c, stream->codecpar) < 0)
	{
		avcodec_free_context(&c);
		return NULL;
	}
	c->pkt_timebase = stream->time_base;
	c->sub_charenc_mode = FF_SUB_CHARENC_MODE_IGNORE;
	if (avcodec_open2(c, codec, NULL) != 0)
	{
		avcodec_free_context(&c);
		return NULL;
	}
	return c;
}

dd_string iw3_subtitle_text_as_utf8(dd_string bytes, dd_arena* arena)
{
	const bool has_bom = (bytes.len >= 3 && bytes.p[0] == 0xEF && bytes.p[1] == 0xBB && bytes.p[2] == 0xBF) ||
	                     (bytes.len >= 2 && bytes.p[0] == 0xFF && bytes.p[1] == 0xFE) ||
	                     (bytes.len >= 2 && bytes.p[0] == 0xFE && bytes.p[1] == 0xFF);
	if (has_bom || txt_utf8_valid(bytes))
	{
		return bytes;
	}

	static const uint16_t high[32] = {
		0x20AC, 0x81,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
		0x2039, 0x0152, 0x8D,   0x017D, 0x8F,   0x90,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
		0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D,   0x017E, 0x0178,
	};

	const size_t max_bytes = bytes.len * 3 + 1;
	dd_slice_u8 buf = dd_arena_bytes(arena, max_bytes);
	if (buf.p == NULL)
	{
		return bytes;
	}

	size_t out_len = 0;
	for (size_t i = 0; i < bytes.len; ++i)
	{
		const uint8_t c = bytes.p[i];
		const uint32_t cp = c < 0x80u ? c : (c < 0xA0u ? high[c - 0x80u] : c);
		const size_t n = txt_utf8_encode(cp, dd_slice_u8_make(buf.p + out_len, buf.len - out_len));
		out_len += n;
	}
	return dd_string_make(buf.p, out_len);
}

static void to_subtitle_events(const AVSubtitle* sub, int64_t packet_pts, double packet_duration, int64_t origin,
                               const iw3_subtitle_script* script, ld_size canvas, bool forced_stream, int32_t gen,
                               iw3_array* out_events)
{
	const int64_t pts = sub->pts != AV_NOPTS_VALUE ? sub->pts : packet_pts;
	if (pts == AV_NOPTS_VALUE)
	{
		return;
	}

	const double base = (double)(pts - origin) / (double)AV_TIME_BASE;
	const double start = base + (double)sub->start_display_time / 1000.0;
	double end = (sub->end_display_time != 0 && sub->end_display_time != UINT32_MAX)
	                 ? base + (double)sub->end_display_time / 1000.0
	                 : 0.0;
	if (end <= start && packet_duration > 0.0)
	{
		end = base + packet_duration;
	}

	if (sub->num_rects == 0)
	{
		iw3_subtitle_event* clear = (iw3_subtitle_event*)iw3_array_push(out_events);
		if (clear != NULL)
		{
			iw3_subtitle_event_init(clear);
			clear->start = start;
			clear->end = start;
			clear->gen = gen;
		}
		return;
	}

	iw3_subtitle_event pictures;
	iw3_subtitle_event_init(&pictures);

	dd_arena utf8_arena;
	dd_arena_init_growable(&utf8_arena, iw3_alloc(), 4096);

	for (uint32_t i = 0; i < sub->num_rects; ++i)
	{
		const AVSubtitleRect* rect = sub->rects[i];
		if (rect == NULL)
		{
			continue;
		}
		const bool forced = forced_stream || (rect->flags & AV_SUBTITLE_FLAG_FORCED) != 0;

		if (rect->type == SUBTITLE_BITMAP && rect->w > 0 && rect->h > 0 && rect->w <= 8192 && rect->h <= 8192 &&
		    rect->data[0] != NULL && rect->data[1] != NULL && rect->linesize[0] >= rect->w)
		{
			iw3_subtitle_image* image = (iw3_subtitle_image*)iw3_array_push(&pictures.images);
			if (image != NULL)
			{
				iw3_subtitle_image_init(image);
				image->rect.left = rect->x;
				image->rect.top = rect->y;
				image->rect.right = rect->x + rect->w;
				image->rect.bottom = rect->y + rect->h;

				const size_t total = (size_t)rect->w * (size_t)rect->h;
				if (iw3_array_reserve(&image->indices, total) == DD_OK)
				{
					image->indices.count = total;
					for (int32_t y = 0; y < rect->h; ++y)
					{
						memcpy(image->indices.p + (size_t)y * (size_t)rect->w,
						       rect->data[0] + (ptrdiff_t)y * rect->linesize[0], (size_t)rect->w);
					}
				}
				const int32_t ncolors = iw3_clamp_i32(rect->nb_colors, 0, 256);
				if (ncolors > 0 && iw3_array_reserve(&image->palette, (size_t)ncolors) == DD_OK)
				{
					image->palette.count = (size_t)ncolors;
					memcpy(image->palette.p, rect->data[1], (size_t)ncolors * sizeof(uint32_t));
				}
				pictures.forced = pictures.forced || forced;
			}
		}
		else if ((rect->type == SUBTITLE_ASS && rect->ass != NULL) ||
		         (rect->type == SUBTITLE_TEXT && rect->text != NULL))
		{
			iw3_subtitle_text text;
			iw3_subtitle_text_init(&text);

			if (rect->type == SUBTITLE_ASS)
			{
				const iw3_ass_event_fields fields = iw3_split_ass_event(iw3_cs(rect->ass));
				const iw3_subtitle_style st = iw3_subtitle_script_style(script, fields.style);
				iw3_parse_ass_dialogue(fields.text, &st, &text);
				if (fields.margin_l > 0)
				{
					text.margin_l = fields.margin_l;
				}
				if (fields.margin_r > 0)
				{
					text.margin_r = fields.margin_r;
				}
				if (fields.margin_v > 0)
				{
					text.margin_v = fields.margin_v;
				}
			}
			else
			{
				const iw3_subtitle_style st = iw3_subtitle_script_style(script, iw3_string_empty());
				iw3_parse_ass_dialogue(iw3_string_empty(), &st, &text);
				iw3_subtitle_run* run = (iw3_subtitle_run*)iw3_array_push(&text.runs);
				if (run != NULL)
				{
					memset(run, 0, sizeof *run);
					run->text = iw3_intern(iw3_cs(rect->text));
					run->color = st.primary;
					run->bold = st.bold;
					run->italic = st.italic;
				}
			}

			for (size_t r = 0; r < text.runs.count; ++r)
			{
				iw3_subtitle_run* run = (iw3_subtitle_run*)iw3_array_at(&text.runs, r);
				const dd_string u8 = iw3_subtitle_text_as_utf8(run->text, &utf8_arena);
				if (u8.p != run->text.p)
				{
					run->text = iw3_intern(u8);
				}
			}

			if (text.runs.count == 0)
			{
				iw3_subtitle_text_free(&text);
				continue;
			}

			iw3_subtitle_event* ev = (iw3_subtitle_event*)iw3_array_push(out_events);
			if (ev != NULL)
			{
				iw3_subtitle_event_init(ev);
				ev->start = start;
				ev->end = end > start ? end : start + 5.0;
				ev->gen = gen;
				ev->forced = forced;
				ev->has_text = true;
				ev->text = text;
			}
			else
			{
				iw3_subtitle_text_free(&text);
			}
		}
	}

	dd_arena_free(&utf8_arena);

	if (pictures.images.count > 0)
	{
		pictures.start = start;
		pictures.end = end > start ? end : start + 3600.0;
		pictures.gen = gen;
		pictures.canvas = canvas;
		iw3_subtitle_event* ev = (iw3_subtitle_event*)iw3_array_push(out_events);
		if (ev != NULL)
		{
			*ev = pictures;
		}
		else
		{
			iw3_subtitle_event_free(&pictures);
		}
	}
	else
	{
		iw3_subtitle_event_free(&pictures);
	}
}

bool iw3_av_format_decoder_open_subtitle_stream(iw3_av_format_decoder* self, int32_t stream_index)
{
	if (self == NULL)
	{
		return false;
	}
	avcodec_free_context(&self->subtitle_context);
	self->subtitle_stream_index = -1;

	AVFormatContext* fc = self->format_context;
	if (fc == NULL || stream_index < 0 || stream_index >= (int32_t)fc->nb_streams)
	{
		return false;
	}

	AVStream* stream = fc->streams[stream_index];
	self->subtitle_context = open_subtitle_decoder(stream);
	if (self->subtitle_context == NULL)
	{
		return false;
	}

	self->subtitle_stream_index = stream_index;
	self->subtitle_base.num = stream->time_base.num;
	self->subtitle_base.den = stream->time_base.den;
	script_of_codec(self->subtitle_context, &self->subtitle_script);
	self->subtitle_canvas.width = self->subtitle_context->width;
	self->subtitle_canvas.height = self->subtitle_context->height;
	self->subtitle_forced = (stream->disposition & AV_DISPOSITION_FORCED) != 0;
	stream->discard = AVDISCARD_DEFAULT;

	for (size_t i = 0; i < self->streams.count; ++i)
	{
		iw3_av_stream_info* st = (iw3_av_stream_info*)iw3_array_at(&self->streams, i);
		if (st->index == stream_index)
		{
			st->is_playing = true;
		}
	}
	return true;
}

int32_t iw3_av_format_decoder_subtitle_stream_id(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->subtitle_stream_index : -1;
}

const iw3_subtitle_script* iw3_av_format_decoder_subtitle_script_info(const iw3_av_format_decoder* self)
{
	return self != NULL ? &self->subtitle_script : NULL;
}

void iw3_av_format_decoder_decode_subtitle(iw3_av_format_decoder* self, const iw3_av_packet* packet, int32_t gen,
                                           iw3_array* out_events)
{
	if (self == NULL || self->subtitle_context == NULL || packet == NULL || packet->pkt == NULL ||
	    packet->pkt->stream_index != self->subtitle_stream_index || out_events == NULL)
	{
		return;
	}

	AVSubtitle sub;
	memset(&sub, 0, sizeof sub);
	int got = 0;
	if (avcodec_decode_subtitle2(self->subtitle_context, &sub, &got, packet->pkt) < 0 || got == 0)
	{
		return;
	}

	if (self->subtitle_context->width > 0 && self->subtitle_context->height > 0)
	{
		self->subtitle_canvas.width = self->subtitle_context->width;
		self->subtitle_canvas.height = self->subtitle_context->height;
	}

	const AVRational time_base = {self->subtitle_base.num, self->subtitle_base.den};
	const int64_t pts = (packet->pkt->pts != AV_NOPTS_VALUE && time_base.den != 0)
	                        ? av_rescale_q(packet->pkt->pts, time_base, AV_TIME_BASE_Q)
	                        : AV_NOPTS_VALUE;
	const double duration = (packet->pkt->duration > 0 && time_base.den != 0)
	                            ? (double)packet->pkt->duration * av_q2d(time_base)
	                            : 0.0;

	to_subtitle_events(&sub, pts, duration, self->time_origin, &self->subtitle_script, self->subtitle_canvas,
	                   self->subtitle_forced, gen, out_events);
	avsubtitle_free(&sub);
}

void iw3_av_format_decoder_flush_subtitles(iw3_av_format_decoder* self)
{
	if (self != NULL && self->subtitle_context != NULL)
	{
		avcodec_flush_buffers(self->subtitle_context);
	}
}

void iw3_subtitle_file_init(iw3_subtitle_file* sf)
{
	memset(sf, 0, sizeof *sf);
	iw3_subtitle_script_init(&sf->script);
	iw3_array_init(&sf->events, sizeof(iw3_subtitle_event));
}

void iw3_subtitle_file_free(iw3_subtitle_file* sf)
{
	if (sf == NULL)
	{
		return;
	}
	iw3_subtitle_script_free(&sf->script);
	for (size_t i = 0; i < sf->events.count; ++i)
	{
		iw3_subtitle_event_free((iw3_subtitle_event*)iw3_array_at(&sf->events, i));
	}
	iw3_array_free(&sf->events);
	memset(sf, 0, sizeof *sf);
}

typedef struct subtitle_file_cancel
{
	const iw3_cancel* cancel;
	uint32_t generation;
} subtitle_file_cancel;

static int subtitle_file_interrupted(void* context)
{
	const subtitle_file_cancel* stop = context;
	return iw3_app_is_closing() || (stop->cancel != NULL && iw3_cancelled(stop->cancel, stop->generation));
}

void iw3_decode_subtitle_file(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_subtitle_file* out)
{
	if (out == NULL)
	{
		return;
	}
	iw3_subtitle_file_init(out);

	const dd_string ext = sys_path_extension(path);
	const bool styled = iw3_text_ieq(ext, iw3_cs(".ass")) || iw3_text_ieq(ext, iw3_cs(".ssa"));
	const char* demuxer = iw3_text_ieq(ext, iw3_cs(".sup"))   ? "sup"
	                      : iw3_text_ieq(ext, iw3_cs(".idx")) ? "vobsub"
	                      : styled                            ? "ass"
	                                                          : NULL;
	const AVInputFormat* format = demuxer != NULL ? av_find_input_format(demuxer) : NULL;
	if (format == NULL)
	{
		return;
	}

	static const uint64_t max_bytes = UINT64_C(128) * 1024 * 1024;
	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_ALL;

	sys_file f;
	memset(&f, 0, sizeof f);
	if (sys_file_open(path, mode, &f, NULL) != DD_OK)
	{
		return;
	}
	uint64_t fsize = 0;
	const dd_status sz_st = sys_file_size(&f, &fsize, NULL);
	sys_file_close(&f);
	if (sz_st != DD_OK || fsize == 0 || fsize > max_bytes)
	{
		return;
	}

	char url[IW3_PATH_CAP];
	(void)iw3_text_copy(dd_slice_of(url, sizeof url), path);

	AVFormatContext* fc = avformat_alloc_context();
	if (fc == NULL)
	{
		return;
	}
	subtitle_file_cancel stop = {cancel, gen};
	fc->interrupt_callback = (AVIOInterruptCB){subtitle_file_interrupted, &stop};
	fc->protocol_whitelist = av_strdup("file");
	if (fc->protocol_whitelist == NULL)
	{
		avformat_free_context(fc);
		return;
	}
	if (avformat_open_input(&fc, url, format, NULL) < 0)
	{
		return;
	}

	if (avformat_find_stream_info(fc, NULL) < 0)
	{
		avformat_close_input(&fc);
		return;
	}

	const int32_t index = av_find_best_stream(fc, AVMEDIA_TYPE_SUBTITLE, -1, -1, NULL, 0);
	if (index < 0)
	{
		avformat_close_input(&fc);
		return;
	}

	AVCodecContext* context = open_subtitle_decoder(fc->streams[index]);
	if (context == NULL)
	{
		avformat_close_input(&fc);
		return;
	}

	script_of_codec(context, &out->script);
	ld_size canvas = {context->width, context->height};
	const AVStream* stream = fc->streams[index];
	const bool forced = (stream->disposition & AV_DISPOSITION_FORCED) != 0;
	AVPacket* packet = av_packet_alloc();

	enum
	{
		MAX_SUBTITLE_EVENTS = 100000
	};

	size_t bitmap_bytes = 0;
	while (packet != NULL && !subtitle_file_interrupted(&stop) && out->events.count < MAX_SUBTITLE_EVENTS &&
	       bitmap_bytes < max_bytes && av_read_frame(fc, packet) >= 0)
	{
		if (packet->stream_index == index)
		{
			AVSubtitle sub;
			memset(&sub, 0, sizeof sub);
			int got = 0;
			if (avcodec_decode_subtitle2(context, &sub, &got, packet) >= 0 && got != 0)
			{
				if (context->width > 0 && context->height > 0)
				{
					canvas.width = context->width;
					canvas.height = context->height;
				}
				const int64_t pts = packet->pts != AV_NOPTS_VALUE
				                        ? av_rescale_q(packet->pts, stream->time_base, AV_TIME_BASE_Q)
				                        : AV_NOPTS_VALUE;
				const double duration = packet->duration > 0 ? (double)packet->duration * av_q2d(stream->time_base)
				                                             : 0.0;
				const size_t first = out->events.count;
				to_subtitle_events(&sub, pts, duration, 0, &out->script, canvas, forced, 0, &out->events);
				for (size_t i = first; i < out->events.count; ++i)
				{
					const iw3_subtitle_event* event = iw3_array_at(&out->events, i);
					for (size_t j = 0; j < event->images.count; ++j)
					{
						const iw3_subtitle_image* image = iw3_array_at(&event->images, j);
						bitmap_bytes += image->indices.count;
					}
				}
			}
			avsubtitle_free(&sub);
		}
		av_packet_unref(packet);
	}

	av_packet_free(&packet);
	avcodec_free_context(&context);
	avformat_close_input(&fc);

	iw3_end_replaced_pictures(&out->events);
	out->canvas = canvas;
}

/* ---- Video & audio stream queries ---------------------------------------------------------------------------- */

static bool is_yuv_format(enum AVPixelFormat f)
{
	return f == AV_PIX_FMT_YUV420P || f == AV_PIX_FMT_YUVJ420P;
}

bool iw3_av_format_decoder_has_audio(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->has_audio : false;
}

bool iw3_av_format_decoder_has_video(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->has_video : false;
}

int32_t iw3_av_format_decoder_video_stream_id(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->video_stream_index : -1;
}

int32_t iw3_av_format_decoder_audio_stream_id(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->audio_stream_index : -1;
}

iw3_video_info iw3_av_format_decoder_video_information(const iw3_av_format_decoder* self)
{
	iw3_video_info result;
	memset(&result, 0, sizeof result);
	result.format = AV_PIX_FMT_NONE;

	if (self != NULL && self->video_context != NULL)
	{
		AVRational ar = self->video_context->sample_aspect_ratio;
		if (ar.num == 0 || ar.den == 0 || ar.den == ar.num)
		{
			ar.num = self->video_stream_aspect_ratio.num;
			ar.den = self->video_stream_aspect_ratio.den;
		}
		if (ar.num != 0 && ar.den != 0)
		{
			result.aspect_ratio.width = ar.num;
			result.aspect_ratio.height = ar.den;
		}
		if (ar.num == 0 || ar.den == 0 || ar.den == ar.num)
		{
			result.display_dimensions.width = self->video_context->width;
			result.display_dimensions.height = self->video_context->height;
		}
		else
		{
			const int64_t width = (int64_t)self->video_context->width;
			const int64_t height = iw3_mul_div(width, (int64_t)ar.den * (int64_t)self->video_context->height,
			                                   (int64_t)ar.num * width);
			result.display_dimensions.width = (int32_t)width;
			result.display_dimensions.height = (int32_t)height;
		}
		result.render_dimensions.width = self->video_context->width;
		result.render_dimensions.height = self->video_context->height;
		result.format = self->video_context->pix_fmt;
		result.is_yuv = is_yuv_format(self->video_context->pix_fmt);
	}
	return result;
}

dd_orientation iw3_av_format_decoder_orientation(const iw3_av_format_decoder* self)
{
	if (self == NULL)
	{
		return DD_ORIENTATION_TOP_LEFT;
	}
	return (dd_orientation)sys_atomic_load_u32(&self->orientation);
}

double iw3_av_format_decoder_video_frame_rate(const iw3_av_format_decoder* self)
{
	if (self == NULL || self->format_context == NULL || self->video_stream_index < 0)
	{
		return 0.0;
	}
	const AVRational guessed = av_guess_frame_rate(self->format_context,
	                                               self->format_context->streams[self->video_stream_index], NULL);
	return (guessed.num > 0 && guessed.den > 0) ? av_q2d(guessed) : 0.0;
}

double iw3_av_format_decoder_video_average_frame_rate(const iw3_av_format_decoder* self)
{
	if (self == NULL || self->format_context == NULL || self->video_stream_index < 0)
	{
		return 0.0;
	}
	const AVRational average = self->format_context->streams[self->video_stream_index]->avg_frame_rate;
	return (average.num > 0 && average.den > 0) ? av_q2d(average) : 0.0;
}

iw3_audio_info iw3_av_format_decoder_audio_info(const iw3_av_format_decoder* self)
{
	iw3_audio_info result;
	iw3_audio_info_init(&result);
	if (self != NULL && self->audio_context != NULL)
	{
		result.channel_layout = iw3_av_copy_channel_layout(&self->audio_context->ch_layout);
		result.sample_rate = (uint32_t)self->audio_context->sample_rate;
		result.sample_fmt = iw3_av_from_sample_format(self->audio_context->sample_fmt);
	}
	return result;
}

double iw3_av_format_decoder_start_time(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->start_time : 0.0;
}

double iw3_av_format_decoder_end_time(const iw3_av_format_decoder* self)
{
	return self != NULL ? self->end_time : 0.0;
}

double iw3_av_format_decoder_to_video_seconds(const iw3_av_format_decoder* self, int64_t vt)
{
	if (self == NULL)
	{
		return 0.0;
	}
	const AVRational base = {self->video_base.num, self->video_base.den};
	return calc_duration_q(vt, base, self->video_start_time);
}

/* ---- Frame extraction & orientation -------------------------------------------------------------------------- */

void iw3_av_decoder_update_orientation(iw3_av_format_decoder* self, const AVFrame* frame)
{
	if (frame == NULL)
	{
		return;
	}
	const AVFrameSideData* side_data = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX);
	if (side_data != NULL)
	{
		sys_atomic_store_u32(&self->orientation, (uint32_t)calc_orientation_impl(
													 turn_from_display_matrix(side_data->data, side_data->size)));
	}
}

double iw3_av_decoder_field_period(const iw3_av_format_decoder* self, const AVFrame* frame, iw3_av_rational base)
{
	if (frame->duration > 0 && base.num > 0 && base.den > 0)
	{
		return (double)frame->duration * (double)base.num / (double)base.den / 2.0;
	}
	const double rate = iw3_av_format_decoder_video_average_frame_rate(self);
	if (rate > 0.0)
	{
		return 0.5 / rate;
	}
	return 0.5 / 25.0;
}

static bool scale_sequential_frame(iw3_av_format_decoder* self, iw3_image** dest_surface, ld_size max_dim,
                                   const iw3_av_frame* frame)
{
	if (self->scaler == NULL)
	{
		self->scaler = iw3_av_scaler_create();
		if (self->scaler == NULL)
		{
			return false;
		}
	}
	return iw3_av_scaler_scale_frame(self->scaler, frame->frm, dest_surface, max_dim, frame->time, frame->orientation,
	                                 self->video_stream_aspect_ratio, false, NULL, false);
}

static bool decode_frame(iw3_av_format_decoder* self, iw3_image** dest_surface, AVCodecContext* ctx,
                         const AVPacket* packet, ld_size max_dim)
{
	if (iw3_av_try_send_packet(ctx, packet) != 0)
	{
		return false;
	}

	AVFrame* frame = av_frame_alloc();
	if (frame == NULL)
	{
		return false;
	}

	if (avcodec_receive_frame(ctx, frame) != 0)
	{
		av_frame_free(&frame);
		return false;
	}

	const int64_t pts = iw3_av_pts_correction_guess(&self->pts_vid, frame->best_effort_timestamp, frame->pts,
	                                                frame->pkt_dts, frame->duration);
	double time = iw3_av_format_decoder_to_video_seconds(self, pts);
	if (frame->repeat_pict != 0)
	{
		time += 1.0 / 25.0;
	}

	if (self->scaler == NULL)
	{
		self->scaler = iw3_av_scaler_create();
		if (self->scaler == NULL)
		{
			av_frame_free(&frame);
			return false;
		}
	}

	const bool ok = iw3_av_scaler_scale_frame(self->scaler, frame, dest_surface, max_dim, time,
	                                          iw3_av_format_decoder_orientation(self), self->video_stream_aspect_ratio,
	                                          false, NULL, false);
	av_frame_free(&frame);
	return ok;
}

static void accept_nearest_frame(iw3_av_format_decoder* self, iw3_av_frame* frame, double wanted_time, double tolerance,
                                 iw3_av_nearest_frame_choice* choice, iw3_av_frame* best, iw3_av_frame* best_previous,
                                 iw3_av_frame* last)
{
	const int64_t pts = iw3_av_pts_correction_guess(&self->pts_vid, frame->frm->best_effort_timestamp, frame->frm->pts,
	                                                frame->frm->pkt_dts, frame->frm->duration);
	const double time = iw3_av_format_decoder_to_video_seconds(self, pts);
	frame->time = time;
	frame->orientation = iw3_av_format_decoder_orientation(self);

	if (time <= wanted_time || self->sequential_prev == NULL)
	{
		iw3_av_frame_release(self->sequential_prev);
		self->sequential_prev = iw3_av_frame_copy(frame);
	}
	if (time >= wanted_time)
	{
		iw3_av_frame_release(self->sequential_next);
		self->sequential_next = iw3_av_frame_copy(frame);
	}

	if (iw3_av_nearest_frame_choice_consider(choice, time, wanted_time, tolerance))
	{
		av_frame_unref(best->frm);
		av_frame_ref(best->frm, frame->frm);
		av_frame_unref(best_previous->frm);
		if (last->frm->data[0] != NULL)
		{
			av_frame_ref(best_previous->frm, last->frm);
		}
	}

	av_frame_unref(last->frm);
	av_frame_ref(last->frm, frame->frm);
}

static bool decode_nearest_frame(iw3_av_format_decoder* self, iw3_image** dest_surface, ld_size max_dim,
                                 double wanted_time, double tolerance, const iw3_cancel* abandon, uint32_t abandon_gen)
{
	if (!self->has_video || self->video_context == NULL)
	{
		return false;
	}
	AVCodecContext* ctx = self->video_context;

	if (self->scaler == NULL)
	{
		self->scaler = iw3_av_scaler_create();
		if (self->scaler == NULL)
		{
			return false;
		}
	}

	iw3_av_frame* best = iw3_av_frame_create();
	iw3_av_frame* best_previous = iw3_av_frame_create();
	iw3_av_frame* last = iw3_av_frame_create();
	iw3_av_frame* frame = iw3_av_frame_create();
	if (best == NULL || best_previous == NULL || last == NULL || frame == NULL)
	{
		iw3_av_frame_release(best);
		iw3_av_frame_release(best_previous);
		iw3_av_frame_release(last);
		iw3_av_frame_release(frame);
		return false;
	}

	iw3_av_nearest_frame_choice choice = iw3_av_nearest_frame_choice_make();
	enum
	{
		MAX_PACKETS = 8192
	};

	for (int32_t i = 0; i < MAX_PACKETS && !choice.reached && !iw3_app_is_closing(); ++i)
	{
		const iw3_av_packet* packet = iw3_av_format_decoder_read_packet(self);
		if (packet == NULL || packet->eof)
		{
			if (packet != NULL && packet->eof && iw3_should_drain_delayed_video_frames_at_eof(&choice))
			{
				if (iw3_av_try_send_packet(ctx, NULL) == 0)
				{
					while (!choice.reached && avcodec_receive_frame(ctx, frame->frm) == 0)
					{
						accept_nearest_frame(self, frame, wanted_time, tolerance, &choice, best, best_previous, last);
						av_frame_unref(frame->frm);
					}
					avcodec_flush_buffers(ctx);
				}
			}
			iw3_av_packet_release(packet);
			break;
		}

		if (packet->pkt->stream_index != self->video_stream_index)
		{
			iw3_av_packet_release(packet);
			continue;
		}

		const int32_t sent = iw3_av_try_send_packet(ctx, packet->pkt);
		iw3_av_packet_release(packet);
		if (sent != 0)
		{
			continue;
		}

		while (!choice.reached && avcodec_receive_frame(ctx, frame->frm) == 0)
		{
			accept_nearest_frame(self, frame, wanted_time, tolerance, &choice, best, best_previous, last);
			av_frame_unref(frame->frm);
		}

		if (choice.found && abandon != NULL && iw3_cancelled(abandon, abandon_gen))
		{
			break;
		}
	}

	bool ok = false;
	if (choice.found)
	{
		const AVFrame* previous = best_previous->frm->data[0] != NULL ? best_previous->frm : NULL;
		const bool second_field = av_is_interlaced(best->frm) &&
		                          (wanted_time - choice.best_time) >=
		                              iw3_av_decoder_field_period(self, best->frm, self->video_base) / 2.0;

		ok = iw3_av_scaler_scale_frame(self->scaler, best->frm, dest_surface, max_dim, choice.best_time,
		                               iw3_av_format_decoder_orientation(self), self->video_stream_aspect_ratio, false,
		                               previous, second_field);
	}

	iw3_av_frame_release(best);
	iw3_av_frame_release(best_previous);
	iw3_av_frame_release(last);
	iw3_av_frame_release(frame);
	return ok;
}

bool iw3_av_format_decoder_extract_seek_frame(iw3_av_format_decoder* self, iw3_image** dest_surface, ld_size max_dim,
                                              double pos_numerator, double pos_denominator, const iw3_cancel* abandon,
                                              uint32_t abandon_gen)
{
	if (self == NULL || !self->has_video || self->video_context == NULL)
	{
		return false;
	}

	const double start = self->start_time;
	const double len = self->end_time - start;
	const double x = iw3_clamp_f64(pos_numerator, 0.0, pos_denominator);
	const double denom = pos_denominator > 1.0 ? pos_denominator : 1.0;
	const double wanted_time = start + floor(x * len / denom);

	iw3_av_format_decoder_seek(self, wanted_time);
	avcodec_flush_buffers(self->video_context);
	iw3_av_pts_correction_clear(&self->pts_vid);

	return decode_nearest_frame(self, dest_surface, max_dim, wanted_time, 0.0, abandon, abandon_gen);
}

bool iw3_av_format_decoder_extract_thumbnail(iw3_av_format_decoder* self, iw3_image** dest_surface, ld_size max_dim,
                                             double pos_numerator, double pos_denominator, bool exact_frame,
                                             double tolerance_fraction, const iw3_cancel* abandon, uint32_t abandon_gen)
{
	if (self == NULL || !self->has_video || self->video_context == NULL)
	{
		return false;
	}

	bool success = false;
	const double duration = self->end_time - self->start_time;
	const double time_wanted = duration * pos_numerator / pos_denominator;

	if (duration > 0.0)
	{
		bool seek_success = iw3_av_format_decoder_seek(self, time_wanted);
		if (seek_success)
		{
			avcodec_flush_buffers(self->video_context);
			iw3_av_pts_correction_clear(&self->pts_vid);
		}
		else
		{
			seek_success = time_wanted <= 2.0;
		}

		if (seek_success)
		{
			if (exact_frame)
			{
				const double tol = duration * (tolerance_fraction > 0.0 ? tolerance_fraction : 0.0);
				success = decode_nearest_frame(self, dest_surface, max_dim, time_wanted, tol, abandon, abandon_gen);
			}
			else
			{
				for (int32_t i = 0; i < 1024 && !success && !iw3_app_is_closing(); ++i)
				{
					const iw3_av_packet* packet = iw3_av_format_decoder_read_packet(self);
					if (packet == NULL || packet->eof)
					{
						if (packet != NULL && packet->eof)
						{
							success = decode_frame(self, dest_surface, self->video_context, NULL, max_dim);
							avcodec_flush_buffers(self->video_context);
						}
						iw3_av_packet_release(packet);
						break;
					}
					if (packet->pkt->stream_index == self->video_stream_index)
					{
						success = decode_frame(self, dest_surface, self->video_context, packet->pkt, max_dim);
					}
					iw3_av_packet_release(packet);
				}
			}
		}
	}

	return success;
}

bool iw3_av_format_decoder_extract_frame_at(iw3_av_format_decoder* self, iw3_image** dest_surface, ld_size max_dim,
                                            double wanted_time, double tolerance_seconds, const iw3_cancel* abandon,
                                            uint32_t abandon_gen)
{
	if (self == NULL || !self->has_video || self->video_context == NULL)
	{
		return false;
	}

	const double start = self->start_time;
	const double max_end = self->end_time > start ? self->end_time : start;
	const double target = iw3_clamp_f64(wanted_time, start, max_end);

	if (self->sequential_prev != NULL && fabs(self->sequential_prev->time - target) <= tolerance_seconds)
	{
		self->sequential_time = self->sequential_prev->time;
		return scale_sequential_frame(self, dest_surface, max_dim, self->sequential_prev);
	}

	if (self->sequential_next != NULL && fabs(self->sequential_next->time - target) <= tolerance_seconds)
	{
		self->sequential_time = self->sequential_next->time;
		return scale_sequential_frame(self, dest_surface, max_dim, self->sequential_next);
	}

	if (self->sequential_prev != NULL && self->sequential_next != NULL && self->sequential_prev->time <= target &&
	    target <= self->sequential_next->time)
	{
		const iw3_av_frame* nearest = fabs(self->sequential_prev->time - target) <=
		                                      fabs(self->sequential_next->time - target)
		                                  ? self->sequential_prev
		                                  : self->sequential_next;
		self->sequential_time = nearest->time;
		return scale_sequential_frame(self, dest_surface, max_dim, nearest);
	}

	if (self->sequential_prev != NULL && target < self->sequential_prev->time)
	{
		clear_sequential_frame_bracket(self);
	}
	else if (self->sequential_next != NULL && target > self->sequential_next->time)
	{
		iw3_av_frame_release(self->sequential_prev);
		self->sequential_prev = self->sequential_next;
		self->sequential_next = NULL;
		self->sequential_time = self->sequential_prev->time;
	}

	static const double max_forward_walk_seconds = 3.0;
	if (self->eof || self->sequential_time < 0.0 || target < self->sequential_time ||
	    target > self->sequential_time + max_forward_walk_seconds)
	{
		if (!iw3_av_format_decoder_seek(self, target) && target > start + 2.0)
		{
			return false;
		}
		avcodec_flush_buffers(self->video_context);
		iw3_av_pts_correction_clear(&self->pts_vid);
		clear_sequential_frame_bracket(self);
	}

	iw3_image* decoded = NULL;
	const double tol = tolerance_seconds > 0.0 ? tolerance_seconds : 0.0;
	if (!decode_nearest_frame(self, &decoded, max_dim, target, tol, abandon, abandon_gen))
	{
		if (self->eof && self->sequential_prev != NULL && self->sequential_prev->time <= target)
		{
			self->sequential_time = self->sequential_prev->time;
			return scale_sequential_frame(self, dest_surface, max_dim, self->sequential_prev);
		}
		self->sequential_time = -1.0;
		return false;
	}

	const double decoded_time = (double)decoded->timestamp / 1000000.0;
	if (self->sequential_prev != NULL &&
	    iw3_should_use_kept_sequential_frame(self->sequential_prev->time, decoded_time, target))
	{
		iw3_image_release(decoded);
		self->sequential_time = self->sequential_prev->time;
		return scale_sequential_frame(self, dest_surface, max_dim, self->sequential_prev);
	}

	self->sequential_time = decoded_time;
	iw3_image_release(*dest_surface);
	*dest_surface = decoded;
	return true;
}

/* ---- Audio peaks & PCM extraction ---------------------------------------------------------------------------- */

static double read_audio_sample(const uint8_t* base, enum AVSampleFormat packed, int32_t index)
{
	if (packed == AV_SAMPLE_FMT_U8)
	{
		return ((int32_t)base[index] - 128) / 128.0;
	}
	if (packed == AV_SAMPLE_FMT_S16)
	{
		int16_t v;
		memcpy(&v, base + (size_t)index * sizeof(int16_t), sizeof v);
		return (double)v / 32768.0;
	}
	if (packed == AV_SAMPLE_FMT_S32)
	{
		int32_t v;
		memcpy(&v, base + (size_t)index * sizeof(int32_t), sizeof v);
		return (double)v / 2147483648.0;
	}
	if (packed == AV_SAMPLE_FMT_FLT)
	{
		float v;
		memcpy(&v, base + (size_t)index * sizeof(float), sizeof v);
		return (double)v;
	}
	if (packed == AV_SAMPLE_FMT_DBL)
	{
		double v;
		memcpy(&v, base + (size_t)index * sizeof(double), sizeof v);
		return v;
	}
	return 0.0;
}

iw3_audio_info iw3_av_frame_audio_info(const AVFrame* frame, const iw3_audio_info* fallback)
{
	iw3_audio_info result;
	iw3_audio_info_init(&result);
	result.channel_layout = av_channel_layout_check(&frame->ch_layout)
	                            ? iw3_av_copy_channel_layout(&frame->ch_layout)
	                            : iw3_channel_layout_retain(fallback->channel_layout);
	result.sample_fmt = frame->format < 0 ? fallback->sample_fmt
	                                      : iw3_av_from_sample_format((enum AVSampleFormat)frame->format);
	result.sample_rate = frame->sample_rate == 0 ? fallback->sample_rate : (uint32_t)frame->sample_rate;
	return result;
}

static void accumulate_audio_peaks(const AVFrame* frame, iw3_array* peaks, double samples_per_bucket,
                                   int64_t* sample_index)
{
	const int32_t samples = frame->nb_samples;
	if (samples <= 0 || peaks->count == 0 || samples_per_bucket <= 0.0)
	{
		return;
	}

	const enum AVSampleFormat fmt = (enum AVSampleFormat)frame->format;
	const enum AVSampleFormat packed = av_get_packed_sample_fmt(fmt);
	const int32_t channels = frame->ch_layout.nb_channels > 1 ? frame->ch_layout.nb_channels : 1;
	const uint8_t* base = frame->extended_data != NULL ? frame->extended_data[0] : frame->data[0];
	const int32_t stride = av_sample_fmt_is_planar(fmt) ? 1 : channels;

	if (base != NULL)
	{
		for (int32_t i = 0; i < samples; ++i)
		{
			const size_t bucket = (size_t)((double)(*sample_index + i) / samples_per_bucket);
			if (bucket >= peaks->count)
			{
				break;
			}
			const double level = iw3_clamp_f64(fabs(read_audio_sample(base, packed, i * stride)), 0.0, 1.0);
			const uint8_t val = (uint8_t)llround(level * 255.0);
			uint8_t* slot = (uint8_t*)iw3_array_at(peaks, bucket);
			if (val > *slot)
			{
				*slot = val;
			}
		}
	}

	*sample_index += samples;
}

void iw3_av_format_decoder_extract_audio_peaks(iw3_av_format_decoder* self, int32_t buckets, const iw3_cancel* abandon,
                                               uint32_t abandon_gen, iw3_array* out_peaks)
{
	if (out_peaks == NULL)
	{
		return;
	}
	iw3_array_clear(out_peaks);

	if (self == NULL || !self->has_audio || self->audio_context == NULL || buckets <= 0)
	{
		return;
	}

	const double duration = self->end_time - self->start_time;
	const int32_t sample_rate = self->audio_context->sample_rate;
	if (duration <= 0.0 || sample_rate <= 0)
	{
		return;
	}

	if (iw3_array_reserve(out_peaks, (size_t)buckets) != DD_OK)
	{
		return;
	}
	out_peaks->count = (size_t)buckets;
	memset(out_peaks->p, 0, (size_t)buckets);

	const double raw_spb = duration * (double)sample_rate / (double)buckets;
	const double samples_per_bucket = raw_spb > 1.0 ? raw_spb : 1.0;
	int64_t sample_index = 0;

	self->io_abandon = abandon;
	self->io_abandon_gen = abandon_gen;

	AVStream* vid_stream = (self->format_context != NULL && self->video_stream_index >= 0)
	                           ? self->format_context->streams[self->video_stream_index]
	                           : NULL;
	const enum AVDiscard prev_discard = vid_stream != NULL ? vid_stream->discard : AVDISCARD_NONE;
	if (vid_stream != NULL)
	{
		vid_stream->discard = AVDISCARD_ALL;
	}

	AVFrame* frm = av_frame_alloc();
	if (frm != NULL)
	{
		for (;;)
		{
			if (iw3_app_is_closing() || (abandon != NULL && iw3_cancelled(abandon, abandon_gen)))
			{
				iw3_array_clear(out_peaks);
				break;
			}

			const iw3_av_packet* packet = iw3_av_format_decoder_read_packet(self);
			if (packet == NULL || packet->eof)
			{
				int32_t status = iw3_av_try_send_packet(self->audio_context, NULL);
				if (status == AVERROR(EAGAIN))
				{
					while ((status = avcodec_receive_frame(self->audio_context, frm)) == 0)
					{
						accumulate_audio_peaks(frm, out_peaks, samples_per_bucket, &sample_index);
						av_frame_unref(frm);
					}
					status = iw3_av_try_send_packet(self->audio_context, NULL);
				}
				if (status < 0 && status != AVERROR_EOF)
				{
					iw3_log_once(iw3_cs("extract_audio_peaks"), iw3_cs("Cannot drain waveform decoder"));
				}
				else
				{
					while ((status = avcodec_receive_frame(self->audio_context, frm)) == 0)
					{
						accumulate_audio_peaks(frm, out_peaks, samples_per_bucket, &sample_index);
						av_frame_unref(frm);
					}
					if (status != AVERROR(EAGAIN) && status != AVERROR_EOF)
					{
						iw3_log_once(iw3_cs("extract_audio_peaks"), iw3_cs("Cannot decode waveform samples"));
					}
				}
				iw3_av_packet_release(packet);
				break;
			}

			if (packet->pkt->stream_index != self->audio_stream_index)
			{
				iw3_av_packet_release(packet);
				continue;
			}

			int32_t status = iw3_av_try_send_packet(self->audio_context, packet->pkt);
			if (status == AVERROR(EAGAIN))
			{
				while (avcodec_receive_frame(self->audio_context, frm) == 0)
				{
					accumulate_audio_peaks(frm, out_peaks, samples_per_bucket, &sample_index);
					av_frame_unref(frm);
				}
				status = iw3_av_try_send_packet(self->audio_context, packet->pkt);
			}
			iw3_av_packet_release(packet);

			if (status < 0)
			{
				iw3_log_once(iw3_cs("extract_audio_peaks"), iw3_cs("Cannot submit waveform packet"));
				continue;
			}

			int32_t rstat = 0;
			while ((rstat = avcodec_receive_frame(self->audio_context, frm)) == 0)
			{
				accumulate_audio_peaks(frm, out_peaks, samples_per_bucket, &sample_index);
				av_frame_unref(frm);
			}
			if (rstat != AVERROR(EAGAIN) && rstat != AVERROR_EOF)
			{
				iw3_log_once(iw3_cs("extract_audio_peaks"), iw3_cs("Cannot decode waveform samples"));
			}
		}
		av_frame_free(&frm);
	}

	if (vid_stream != NULL)
	{
		vid_stream->discard = prev_discard;
	}
	self->io_abandon = NULL;
	self->io_abandon_gen = 0;
}

void iw3_av_format_decoder_extract_audio_pcm(iw3_av_format_decoder* self, int32_t sample_rate, double max_seconds,
                                             const iw3_cancel* abandon, uint32_t abandon_gen, iw3_array* out_pcm)
{
	iw3_av_format_decoder_extract_audio_pcm_range(self, sample_rate, 0.0, max_seconds, abandon, abandon_gen, out_pcm);
}

typedef struct iw3_pcm_extract_ctx
{
	SwrContext* swr;
	iw3_audio_info stream_format;
	iw3_audio_info input_format;
	const iw3_channel_layout* out_layout;
	int32_t sample_rate;
	double wanted_start;
	size_t wanted_frames;
	iw3_array* result;
	iw3_array converted;
	bool finished;
	bool failed;
	bool has_next_dest;
	int64_t next_dest_frame;
} iw3_pcm_extract_ctx;

enum
{
	IW3_PCM_CHANNELS = 2
};

static int32_t pcm_drain_frame(iw3_pcm_extract_ctx* ctx, const AVFrame* frame, double frame_time)
{
	if (ctx->swr == NULL)
	{
		return 0;
	}
	const int32_t capacity = swr_get_out_samples(ctx->swr, frame != NULL ? frame->nb_samples : 0);
	if (capacity < 0)
	{
		ctx->failed = true;
		ctx->finished = true;
		return 0;
	}
	if (capacity == 0)
	{
		return 0;
	}

	const size_t needed = (size_t)capacity * IW3_PCM_CHANNELS;
	if (iw3_array_reserve(&ctx->converted, needed) != DD_OK)
	{
		ctx->failed = true;
		ctx->finished = true;
		return 0;
	}
	ctx->converted.count = needed;

	uint8_t* out_ptr = ctx->converted.p;
	const uint8_t* const* in_ptr = frame != NULL ? (const uint8_t* const*)frame->extended_data : NULL;
	const double delayed_frames = frame != NULL
	                                  ? (double)swr_get_delay(ctx->swr, (int64_t)ctx->input_format.sample_rate *
	                                                                        ctx->sample_rate) /
	                                        (double)ctx->input_format.sample_rate
	                                  : 0.0;
	const int32_t produced = swr_convert(ctx->swr, &out_ptr, capacity, in_ptr, frame != NULL ? frame->nb_samples : 0);
	if (produced < 0)
	{
		ctx->failed = true;
		ctx->finished = true;
		return 0;
	}
	if (produced == 0)
	{
		return 0;
	}

	static const double placement_limit = 1.0e15;
	const int64_t source_frames = (int64_t)produced;
	const double offset_frames = (frame_time - ctx->wanted_start) * (double)ctx->sample_rate - delayed_frames;
	const int64_t timestamp_frame = isfinite(offset_frames)
	                                    ? (int64_t)llround(
											  iw3_clamp_f64(offset_frames, -placement_limit, placement_limit))
	                                    : 0;

	int64_t destination_frame = (ctx->has_next_dest && ctx->next_dest_frame > timestamp_frame) ? ctx->next_dest_frame
	                                                                                           : timestamp_frame;
	const int64_t output_end = destination_frame + source_frames;
	int64_t source_frame = 0;

	if (destination_frame < 0)
	{
		source_frame = source_frames < -destination_frame ? source_frames : -destination_frame;
		destination_frame = 0;
	}

	const int64_t room_raw = (int64_t)ctx->wanted_frames - destination_frame;
	const int64_t room = room_raw > 0 ? room_raw : 0;
	const int64_t avail = source_frames - source_frame;
	const int64_t take = avail < room ? avail : room;
	if (take > 0)
	{
		memcpy(ctx->result->p + (size_t)destination_frame * IW3_PCM_CHANNELS * sizeof(int16_t),
		       ctx->converted.p + (size_t)source_frame * IW3_PCM_CHANNELS * sizeof(int16_t),
		       (size_t)take * IW3_PCM_CHANNELS * sizeof(int16_t));
	}

	ctx->has_next_dest = true;
	ctx->next_dest_frame = output_end;
	if (destination_frame >= (int64_t)ctx->wanted_frames || destination_frame + take >= (int64_t)ctx->wanted_frames)
	{
		ctx->finished = true;
	}
	return produced;
}

static void pcm_drain_tail(iw3_pcm_extract_ctx* ctx)
{
	while (!ctx->finished && ctx->swr != NULL)
	{
		const double next_time = ctx->wanted_start +
		                         (double)(ctx->has_next_dest ? ctx->next_dest_frame : 0) / (double)ctx->sample_rate;
		if (pcm_drain_frame(ctx, NULL, next_time) == 0)
		{
			break;
		}
	}
}

static void pcm_receive_frames(iw3_av_format_decoder* self, iw3_pcm_extract_ctx* ctx, AVFrame* frm)
{
	int32_t status = AVERROR(EAGAIN);
	while (!ctx->finished && (status = avcodec_receive_frame(self->audio_context, frm)) == 0)
	{
		iw3_audio_info format = iw3_av_frame_audio_info(frm, &ctx->stream_format);
		if (ctx->swr == NULL || !iw3_audio_info_eq(&format, &ctx->input_format))
		{
			pcm_drain_tail(ctx);
			if (ctx->finished)
			{
				iw3_audio_info_free(&format);
				break;
			}
			swr_free(&ctx->swr);
			if (format.channel_layout == NULL || format.sample_rate == 0 ||
			    swr_alloc_set_opts2(&ctx->swr, iw3_channel_layout_handle(ctx->out_layout), AV_SAMPLE_FMT_S16,
			                        ctx->sample_rate, iw3_channel_layout_handle(format.channel_layout),
			                        iw3_av_to_sample_format(format.sample_fmt), (int32_t)format.sample_rate, 0,
			                        NULL) < 0 ||
			    ctx->swr == NULL || swr_init(ctx->swr) < 0)
			{
				ctx->failed = true;
				ctx->finished = true;
				iw3_audio_info_free(&format);
				break;
			}
			iw3_audio_info_free(&ctx->input_format);
			ctx->input_format = format;
		}
		else
		{
			iw3_audio_info_free(&format);
		}

		const int64_t pts = iw3_av_pts_correction_guess(&self->pts_aud, frm->best_effort_timestamp, frm->pts,
		                                                frm->pkt_dts, frm->duration);
		const AVRational audio_tb = {self->audio_base.num, self->audio_base.den};
		const double frame_time = calc_duration_q(pts, audio_tb, self->audio_start_time);
		pcm_drain_frame(ctx, frm, frame_time);
		av_frame_unref(frm);
	}

	if (!ctx->finished && status != AVERROR(EAGAIN) && status != AVERROR_EOF)
	{
		iw3_log_once(iw3_cs("extract_audio_pcm_range"), iw3_cs("Cannot decode PCM samples"));
	}
}

void iw3_av_format_decoder_extract_audio_pcm_range(iw3_av_format_decoder* self, int32_t sample_rate,
                                                   double start_seconds, double duration_seconds,
                                                   const iw3_cancel* abandon, uint32_t abandon_gen, iw3_array* out_pcm)
{
	if (out_pcm == NULL)
	{
		return;
	}
	iw3_array_clear(out_pcm);

	static const double max_range_seconds = 60.0;
	enum
	{
		MAX_SAMPLE_RATE = 384000
	};
	const double max_timestamp_seconds = (double)INT64_MAX / (double)AV_TIME_BASE;

	if (self == NULL || !self->has_audio || self->audio_context == NULL || sample_rate <= 0 ||
	    sample_rate > MAX_SAMPLE_RATE || !isfinite(start_seconds) || !isfinite(duration_seconds) ||
	    start_seconds < 0.0 || duration_seconds <= 0.0 || duration_seconds > max_range_seconds ||
	    start_seconds > max_timestamp_seconds - duration_seconds)
	{
		return;
	}

	const iw3_channel_layout* layout = iw3_av_get_def_channel_layout(IW3_PCM_CHANNELS);
	if (layout == NULL)
	{
		return;
	}

	const double wanted_start = start_seconds > 0.0 ? start_seconds : 0.0;
	const double wanted_frames_double = ceil(duration_seconds * (double)sample_rate);
	if (wanted_frames_double > (double)(SIZE_MAX / IW3_PCM_CHANNELS))
	{
		iw3_channel_layout_release(layout);
		return;
	}

	const size_t wanted_frames = (size_t)wanted_frames_double;
	if (iw3_array_reserve(out_pcm, wanted_frames * IW3_PCM_CHANNELS) != DD_OK)
	{
		iw3_channel_layout_release(layout);
		return;
	}
	out_pcm->count = wanted_frames * IW3_PCM_CHANNELS;
	memset(out_pcm->p, 0, out_pcm->count * sizeof(int16_t));

	iw3_pcm_extract_ctx ctx;
	memset(&ctx, 0, sizeof ctx);
	ctx.stream_format = iw3_av_format_decoder_audio_info(self);
	iw3_audio_info_init(&ctx.input_format);
	ctx.out_layout = layout;
	ctx.sample_rate = sample_rate;
	ctx.wanted_start = wanted_start;
	ctx.wanted_frames = wanted_frames;
	ctx.result = out_pcm;
	iw3_array_init(&ctx.converted, sizeof(int16_t));

	self->io_abandon = abandon;
	self->io_abandon_gen = abandon_gen;

	iw3_av_format_decoder_seek(self, wanted_start);
	avcodec_flush_buffers(self->audio_context);
	iw3_av_pts_correction_clear(&self->pts_aud);

	AVStream* vid_stream = (self->format_context != NULL && self->video_stream_index >= 0)
	                           ? self->format_context->streams[self->video_stream_index]
	                           : NULL;
	const enum AVDiscard prev_discard = vid_stream != NULL ? vid_stream->discard : AVDISCARD_NONE;
	if (vid_stream != NULL)
	{
		vid_stream->discard = AVDISCARD_ALL;
	}

	AVFrame* frm = av_frame_alloc();
	if (frm == NULL)
	{
		ctx.failed = true;
	}

	while (!ctx.finished && frm != NULL)
	{
		if (iw3_app_is_closing() || (abandon != NULL && iw3_cancelled(abandon, abandon_gen)))
		{
			ctx.failed = true;
			break;
		}

		const iw3_av_packet* packet = iw3_av_format_decoder_read_packet(self);
		if (packet == NULL || packet->eof)
		{
			iw3_av_packet_release(packet);
			break;
		}

		if (packet->pkt->stream_index != self->audio_stream_index)
		{
			iw3_av_packet_release(packet);
			continue;
		}

		int32_t status = iw3_av_try_send_packet(self->audio_context, packet->pkt);
		if (status == AVERROR(EAGAIN))
		{
			pcm_receive_frames(self, &ctx, frm);
			if (ctx.finished)
			{
				iw3_av_packet_release(packet);
				break;
			}
			status = iw3_av_try_send_packet(self->audio_context, packet->pkt);
		}
		iw3_av_packet_release(packet);

		if (status < 0)
		{
			iw3_log_once(iw3_cs("extract_audio_pcm_range"), iw3_cs("Cannot submit PCM packet"));
			continue;
		}

		pcm_receive_frames(self, &ctx, frm);
	}

	if (!ctx.finished && !ctx.failed && frm != NULL)
	{
		int32_t status = iw3_av_try_send_packet(self->audio_context, NULL);
		if (status == AVERROR(EAGAIN))
		{
			pcm_receive_frames(self, &ctx, frm);
			status = iw3_av_try_send_packet(self->audio_context, NULL);
		}
		if (status < 0 && status != AVERROR_EOF)
		{
			iw3_log_once(iw3_cs("extract_audio_pcm_range"), iw3_cs("Cannot drain PCM decoder"));
		}
		pcm_receive_frames(self, &ctx, frm);
		pcm_drain_tail(&ctx);
	}

	if (ctx.failed)
	{
		iw3_array_clear(out_pcm);
	}

	av_frame_free(&frm);
	if (vid_stream != NULL)
	{
		vid_stream->discard = prev_discard;
	}
	self->io_abandon = NULL;
	self->io_abandon_gen = 0;

	swr_free(&ctx.swr);
	iw3_array_free(&ctx.converted);
	iw3_audio_info_free(&ctx.stream_format);
	iw3_audio_info_free(&ctx.input_format);
	iw3_channel_layout_release(layout);
}

struct iw3_file_load_result iw3_av_format_decoder_render_frame(const iw3_av_format_decoder* self_const,
                                                               const iw3_av_frame* frame_in)
{
	iw3_av_format_decoder* self = (iw3_av_format_decoder*)(uintptr_t)self_const;
	struct iw3_file_load_result result;
	memset(&result, 0, sizeof result);

	if (self == NULL || self->video_context == NULL || frame_in == NULL)
	{
		return result;
	}

	if (self->scaler == NULL)
	{
		self->scaler = iw3_av_scaler_create();
		if (self->scaler == NULL)
		{
			return result;
		}
	}

	iw3_image* s = NULL;
	if (iw3_av_scaler_scale_av_frame(self->scaler, frame_in, &s) && s != NULL)
	{
		result.s = s;
		result.success = s->pixels.width > 0 && s->pixels.height > 0;
	}
	else
	{
		iw3_image_release(s);
	}
	return result;
}

/* ==============================================================================================================
 * ImageWalker 3.0 Media API (Media.cpp, MediaDecode.cpp, FfmpegInput.h)
 * ============================================================================================================== */

enum
{
	IW3_MEDIA_MAX_VIDEO_PIXELS = 36 * 1024 * 1024,
	IW3_MEDIA_STREAM_LIMIT = 64
};

static const int64_t IW3_MEDIA_MAXIMUM_TIME = INT64_C(100) * 366 * 24 * 3600 * IW3_TICKS_PER_SECOND;
static const int64_t IW3_MEDIA_SUBTITLE_FALLBACK = 5 * (int64_t)IW3_TICKS_PER_SECOND;

void iw3_media_info_init(iw3_media_info* info)
{
	memset(info, 0, sizeof(*info));
	iw3_array_init(&info->streams, sizeof(iw3_media_stream_info));
}

void iw3_media_info_free(iw3_media_info* info)
{
	if (info == NULL)
	{
		return;
	}
	iw3_array_free(&info->streams);
	memset(info, 0, sizeof(*info));
}

dd_status iw3_media_info_copy(iw3_media_info* dst, const iw3_media_info* src)
{
	if (dst->streams.stride == 0)
	{
		iw3_array_init(&dst->streams, sizeof(iw3_media_stream_info));
	}
	const dd_status st = iw3_array_copy(&dst->streams, &src->streams);
	if (st == DD_OK)
	{
		dst->duration = src->duration;
		dst->width = src->width;
		dst->height = src->height;
		dst->frame_rate = src->frame_rate;
		dst->codec = src->codec;
		memcpy(dst->error, src->error, sizeof(dst->error));
		dst->has_duration = src->has_duration;
		dst->has_video = src->has_video;
		dst->has_audio = src->has_audio;
	}
	return st;
}

void iw3_media_video_frame_init(iw3_media_video_frame* frame)
{
	memset(frame, 0, sizeof(*frame));
}

void iw3_media_video_frame_free(iw3_media_video_frame* frame)
{
	if (frame == NULL)
	{
		return;
	}
	iw3_image_release(frame->picture);
	memset(frame, 0, sizeof(*frame));
}

void iw3_media_audio_block_init(iw3_media_audio_block* block)
{
	memset(block, 0, sizeof(*block));
	iw3_array_init(&block->samples, sizeof(uint8_t));
}

void iw3_media_audio_block_free(iw3_media_audio_block* block)
{
	if (block == NULL)
	{
		return;
	}
	iw3_array_free(&block->samples);
	memset(block, 0, sizeof(*block));
}

bool iw3_media_is_media(iw3_item_kind kind)
{
	return kind == IW3_ITEM_VIDEO || kind == IW3_ITEM_AUDIO;
}

dd_string iw3_media_duration_text(int64_t ticks, dd_slice_u8 out)
{
	const int64_t seconds = (ticks > 0 ? ticks : 0) / IW3_TICKS_PER_SECOND;
	char buf[32];
	if (seconds >= 3600)
	{
		snprintf(buf, sizeof(buf), "%" PRId64 ":%02" PRId64 ":%02" PRId64, seconds / 3600, (seconds / 60) % 60,
		         seconds % 60);
	}
	else
	{
		snprintf(buf, sizeof(buf), "%" PRId64 ":%02" PRId64, seconds / 60, seconds % 60);
	}
	return iw3_text_copy(out, iw3_cs(buf));
}

double iw3_media_frame_rate(uint32_t numerator, uint32_t denominator)
{
	if (numerator == 0u || denominator == 0u)
	{
		return 0.0;
	}
	const double result = (double)numerator / (double)denominator;
	return (result >= 0.001 && result <= 1000.0) ? result : 0.0;
}

/* ---- FfmpegInput for MediaDecode ----------------------------------------------------------------------------- */

typedef struct media_ffmpeg_input
{
	sys_file owned_file;
	bool has_owned_file;
	iw3_rendered_audio_stream* rendered;
	dd_file_reader reader;
	int64_t offset;
	const iw3_cancel* cancel;
	uint32_t gen;
	AVIOContext* buffer;
	AVFormatContext* format;
} media_ffmpeg_input;

static bool media_input_stopped(const media_ffmpeg_input* self)
{
	return iw3_app_is_closing() || (self->cancel != NULL && iw3_cancelled(self->cancel, self->gen));
}

static int media_io_read(void* opaque, uint8_t* bytes, int size)
{
	media_ffmpeg_input* self = (media_ffmpeg_input*)opaque;
	if (media_input_stopped(self))
	{
		return AVERROR_EXIT;
	}
	const uint64_t uend = self->reader.size != NULL ? self->reader.size(self->reader.ctx) : 0u;
	if (uend > (uint64_t)INT64_MAX)
	{
		return AVERROR(EIO);
	}
	const int64_t end = (int64_t)uend;
	if (self->offset >= end)
	{
		return AVERROR_EOF;
	}
	const int64_t rem = end - self->offset;
	const int n = (int)(size < rem ? size : rem);
	size_t got = 0;
	if (self->reader.read_at(self->reader.ctx, (uint64_t)self->offset, dd_slice_of(bytes, (size_t)n), &got) != DD_OK ||
	    got == 0)
	{
		return AVERROR(EIO);
	}
	self->offset += (int64_t)got;
	return (int)got;
}

static int64_t media_io_seek(void* opaque, int64_t position, int whence)
{
	media_ffmpeg_input* self = (media_ffmpeg_input*)opaque;
	if (media_input_stopped(self))
	{
		return AVERROR_EXIT;
	}
	const int origin = whence & ~AVSEEK_FORCE;
	const uint64_t uend = self->reader.size != NULL ? self->reader.size(self->reader.ctx) : 0u;
	const int64_t end = uend <= (uint64_t)INT64_MAX ? (int64_t)uend : -1;
	if (origin == AVSEEK_SIZE)
	{
		return end;
	}
	int64_t base = -1;
	if (origin == SEEK_SET)
	{
		base = 0;
	}
	else if (origin == SEEK_CUR)
	{
		base = self->offset;
	}
	else if (origin == SEEK_END)
	{
		base = end;
	}
	if (base < 0 || position < -base || position > INT64_MAX - base)
	{
		return AVERROR(EINVAL);
	}
	self->offset = base + position;
	return self->offset;
}

static int media_io_interrupt(void* ctx)
{
	return media_input_stopped((const media_ffmpeg_input*)ctx) ? 1 : 0;
}

static int media_io_open_forbidden(AVFormatContext* s, AVIOContext** pb, const char* url, int flags, AVDictionary** opt)
{
	(void)s;
	(void)pb;
	(void)url;
	(void)flags;
	(void)opt;
	return AVERROR(EACCES);
}

static void media_ffmpeg_input_close(media_ffmpeg_input* self)
{
	if (self->format != NULL)
	{
		avformat_close_input(&self->format);
	}
	if (self->buffer != NULL)
	{
		av_freep(&self->buffer->buffer);
		avio_context_free(&self->buffer);
	}
	if (self->rendered != NULL)
	{
		iw3_rendered_audio_stream_destroy(self->rendered);
		self->rendered = NULL;
	}
	if (self->has_owned_file)
	{
		sys_file_close(&self->owned_file);
		self->has_owned_file = false;
	}
}

static int media_ffmpeg_input_open(media_ffmpeg_input* self, dd_string path, const iw3_cancel* cancel, uint32_t gen)
{
	memset(self, 0, sizeof(*self));
	self->cancel = cancel;
	self->gen = gen;
	if (media_input_stopped(self))
	{
		return AVERROR_EXIT;
	}

	self->rendered = iw3_retro_rendered_stream(path, cancel, gen);
	if (self->rendered != NULL)
	{
		self->reader = iw3_rendered_audio_stream_reader(self->rendered);
	}
	else
	{
		sys_open_mode mode;
		memset(&mode, 0, sizeof(mode));
		mode.access = SYS_ACCESS_READ;
		mode.disposition = SYS_OPEN_EXISTING;
		mode.share = SYS_SHARE_ALL;
		if (sys_file_open(path, mode, &self->owned_file, NULL) != DD_OK)
		{
			return AVERROR(EIO);
		}
		self->has_owned_file = true;
		self->reader = sys_file_reader(&self->owned_file);
	}

	const uint64_t sz = self->reader.size != NULL ? self->reader.size(self->reader.ctx) : 0u;
	if (sz == 0u || sz > (uint64_t)INT64_MAX)
	{
		return AVERROR(EIO);
	}

	const int buf_size = self->rendered != NULL ? (int)IW3_RENDERED_AUDIO_MAX_READ_BYTES : (128 * 1024);
	uint8_t* io_buf = (uint8_t*)av_malloc((size_t)buf_size);
	self->format = avformat_alloc_context();
	self->buffer = io_buf != NULL ? avio_alloc_context(io_buf, buf_size, 0, self, media_io_read, NULL, media_io_seek)
	                              : NULL;
	if (self->buffer == NULL || self->format == NULL)
	{
		if (self->buffer == NULL)
		{
			av_free(io_buf);
		}
		return AVERROR(ENOMEM);
	}

	self->format->pb = self->buffer;
	self->format->flags |= AVFMT_FLAG_CUSTOM_IO | AVFMT_FLAG_GENPTS;
	self->format->max_streams = IW3_MEDIA_STREAM_LIMIT;
	self->format->interrupt_callback.callback = media_io_interrupt;
	self->format->interrupt_callback.opaque = self;
	self->format->io_open = media_io_open_forbidden;
	self->format->protocol_whitelist = av_strdup("none");
	if (self->format->protocol_whitelist == NULL)
	{
		return AVERROR(ENOMEM);
	}

	const AVInputFormat* fmt = self->rendered != NULL ? av_find_input_format("wav") : NULL;
	AVDictionary* open_opts = NULL;
	if (self->rendered != NULL)
	{
		(void)av_dict_set_int(&open_opts, "max_size", IW3_RENDERED_AUDIO_PACKET_BYTES, 0);
		self->format->probesize = IW3_RENDERED_AUDIO_MAX_READ_BYTES;
		self->format->max_analyze_duration = AV_TIME_BASE / 20;
	}
	const int opened = avformat_open_input(&self->format, NULL, fmt, &open_opts);
	av_dict_free(&open_opts);
	if (opened < 0)
	{
		return opened;
	}
	if ((self->format->ctx_flags & AVFMTCTX_NOHEADER) != 0)
	{
		self->format->codec_whitelist = av_strdup("ac3,eac3,dca,vorbis,opus,mp2,mp3,aac,aac_latm,flac");
		if (self->format->codec_whitelist == NULL)
		{
			return AVERROR(ENOMEM);
		}
	}
	if (self->format->nb_streams > IW3_MEDIA_STREAM_LIMIT)
	{
		return AVERROR_INVALIDDATA;
	}

	AVDictionary* options[IW3_MEDIA_STREAM_LIMIT];
	memset(options, 0, sizeof(options));
	for (uint32_t i = 0; i < self->format->nb_streams; ++i)
	{
		if (av_dict_set_int(&options[i], "max_pixels", IW3_MEDIA_MAX_VIDEO_PIXELS, 0) < 0 ||
		    av_dict_set_int(&options[i], "max_samples", 2 * 1024 * 1024, 0) < 0)
		{
			for (uint32_t j = 0; j < IW3_MEDIA_STREAM_LIMIT; ++j)
			{
				av_dict_free(&options[j]);
			}
			return AVERROR(ENOMEM);
		}
	}

	const int result = avformat_find_stream_info(self->format, options);
	for (uint32_t j = 0; j < IW3_MEDIA_STREAM_LIMIT; ++j)
	{
		av_dict_free(&options[j]);
	}
	av_freep(&self->format->codec_whitelist);
	return result;
}

/* ---- MediaDecode helpers ------------------------------------------------------------------------------------- */

static bool media_is_picture_stream(const AVStream* stream)
{
	return stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
	       (stream->disposition & (AV_DISPOSITION_ATTACHED_PIC | AV_DISPOSITION_TIMED_THUMBNAILS)) == 0;
}

static bool media_usable_size(int32_t width, int32_t height)
{
	return width > 0 && height > 0 && width <= 8192 && height <= 8192 &&
	       (int64_t)width * (int64_t)height <= IW3_MEDIA_MAX_VIDEO_PIXELS;
}

static int64_t media_time_in_ticks(int64_t value, AVRational time_base)
{
	if (value == AV_NOPTS_VALUE || time_base.num <= 0 || time_base.den <= 0)
	{
		return AV_NOPTS_VALUE;
	}
	const AVRational tick_time = {1, IW3_TICKS_PER_SECOND};
	const int64_t time = av_rescale_q(value, time_base, tick_time);
	return (time < -IW3_MEDIA_MAXIMUM_TIME || time > IW3_MEDIA_MAXIMUM_TIME) ? AV_NOPTS_VALUE : time;
}

static bool media_decodable(const AVStream* stream)
{
	const AVCodecParameters* codec = stream->codecpar;
	if (avcodec_find_decoder(codec->codec_id) == NULL)
	{
		return false;
	}
	return codec->codec_type != AVMEDIA_TYPE_VIDEO || codec->width <= 0 || codec->height <= 0 ||
	       media_usable_size(codec->width, codec->height);
}

static bool media_text_subtitle(enum AVCodecID codec)
{
	return codec == AV_CODEC_ID_SUBRIP || codec == AV_CODEC_ID_SRT || codec == AV_CODEC_ID_ASS ||
	       codec == AV_CODEC_ID_SSA || codec == AV_CODEC_ID_MOV_TEXT || codec == AV_CODEC_ID_WEBVTT ||
	       codec == AV_CODEC_ID_TEXT;
}

static bool media_bitmap_subtitle(enum AVCodecID codec)
{
	return (codec == AV_CODEC_ID_HDMV_PGS_SUBTITLE || codec == AV_CODEC_ID_DVD_SUBTITLE ||
	        codec == AV_CODEC_ID_DVB_SUBTITLE) &&
	       avcodec_find_decoder(codec) != NULL;
}

static bool media_is_kind(const AVStream* stream, enum AVMediaType type)
{
	return stream->codecpar->codec_type == type && (type != AVMEDIA_TYPE_VIDEO || media_is_picture_stream(stream));
}

static const AVStream* media_primary(const AVFormatContext* input, enum AVMediaType type, bool decodable_only)
{
	const AVStream* first = NULL;
	for (uint32_t i = 0; i < input->nb_streams; ++i)
	{
		const AVStream* stream = input->streams[i];
		if (!media_is_kind(stream, type) || (decodable_only && !media_decodable(stream)))
		{
			continue;
		}
		if ((stream->disposition & AV_DISPOSITION_DEFAULT) != 0)
		{
			return stream;
		}
		if (first == NULL)
		{
			first = stream;
		}
	}
	return first;
}

static const AVStream* media_chosen(const AVFormatContext* input, enum AVMediaType type, int32_t index)
{
	if (index >= 0 && (uint32_t)index < input->nb_streams)
	{
		const AVStream* stream = input->streams[index];
		if (media_is_kind(stream, type) && media_decodable(stream))
		{
			return stream;
		}
	}
	return media_primary(input, type, true);
}

static dd_string media_tag(const AVStream* stream, const char* key)
{
	const AVDictionaryEntry* entry = av_dict_get(stream->metadata, key, NULL, 0);
	return (entry != NULL && entry->value != NULL) ? iw3_cs(entry->value) : iw3_string_empty();
}

static dd_string media_stream_name(const AVStream* stream, int32_t number, dd_slice_u8 out)
{
	const AVCodecParameters* codec = stream->codecpar;
	const char* cname = avcodec_get_name(codec->codec_id);
	const char* base = (strncmp(cname, "pcm_", 4) == 0) ? "PCM" : cname;

	char what[128];
	size_t wlen = strlen(base);
	if (wlen >= sizeof(what))
	{
		wlen = sizeof(what) - 1u;
	}
	for (size_t i = 0; i < wlen; ++i)
	{
		const char c = base[i];
		what[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
	}
	what[wlen] = '\0';

	if (codec->codec_type == AVMEDIA_TYPE_AUDIO)
	{
		const int32_t ch = codec->ch_layout.nb_channels;
		if (ch == 1)
		{
			(void)iw3_text_append(dd_slice_of(what, sizeof(what)), iw3_cs(" mono"));
		}
		else if (ch == 2)
		{
			(void)iw3_text_append(dd_slice_of(what, sizeof(what)), iw3_cs(" stereo"));
		}
		else if (ch == 6)
		{
			(void)iw3_text_append(dd_slice_of(what, sizeof(what)), iw3_cs(" 5.1"));
		}
		else if (ch == 8)
		{
			(void)iw3_text_append(dd_slice_of(what, sizeof(what)), iw3_cs(" 7.1"));
		}
		else if (ch > 0)
		{
			char chbuf[32];
			snprintf(chbuf, sizeof(chbuf), " %" PRId32 " channels", ch);
			(void)iw3_text_append(dd_slice_of(what, sizeof(what)), iw3_cs(chbuf));
		}
	}
	else if (codec->codec_type == AVMEDIA_TYPE_VIDEO && codec->width > 0 && codec->height > 0)
	{
		char dimbuf[64];
		snprintf(dimbuf, sizeof(dimbuf), " %" PRId32 " x %" PRId32, codec->width, codec->height);
		(void)iw3_text_append(dd_slice_of(what, sizeof(what)), iw3_cs(dimbuf));
	}

	const dd_string title = media_tag(stream, "title");
	char lang_buf[128];
	const dd_string language = iw3_language_name(media_tag(stream, "language"),
	                                             dd_slice_of(lang_buf, sizeof(lang_buf)));

	char name_buf[256];
	name_buf[0] = '\0';
	if (title.len > 0)
	{
		(void)iw3_text_copy(dd_slice_of(name_buf, sizeof(name_buf)), title);
		const bool says_lang = language.len > 0 && txt_contains(title, language);
		if (language.len > 0 && !says_lang)
		{
			(void)iw3_text_append(dd_slice_of(name_buf, sizeof(name_buf)), iw3_cs(" ("));
			(void)iw3_text_append(dd_slice_of(name_buf, sizeof(name_buf)), language);
			(void)iw3_text_append(dd_slice_of(name_buf, sizeof(name_buf)), iw3_cs(")"));
		}
	}
	else if (language.len > 0)
	{
		(void)iw3_text_copy(dd_slice_of(name_buf, sizeof(name_buf)), language);
	}
	else
	{
		snprintf(name_buf, sizeof(name_buf), "Track %" PRId32, number);
	}

	if ((stream->disposition & AV_DISPOSITION_FORCED) != 0)
	{
		(void)iw3_text_append(dd_slice_of(name_buf, sizeof(name_buf)), iw3_cs(", forced"));
	}

	(void)iw3_text_copy(out, iw3_cs(name_buf));
	(void)iw3_text_append(out, iw3_cs(" \xC2\xB7 "));
	return iw3_text_append(out, iw3_cs(what));
}

static void populate_media_info(const AVFormatContext* input, iw3_media_info* info)
{
	iw3_media_info_init(info);
	const AVRational micro = {1, AV_TIME_BASE};
	const int64_t time = media_time_in_ticks(input->duration, micro);
	if (time != AV_NOPTS_VALUE && time > 0)
	{
		info->has_duration = true;
		info->duration = time;
	}

	char codec_buf[256];
	codec_buf[0] = '\0';

	const AVStream* video = media_primary(input, AVMEDIA_TYPE_VIDEO, false);
	if (video != NULL)
	{
		info->has_video = true;
		info->width = video->codecpar->width;
		info->height = video->codecpar->height;
		const AVRational rate = video->avg_frame_rate;
		if (rate.num > 0 && rate.den > 0)
		{
			info->frame_rate = iw3_media_frame_rate((uint32_t)rate.num, (uint32_t)rate.den);
		}
		(void)iw3_text_copy(dd_slice_of(codec_buf, sizeof(codec_buf)), iw3_cs("Video: "));
		(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)),
		                      iw3_cs(avcodec_get_name(video->codecpar->codec_id)));
	}

	const AVStream* audio = media_primary(input, AVMEDIA_TYPE_AUDIO, false);
	if (audio != NULL)
	{
		info->has_audio = true;
		const char* cname = avcodec_get_name(audio->codecpar->codec_id);
		if (codec_buf[0] != '\0')
		{
			(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)), iw3_cs("; "));
		}
		(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)), iw3_cs("Audio: "));
		if (strncmp(cname, "pcm_", 4) == 0)
		{
			(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)), iw3_cs("PCM ("));
			(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)), iw3_cs(cname + 4));
			(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)), iw3_cs(")"));
		}
		else
		{
			(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)), iw3_cs(cname));
		}
	}

	if (codec_buf[0] != '\0')
	{
		info->codec = iw3_intern(iw3_cs(codec_buf));
	}

	int32_t videos = 0;
	int32_t sounds = 0;
	int32_t texts = 0;
	for (uint32_t i = 0; i < input->nb_streams; ++i)
	{
		const AVStream* stream = input->streams[i];
		iw3_media_stream_info si;
		memset(&si, 0, sizeof(si));
		si.index = (int32_t)i;
		si.is_default = (stream->disposition & AV_DISPOSITION_DEFAULT) != 0;
		si.language = iw3_intern(media_tag(stream, "language"));
		si.forced = (stream->disposition & AV_DISPOSITION_FORCED) != 0;

		char nbuf[384];
		if (media_is_kind(stream, AVMEDIA_TYPE_VIDEO))
		{
			si.kind = IW3_MEDIA_STREAM_VIDEO;
			si.playable = media_decodable(stream);
			si.name = iw3_intern(media_stream_name(stream, ++videos, dd_slice_of(nbuf, sizeof(nbuf))));
		}
		else if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
		{
			si.kind = IW3_MEDIA_STREAM_AUDIO;
			si.playable = media_decodable(stream);
			si.name = iw3_intern(media_stream_name(stream, ++sounds, dd_slice_of(nbuf, sizeof(nbuf))));
		}
		else if (stream->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE)
		{
			si.kind = IW3_MEDIA_STREAM_SUBTITLE;
			si.playable = media_text_subtitle(stream->codecpar->codec_id) ||
			              media_bitmap_subtitle(stream->codecpar->codec_id);
			si.name = iw3_intern(media_stream_name(stream, ++texts, dd_slice_of(nbuf, sizeof(nbuf))));
		}
		else
		{
			continue;
		}
		iw3_media_stream_info* slot = (iw3_media_stream_info*)iw3_array_push(&info->streams);
		if (slot != NULL)
		{
			*slot = si;
		}
	}
}

static void format_av_error(const char* prefix, int code, dd_slice_u8 out)
{
	char err[AV_ERROR_MAX_STRING_SIZE];
	memset(err, 0, sizeof(err));
	av_strerror(code, err, sizeof(err));
	(void)iw3_text_copy(out, iw3_cs(prefix));
	(void)iw3_text_append(out, iw3_cs(": "));
	(void)iw3_text_append(out, iw3_cs(err));
}

static dd_string strip_subtitle_markup(dd_string text, bool ass, dd_slice_u8 out)
{
	iw3_array buf;
	iw3_array_init(&buf, 1);

	for (size_t i = 0; i < text.len; ++i)
	{
		const uint8_t c = text.p[i];
		if (ass && c == '{')
		{
			const uint8_t* close = (const uint8_t*)memchr(text.p + i, '}', text.len - i);
			if (close != NULL)
			{
				i = (size_t)(close - text.p);
				continue;
			}
		}
		if (ass && c == '\\' && i + 1u < text.len && (text.p[i + 1u] == 'N' || text.p[i + 1u] == 'n'))
		{
			uint8_t* ch = (uint8_t*)iw3_array_push(&buf);
			if (ch != NULL)
			{
				*ch = '\n';
			}
			++i;
			continue;
		}
		if (!ass && c == '<')
		{
			const uint8_t* close = (const uint8_t*)memchr(text.p + i, '>', text.len - i);
			if (close != NULL)
			{
				i = (size_t)(close - text.p);
				continue;
			}
		}
		if (c == '\r')
		{
			continue;
		}
		uint8_t* ch = (uint8_t*)iw3_array_push(&buf);
		if (ch != NULL)
		{
			*ch = c;
		}
	}

	size_t start = 0;
	size_t end = buf.count;
	while (start < end && (buf.p[start] == '\n' || buf.p[start] == ' '))
	{
		++start;
	}
	while (end > start && (buf.p[end - 1u] == '\n' || buf.p[end - 1u] == ' '))
	{
		--end;
	}

	const dd_string res = iw3_text_copy(out, dd_string_make((const uint8_t*)(buf.p + start), end - start));
	iw3_array_free(&buf);
	return res;
}

dd_string iw3_media_subtitle_text(dd_string codec, dd_view_u8 packet, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return iw3_string_empty();
	}
	out.p[0] = '\0';
	if (packet.p == NULL || packet.len == 0)
	{
		return iw3_string_empty();
	}

	size_t len = packet.len;
	while (len > 0 && packet.p[len - 1u] == '\0')
	{
		--len;
	}

	if (dd_string_eq(codec, iw3_cs("mov_text")))
	{
		if (packet.len < 2u)
		{
			return iw3_string_empty();
		}
		const size_t tlen = ((size_t)packet.p[0] << 8u) | packet.p[1];
		const size_t avail = packet.len - 2u;
		return strip_subtitle_markup(dd_string_make((const uint8_t*)(packet.p + 2u), tlen < avail ? tlen : avail),
		                             false, out);
	}

	if (dd_string_eq(codec, iw3_cs("ass")) || dd_string_eq(codec, iw3_cs("ssa")))
	{
		const dd_string s = dd_string_make((const uint8_t*)packet.p, len);
		size_t fields = txt_str_starts(s, iw3_cs("Dialogue:")) ? 9u : 8u;
		size_t position = 0;
		for (; fields > 0 && position < s.len; --fields)
		{
			const uint8_t* comma = (const uint8_t*)memchr(s.p + position, ',', s.len - position);
			if (comma == NULL)
			{
				return iw3_string_empty();
			}
			position = (size_t)(comma - s.p) + 1u;
		}
		return strip_subtitle_markup(dd_string_make((const uint8_t*)(s.p + position), s.len - position), true, out);
	}

	if (dd_string_eq(codec, iw3_cs("subrip")) || dd_string_eq(codec, iw3_cs("srt")) ||
	    dd_string_eq(codec, iw3_cs("webvtt")) || dd_string_eq(codec, iw3_cs("text")))
	{
		return strip_subtitle_markup(dd_string_make((const uint8_t*)packet.p, len), false, out);
	}

	return iw3_string_empty();
}

typedef struct media_track
{
	media_ffmpeg_input input;
	const AVStream* stream;
	AVCodecContext* codec;
	bool hw_guard;
	AVPacket* packet;
	AVFrame* frame;
	bool flushing;
	int64_t next_time;
	int64_t origin;
	const AVStream* subtitles;
	AVCodecContext* subtitle_decoder;
	iw3_subtitle_script subtitle_script;
	char subtitle_codec[32];
	iw3_array said;               /* iw3_media_subtitle_event */
	iw3_array rendered_subtitles; /* iw3_subtitle_event */
} media_track;

static void media_track_clear_rendered_subtitles(media_track* t)
{
	for (size_t i = 0; i < t->rendered_subtitles.count; ++i)
	{
		iw3_subtitle_event_free(iw3_array_at(&t->rendered_subtitles, i));
	}
	iw3_array_clear(&t->rendered_subtitles);
}

static void media_track_close(media_track* t)
{
	av_frame_free(&t->frame);
	av_packet_free(&t->packet);
	avcodec_free_context(&t->codec);
	hold_decode_guard(&t->hw_guard, false);
	avcodec_free_context(&t->subtitle_decoder);
	media_ffmpeg_input_close(&t->input);
	iw3_array_free(&t->said);
	media_track_clear_rendered_subtitles(t);
	iw3_array_free(&t->rendered_subtitles);
	iw3_subtitle_script_free(&t->subtitle_script);
	memset(t, 0, sizeof(*t));
}

static int media_open_codec(media_track* t, const AVCodec* impl, AVBufferRef* device)
{
	const AVCodecParameters* par = t->stream->codecpar;
	t->codec = avcodec_alloc_context3(impl);
	if (t->codec == NULL)
	{
		return AVERROR(ENOMEM);
	}
	const int code = avcodec_parameters_to_context(t->codec, par);
	if (code < 0)
	{
		return code;
	}
	t->codec->pkt_timebase = t->stream->time_base;
	t->codec->max_pixels = IW3_MEDIA_MAX_VIDEO_PIXELS;
	t->codec->max_samples = 2 * 1024 * 1024;
	if (device != NULL)
	{
		t->codec->hw_device_ctx = av_buffer_ref(device);
		if (t->codec->hw_device_ctx == NULL)
		{
			return AVERROR(ENOMEM);
		}
		t->codec->get_format = get_hw_format;
		t->codec->extra_hw_frames = IW3_HW_FRAMES_HELD_OUTSIDE_QUEUE;
		t->codec->thread_count = 1;
	}
	else
	{
		const int32_t caps = impl->capabilities;
		const bool threads = (caps & (AV_CODEC_CAP_FRAME_THREADS | AV_CODEC_CAP_SLICE_THREADS |
		                              AV_CODEC_CAP_OTHER_THREADS)) != 0;
		t->codec->thread_count = (par->codec_type == AVMEDIA_TYPE_VIDEO && threads)
		                             ? iw3_av_video_decode_threads((caps & AV_CODEC_CAP_FRAME_THREADS) != 0,
		                                                           decoded_frame_bytes(par), sys_cpu_count())
		                             : 1;
		t->codec->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
	}
	return avcodec_open2(t->codec, impl, NULL);
}

static int media_track_open(media_track* t, media_ffmpeg_input* source, const AVStream* selected, const AVStream* text,
                            bool gpu)
{
	t->input = *source;
	memset(source, 0, sizeof(*source));
	if (t->input.has_owned_file)
	{
		t->input.reader = sys_file_reader(&t->input.owned_file);
	}
	t->input.buffer->opaque = &t->input;
	t->input.format->interrupt_callback.opaque = &t->input;
	t->stream = selected;
	iw3_array_init(&t->said, sizeof(iw3_media_subtitle_event));
	iw3_array_init(&t->rendered_subtitles, sizeof(iw3_subtitle_event));
	iw3_subtitle_script_init(&t->subtitle_script);

	const AVRational micro = {1, AV_TIME_BASE};
	const int64_t start = media_time_in_ticks(t->input.format->start_time, micro);
	if (start != AV_NOPTS_VALUE)
	{
		t->origin = start;
	}

	const AVCodec* impl = avcodec_find_decoder(selected->codecpar->codec_id);
	if (impl == NULL)
	{
		return AVERROR_DECODER_NOT_FOUND;
	}
	t->frame = av_frame_alloc();
	t->packet = av_packet_alloc();
	if (t->frame == NULL || t->packet == NULL)
	{
		return AVERROR(ENOMEM);
	}
	if (gpu && (selected->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0)
	{
		iw3_hw_decode_choice hw = choose_hw_decode(selected->codecpar, impl);
		if (hw.device != NULL)
		{
			hold_decode_guard(&t->hw_guard, true);
			if (media_open_codec(t, hw.codec, hw.device) < 0)
			{
				avcodec_free_context(&t->codec);
				hold_decode_guard(&t->hw_guard, false);
				iw3_log(iw3_cs("video reader"), iw3_cs("hardware decoder could not open - decoding in software"));
			}
			av_buffer_unref(&hw.device);
		}
	}
	const int open_res = t->codec == NULL ? media_open_codec(t, impl, NULL) : 0;
	if (open_res < 0)
	{
		return open_res;
	}

	if (text != NULL && media_text_subtitle(text->codecpar->codec_id))
	{
		t->subtitles = text;
		(void)iw3_text_copy(dd_slice_of(t->subtitle_codec, sizeof(t->subtitle_codec)),
		                    iw3_cs(avcodec_get_name(text->codecpar->codec_id)));
	}
	if (text != NULL && (media_bitmap_subtitle(text->codecpar->codec_id) ||
	                     text->codecpar->codec_id == AV_CODEC_ID_ASS || text->codecpar->codec_id == AV_CODEC_ID_SSA))
	{
		t->subtitle_decoder = open_subtitle_decoder(text);
		if (t->subtitle_decoder != NULL)
		{
			t->subtitles = text;
			script_of_codec(t->subtitle_decoder, &t->subtitle_script);
		}
		else
		{
			iw3_log(iw3_cs("subtitle playback"), iw3_cs("Could not open the subtitle decoder."));
		}
	}

	for (uint32_t i = 0; i < t->input.format->nb_streams; ++i)
	{
		if (t->input.format->streams[i] != t->stream && t->input.format->streams[i] != t->subtitles)
		{
			t->input.format->streams[i]->discard = AVDISCARD_ALL;
		}
	}
	return 0;
}

static void media_track_subtitle(media_track* t, const AVPacket* source)
{
	if (t->subtitle_decoder != NULL)
	{
		AVSubtitle sub = {0};
		int got = 0;
		if (avcodec_decode_subtitle2(t->subtitle_decoder, &sub, &got, source) >= 0 && got != 0)
		{
			const int64_t stamp = source->pts != AV_NOPTS_VALUE ? source->pts : source->dts;
			const int64_t pts = stamp != AV_NOPTS_VALUE ? av_rescale_q(stamp, t->subtitles->time_base, AV_TIME_BASE_Q)
			                                            : AV_NOPTS_VALUE;
			const int64_t origin = av_rescale_q(t->origin, (AVRational){1, IW3_TICKS_PER_SECOND}, AV_TIME_BASE_Q);
			const double duration = source->duration > 0 ? (double)source->duration * av_q2d(t->subtitles->time_base)
			                                             : 0.0;
			const ld_size canvas = {t->subtitle_decoder->width, t->subtitle_decoder->height};
			to_subtitle_events(&sub, pts, duration, origin, &t->subtitle_script, canvas,
			                   (t->subtitles->disposition & AV_DISPOSITION_FORCED) != 0, 0, &t->rendered_subtitles);
		}
		avsubtitle_free(&sub);
	}
	if (t->subtitle_codec[0] == '\0')
	{
		return;
	}
	char txt_buf[IW3_MESSAGE_CAP];
	const dd_string text = iw3_media_subtitle_text(iw3_cs(t->subtitle_codec),
	                                               dd_view_of(source->data,
	                                                          source->size > 0 ? (size_t)source->size : 0u),
	                                               dd_slice_of(txt_buf, sizeof(txt_buf)));
	const int64_t start = media_time_in_ticks(source->pts != AV_NOPTS_VALUE ? source->pts : source->dts,
	                                          t->subtitles->time_base);
	if (start == AV_NOPTS_VALUE)
	{
		return;
	}
	const int64_t length = media_time_in_ticks(source->duration, t->subtitles->time_base);
	const int64_t ev_start = start - t->origin;
	const int64_t ev_end = ev_start + ((length != AV_NOPTS_VALUE && length > 0) ? length : IW3_MEDIA_SUBTITLE_FALLBACK);

	if (text.len == 0)
	{
		if (t->said.count > 0)
		{
			iw3_media_subtitle_event* back = (iw3_media_subtitle_event*)iw3_array_last(&t->said);
			if (back->end > ev_start)
			{
				back->end = ev_start;
			}
		}
		return;
	}

	iw3_media_subtitle_event* ev = (iw3_media_subtitle_event*)iw3_array_push(&t->said);
	if (ev != NULL)
	{
		ev->start = ev_start;
		ev->end = ev_end;
		ev->text = iw3_intern(text);
	}
}

static int media_track_read(media_track* t)
{
	av_frame_unref(t->frame);
	for (int32_t damaged = 0; !media_input_stopped(&t->input);)
	{
		const int result = avcodec_receive_frame(t->codec, t->frame);
		if (result >= 0 || result == AVERROR_EOF)
		{
			return result;
		}
		if (result != AVERROR(EAGAIN) && (result != AVERROR_INVALIDDATA || ++damaged > 32))
		{
			return result;
		}
		if (t->flushing)
		{
			return result == AVERROR(EAGAIN) ? AVERROR_EOF : result;
		}
		int consumed = 0;
		for (;;)
		{
			av_packet_unref(t->packet);
			consumed = av_read_frame(t->input.format, t->packet);
			if (consumed < 0 || media_input_stopped(&t->input))
			{
				break;
			}
			if (t->packet->stream_index == t->stream->index)
			{
				break;
			}
			if (t->subtitles != NULL && t->packet->stream_index == t->subtitles->index)
			{
				media_track_subtitle(t, t->packet);
			}
		}
		if (consumed == AVERROR_EOF && t->input.buffer->error < 0)
		{
			return t->input.buffer->error;
		}
		if (consumed == AVERROR_EOF)
		{
			t->flushing = true;
		}
		else if (consumed < 0)
		{
			return consumed;
		}
		const int sent = avcodec_send_packet(t->codec, t->flushing ? NULL : t->packet);
		av_packet_unref(t->packet);
		if (sent < 0 && (sent != AVERROR_INVALIDDATA || ++damaged > 32))
		{
			return sent;
		}
	}
	return AVERROR_EXIT;
}

static bool media_track_seek(media_track* t, int64_t time)
{
	const AVRational tick_time = {1, IW3_TICKS_PER_SECOND};
	const int64_t target = av_rescale_q_rnd(time + t->origin, tick_time, t->stream->time_base, AV_ROUND_DOWN);
	if (av_seek_frame(t->input.format, t->stream->index, target, AVSEEK_FLAG_BACKWARD) < 0)
	{
		return false;
	}
	avcodec_flush_buffers(t->codec);
	av_packet_unref(t->packet);
	av_frame_unref(t->frame);
	t->flushing = false;
	t->next_time = time;
	iw3_array_clear(&t->said);
	if (t->subtitle_decoder != NULL)
	{
		avcodec_flush_buffers(t->subtitle_decoder);
		media_track_clear_rendered_subtitles(t);
	}
	return true;
}

static int64_t media_track_time(const media_track* t)
{
	const int64_t ts = media_time_in_ticks(t->frame->best_effort_timestamp, t->stream->time_base);
	return ts != AV_NOPTS_VALUE ? ts - t->origin : t->next_time;
}

/* ---- Picture conversion -------------------------------------------------------------------------------------- */

static const int* scaler_coefficients(dd_yuv_matrix matrix)
{
	int colorspace = SWS_CS_ITU601;
	switch (matrix)
	{
	case DD_YUV_BT709: colorspace = SWS_CS_ITU709; break;
	case DD_YUV_BT2020: colorspace = SWS_CS_BT2020; break;
	case DD_YUV_DEFAULT:
	case DD_YUV_BT601: colorspace = SWS_CS_ITU601; break;
	}
	return sws_getCoefficients(colorspace);
}

/* swscale defaults to BT.601 limited range for any YUV source, which is wrong for most HD and for anything full
   range, so the signalled matrix is pushed into the context. Refused, harmlessly, for an RGB source. */
static void scaler_apply_colorspace(SwsContext* scaler, dd_yuv_matrix matrix, bool limited_range)
{
	const int* coefficients = scaler_coefficients(matrix);
	const int src_range = limited_range ? 0 : 1;
	sws_setColorspaceDetails(scaler, coefficients, src_range, coefficients, 1, 0, 1 << 16, 1 << 16);
}

/* PQ and HLG carry light an SDR display cannot show. Drawn as they are, reference white comes out a dull grey and
   the colours wash out. */
static bool media_is_hdr(const AVFrame* frame)
{
	return frame->color_trc == AVCOL_TRC_SMPTE2084 || frame->color_trc == AVCOL_TRC_ARIB_STD_B67;
}

/* What an SDR picture shows as white, in the light PQ and HLG describe: 203 nits, where BT.2408 puts HDR reference
   white. */
static const double IW3_SDR_WHITE_NITS = 203.0;

enum
{
	IW3_TONE_MAP_SIZE = 33,
	IW3_TONE_MAP_KEY_LEN = 21
};

/* The brightest light a PQ picture is meant to hold: the content's measured peak where the file records it, else
   its mastering display's, else the 1000 nits most PQ is graded to. */
static double pq_source_peak_nits(const AVFrame* frame)
{
	const AVFrameSideData* sd = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
	if (sd != NULL && sd->size >= sizeof(AVContentLightMetadata))
	{
		AVContentLightMetadata cll;
		memcpy(&cll, sd->data, sizeof cll);
		if (cll.MaxCLL > 0)
		{
			return iw3_clamp_f64((double)cll.MaxCLL, IW3_SDR_WHITE_NITS, 10000.0);
		}
	}
	sd = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
	if (sd != NULL && sd->size >= sizeof(AVMasteringDisplayMetadata))
	{
		AVMasteringDisplayMetadata mdm;
		memcpy(&mdm, sd->data, sizeof mdm);
		if (mdm.has_luminance && mdm.max_luminance.num > 0 && mdm.max_luminance.den > 0)
		{
			return iw3_clamp_f64(av_q2d(mdm.max_luminance), IW3_SDR_WHITE_NITS, 10000.0);
		}
	}
	return 1000.0;
}

typedef struct tone_map_key
{
	int32_t v[IW3_TONE_MAP_KEY_LEN];
} tone_map_key;

/* Everything the mapping reads from a frame. HLG is rendered from its transfer and primaries alone; PQ adds the peak
   its highlights roll off from and what swscale reads of its mastering display. */
static tone_map_key make_tone_map_key(const AVFrame* frame)
{
	tone_map_key key;
	memset(&key, 0, sizeof key);
	key.v[0] = (int32_t)frame->color_trc;
	key.v[1] = (int32_t)frame->color_primaries;
	if (frame->color_trc != AVCOL_TRC_SMPTE2084)
	{
		return key;
	}
	key.v[2] = (int32_t)lround(pq_source_peak_nits(frame));
	const AVFrameSideData* sd = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
	if (sd != NULL && sd->size >= sizeof(AVMasteringDisplayMetadata))
	{
		AVMasteringDisplayMetadata mdm;
		memcpy(&mdm, sd->data, sizeof mdm);
		if (mdm.has_luminance)
		{
			key.v[3] = 1;
			key.v[4] = mdm.min_luminance.num;
			key.v[5] = mdm.min_luminance.den;
			key.v[6] = mdm.max_luminance.num;
			key.v[7] = mdm.max_luminance.den;
		}
		if (mdm.has_primaries)
		{
			key.v[8] = 1;
			for (int32_t i = 0; i < 3; ++i)
			{
				key.v[9 + i * 4] = mdm.display_primaries[i][0].num;
				key.v[10 + i * 4] = mdm.display_primaries[i][0].den;
				key.v[11 + i * 4] = mdm.display_primaries[i][1].num;
				key.v[12 + i * 4] = mdm.display_primaries[i][1].den;
			}
		}
	}
	return key;
}

/* Every R'G'B' signal the YUV matrix can produce, taken by swscale to light in dst: PQ decoded, or HLG rendered for
   SDR white, and the wide gamut mapped into BT.709 colorimetrically, so every light level stays where it was. */
static bool tone_map_light(const AVFrame* frame, AVFrame* src, AVFrame* dst, SwsContext* ctx)
{
	/* 33 samples an axis is the size colour grading uses: trilinear blending between samples stays well inside one
	   8-bit step of the mapping it approximates. */
	const int32_t n = IW3_TONE_MAP_SIZE;
	src->format = AV_PIX_FMT_RGB48LE;
	src->width = n * n;
	src->height = n;
	src->color_trc = frame->color_trc;
	src->color_primaries = frame->color_primaries;
	src->colorspace = AVCOL_SPC_RGB;
	src->color_range = AVCOL_RANGE_JPEG;

	if (frame->color_trc == AVCOL_TRC_ARIB_STD_B67)
	{
		/* HLG is rendered for the display named here, SDR white: BT.2100's HLG EOTF then puts the signal's peak on
		   white, highlights already rolled off by HLG's own log segment, as the platform's player shows it. */
		AVMasteringDisplayMetadata* display = av_mastering_display_metadata_create_side_data(src);
		if (display == NULL)
		{
			return false;
		}
		display->has_luminance = 1;
		display->min_luminance = av_make_q(0, 1);
		display->max_luminance = av_make_q((int)IW3_SDR_WHITE_NITS, 1);
	}
	else
	{
		const AVFrameSideData* sd = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
		if (sd != NULL)
		{
			AVFrameSideData* copy = av_frame_new_side_data(src, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, sd->size);
			if (copy != NULL)
			{
				memcpy(copy->data, sd->data, sd->size);
			}
		}
	}

	if (av_frame_get_buffer(src, 0) < 0)
	{
		return false;
	}
	for (int32_t b = 0; b < n; ++b)
	{
		uint16_t* row = (uint16_t*)(src->data[0] + (ptrdiff_t)src->linesize[0] * b);
		for (int32_t g = 0; g < n; ++g)
		{
			for (int32_t r = 0; r < n; ++r)
			{
				uint16_t* px = row + (size_t)(g * n + r) * 3;
				px[0] = (uint16_t)(r * 65535 / (n - 1));
				px[1] = (uint16_t)(g * 65535 / (n - 1));
				px[2] = (uint16_t)(b * 65535 / (n - 1));
			}
		}
	}

	/* swscale's own perceptual tone mapping is not used: it rescales the whole PQ range, which pulls reference white
	   down to a grey darker than the untouched signal shows. */
	dst->format = AV_PIX_FMT_RGB48LE;
	dst->width = src->width;
	dst->height = src->height;
	dst->color_trc = AVCOL_TRC_SMPTE2084;
	dst->color_primaries = AVCOL_PRI_BT709;
	dst->colorspace = AVCOL_SPC_RGB;
	dst->color_range = AVCOL_RANGE_JPEG;
	ctx->intent = SWS_INTENT_RELATIVE_COLORIMETRIC;
	if (sws_scale_frame(ctx, dst, src) < 0)
	{
		iw3_log(iw3_cs("make_tone_map_lut"), iw3_cs("swscale could not map this HDR signal"));
		return false;
	}
	return true;
}

/* The light of each cube sample, in light, rolled off and encoded as the SDR signal the cube answers. */
static const iw3_tone_map_lut* tone_map_cube(const AVFrame* frame, const AVFrame* samples)
{
	const int32_t n = IW3_TONE_MAP_SIZE;
	const bool hlg = frame->color_trc == AVCOL_TRC_ARIB_STD_B67;
	const double source_peak = hlg ? 0.0 : lf_pq_from_nits(pq_source_peak_nits(frame));
	const double target_peak = lf_pq_from_nits(IW3_SDR_WHITE_NITS);
	const size_t sample_count = (size_t)n * (size_t)n * (size_t)n * 4;
	iw3_tone_map_lut* lut = (iw3_tone_map_lut*)iw3_shared_alloc(sizeof(iw3_tone_map_lut) +
	                                                                sample_count * sizeof(uint16_t),
	                                                            IW3_SHARED_TONE_MAP_LUT, NULL);
	if (lut == NULL)
	{
		return NULL;
	}
	lut->size = n;
	lut->rgba.p = (uint8_t*)(lut + 1);
	lut->rgba.count = sample_count;
	lut->rgba.capacity = sample_count;
	lut->rgba.stride = sizeof(uint16_t);
	uint16_t* rgba = (uint16_t*)lut->rgba.p;

	for (int32_t b = 0; b < n; ++b)
	{
		const uint16_t* row = (const uint16_t*)(samples->data[0] + (ptrdiff_t)samples->linesize[0] * b);
		for (int32_t i = 0; i < n * n; ++i)
		{
			const uint16_t* px = row + (size_t)i * 3;
			const double light[3] = {
				lf_pq_to_nits((double)px[0] / 65535.0),
				lf_pq_to_nits((double)px[1] / 65535.0),
				lf_pq_to_nits((double)px[2] / 65535.0),
			};

			/* PQ is rolled off on luminance, by BT.2390's EETF, every channel scaled alike so a highlight keeps its
			   hue as it compresses. HLG already peaks at white. */
			const double luminance = 0.2126 * light[0] + 0.7152 * light[1] + 0.0722 * light[2];
			const double mapped = hlg ? luminance
			                          : lf_pq_to_nits(
											lf_bt2390_eetf(lf_pq_from_nits(luminance), source_peak, target_peak));
			const double gain = luminance > 0.0 ? mapped / luminance : 1.0;
			const double white = mapped / IW3_SDR_WHITE_NITS < 1.0 ? mapped / IW3_SDR_WHITE_NITS : 1.0;
			double relative[3];
			double brightest = 0.0;
			for (int32_t c = 0; c < 3; ++c)
			{
				relative[c] = light[c] * gain / IW3_SDR_WHITE_NITS;
				brightest = relative[c] > brightest ? relative[c] : brightest;
			}

			/* A saturated highlight can carry one channel past white while its luminance fits: it is desaturated
			   towards that luminance until it fits, where clipping the channel would shift its hue. */
			if (brightest > 1.0 && brightest > white)
			{
				const double fit = (1.0 - white) / (brightest - white);
				for (int32_t c = 0; c < 3; ++c)
				{
					relative[c] = white + (relative[c] - white) * fit;
				}
			}

			/* Encoded for BT.1886, the display an SDR video signal is made for. */
			uint16_t* out = rgba + ((size_t)b * (size_t)n * (size_t)n + (size_t)i) * 4;
			for (int32_t c = 0; c < 3; ++c)
			{
				out[c] = (uint16_t)llround(pow(iw3_clamp_f64(relative[c], 0.0, 1.0), 1.0 / 2.4) * 65535.0);
			}
			out[3] = 0xffffu;
		}
	}
	return lut;
}

/* The cube that maps every R'G'B' signal of an HDR clip to the BT.709 SDR picture Diffractor shows for it. Built
   once per clip: swscale's colour management is far too costly to run on every frame. */
static const iw3_tone_map_lut* make_tone_map_lut(const AVFrame* frame)
{
	AVFrame* src = av_frame_alloc();
	AVFrame* dst = av_frame_alloc();
	SwsContext* ctx = sws_alloc_context();
	const iw3_tone_map_lut* lut = (src != NULL && dst != NULL && ctx != NULL && tone_map_light(frame, src, dst, ctx))
	                                  ? tone_map_cube(frame, dst)
	                                  : NULL;
	av_frame_free(&src);
	av_frame_free(&dst);
	sws_free_context(&ctx);
	return lut;
}

/* A decoded picture into a packed 8-bit one: the matrix and range the stream signals, and HDR tone-mapped to SDR
   through a cube built once per clip. What it keeps - the scaler, the cube and the HDR signal rows - is reused frame
   after frame, so a steady stream allocates nothing. */
typedef struct media_converter
{
	SwsContext* scaler;
	AVFrame* target;
	pf_tone_mapper* mapper;
	bool allow_gpu;
	const iw3_tone_map_lut* lut; /* retained */
	tone_map_key key;
	bool lut_failed;
	uint16_t* signal;
	size_t signal_cap; /* samples */
} media_converter;

static void media_converter_free(media_converter* c)
{
	pf_tone_mapper_destroy(c->mapper);
	sws_freeContext(c->scaler);
	av_frame_free(&c->target);
	iw3_tone_map_lut_release(c->lut);
	if (c->signal != NULL)
	{
		dd_free(iw3_alloc(), c->signal, c->signal_cap * sizeof(uint16_t));
	}
	memset(c, 0, sizeof *c);
}

static void noop_buffer_free(void* opaque, uint8_t* data)
{
	(void)opaque;
	(void)data;
}

/* threads of 0 converts on a slice thread per core, as a 4K picture needs to keep pace with its frame rate; 1 keeps
   the conversion on the caller's thread, for work already spread across threads. */
static SwsContext* media_converter_scaler(media_converter* c, const AVFrame* frame, int32_t width, int32_t height,
                                          enum AVPixelFormat dst_format, unsigned flags, int threads)
{
	SwsContext* s = c->scaler;
	if (s != NULL && s->src_w == frame->width && s->src_h == frame->height && s->src_format == frame->format &&
	    s->dst_w == width && s->dst_h == height && s->dst_format == (int)dst_format && s->flags == flags)
	{
		return s;
	}
	sws_freeContext(c->scaler);
	c->scaler = sws_alloc_context();
	if (c->scaler == NULL)
	{
		return NULL;
	}
	s = c->scaler;
	s->src_w = frame->width;
	s->src_h = frame->height;
	s->src_format = frame->format;
	s->dst_w = width;
	s->dst_h = height;
	s->dst_format = dst_format;
	s->flags = flags;
	s->threads = threads;
	if (sws_init_context(s, NULL, NULL) < 0)
	{
		sws_free_context(&c->scaler);
		return NULL;
	}
	return s;
}

/* frame scaled into rows, one packed plane of the scaler's destination format. */
static bool media_converter_scale(media_converter* c, const AVFrame* frame, uint8_t* rows, size_t stride)
{
	SwsContext* s = c->scaler;
	if (s->threads <= 1)
	{
		uint8_t* data[4] = {rows, NULL, NULL, NULL};
		const int linesize[4] = {(int)stride, 0, 0, 0};
		return sws_scale(s, (const uint8_t* const*)frame->data, frame->linesize, 0, frame->height, data, linesize) ==
		       s->dst_h;
	}

	/* sws_scale runs on one slice context alone; sws_scale_frame spreads the picture across all of them. Its target
	   wraps the caller's rows, so it writes there rather than into a buffer of its own. */
	if (c->target == NULL && (c->target = av_frame_alloc()) == NULL)
	{
		return false;
	}
	AVFrame* target = c->target;
	target->buf[0] = av_buffer_create(rows, stride * (size_t)s->dst_h, noop_buffer_free, NULL, 0);
	if (target->buf[0] == NULL)
	{
		return false;
	}
	target->data[0] = rows;
	target->linesize[0] = (int)stride;
	target->width = s->dst_w;
	target->height = s->dst_h;
	target->format = s->dst_format;
	const int scaled = sws_scale_frame(s, target, frame);
	av_frame_unref(target);
	return scaled >= 0;
}

static uint16_t* media_converter_signal(media_converter* c, size_t samples)
{
	if (c->signal_cap < samples)
	{
		uint16_t* next = (uint16_t*)dd_alloc(iw3_alloc(), samples * sizeof(uint16_t));
		if (next == NULL)
		{
			return NULL;
		}
		if (c->signal != NULL)
		{
			dd_free(iw3_alloc(), c->signal, c->signal_cap * sizeof(uint16_t));
		}
		c->signal = next;
		c->signal_cap = samples;
	}
	return c->signal;
}

static const iw3_tone_map_lut* media_converter_lut(media_converter* c, const AVFrame* frame)
{
	const tone_map_key key = make_tone_map_key(frame);
	if ((c->lut != NULL || c->lut_failed) && memcmp(&key, &c->key, sizeof key) == 0)
	{
		return c->lut;
	}
	iw3_tone_map_lut_release(c->lut);
	c->lut = make_tone_map_lut(frame);
	c->lut_failed = c->lut == NULL;
	c->key = key;
	return c->lut;
}

static bool media_gpu_hdr(media_converter* c, const AVFrame* frame, const iw3_tone_map_lut* lut, dd_yuv_matrix matrix,
                          bool limited, dd_image_slice dst)
{
	const bool separate = frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUV420P10LE ||
	                      frame->format == AV_PIX_FMT_YUVJ420P;
	if (!c->allow_gpu || frame->width != dst.width || frame->height != dst.height ||
	    (!separate && frame->format != AV_PIX_FMT_NV12 && frame->format != AV_PIX_FMT_P010LE) ||
	    frame->linesize[0] <= 0 || frame->linesize[1] <= 0 || (separate && frame->linesize[2] <= 0))
	{
		return false;
	}
	const pf_video_planes src = {.y = frame->data[0],
	                             .u = frame->data[1],
	                             .v = separate ? frame->data[2] : NULL,
	                             .y_stride = frame->linesize[0],
	                             .u_stride = frame->linesize[1],
	                             .v_stride = frame->linesize[2],
	                             .matrix = matrix,
	                             .siting = iw3_av_chroma_siting(frame->chroma_location),
	                             .limited_range = limited,
	                             .ten_bit = frame->format == AV_PIX_FMT_YUV420P10LE ||
	                                        frame->format == AV_PIX_FMT_P010LE};
	const draw_tone_map map = iw3_tone_map_lut_view(lut);
	if ((c->mapper != NULL || pf_tone_mapper_create(iw3_alloc(), &c->mapper) == DD_OK) &&
	    pf_tone_mapper_apply(c->mapper, &src, &map, dst) == DD_OK)
	{
		return true;
	}
	pf_tone_mapper_destroy(c->mapper);
	c->mapper = NULL;
	c->allow_gpu = false;
	iw3_log(iw3_cs("video reader"), iw3_cs("GPU tone mapping unavailable - converting in software"));
	return false;
}

/* frame into out, a BGRA8 or BGRX8 picture of the size it is scaled to. */
static bool media_converter_convert(media_converter* c, const AVFrame* frame, dd_image_slice out, unsigned flags,
                                    int threads)
{
	dd_yuv_matrix matrix = DD_YUV_DEFAULT;
	bool limited_range = true;
	iw3_av_frame_color_space(frame, &matrix, &limited_range);

	const iw3_tone_map_lut* lut = media_is_hdr(frame) ? media_converter_lut(c, frame) : NULL;
	if (lut != NULL && media_gpu_hdr(c, frame, lut, matrix, limited_range, out))
	{
		return true;
	}
	const enum AVPixelFormat scaled_format = lut != NULL ? AV_PIX_FMT_RGB48LE : AV_PIX_FMT_BGRA;
	SwsContext* s = media_converter_scaler(c, frame, out.width, out.height, scaled_format, flags, threads);
	if (s == NULL)
	{
		return false;
	}
	scaler_apply_colorspace(s, matrix, limited_range);

	if (lut == NULL)
	{
		return media_converter_scale(c, frame, out.pixels, (size_t)out.stride);
	}

	/* The matrix alone, into 16-bit R'G'B', then through the cube: the two steps Diffractor takes. */
	const size_t row_samples = (size_t)out.width * 3;
	uint16_t* signal = media_converter_signal(c, row_samples * (size_t)out.height);
	if (signal == NULL || !media_converter_scale(c, frame, (uint8_t*)signal, row_samples * sizeof(uint16_t)))
	{
		return false;
	}
	const draw_tone_map map = iw3_tone_map_lut_view(lut);
	for (int32_t y = 0; y < out.height; ++y)
	{
		uint32_t* row = (uint32_t*)(out.pixels + (ptrdiff_t)y * out.stride);
		(void)draw_tone_map_apply(&map, dd_view_u16_make(signal + row_samples * (size_t)y, row_samples),
		                          dd_slice_u32_make(row, (size_t)out.width));
	}
	return true;
}

/* ---- VideoReader --------------------------------------------------------------------------------------------- */

enum
{
	/* Pictures in the player's queue, on screen, held as the frame before a seek target, and in the UI's hands. */
	IW3_READER_POOLED_PICTURES = 12
};

/* How late a frame may run before the reader thins the picture: past this, it converts one frame a tenth of a
   second and lets the decoder drop the frames nothing references. */
static const int64_t IW3_CATCH_UP_TICKS = IW3_TICKS_PER_SECOND / 10;

struct iw3_media_video_reader
{
	iw3_media_info info;
	bool planar;
	bool gpu_presentation;
	AVFrame* downloaded;
	char error[IW3_LINE_CAP];
	media_track track;
	bool has_track;
	media_converter converter;
	const iw3_image* pictures[IW3_READER_POOLED_PICTURES]; /* retained */
	int64_t deadline;                                      /* INT64_MIN: none */
	bool drop_decode;
	int64_t kept_time; /* the last frame converted while late; INT64_MIN: none */
};

static void reader_release_pictures(iw3_media_video_reader* self)
{
	for (size_t i = 0; i < IW3_READER_POOLED_PICTURES; ++i)
	{
		iw3_image_release(self->pictures[i]);
		self->pictures[i] = NULL;
	}
}

/* A picture of this size nothing else holds - one the player has finished with - else a new one, kept for reuse.
   Steady playback so draws on the same dozen pictures and allocates none. */
static iw3_image* reader_acquire_picture(iw3_media_video_reader* self, dd_pixel_format format, int32_t width,
                                         int32_t height)
{
	size_t free_slot = SIZE_MAX;
	for (size_t i = 0; i < IW3_READER_POOLED_PICTURES; ++i)
	{
		const iw3_image* pic = self->pictures[i];
		if (pic == NULL || sys_atomic_load_u32(&pic->shared.refs) == 1u)
		{
			if (pic != NULL && pic->pixels.format == format && pic->pixels.width == width &&
			    pic->pixels.height == height)
			{
				iw3_image* reused = (iw3_image*)(uintptr_t)iw3_image_retain(pic);
				reused->orientation = DD_ORIENTATION_NONE;
				reused->limited_range = false;
				reused->timestamp = 0;
				return reused;
			}
			free_slot = free_slot == SIZE_MAX ? i : free_slot;
		}
	}
	iw3_image* pic = iw3_image_create(format, width, height);
	if (pic != NULL && free_slot != SIZE_MAX)
	{
		iw3_image_release(self->pictures[free_slot]);
		self->pictures[free_slot] = iw3_image_retain(pic);
	}
	return pic;
}

/* The picture the caller handed back, when only it and the pool hold it: decoded into again, so a caller reading
   frame after frame into one picture keeps that picture. */
static iw3_image* reader_reuse_handed_back(const iw3_media_video_reader* self, const iw3_image* handed,
                                           dd_pixel_format format, int32_t width, int32_t height)
{
	if (handed == NULL || handed->video != NULL || handed->pixels.format != format || handed->pixels.width != width ||
	    handed->pixels.height != height)
	{
		return NULL;
	}
	uint32_t holders = 1u;
	for (size_t i = 0; i < IW3_READER_POOLED_PICTURES; ++i)
	{
		holders += self->pictures[i] == handed ? 1u : 0u;
	}
	if (sys_atomic_load_u32(&handed->shared.refs) != holders)
	{
		return NULL;
	}
	iw3_image* reused = (iw3_image*)(uintptr_t)handed;
	reused->orientation = DD_ORIENTATION_NONE;
	reused->limited_range = false;
	reused->timestamp = 0;
	return reused;
}

static void reader_reset(iw3_media_video_reader* self)
{
	av_frame_free(&self->downloaded);
	media_converter_free(&self->converter);
	reader_release_pictures(self);
	self->deadline = INT64_MIN;
	self->drop_decode = false;
	self->kept_time = INT64_MIN;
}

iw3_media_video_reader* iw3_media_video_reader_create(void)
{
	iw3_media_video_reader* self = (iw3_media_video_reader*)dd_alloc(iw3_alloc(), sizeof(*self));
	if (self == NULL)
	{
		return NULL;
	}
	memset(self, 0, sizeof(*self));
	iw3_media_info_init(&self->info);
	self->deadline = INT64_MIN;
	self->kept_time = INT64_MIN;
	return self;
}

void iw3_media_video_reader_destroy(iw3_media_video_reader* self)
{
	if (self == NULL)
	{
		return;
	}
	reader_reset(self);
	if (self->has_track)
	{
		media_track_close(&self->track);
	}
	iw3_media_info_free(&self->info);
	dd_free(iw3_alloc(), self, sizeof(*self));
}

bool iw3_media_video_reader_open(iw3_media_video_reader* self, dd_string path, const iw3_cancel* cancel, uint32_t gen,
                                 int32_t stream, int32_t subtitle, iw3_video_output output)
{
	if (self == NULL)
	{
		return false;
	}
	reader_reset(self);
	if (self->has_track)
	{
		media_track_close(&self->track);
		self->has_track = false;
	}
	iw3_media_info_free(&self->info);
	iw3_media_info_init(&self->info);
	self->error[0] = '\0';

	media_ffmpeg_input input;
	const int code = media_ffmpeg_input_open(&input, path, cancel, gen);
	if (code < 0)
	{
		format_av_error("Could not read the media", code, dd_slice_of(self->error, sizeof(self->error)));
		media_ffmpeg_input_close(&input);
		return false;
	}

	populate_media_info(input.format, &self->info);
	const AVStream* selected = media_chosen(input.format, AVMEDIA_TYPE_VIDEO, stream);
	if (selected == NULL)
	{
		format_av_error("No supported video could be decoded", AVERROR_DECODER_NOT_FOUND,
		                dd_slice_of(self->error, sizeof(self->error)));
		media_ffmpeg_input_close(&input);
		return false;
	}

	const AVStream* text = (subtitle >= 0 && (uint32_t)subtitle < input.format->nb_streams)
	                           ? input.format->streams[subtitle]
	                           : NULL;
	self->planar = output.planar;
	self->gpu_presentation = output.gpu;
	self->converter.allow_gpu = output.gpu;
	const int tcode = media_track_open(&self->track, &input, selected, text, output.gpu);
	if (tcode < 0)
	{
		format_av_error("No supported video could be decoded", tcode, dd_slice_of(self->error, sizeof(self->error)));
		media_track_close(&self->track);
		return false;
	}
	self->has_track = true;
	return true;
}

const iw3_media_info* iw3_media_video_reader_info(const iw3_media_video_reader* self)
{
	return self != NULL ? &self->info : NULL;
}

dd_string iw3_media_video_reader_error(const iw3_media_video_reader* self)
{
	return self != NULL ? iw3_cs(self->error) : iw3_string_empty();
}

int32_t iw3_media_video_reader_stream_index(const iw3_media_video_reader* self)
{
	return (self != NULL && self->has_track) ? self->track.stream->index : -1;
}

int32_t iw3_media_video_reader_subtitle_index(const iw3_media_video_reader* self)
{
	return (self != NULL && self->has_track && self->track.subtitles != NULL) ? self->track.subtitles->index : -1;
}

void iw3_media_video_reader_take_subtitles(iw3_media_video_reader* self, iw3_array* out_events)
{
	if (self == NULL || !self->has_track || out_events == NULL)
	{
		return;
	}
	(void)iw3_array_copy(out_events, &self->track.said);
	iw3_array_clear(&self->track.said);
}

void iw3_media_video_reader_publish_rendered_subtitles(iw3_media_video_reader* self, iw3_subtitle_events* store)
{
	if (self == NULL || !self->has_track || self->track.rendered_subtitles.count == 0)
	{
		return;
	}
	media_track* t = &self->track;
	const ld_size video = {t->codec->width, t->codec->height};
	if (video.width > 0 && video.height > 0)
	{
		iw3_subtitle_events_set_layout(store, video);
		for (size_t i = 0; i < t->rendered_subtitles.count; ++i)
		{
			iw3_subtitle_event* event = iw3_array_at(&t->rendered_subtitles, i);
			if (event->has_text)
			{
				iw3_render_subtitle_text(&event->text, &t->subtitle_script, video, &event->bitmaps);
			}
			else
			{
				iw3_subtitle_events_end_open(store, event->start);
				iw3_render_subtitle_images(&event->images, event->canvas, video, &event->bitmaps);
			}
			if (event->bitmaps.count != 0)
			{
				iw3_subtitle_events_add(store, event);
			}
		}
	}
	media_track_clear_rendered_subtitles(t);
}

static int64_t reader_frame_duration(const iw3_media_video_reader* self)
{
	const AVFrame* frame = self->track.frame;
	const int64_t duration = media_time_in_ticks(frame->duration, self->track.stream->time_base);
	if (duration > 0)
	{
		return duration;
	}
	const AVRational rate = self->track.stream->avg_frame_rate;
	const AVRational tick_time = {1, IW3_TICKS_PER_SECOND};
	return (rate.num > 0 && rate.den > 0) ? av_rescale_q(1, av_inv_q(rate), tick_time) : IW3_TICKS_PER_SECOND / 30;
}

/* Whether a frame is worth its conversion. On time, every frame is. Running late - two frames behind the deadline -
   only one a tenth of a second is, so the picture keeps moving while the decoder catches up; and past a tenth of a
   second behind during playback, the decoder drops the frames no other frame references. */
static bool reader_keep_frame(iw3_media_video_reader* self, int64_t time, int64_t duration)
{
	const bool late = self->deadline != INT64_MIN && time + 2 * duration <= self->deadline;
	self->track.codec->skip_frame = (late && self->drop_decode && self->deadline - time >= IW3_CATCH_UP_TICKS)
	                                    ? AVDISCARD_NONREF
	                                    : AVDISCARD_DEFAULT;
	if (late && self->kept_time != INT64_MIN && time >= self->kept_time && time - self->kept_time < IW3_CATCH_UP_TICKS)
	{
		return false;
	}
	self->kept_time = late ? time : INT64_MIN;
	return true;
}

static dd_orientation reader_orientation(const iw3_media_video_reader* self)
{
	const AVFrameSideData* fside = av_frame_get_side_data(self->track.frame, AV_FRAME_DATA_DISPLAYMATRIX);
	if (fside != NULL)
	{
		return calc_orientation_impl(turn_from_display_matrix(fside->data, fside->size));
	}
	const AVCodecParameters* par = self->track.stream->codecpar;
	const AVPacketSideData* pside = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data,
	                                                        AV_PKT_DATA_DISPLAYMATRIX);
	return pside != NULL ? calc_orientation_impl(turn_from_display_matrix(pside->data, pside->size))
	                     : DD_ORIENTATION_TOP_LEFT;
}

static dd_pixel_format reader_format(const iw3_media_video_reader* self, const AVFrame* frame, int32_t width,
                                     int32_t height)
{
	if (self->planar && width == frame->width && height == frame->height && width % 2 == 0 && height % 2 == 0 &&
	    !media_is_hdr(frame))
	{
		if (frame->format == AV_PIX_FMT_NV12 || frame->format == AV_PIX_FMT_YUV420P ||
		    frame->format == AV_PIX_FMT_YUVJ420P)
		{
			return DD_PIXEL_NV12;
		}
		if (frame->format == AV_PIX_FMT_P010LE || frame->format == AV_PIX_FMT_YUV420P10LE)
		{
			return DD_PIXEL_P010;
		}
	}
	return DD_PIXEL_BGRX8;
}

static bool reader_planes(media_converter* converter, const AVFrame* frame, iw3_image* img)
{
	iw3_av_frame_color_space(frame, &img->matrix, &img->limited_range);
	img->siting = iw3_av_chroma_siting(frame->chroma_location);
	const enum AVPixelFormat format = img->pixels.format == DD_PIXEL_NV12 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_P010LE;
	uint8_t* planes[4] = {img->pixels.pixels, img->pixels.chroma, NULL, NULL};
	const int strides[4] = {(int)img->pixels.stride, (int)img->pixels.chroma_stride, 0, 0};
	if (frame->format == format)
	{
		av_image_copy(planes, strides, (const uint8_t* const*)frame->data, frame->linesize, format, frame->width,
		              frame->height);
		return true;
	}
	SwsContext* scaler = media_converter_scaler(converter, frame, frame->width, frame->height, format, SWS_POINT, 1);
	if (scaler == NULL)
	{
		return false;
	}
	const int* coefficients = scaler_coefficients(img->matrix);
	const int full = img->limited_range ? 0 : 1;
	return sws_setColorspaceDetails(scaler, coefficients, full, coefficients, full, 0, 1 << 16, 1 << 16) >= 0 &&
	       sws_scale(scaler, (const uint8_t* const*)frame->data, frame->linesize, 0, frame->height, planes, strides) ==
	           frame->height;
}

/* The decoded frame, scaled to fit limit - rotated by a quarter turn when the stream says so - into a picture from
   the reader's pool. */
static bool reader_convert(iw3_media_video_reader* self, iw3_media_video_frame* result, ld_size limit)
{
	const AVFrame* frame = self->track.frame;
	if (!media_usable_size(frame->width, frame->height) || limit.width <= 0 || limit.height <= 0)
	{
		format_av_error("The video picture exceeds the playback size limit", AVERROR(EINVAL),
		                dd_slice_of(self->error, sizeof(self->error)));
		return false;
	}

	const dd_orientation orient = reader_orientation(self);
	const bool quarter = orient == DD_ORIENTATION_RIGHT_TOP || orient == DD_ORIENTATION_LEFT_BOTTOM ||
	                     orient == DD_ORIENTATION_LEFT_TOP || orient == DD_ORIENTATION_RIGHT_BOTTOM;
	const double aspect = (frame->sample_aspect_ratio.num > 0 && frame->sample_aspect_ratio.den > 0)
	                          ? av_q2d(frame->sample_aspect_ratio)
	                          : 1.0;
	const double clamped_aspect = iw3_clamp_f64(aspect, 0.125, 8.0);
	const double square_width = (double)frame->width * clamped_aspect;
	const double rx = (double)(quarter ? limit.height : limit.width) / square_width;
	const double ry = (double)(quarter ? limit.width : limit.height) / (double)frame->height;
	double ratio = 1.0;
	if (rx < ratio)
	{
		ratio = rx;
	}
	if (ry < ratio)
	{
		ratio = ry;
	}
	const int32_t width = iw3_max_i32(1, (int32_t)llround(square_width * ratio));
	const int32_t height = iw3_max_i32(1, (int32_t)llround((double)frame->height * ratio));

	const dd_pixel_format format = reader_format(self, frame, width, height);
	iw3_image* const reused = reader_reuse_handed_back(self, result->picture, format, width, height);
	iw3_image* img = reused != NULL ? reused : reader_acquire_picture(self, format, width, height);
	if (img == NULL)
	{
		format_av_error("Cannot allocate the video picture", AVERROR(ENOMEM),
		                dd_slice_of(self->error, sizeof(self->error)));
		return false;
	}
	const bool converted = dd_pixel_is_planar(format)
	                           ? reader_planes(&self->converter, frame, img)
	                           : media_converter_convert(&self->converter, frame, img->pixels, SWS_BILINEAR, 0);
	if (!converted)
	{
		if (reused == NULL)
		{
			iw3_image_release(img);
		}
		format_av_error("Cannot convert the video pixels", AVERROR_INVALIDDATA,
		                dd_slice_of(self->error, sizeof(self->error)));
		return false;
	}
	img->orientation = orient;
	if (reused == NULL)
	{
		iw3_image_release(result->picture);
		result->picture = img;
	}
	return true;
}

/* Only an unscaled, upright picture can go straight from the decoder to the texture table. */
static bool reader_video_surface(iw3_media_video_reader* self, iw3_media_video_frame* result, ld_size limit)
{
	const AVFrame* frame = self->track.frame;
	const AVRational aspect = frame->sample_aspect_ratio;
	if (!self->gpu_presentation || frame->format != AV_PIX_FMT_D3D11 || frame->hw_frames_ctx == NULL ||
	    !media_usable_size(frame->width, frame->height) || frame->width > limit.width || frame->height > limit.height ||
	    (aspect.num > 0 && aspect.den > 0 && aspect.num != aspect.den) ||
	    reader_orientation(self) > DD_ORIENTATION_TOP_LEFT)
	{
		return false;
	}
	const bool hdr = media_is_hdr(frame);
	const iw3_tone_map_lut* lut = hdr ? media_converter_lut(&self->converter, frame) : NULL;
	if (hdr && lut == NULL)
	{
		return false;
	}
	const draw_tone_map map = iw3_tone_map_lut_view(lut);
	dd_yuv_matrix matrix = DD_YUV_DEFAULT;
	bool limited = true;
	iw3_av_frame_color_space(frame, &matrix, &limited);
	const dd_chroma_siting siting = iw3_av_chroma_siting(frame->chroma_location);
	pf_video_surface* video = NULL;
	if (pf_video_surface_create(iw3_alloc(), frame->data[0], (uint32_t)(uintptr_t)frame->data[1], frame->width,
	                            frame->height, matrix, siting, limited, hdr ? &map : NULL, &video) != DD_OK)
	{
		return false;
	}
	iw3_image* image = iw3_image_from_video(video, frame->width, frame->height);
	if (image == NULL)
	{
		return false;
	}
	iw3_image_release(result->picture);
	result->picture = image;
	return true;
}

static int reader_download(iw3_media_video_reader* self)
{
	AVFrame* frame = self->track.frame;
	if (frame->hw_frames_ctx == NULL)
	{
		return 0;
	}
	if (self->downloaded == NULL)
	{
		self->downloaded = av_frame_alloc();
		if (self->downloaded == NULL)
		{
			return AVERROR(ENOMEM);
		}
	}
	AVFrame* cpu = self->downloaded;
	av_frame_unref(cpu);
	const int transfer = av_hwframe_transfer_data(cpu, frame, 0);
	const int code = transfer < 0 ? transfer : av_frame_copy_props(cpu, frame);
	if (code >= 0)
	{
		av_frame_unref(frame);
		av_frame_move_ref(frame, cpu);
	}
	return code;
}

/* A lost device must not end playback. Reopen just the video codec and decode back to the current timestamp. */
static bool reader_recover(media_track* t, int64_t time)
{
	if (t->codec->hw_device_ctx == NULL || media_input_stopped(&t->input))
	{
		return false;
	}
	const AVCodec* software = avcodec_find_decoder(t->stream->codecpar->codec_id);
	if (software == NULL)
	{
		return false;
	}
	iw3_log(iw3_cs("video reader"), iw3_cs("hardware decoding stopped - resuming in software"));
	AVCodecContext* hardware = t->codec;
	if (media_open_codec(t, software, NULL) < 0 || !media_track_seek(t, time))
	{
		avcodec_free_context(&t->codec);
		t->codec = hardware;
		return false;
	}
	avcodec_free_context(&hardware);
	hold_decode_guard(&t->hw_guard, false);
	return true;
}

iw3_media_read_result iw3_media_video_reader_read(iw3_media_video_reader* self, iw3_media_video_frame* result,
                                                  ld_size limit)
{
	if (self == NULL || !self->has_track)
	{
		return IW3_MEDIA_READ_END;
	}
	int64_t resume = INT64_MIN;
	for (;;)
	{
		const int read = media_track_read(&self->track);
		if (read == AVERROR_EOF)
		{
			return IW3_MEDIA_READ_END;
		}
		if (read < 0)
		{
			resume = self->track.next_time;
			if (reader_recover(&self->track, resume))
			{
				continue;
			}
			format_av_error("Video decoding stopped", read, dd_slice_of(self->error, sizeof(self->error)));
			return IW3_MEDIA_READ_FAILED;
		}

		const int64_t duration = reader_frame_duration(self);
		const int64_t time = media_track_time(&self->track);
		self->track.next_time = time + (duration > 1 ? duration : 1);
		if (time < resume || !reader_keep_frame(self, time, duration))
		{
			continue;
		}
		const bool resident = reader_video_surface(self, result, limit);
		const int download = resident ? 0 : reader_download(self);
		if (download < 0)
		{
			resume = time;
			if (reader_recover(&self->track, resume))
			{
				continue;
			}
			format_av_error("Cannot read the hardware picture", download,
			                dd_slice_of(self->error, sizeof(self->error)));
			return IW3_MEDIA_READ_FAILED;
		}
		if (!resident && !reader_convert(self, result, limit))
		{
			return IW3_MEDIA_READ_FAILED;
		}
		result->duration = duration;
		result->time = time;
		return IW3_MEDIA_READ_SAMPLE;
	}
}

void iw3_media_video_reader_set_deadline(iw3_media_video_reader* self, int64_t deadline, bool drop_decode)
{
	if (self != NULL)
	{
		self->deadline = deadline;
		self->drop_decode = drop_decode;
	}
}

bool iw3_media_video_reader_seek(iw3_media_video_reader* self, int64_t time)
{
	if (self == NULL)
	{
		return false;
	}
	const int64_t max_t = self->info.has_duration ? self->info.duration : IW3_MEDIA_MAXIMUM_TIME;
	const int64_t target = time < 0 ? 0 : (time > max_t ? max_t : time);
	self->kept_time = INT64_MIN;
	return !self->has_track || media_track_seek(&self->track, target);
}

/* ---- AudioReader --------------------------------------------------------------------------------------------- */

struct iw3_media_audio_reader
{
	iw3_media_info info;
	char error[IW3_LINE_CAP];
	media_track track;
	bool has_track;
	SwrContext* resample;
	AVChannelLayout source_layout;
	AVChannelLayout target_layout;
	int32_t source_rate;
	int32_t source_format;
	iw3_media_audio_format target;
	bool have_audio_time;
};

static enum AVSampleFormat media_to_av_sample_format(iw3_media_sample_format format)
{
	switch (format)
	{
	case IW3_MEDIA_SAMPLE_INT16: return AV_SAMPLE_FMT_S16;
	case IW3_MEDIA_SAMPLE_INT32: return AV_SAMPLE_FMT_S32;
	case IW3_MEDIA_SAMPLE_FLOAT32: return AV_SAMPLE_FMT_FLT;
	}
	return AV_SAMPLE_FMT_FLT;
}

iw3_media_audio_reader* iw3_media_audio_reader_create(void)
{
	iw3_media_audio_reader* self = (iw3_media_audio_reader*)dd_alloc(iw3_alloc(), sizeof(*self));
	if (self == NULL)
	{
		return NULL;
	}
	memset(self, 0, sizeof(*self));
	iw3_media_info_init(&self->info);
	self->source_format = -1;
	return self;
}

void iw3_media_audio_reader_destroy(iw3_media_audio_reader* self)
{
	if (self == NULL)
	{
		return;
	}
	swr_free(&self->resample);
	av_channel_layout_uninit(&self->source_layout);
	av_channel_layout_uninit(&self->target_layout);
	if (self->has_track)
	{
		media_track_close(&self->track);
	}
	iw3_media_info_free(&self->info);
	dd_free(iw3_alloc(), self, sizeof(*self));
}

bool iw3_media_audio_reader_open(iw3_media_audio_reader* self, dd_string path, const iw3_cancel* cancel, uint32_t gen,
                                 int32_t stream)
{
	if (self == NULL)
	{
		return false;
	}
	swr_free(&self->resample);
	av_channel_layout_uninit(&self->source_layout);
	av_channel_layout_uninit(&self->target_layout);
	self->source_rate = 0;
	self->source_format = -1;
	self->have_audio_time = false;
	if (self->has_track)
	{
		media_track_close(&self->track);
		self->has_track = false;
	}
	iw3_media_info_free(&self->info);
	iw3_media_info_init(&self->info);
	self->error[0] = '\0';

	media_ffmpeg_input input;
	const int code = media_ffmpeg_input_open(&input, path, cancel, gen);
	if (code < 0)
	{
		format_av_error("Could not read the media", code, dd_slice_of(self->error, sizeof(self->error)));
		media_ffmpeg_input_close(&input);
		return false;
	}

	populate_media_info(input.format, &self->info);
	const AVStream* selected = media_chosen(input.format, AVMEDIA_TYPE_AUDIO, stream);
	if (selected == NULL)
	{
		format_av_error("No supported sound could be decoded", AVERROR_DECODER_NOT_FOUND,
		                dd_slice_of(self->error, sizeof(self->error)));
		media_ffmpeg_input_close(&input);
		return false;
	}

	const int tcode = media_track_open(&self->track, &input, selected, NULL, false);
	if (tcode < 0)
	{
		format_av_error("No supported sound could be decoded", tcode, dd_slice_of(self->error, sizeof(self->error)));
		media_track_close(&self->track);
		return false;
	}
	self->has_track = true;
	return true;
}

const iw3_media_info* iw3_media_audio_reader_info(const iw3_media_audio_reader* self)
{
	return self != NULL ? &self->info : NULL;
}

dd_string iw3_media_audio_reader_error(const iw3_media_audio_reader* self)
{
	return self != NULL ? iw3_cs(self->error) : iw3_string_empty();
}

int32_t iw3_media_audio_reader_stream_index(const iw3_media_audio_reader* self)
{
	return (self != NULL && self->has_track) ? self->track.stream->index : -1;
}

bool iw3_media_audio_reader_decode_audio(iw3_media_audio_reader* self, const iw3_media_audio_format* format)
{
	if (self == NULL || !self->has_track || format == NULL || format->sample_rate < 1000u ||
	    format->sample_rate > 384000u || format->channels == 0u || format->channels > 32u)
	{
		return false;
	}

	av_channel_layout_uninit(&self->target_layout);
	if (format->channel_mask == 0u || av_channel_layout_from_mask(&self->target_layout, format->channel_mask) < 0 ||
	    self->target_layout.nb_channels != (int32_t)format->channels)
	{
		av_channel_layout_uninit(&self->target_layout);
		av_channel_layout_default(&self->target_layout, (int32_t)format->channels);
	}
	swr_free(&self->resample);
	self->target = *format;
	self->have_audio_time = false;
	return true;
}

static int audio_reader_configure_resample(iw3_media_audio_reader* self, const AVFrame* frame)
{
	const int32_t channels = frame->ch_layout.nb_channels;
	if (channels < 1 || channels > 32 || frame->sample_rate < 1000 || frame->sample_rate > 384000 ||
	    frame->nb_samples <= 0 || frame->nb_samples > 2 * frame->sample_rate || frame->extended_data == NULL)
	{
		return AVERROR_INVALIDDATA;
	}
	AVChannelLayout layout;
	memset(&layout, 0, sizeof(layout));
	if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
	{
		av_channel_layout_default(&layout, channels);
	}
	else
	{
		const int cr = av_channel_layout_copy(&layout, &frame->ch_layout);
		if (cr < 0)
		{
			return cr;
		}
	}

	if (self->resample != NULL && frame->sample_rate == self->source_rate && frame->format == self->source_format &&
	    av_channel_layout_compare(&self->source_layout, &layout) == 0)
	{
		av_channel_layout_uninit(&layout);
		return 0;
	}

	swr_free(&self->resample);
	av_channel_layout_uninit(&self->source_layout);
	self->source_layout = layout;
	self->source_rate = frame->sample_rate;
	self->source_format = frame->format;
	self->have_audio_time = false;

	const int r = swr_alloc_set_opts2(&self->resample, &self->target_layout,
	                                  media_to_av_sample_format(self->target.format), (int)self->target.sample_rate,
	                                  &self->source_layout, (enum AVSampleFormat)self->source_format, self->source_rate,
	                                  0, NULL);
	return r < 0 ? r : swr_init(self->resample);
}

iw3_media_read_result iw3_media_audio_reader_read(iw3_media_audio_reader* self, iw3_media_audio_block* block)
{
	if (self == NULL || !self->has_track || self->target.sample_rate == 0u || block == NULL)
	{
		return IW3_MEDIA_READ_END;
	}
	iw3_array_clear(&block->samples);

	for (;;)
	{
		const int read = media_track_read(&self->track);
		if (read < 0 && read != AVERROR_EOF)
		{
			format_av_error("Audio decoding stopped", read, dd_slice_of(self->error, sizeof(self->error)));
			return IW3_MEDIA_READ_FAILED;
		}
		const bool end = read == AVERROR_EOF;
		const AVFrame* frame = self->track.frame;
		if (end && self->resample == NULL)
		{
			return IW3_MEDIA_READ_END;
		}
		if (!end)
		{
			const int cfg = audio_reader_configure_resample(self, frame);
			if (cfg < 0)
			{
				format_av_error("Cannot convert the audio format", cfg, dd_slice_of(self->error, sizeof(self->error)));
				return IW3_MEDIA_READ_FAILED;
			}
		}

		const int64_t delay = swr_get_delay(self->resample, IW3_TICKS_PER_SECOND);
		const int64_t time = end ? self->track.next_time : media_track_time(&self->track) - delay;
		const int64_t diff = time >= self->track.next_time ? time - self->track.next_time
		                                                   : self->track.next_time - time;
		if (!self->have_audio_time || diff > IW3_TICKS_PER_SECOND / 20)
		{
			self->track.next_time = time;
		}
		self->have_audio_time = true;

		const int capacity = swr_get_out_samples(self->resample, end ? 0 : frame->nb_samples);
		if (capacity < 0 || capacity > (int)(2u * self->target.sample_rate + 4096u))
		{
			format_av_error("The audio block exceeds the playback size limit", AVERROR(EINVAL),
			                dd_slice_of(self->error, sizeof(self->error)));
			return IW3_MEDIA_READ_FAILED;
		}

		const uint32_t fb = iw3_media_audio_format_frame_bytes(&self->target);
		const size_t cap_bytes = (size_t)capacity * fb;
		if (iw3_array_reserve(&block->samples, cap_bytes) != DD_OK)
		{
			return IW3_MEDIA_READ_FAILED;
		}
		block->samples.count = cap_bytes;

		uint8_t* output = block->samples.p;
		const uint8_t* planes[32] = {0};
		if (!end)
		{
			const int32_t plane_count = av_sample_fmt_is_planar((enum AVSampleFormat)frame->format)
			                                ? frame->ch_layout.nb_channels
			                                : 1;
			for (int32_t p = 0; p < plane_count && p < 32; ++p)
			{
				planes[p] = frame->extended_data[p];
			}
		}

		const int samples = end ? swr_convert(self->resample, &output, capacity, NULL, 0)
		                        : swr_convert(self->resample, &output, capacity, (const uint8_t* const*)planes,
		                                      frame->nb_samples);
		if (samples < 0)
		{
			format_av_error("Cannot resample audio", samples, dd_slice_of(self->error, sizeof(self->error)));
			return IW3_MEDIA_READ_FAILED;
		}
		block->samples.count = (size_t)samples * fb;
		if (samples == 0)
		{
			if (end)
			{
				return IW3_MEDIA_READ_END;
			}
			continue;
		}
		block->time = self->track.next_time;
		const AVRational rate_tb = {1, (int)self->target.sample_rate};
		const AVRational tick_tb = {1, IW3_TICKS_PER_SECOND};
		self->track.next_time += av_rescale_q(samples, rate_tb, tick_tb);
		return IW3_MEDIA_READ_SAMPLE;
	}
}

bool iw3_media_audio_reader_seek(iw3_media_audio_reader* self, int64_t time)
{
	if (self == NULL)
	{
		return false;
	}
	const int64_t max_t = self->info.has_duration ? self->info.duration : IW3_MEDIA_MAXIMUM_TIME;
	const int64_t target = time < 0 ? 0 : (time > max_t ? max_t : time);
	const bool sought = !self->has_track || media_track_seek(&self->track, target);
	swr_free(&self->resample);
	self->have_audio_time = false;
	return sought;
}

/* ---- SoftwareDecoder & Probe --------------------------------------------------------------------------------- */

struct iw3_media_software_decoder
{
	iw3_media_info info;
	char error[IW3_LINE_CAP];
	iw3_media_video_reader* video;
	iw3_media_audio_reader* audio;
};

iw3_media_software_decoder* iw3_media_software_decoder_create(void)
{
	iw3_media_software_decoder* self = (iw3_media_software_decoder*)dd_alloc(iw3_alloc(), sizeof(*self));
	if (self == NULL)
	{
		return NULL;
	}
	memset(self, 0, sizeof(*self));
	iw3_media_info_init(&self->info);
	return self;
}

void iw3_media_software_decoder_destroy(iw3_media_software_decoder* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_media_video_reader_destroy(self->video);
	iw3_media_audio_reader_destroy(self->audio);
	iw3_media_info_free(&self->info);
	dd_free(iw3_alloc(), self, sizeof(*self));
}

bool iw3_media_software_decoder_open(iw3_media_software_decoder* self, dd_string path, const iw3_cancel* cancel,
                                     uint32_t gen, bool video_only)
{
	if (self == NULL)
	{
		return false;
	}
	iw3_media_video_reader_destroy(self->video);
	self->video = NULL;
	iw3_media_audio_reader_destroy(self->audio);
	self->audio = NULL;
	iw3_media_info_free(&self->info);
	iw3_media_info_init(&self->info);
	self->error[0] = '\0';

	iw3_media_video_reader* video = iw3_media_video_reader_create();
	if (video == NULL)
	{
		return false;
	}
	const bool video_opened = iw3_media_video_reader_open(video, path, cancel, gen, -1, -1, (iw3_video_output){0});
	(void)iw3_media_info_copy(&self->info, iw3_media_video_reader_info(video));
	if (cancel != NULL && iw3_cancelled(cancel, gen))
	{
		iw3_media_video_reader_destroy(video);
		return false;
	}
	if (video_opened)
	{
		self->video = video;
	}
	else
	{
		(void)iw3_text_copy(dd_slice_of(self->error, sizeof(self->error)), iw3_media_video_reader_error(video));
		iw3_media_video_reader_destroy(video);
	}

	const bool try_audio = !video_only && (self->video != NULL || self->info.has_audio ||
	                                       txt_contains(iw3_cs(self->error), iw3_cs("No supported video")));
	if (try_audio)
	{
		iw3_media_audio_reader* audio = iw3_media_audio_reader_create();
		if (audio != NULL)
		{
			if (iw3_media_audio_reader_open(audio, path, cancel, gen, -1))
			{
				if (!video_opened)
				{
					(void)iw3_media_info_copy(&self->info, iw3_media_audio_reader_info(audio));
				}
				self->audio = audio;
			}
			else
			{
				if (self->video == NULL)
				{
					(void)iw3_text_copy(dd_slice_of(self->error, sizeof(self->error)),
					                    iw3_media_audio_reader_error(audio));
				}
				iw3_media_audio_reader_destroy(audio);
			}
		}
	}

	if (self->video != NULL || self->audio != NULL)
	{
		self->error[0] = '\0';
		return true;
	}
	if (self->error[0] == '\0')
	{
		(void)iw3_text_copy(dd_slice_of(self->error, sizeof(self->error)),
		                    iw3_cs("No supported track could be decoded"));
	}
	return false;
}

const iw3_media_info* iw3_media_software_decoder_info(const iw3_media_software_decoder* self)
{
	return self != NULL ? &self->info : NULL;
}

bool iw3_media_software_decoder_has_video(const iw3_media_software_decoder* self)
{
	return self != NULL && self->video != NULL;
}

bool iw3_media_software_decoder_has_audio(const iw3_media_software_decoder* self)
{
	return self != NULL && self->audio != NULL;
}

dd_string iw3_media_software_decoder_error(const iw3_media_software_decoder* self)
{
	if (self == NULL)
	{
		return iw3_string_empty();
	}
	if (self->error[0] == '\0')
	{
		if (self->video != NULL)
		{
			const dd_string ve = iw3_media_video_reader_error(self->video);
			if (ve.len > 0)
			{
				return ve;
			}
		}
		if (self->audio != NULL)
		{
			return iw3_media_audio_reader_error(self->audio);
		}
	}
	return iw3_cs(self->error);
}

bool iw3_media_software_decoder_decode_audio(iw3_media_software_decoder* self, const iw3_media_audio_format* format)
{
	return self != NULL && self->audio != NULL && iw3_media_audio_reader_decode_audio(self->audio, format);
}

iw3_media_read_result iw3_media_software_decoder_read_video(iw3_media_software_decoder* self,
                                                            iw3_media_video_frame* frame, ld_size limit)
{
	return (self != NULL && self->video != NULL) ? iw3_media_video_reader_read(self->video, frame, limit)
	                                             : IW3_MEDIA_READ_END;
}

iw3_media_read_result iw3_media_software_decoder_read_audio(iw3_media_software_decoder* self,
                                                            iw3_media_audio_block* block)
{
	return (self != NULL && self->audio != NULL) ? iw3_media_audio_reader_read(self->audio, block) : IW3_MEDIA_READ_END;
}

bool iw3_media_software_decoder_seek(iw3_media_software_decoder* self, int64_t time)
{
	if (self == NULL)
	{
		return false;
	}
	const bool v = self->video == NULL || iw3_media_video_reader_seek(self->video, time);
	const bool a = self->audio == NULL || iw3_media_audio_reader_seek(self->audio, time);
	return v && a;
}

void iw3_media_probe_software(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_media_info* out)
{
	iw3_media_info_init(out);
	media_ffmpeg_input input;
	const int code = media_ffmpeg_input_open(&input, path, cancel, gen);
	if (code < 0)
	{
		format_av_error("Could not read the media", code, dd_slice_of(out->error, sizeof(out->error)));
		media_ffmpeg_input_close(&input);
		return;
	}
	populate_media_info(input.format, out);
	if (!out->has_video && !out->has_audio)
	{
		(void)iw3_text_copy(dd_slice_of(out->error, sizeof(out->error)), iw3_cs("No audio or video track was found."));
	}
	media_ffmpeg_input_close(&input);
}

const iw3_image* iw3_media_picture_at(iw3_media_video_reader* reader, int64_t time, ld_size limit,
                                      const iw3_cancel* cancel, uint32_t gen)
{
	if (reader == NULL || !iw3_media_video_reader_seek(reader, time))
	{
		return NULL;
	}
	iw3_media_video_frame frame;
	iw3_media_video_frame_init(&frame);
	iw3_media_read_result result = IW3_MEDIA_READ_END;
	bool read = false;
	while ((cancel == NULL || !iw3_cancelled(cancel, gen)) &&
	       (result = iw3_media_video_reader_read(reader, &frame, limit)) == IW3_MEDIA_READ_SAMPLE)
	{
		read = true;
		if (frame.time + frame.duration > time)
		{
			const iw3_image* pic = iw3_image_retain(frame.picture);
			iw3_media_video_frame_free(&frame);
			return pic;
		}
	}
	const iw3_image* pic = (read && result == IW3_MEDIA_READ_END) ? iw3_image_retain(frame.picture) : NULL;
	iw3_media_video_frame_free(&frame);
	return pic;
}

/* ---- Top-level probe, poster, and unified Decoder ------------------------------------------------------------ */

void iw3_media_probe(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_media_info* out)
{
	iw3_media_info_init(out);
	if (cancel != NULL && iw3_cancelled(cancel, gen))
	{
		return;
	}
	iw3_media_probe_software(path, cancel, gen, out);
	if (cancel != NULL && iw3_cancelled(cancel, gen))
	{
		iw3_media_info_free(out);
		return;
	}
	if (out->has_audio || out->has_video)
	{
		return;
	}

	iw3_media_info native;
	iw3_media_system_probe(path, cancel, gen, &native);
	if (cancel != NULL && iw3_cancelled(cancel, gen))
	{
		iw3_media_info_free(&native);
		iw3_media_info_free(out);
		return;
	}
	if (native.has_audio || native.has_video)
	{
		iw3_media_info_free(out);
		*out = native;
		return;
	}
	iw3_media_info_free(&native);
}

iw3_image* iw3_media_poster(dd_string path, int32_t max_width, int32_t max_height, const iw3_cancel* cancel,
                            uint32_t gen)
{
	if ((cancel != NULL && iw3_cancelled(cancel, gen)) || max_width <= 0 || max_height <= 0)
	{
		return NULL;
	}

	iw3_media_software_decoder* dec = iw3_media_software_decoder_create();
	if (dec != NULL && iw3_media_software_decoder_open(dec, path, cancel, gen, true))
	{
		iw3_media_video_frame frame;
		iw3_media_video_frame_init(&frame);
		const ld_size lim = {max_width, max_height};
		if (iw3_media_software_decoder_read_video(dec, &frame, lim) == IW3_MEDIA_READ_SAMPLE && frame.picture != NULL &&
		    (cancel == NULL || !iw3_cancelled(cancel, gen)))
		{
			iw3_image* copy = iw3_image_copy(iw3_image_view(frame.picture));
			if (copy != NULL)
			{
				for (int32_t y = 0; y < copy->pixels.height; ++y)
				{
					uint8_t* row = copy->pixels.pixels + (size_t)y * (size_t)copy->pixels.stride;
					for (int32_t x = 0; x < copy->pixels.width; ++x)
					{
						row[(size_t)x * 4u + 3u] = 0xFFu;
					}
				}
			}
			iw3_media_video_frame_free(&frame);
			iw3_media_software_decoder_destroy(dec);
			return copy;
		}
		iw3_media_video_frame_free(&frame);
	}
	iw3_media_software_decoder_destroy(dec);

	if (cancel != NULL && iw3_cancelled(cancel, gen))
	{
		return NULL;
	}
	return iw3_media_system_poster(path, max_width, max_height, cancel, gen);
}

struct iw3_media_decoder
{
	iw3_media_software_decoder* bundled;
	iw3_media_system_decoder* fallback;
	char notice[IW3_LINE_CAP];
	bool using_bundled;
};

iw3_media_decoder* iw3_media_decoder_create(void)
{
	iw3_media_decoder* self = (iw3_media_decoder*)dd_alloc(iw3_alloc(), sizeof(*self));
	if (self == NULL)
	{
		return NULL;
	}
	memset(self, 0, sizeof(*self));
	self->bundled = iw3_media_software_decoder_create();
	if (self->bundled == NULL)
	{
		dd_free(iw3_alloc(), self, sizeof(*self));
		return NULL;
	}
	return self;
}

void iw3_media_decoder_destroy(iw3_media_decoder* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_media_software_decoder_destroy(self->bundled);
	iw3_media_system_decoder_destroy(self->fallback);
	dd_free(iw3_alloc(), self, sizeof(*self));
}

bool iw3_media_decoder_open(iw3_media_decoder* self, dd_string path, const iw3_cancel* cancel, uint32_t gen)
{
	if (self == NULL)
	{
		return false;
	}
	iw3_media_system_decoder_destroy(self->fallback);
	self->fallback = NULL;
	self->notice[0] = '\0';

	self->using_bundled = iw3_media_software_decoder_open(self->bundled, path, cancel, gen, false);
	const iw3_media_info* info = iw3_media_software_decoder_info(self->bundled);
	const bool missing_video = info != NULL && info->has_video && !iw3_media_software_decoder_has_video(self->bundled);

	if ((cancel == NULL || !iw3_cancelled(cancel, gen)) && (!self->using_bundled || missing_video))
	{
		iw3_media_system_decoder* fb = iw3_media_system_open(path, true);
		if (fb != NULL && (!missing_video || iw3_media_system_decoder_has_video(fb)))
		{
			self->fallback = fb;
			self->using_bundled = false;
			iw3_media_software_decoder_destroy(self->bundled);
			self->bundled = iw3_media_software_decoder_create();
			return true;
		}
		iw3_media_system_decoder_destroy(fb);
	}

	if (self->using_bundled && missing_video)
	{
		(void)iw3_text_copy(dd_slice_of(self->notice, sizeof(self->notice)),
		                    iw3_cs("The video codec is unavailable; playing sound only."));
	}
	else if (self->using_bundled && info != NULL && info->has_audio &&
	         !iw3_media_software_decoder_has_audio(self->bundled))
	{
		(void)iw3_text_copy(dd_slice_of(self->notice, sizeof(self->notice)),
		                    iw3_cs("The audio codec is unavailable; playing video without sound."));
	}

	return (cancel == NULL || !iw3_cancelled(cancel, gen)) && self->using_bundled;
}

bool iw3_media_decoder_decode_audio(iw3_media_decoder* self, const iw3_media_audio_format* format)
{
	if (self == NULL)
	{
		return false;
	}
	return self->using_bundled
	           ? iw3_media_software_decoder_decode_audio(self->bundled, format)
	           : (self->fallback != NULL && iw3_media_system_decoder_decode_audio(self->fallback, format));
}

dd_string iw3_media_decoder_error(const iw3_media_decoder* self)
{
	if (self == NULL)
	{
		return iw3_string_empty();
	}
	return self->fallback != NULL ? iw3_media_system_decoder_error(self->fallback)
	                              : iw3_media_software_decoder_error(self->bundled);
}

dd_string iw3_media_decoder_notice(const iw3_media_decoder* self)
{
	return self != NULL ? iw3_cs(self->notice) : iw3_string_empty();
}

bool iw3_media_decoder_has_video(const iw3_media_decoder* self)
{
	if (self == NULL)
	{
		return false;
	}
	return self->using_bundled ? iw3_media_software_decoder_has_video(self->bundled)
	                           : (self->fallback != NULL && iw3_media_system_decoder_has_video(self->fallback));
}

bool iw3_media_decoder_has_audio(const iw3_media_decoder* self)
{
	if (self == NULL)
	{
		return false;
	}
	return self->using_bundled ? iw3_media_software_decoder_has_audio(self->bundled)
	                           : (self->fallback != NULL && iw3_media_system_decoder_has_audio(self->fallback));
}

bool iw3_media_decoder_can_seek(const iw3_media_decoder* self)
{
	if (self == NULL)
	{
		return false;
	}
	if (self->using_bundled)
	{
		const iw3_media_info* info = iw3_media_software_decoder_info(self->bundled);
		return info != NULL && info->has_duration;
	}
	return self->fallback != NULL && iw3_media_system_decoder_can_seek(self->fallback);
}

bool iw3_media_decoder_duration(const iw3_media_decoder* self, int64_t* out_duration)
{
	if (self == NULL || out_duration == NULL)
	{
		return false;
	}
	if (self->using_bundled)
	{
		const iw3_media_info* info = iw3_media_software_decoder_info(self->bundled);
		if (info != NULL && info->has_duration)
		{
			*out_duration = info->duration;
			return true;
		}
	}
	return self->fallback != NULL && iw3_media_system_decoder_duration(self->fallback, out_duration);
}

iw3_media_read_result iw3_media_decoder_read_video(iw3_media_decoder* self, iw3_media_video_frame* frame)
{
	if (self == NULL)
	{
		return IW3_MEDIA_READ_END;
	}
	const ld_size lim = {1920, 1080};
	if (self->using_bundled)
	{
		return iw3_media_software_decoder_read_video(self->bundled, frame, lim);
	}
	return self->fallback != NULL ? iw3_media_system_decoder_read_video(self->fallback, frame) : IW3_MEDIA_READ_END;
}

iw3_media_read_result iw3_media_decoder_read_audio(iw3_media_decoder* self, iw3_media_audio_block* block)
{
	if (self == NULL)
	{
		return IW3_MEDIA_READ_END;
	}
	if (self->using_bundled)
	{
		return iw3_media_software_decoder_read_audio(self->bundled, block);
	}
	return self->fallback != NULL ? iw3_media_system_decoder_read_audio(self->fallback, block) : IW3_MEDIA_READ_END;
}

bool iw3_media_decoder_seek(iw3_media_decoder* self, int64_t time)
{
	if (self == NULL)
	{
		return false;
	}
	return self->using_bundled ? iw3_media_software_decoder_seek(self->bundled, time)
	                           : (self->fallback != NULL && iw3_media_system_decoder_seek(self->fallback, time));
}

/* ---- Audio resampler & video scaler -------------------------------------------------------------------------- */

struct iw3_audio_resampler
{
	iw3_audio_info stream_info;
	iw3_audio_info frame_info;
	iw3_audio_info output_info;
	SwrContext* aud_resampler;
	uint8_t* out_buffer;
	int32_t out_buffer_size;
	double gain;
};

iw3_audio_resampler* iw3_audio_resampler_create(const iw3_audio_info* info)
{
	if (info == NULL)
	{
		return NULL;
	}
	const dd_allocator* alloc = iw3_alloc();
	iw3_audio_resampler* self = (iw3_audio_resampler*)dd_alloc(alloc, sizeof *self);
	if (self == NULL)
	{
		return NULL;
	}
	memset(self, 0, sizeof *self);
	self->stream_info = iw3_audio_info_copy(info);
	iw3_audio_info_init(&self->frame_info);
	iw3_audio_info_init(&self->output_info);
	self->gain = 1.0;
	return self;
}

struct iw3_av_scaler
{
	media_converter converter;
	AVFrame* progressive;
	dd_arena scratch;
};

iw3_av_scaler* iw3_av_scaler_create(void)
{
	const dd_allocator* alloc = iw3_alloc();
	iw3_av_scaler* self = (iw3_av_scaler*)dd_alloc(alloc, sizeof *self);
	if (self == NULL)
	{
		return NULL;
	}
	memset(self, 0, sizeof *self);
	dd_arena_init_growable(&self->scratch, alloc, 16 * 1024);
	return self;
}

void iw3_av_scaler_destroy(iw3_av_scaler* self)
{
	if (self == NULL)
	{
		return;
	}
	dd_arena_free(&self->scratch);
	av_frame_free(&self->progressive);
	media_converter_free(&self->converter);
	dd_free(iw3_alloc(), self, sizeof *self);
}

static uint64_t scaler_timestamp_from_seconds(double time)
{
	if (!isfinite(time) || time <= 0.0)
	{
		return 0u;
	}
	return (uint64_t)llround(time * (double)IW3_TICKS_PER_SECOND);
}

bool iw3_av_scaler_scale_frame(iw3_av_scaler* self, const struct AVFrame* frame, iw3_image** surface_out,
                               ld_size max_dim, double time, dd_orientation orientation, iw3_av_rational container_sar,
                               bool preserve_alpha, const struct AVFrame* previous, bool second_field)
{
	(void)previous;
	(void)second_field;
	if (self == NULL || frame == NULL || surface_out == NULL || frame->width <= 0 || frame->height <= 0)
	{
		return false;
	}
	*surface_out = NULL;

	const enum AVPixelFormat fmt = (enum AVPixelFormat)frame->format;
	if (fmt == AV_PIX_FMT_NONE)
	{
		return false;
	}

	ld_size disp_dims = {frame->width, frame->height};
	AVRational sar = frame->sample_aspect_ratio;
	if (sar.num == 0 || sar.den == 0 || sar.num == sar.den)
	{
		sar.num = container_sar.num;
		sar.den = container_sar.den;
	}
	if (sar.num > 0 && sar.den > 0 && sar.num != sar.den)
	{
		const int64_t w = (int64_t)frame->width;
		disp_dims.height = (int32_t)iw3_mul_div(w, (int64_t)sar.den * (int64_t)frame->height, (int64_t)sar.num * w);
	}

	const ld_size dst_dims = draw_scale_dimensions_to_size(disp_dims, max_dim, true);
	if (dst_dims.width <= 0 || dst_dims.height <= 0)
	{
		return false;
	}

	dd_yuv_matrix matrix = DD_YUV_DEFAULT;
	bool limited_range = true;
	iw3_av_frame_color_space(frame, &matrix, &limited_range);

	const dd_pixel_format dst_fmt = (preserve_alpha && iw3_av_frame_uses_alpha(frame)) ? DD_PIXEL_BGRA8
	                                                                                   : DD_PIXEL_BGRX8;
	iw3_image* surface = iw3_image_create(dst_fmt, dst_dims.width, dst_dims.height);
	if (surface == NULL)
	{
		return false;
	}
	surface->orientation = orientation;
	surface->limited_range = limited_range;
	surface->timestamp = scaler_timestamp_from_seconds(time);

	/* Thumbnails are already decoded across the pool, so each converts on its own thread. */
	if (!media_converter_convert(&self->converter, frame, surface->pixels, SWS_BICUBIC, 1))
	{
		iw3_image_release(surface);
		return false;
	}
	if (dst_fmt == DD_PIXEL_BGRX8)
	{
		for (int32_t y = 0; y < dst_dims.height; ++y)
		{
			uint8_t* row = surface->pixels.pixels + (size_t)y * (size_t)surface->pixels.stride;
			for (int32_t x = 0; x < dst_dims.width; ++x)
			{
				row[(size_t)x * 4u + 3u] = 0xFFu;
			}
		}
	}
	*surface_out = surface;
	return true;
}

bool iw3_av_scaler_scale_av_frame(iw3_av_scaler* self, const iw3_av_frame* frame, iw3_image** surface_out)
{
	if (self == NULL || frame == NULL || surface_out == NULL)
	{
		return false;
	}
	*surface_out = NULL;
	if (frame->surface != NULL)
	{
		iw3_image* copy = iw3_image_copy(iw3_image_view(frame->surface));
		if (copy == NULL)
		{
			return false;
		}
		copy->timestamp = frame->surface->timestamp;
		*surface_out = copy;
		return true;
	}
	if (frame->frm == NULL)
	{
		return false;
	}
	const ld_size src_dim = {frame->frm->width, frame->frm->height};
	const iw3_av_rational sar = {frame->frm->sample_aspect_ratio.num, frame->frm->sample_aspect_ratio.den};
	return iw3_av_scaler_scale_frame(self, frame->frm, surface_out, src_dim, frame->time, frame->orientation, sar, true,
	                                 NULL, false);
}

/* ---- Verbose FFmpeg media inspection ------------------------------------------------------------------------- */

static void inspect_append_token(char* dst, size_t cap, dd_string token)
{
	if (dst == NULL || cap == 0 || token.len == 0 || token.p == NULL)
	{
		return;
	}
	const size_t cur = strlen(dst);
	if (cur == 0)
	{
		iw3_text_copy(dd_slice_of((uint8_t*)dst, cap), token);
		return;
	}
	if (cur + 2 >= cap)
	{
		return;
	}
	dst[cur] = ' ';
	dst[cur + 1] = ' ';
	dst[cur + 2] = '\0';
	iw3_text_copy(dd_slice_of((uint8_t*)(dst + cur + 2), cap - (cur + 2)), token);
}

static dd_string inspect_matrix_name(int space)
{
	switch (space)
	{
	case AVCOL_SPC_BT709: return iw3_cs("BT.709");
	case AVCOL_SPC_FCC: return iw3_cs("FCC");
	case AVCOL_SPC_BT470BG:
	case AVCOL_SPC_SMPTE170M: return iw3_cs("BT.601");
	case AVCOL_SPC_SMPTE240M: return iw3_cs("SMPTE 240M");
	case AVCOL_SPC_BT2020_NCL: return iw3_cs("BT.2020");
	case AVCOL_SPC_BT2020_CL: return iw3_cs("BT.2020 constant luminance");
	case AVCOL_SPC_ICTCP: return iw3_cs("ICtCp");
	default: return iw3_string_empty();
	}
}

static dd_string inspect_video_colour_text(const AVCodecParameters* codec, dd_slice_u8 out)
{
	const AVPixFmtDescriptor* desc = codec->format == AV_PIX_FMT_NONE
	                                     ? NULL
	                                     : av_pix_fmt_desc_get((enum AVPixelFormat)codec->format);
	if (desc != NULL && ((desc->flags & AV_PIX_FMT_FLAG_RGB) != 0 || desc->nb_components < 3))
	{
		return iw3_string_empty();
	}
	int space = (int)codec->color_space;
	bool assumed = false;
	if (space == AVCOL_SPC_UNSPECIFIED || space == AVCOL_SPC_RESERVED)
	{
		if (codec->width <= 0 || codec->height <= 0)
		{
			return iw3_string_empty();
		}
		if (codec->color_primaries == AVCOL_PRI_BT2020 || codec->color_trc == AVCOL_TRC_SMPTE2084 ||
		    codec->color_trc == AVCOL_TRC_ARIB_STD_B67)
		{
			space = AVCOL_SPC_BT2020_NCL;
		}
		else
		{
			space = (codec->width >= 1280 || codec->height >= 720) ? AVCOL_SPC_BT709 : AVCOL_SPC_BT470BG;
		}
		assumed = true;
	}
	const dd_string name = inspect_matrix_name(space);
	char buf[128];
	if (name.len > 0)
	{
		snprintf(buf, sizeof buf, "%.*s%s%s", (int)name.len, (const char*)name.p,
		         codec->color_range == AVCOL_RANGE_JPEG ? " full range" : "", assumed ? " (assumed)" : "");
	}
	else
	{
		snprintf(buf, sizeof buf, "matrix %d%s%s", space, codec->color_range == AVCOL_RANGE_JPEG ? " full range" : "",
		         assumed ? " (assumed)" : "");
	}
	return iw3_text_copy(out, iw3_cs(buf));
}

static dd_string inspect_audio_sample_type(const AVCodecParameters* codec, dd_slice_u8 out)
{
	int bits = codec->bits_per_raw_sample > 0 ? codec->bits_per_raw_sample : codec->bits_per_coded_sample;
	if (bits > 0)
	{
		char buf[32];
		snprintf(buf, sizeof buf, "%dbit", bits);
		return iw3_text_copy(out, iw3_cs(buf));
	}
	const enum AVSampleFormat sfmt = (enum AVSampleFormat)codec->format;
	if (sfmt == AV_SAMPLE_FMT_U8 || sfmt == AV_SAMPLE_FMT_U8P) return iw3_text_copy(out, iw3_cs("8bit"));
	if (sfmt == AV_SAMPLE_FMT_S16 || sfmt == AV_SAMPLE_FMT_S16P) return iw3_text_copy(out, iw3_cs("16bit"));
	if (sfmt == AV_SAMPLE_FMT_S32 || sfmt == AV_SAMPLE_FMT_S32P) return iw3_text_copy(out, iw3_cs("32bit"));
	if (sfmt == AV_SAMPLE_FMT_FLT || sfmt == AV_SAMPLE_FMT_FLTP) return iw3_text_copy(out, iw3_cs("32bit float"));
	if (sfmt == AV_SAMPLE_FMT_DBL || sfmt == AV_SAMPLE_FMT_DBLP) return iw3_text_copy(out, iw3_cs("64bit float"));
	return iw3_string_empty();
}

void iw3_av_inspect_media(dd_string path, const iw3_cancel* cancel, uint32_t cancel_gen, iw3_verbose_info* out)
{
	if (out == NULL || path.len == 0 || (cancel != NULL && iw3_cancelled(cancel, cancel_gen)))
	{
		return;
	}

	iw3_av_format_decoder* dec = iw3_av_format_decoder_create();
	if (dec == NULL)
	{
		return;
	}
	if (!iw3_av_format_decoder_open_path(dec, path, IW3_MEDIA_INTENT_METADATA) || dec->format_context == NULL)
	{
		iw3_av_format_decoder_destroy(dec);
		return;
	}
	if (cancel != NULL && iw3_cancelled(cancel, cancel_gen))
	{
		iw3_av_format_decoder_destroy(dec);
		return;
	}

	const AVFormatContext* fmt = dec->format_context;
	if (fmt->bit_rate > 0)
	{
		out->bitrate = fmt->bit_rate;
	}

	iw3_verbose_block media_block;
	memset(&media_block, 0, sizeof media_block);
	media_block.standard = IW3_VERBOSE_MEDIA;
	media_block.parsed = true;
	iw3_array_init(&media_block.raw, sizeof(uint8_t));
	iw3_metadata_kv_list_init(&media_block.rows);

	if (fmt->iformat != NULL && fmt->iformat->long_name != NULL)
	{
		iw3_metadata_kv row;
		memset(&row, 0, sizeof row);
		row.key = iw3_cs("Format");
		row.value = iw3_cs(fmt->iformat->long_name);
		row.id = iw3_cs("media.format");
		(void)iw3_metadata_kv_list_add(&media_block.rows, &row);
	}
	for (const AVDictionaryEntry* tag = NULL;
	     (tag = av_dict_get(fmt->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)) != NULL;)
	{
		if (tag->key == NULL || tag->value == NULL || tag->value[0] == '\0')
		{
			continue;
		}
		char id_buf[IW3_LINE_CAP];
		snprintf(id_buf, sizeof id_buf, "media.tag.%s", tag->key);
		iw3_metadata_kv row;
		memset(&row, 0, sizeof row);
		row.key = iw3_cs(tag->key);
		row.value = iw3_cs(tag->value);
		row.id = iw3_cs(id_buf);
		(void)iw3_metadata_kv_list_add(&media_block.rows, &row);
	}

	int32_t audio_track = 0;
	for (unsigned i = 0; i < fmt->nb_streams; ++i)
	{
		const AVStream* st = fmt->streams[i];
		const AVCodecParameters* codec = st->codecpar;
		iw3_verbose_stream s;
		memset(&s, 0, sizeof s);
		s.index = (int32_t)i;
		s.stream_id = (int32_t)i;

		if (codec->codec_type == AVMEDIA_TYPE_VIDEO)
		{
			s.kind = IW3_VERBOSE_STREAM_VIDEO;
		}
		else if (codec->codec_type == AVMEDIA_TYPE_AUDIO)
		{
			s.kind = IW3_VERBOSE_STREAM_AUDIO;
			s.audio_track_number = ++audio_track;
		}
		else if (codec->codec_type == AVMEDIA_TYPE_SUBTITLE)
		{
			s.kind = IW3_VERBOSE_STREAM_SUBTITLE;
		}
		else
		{
			s.kind = IW3_VERBOSE_STREAM_DATA;
		}

		const AVDictionaryEntry* title_tag = av_dict_get(st->metadata, "title", NULL, 0);
		if (title_tag != NULL && title_tag->value != NULL && title_tag->value[0] != '\0')
		{
			iw3_text_copy(dd_slice_of((uint8_t*)s.title, sizeof s.title), iw3_cs(title_tag->value));
		}
		const AVDictionaryEntry* lang_tag = av_dict_get(st->metadata, "language", NULL, 0);
		if (lang_tag != NULL && lang_tag->value != NULL && lang_tag->value[0] != '\0' &&
		    strcmp(lang_tag->value, "und") != 0)
		{
			if (s.title[0] == '\0')
			{
				iw3_text_copy(dd_slice_of((uint8_t*)s.title, sizeof s.title), iw3_cs(lang_tag->value));
			}
			else
			{
				char tmp[IW3_LINE_CAP];
				snprintf(tmp, sizeof tmp, "%.900s (%.100s)", s.title, lang_tag->value);
				iw3_text_copy(dd_slice_of((uint8_t*)s.title, sizeof s.title), iw3_cs(tmp));
			}
		}
		if (s.title[0] == '\0' && s.kind == IW3_VERBOSE_STREAM_AUDIO)
		{
			snprintf(s.title, sizeof s.title, "Track %" PRId32, s.audio_track_number);
		}

		const char* cname = avcodec_get_name(codec->codec_id);
		if (cname != NULL)
		{
			iw3_text_copy(dd_slice_of((uint8_t*)s.codec, sizeof s.codec), iw3_cs(cname));
		}
		if (codec->codec_tag != 0)
		{
			char tag_buf[AV_FOURCC_MAX_STRING_SIZE];
			memset(tag_buf, 0, sizeof tag_buf);
			const char* tag_str = av_fourcc_make_string(tag_buf, codec->codec_tag);
			if (tag_str != NULL && strchr(tag_str, '[') == NULL)
			{
				iw3_text_copy(dd_slice_of((uint8_t*)s.fourcc, sizeof s.fourcc), iw3_cs(tag_str));
			}
		}

		if (s.kind == IW3_VERBOSE_STREAM_VIDEO)
		{
			const char* profile = avcodec_profile_name(codec->codec_id, codec->profile);
			if (profile != NULL)
			{
				inspect_append_token(s.codec, sizeof s.codec, iw3_cs(profile));
			}
			const char* pix_name = av_get_pix_fmt_name((enum AVPixelFormat)codec->format);
			if (pix_name != NULL)
			{
				iw3_text_copy(dd_slice_of((uint8_t*)s.format, sizeof s.format), iw3_cs(pix_name));
			}
			const AVPixFmtDescriptor* desc = codec->format == AV_PIX_FMT_NONE
			                                     ? NULL
			                                     : av_pix_fmt_desc_get((enum AVPixelFormat)codec->format);
			if (desc != NULL && desc->comp[0].depth > 0)
			{
				char depth_buf[32];
				snprintf(depth_buf, sizeof depth_buf, "%dbit", desc->comp[0].depth);
				inspect_append_token(s.format, sizeof s.format, iw3_cs(depth_buf));
			}
			char col_buf[128];
			inspect_append_token(s.format, sizeof s.format,
			                     inspect_video_colour_text(codec, dd_slice_of((uint8_t*)col_buf, sizeof col_buf)));
			if (codec->color_trc == AVCOL_TRC_SMPTE2084)
			{
				inspect_append_token(s.format, sizeof s.format, iw3_cs("HDR PQ"));
			}
			else if (codec->color_trc == AVCOL_TRC_ARIB_STD_B67)
			{
				inspect_append_token(s.format, sizeof s.format, iw3_cs("HDR HLG"));
			}
			if (codec->field_order == AV_FIELD_TT || codec->field_order == AV_FIELD_BT)
			{
				inspect_append_token(s.format, sizeof s.format, iw3_cs("interlaced, top field first"));
			}
			else if (codec->field_order == AV_FIELD_BB || codec->field_order == AV_FIELD_TB)
			{
				inspect_append_token(s.format, sizeof s.format, iw3_cs("interlaced, bottom field first"));
			}
			const AVPacketSideData* mat = av_packet_side_data_get(codec->coded_side_data, codec->nb_coded_side_data,
			                                                      AV_PKT_DATA_DISPLAYMATRIX);
			if (mat != NULL && mat->size >= 9u * sizeof(int32_t))
			{
				const double theta = -av_display_rotation_get((const int32_t*)mat->data);
				if (isfinite(theta) && llround(theta) != 0)
				{
					char rot_buf[48];
					snprintf(rot_buf, sizeof rot_buf, "rotation=%" PRId64, (int64_t)llround(theta));
					inspect_append_token(s.format, sizeof s.format, iw3_cs(rot_buf));
				}
			}

			if (out->video_codec[0] == '\0' && (st->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0)
			{
				iw3_text_copy(dd_slice_of((uint8_t*)out->video_codec, sizeof out->video_codec), iw3_cs(s.codec));
				if (pix_name != NULL)
				{
					iw3_text_copy(dd_slice_of((uint8_t*)out->pixel_format, sizeof out->pixel_format), iw3_cs(pix_name));
				}
			}
		}
		else if (s.kind == IW3_VERBOSE_STREAM_AUDIO)
		{
			char rate_buf[64];
			const dd_string rate = iw3_verbose_format_sample_rate(codec->sample_rate,
			                                                      dd_slice_of((uint8_t*)rate_buf, sizeof rate_buf));
			iw3_text_copy(dd_slice_of((uint8_t*)s.format, sizeof s.format), rate);
			if (codec->ch_layout.nb_channels > 0)
			{
				char ch_buf[64];
				inspect_append_token(s.format, sizeof s.format,
				                     iw3_verbose_format_channels(codec->ch_layout.nb_channels,
				                                                 dd_slice_of((uint8_t*)ch_buf, sizeof ch_buf)));
			}
			char st_buf[32];
			const dd_string sample_type = inspect_audio_sample_type(codec,
			                                                        dd_slice_of((uint8_t*)st_buf, sizeof st_buf));
			inspect_append_token(s.format, sizeof s.format, sample_type);
			if (out->audio_codec[0] == '\0')
			{
				iw3_text_copy(dd_slice_of((uint8_t*)out->audio_codec, sizeof out->audio_codec), iw3_cs(s.codec));
				out->audio_sample_rate = codec->sample_rate;
				out->audio_channels = codec->ch_layout.nb_channels;
				iw3_text_copy(dd_slice_of((uint8_t*)out->audio_sample_type, sizeof out->audio_sample_type),
				              sample_type);
			}
		}

		(void)iw3_array_append(&out->streams, dd_view_of(&s, sizeof s));
	}

	if (media_block.rows.items.count > 0)
	{
		(void)iw3_array_append(&out->blocks, dd_view_of(&media_block, sizeof media_block));
	}
	else
	{
		iw3_array_free(&media_block.raw);
		iw3_metadata_kv_list_free(&media_block.rows);
	}

	iw3_av_format_decoder_destroy(dec);
}
