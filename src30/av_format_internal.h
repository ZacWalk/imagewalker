// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Internal shared definitions between av_format.c and av_format_convert.c.

#ifndef IW3_AV_FORMAT_INTERNAL_H
#define IW3_AV_FORMAT_INTERNAL_H

#include "av_format.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/settings.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/timecode.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#ifdef __cplusplus
extern "C"
{
#endif

struct iw3_channel_layout
{
	iw3_shared shared; /* IW3_SHARED_CHANNEL_LAYOUT */
	AVChannelLayout layout;
};

struct iw3_tone_map_lut
{
	iw3_shared shared; /* IW3_SHARED_TONE_MAP_LUT */
	int32_t size;
	iw3_array rgba; /* uint16_t */
};

struct iw3_av_packet
{
	iw3_shared shared; /* IW3_SHARED_AV_PACKET */
	AVPacket* pkt;
	int32_t seek_ver;
	bool eof;
};

struct iw3_av_frame
{
	iw3_shared shared; /* IW3_SHARED_AV_FRAME */
	double time;
	int32_t gen;
	dd_orientation orientation;
	bool eof;
	AVFrame* frm;
	const iw3_image* surface;         /* retained */
	const iw3_tone_map_lut* tone_map; /* retained */
	dd_yuv_matrix matrix;
	dd_chroma_siting siting;
};

struct iw3_av_format_decoder
{
	AVFormatContext* format_context;
	dd_string path; /* interned */
	bool eof;

	iw3_av_pts_correction pts_vid;
	iw3_av_pts_correction pts_aud;

	sys_file owned_file;
	bool has_owned_file;
	dd_file_reader reader;
	uint64_t reader_pos;
	struct iw3_rendered_audio_stream* owned_rendered_stream;
	const lf_media_scan_result* media_scan;

	AVCodecContext* subtitle_context;
	int32_t subtitle_stream_index;
	iw3_av_rational subtitle_base;
	iw3_subtitle_script subtitle_script;
	ld_size subtitle_canvas;
	bool subtitle_forced;

	iw3_av_scaler* scaler;
	iw3_av_scaler* presentation_scaler;

	AVCodecContext* video_context;
	AVCodecContext* audio_context;
	AVBufferRef* hw_device_ctx;
	bool hw_decode_guard_held;

	bool has_video;
	bool has_audio;
	bool has_multiple_audio_streams;

	int32_t video_stream_index;
	int32_t audio_stream_index;
	int64_t bitrate;

	iw3_array streams; /* iw3_av_stream_info */
	const iw3_image* cover_art;

	double start_time;
	double end_time;
	uint32_t orientation; /* dd_orientation, accessed atomically via sys_atomic_*_u32 */

	double sequential_time;
	const iw3_av_frame* sequential_prev;
	const iw3_av_frame* sequential_next;

	const iw3_av_frame* field_history;
	int32_t field_history_gen;

	iw3_av_rational video_base;
	iw3_av_rational audio_base;
	iw3_av_rational video_stream_aspect_ratio;

	int64_t video_start_time;
	int64_t audio_start_time;
	int64_t time_origin;

	const iw3_cancel* io_abandon;
	uint32_t io_abandon_gen;
};

enum AVSampleFormat iw3_av_to_sample_format(iw3_audio_sample_t sample_fmt);
iw3_audio_sample_t iw3_av_from_sample_format(enum AVSampleFormat format);
const iw3_channel_layout* iw3_av_copy_channel_layout(const AVChannelLayout* src);
iw3_audio_info iw3_av_frame_audio_info(const AVFrame* frame, const iw3_audio_info* fallback);

int32_t iw3_av_try_send_packet(AVCodecContext* avctx, const AVPacket* avpkt);
int32_t iw3_av_hw_surface_format(const AVFrame* frame);
bool iw3_av_is_closing(void);
double iw3_av_calc_duration_q(int64_t t, AVRational base, int64_t start);
void iw3_av_decoder_update_orientation(iw3_av_format_decoder* self, const AVFrame* frame);
double iw3_av_decoder_field_period(const iw3_av_format_decoder* self, const AVFrame* frame, iw3_av_rational base);

int64_t iw3_av_codec_working_bytes_per_pixel(enum AVCodecID codec_id);
int64_t iw3_av_codec_pixel_ceiling(enum AVCodecID codec_id);
AVDictionary** iw3_av_alloc_stream_probe_options(const AVFormatContext* fc);
void iw3_av_free_stream_probe_options(AVDictionary*** opts, uint32_t count);
bool iw3_av_reject_over_budget_codec_working(struct iw3_load_diagnostic* diagnostic, enum AVCodecID codec_id,
                                             ld_size source_dimensions, dd_string format);

bool iw3_av_frame_uses_alpha(const AVFrame* frame);
dd_string iw3_av_normalize_still_extension_hint(dd_string extension_hint, dd_slice_u8 out);
bool iw3_av_tga_declares_alpha(dd_view_u8 data, dd_string extension_hint);
ld_size iw3_av_hinted_tga_dimensions(dd_view_u8 data, dd_string extension_hint);
bool iw3_av_reject_hinted_over_budget_still(struct iw3_load_diagnostic* diagnostic, dd_view_u8 data,
                                            dd_string extension_hint);
bool iw3_av_is_cpu_video_format(int32_t surface_format);

#ifdef __cplusplus
}
#endif

#endif
