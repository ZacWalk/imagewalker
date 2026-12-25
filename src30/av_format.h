// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: FFmpeg-based media format decoder, ImageWalker 3.0 playback readers (VideoReader, AudioReader,
// SoftwareDecoder, Decoder), local media probing and poster decoding, and the system codec fallback
// interface (Media Foundation on Windows, no-op on Linux/macOS).

#ifndef IW3_AV_FORMAT_H
#define IW3_AV_FORMAT_H

#include "av_sound.h"
#include "av_subtitle.h"
#include "files.h"
#include "libdesktop/draw/surface.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/text/date.h"

#include <float.h>
#include <libavcodec/codec_id.h>
#include <libavutil/pixfmt.h>
#include <libavutil/samplefmt.h>

#ifdef __cplusplus
extern "C"
{
#endif

struct AVBufferRef;
struct AVCodecContext;
struct AVFormatContext;
struct AVFrame;
struct AVHWFramesContext;
struct AVPacket;
struct AVStream;
struct SwrContext;
struct SwsContext;
struct iw3_rendered_audio_stream;
struct iw3_load_diagnostic;
struct iw3_file_load_result;

typedef struct iw3_file_scan_result
{
	uint32_t nb_streams;
	int32_t duration;
	const iw3_bytes* xmp_packet;
	iw3_metadata_kv_list ffmpeg_metadata;
	dd_string audio_codec;
	uint32_t audio_sample_rate;
	uint16_t audio_channels;
	iw3_audio_sample_t audio_sample_type;
	dd_string video_codec;
	uint32_t width;
	uint32_t height;
	dd_string pixel_format;
	lf_picture_format picture;
	uint8_t colour_primaries;
	uint8_t colour_transfer;
	float frame_rate;
	dd_orientation orientation;
	const iw3_image* cover_art;
	int64_t created_utc;
	dd_string bitrate;
} iw3_file_scan_result;

enum
{
	IW3_SHARED_CHANNEL_LAYOUT = IW3_SHARED_FIRST_MODULE + 4,
	IW3_SHARED_TONE_MAP_LUT = IW3_SHARED_FIRST_MODULE + 5,
	IW3_SHARED_AV_PACKET = IW3_SHARED_FIRST_MODULE + 6,
	IW3_SHARED_AV_FRAME = IW3_SHARED_FIRST_MODULE + 7,
	IW3_TICKS_PER_SECOND = 10000000
};

typedef enum iw3_media_intent
{
	IW3_MEDIA_INTENT_METADATA = 0,
	IW3_MEDIA_INTENT_THUMBNAIL = 1,
	IW3_MEDIA_INTENT_PLAYBACK = 2
} iw3_media_intent;

static inline bool iw3_av_hw_decode_eligible(enum AVCodecID codec, enum AVPixelFormat format)
{
	const bool any = format == AV_PIX_FMT_NONE;
	const bool eight_bit_420 = format == AV_PIX_FMT_YUV420P || format == AV_PIX_FMT_YUVJ420P;

	switch ((int)codec)
	{
	case AV_CODEC_ID_H264:
	case AV_CODEC_ID_MPEG2VIDEO:
	case AV_CODEC_ID_VC1:
	case AV_CODEC_ID_WMV3: return any || eight_bit_420;
	case AV_CODEC_ID_HEVC:
	case AV_CODEC_ID_VP9:
	case AV_CODEC_ID_AV1: return any || eight_bit_420 || format == AV_PIX_FMT_YUV420P10LE;
	default: return false;
	}
}

static const size_t IW3_AV_FRAME_THREAD_BYTES = (size_t)192 * 1024 * 1024;

static inline int32_t iw3_av_video_decode_threads(bool frame_threading, size_t frame_bytes, uint32_t cores)
{
	const int32_t by_cores = iw3_clamp_i32((int32_t)cores, 1, 8);
	if (!frame_threading || frame_bytes == 0)
	{
		return by_cores;
	}
	const size_t raw = IW3_AV_FRAME_THREAD_BYTES / frame_bytes;
	const int32_t by_memory = (int32_t)iw3_min_size((size_t)8, iw3_max_size((size_t)2, raw));
	return iw3_min_i32(by_cores, by_memory);
}

/* ---- Tone-mapping LUT ---------------------------------------------------------------------------------------- */

typedef struct iw3_tone_map_lut iw3_tone_map_lut;

const iw3_tone_map_lut* iw3_tone_map_lut_retain(const iw3_tone_map_lut* lut);
void iw3_tone_map_lut_release(const iw3_tone_map_lut* lut);
draw_tone_map iw3_tone_map_lut_view(const iw3_tone_map_lut* lut);

/* ---- Video picture & refcounted packet / frame --------------------------------------------------------------- */

typedef struct iw3_av_video_picture
{
	int32_t width;
	int32_t height;
	dd_orientation orientation;
	dd_yuv_matrix matrix;
	bool limited_range;
	dd_chroma_siting siting;
	const iw3_tone_map_lut* tone_map;
	void* texture;
	uintptr_t index;
	void (*lock)(void* ctx);
	void (*unlock)(void* ctx);
	void* lock_ctx;
} iw3_av_video_picture;

typedef struct iw3_av_packet iw3_av_packet;
typedef struct iw3_av_frame iw3_av_frame;

iw3_av_packet* iw3_av_packet_create(void);
const iw3_av_packet* iw3_av_packet_retain(const iw3_av_packet* p);
void iw3_av_packet_release(const iw3_av_packet* p);
bool iw3_av_packet_is_empty(const iw3_av_packet* p);
int32_t iw3_av_packet_stream_index(const iw3_av_packet* p);
void iw3_av_packet_set_stream_index(iw3_av_packet* p, int32_t stream_index);
bool iw3_av_packet_is_eof(const iw3_av_packet* p);
void iw3_av_packet_set_eof(iw3_av_packet* p, bool eof);
int32_t iw3_av_packet_seek_ver(const iw3_av_packet* p);
void iw3_av_packet_set_seek_ver(iw3_av_packet* p, int32_t seek_ver);
size_t iw3_av_packet_queued_bytes(const iw3_av_packet* p);
struct AVPacket* iw3_av_packet_handle(iw3_av_packet* p);

iw3_av_frame* iw3_av_frame_create(void);
iw3_av_frame* iw3_av_frame_copy(const iw3_av_frame* other);
const iw3_av_frame* iw3_av_frame_retain(const iw3_av_frame* f);
void iw3_av_frame_release(const iw3_av_frame* f);
bool iw3_av_frame_is_empty(const iw3_av_frame* f);
double iw3_av_frame_time(const iw3_av_frame* f);
int32_t iw3_av_frame_seek_gen(const iw3_av_frame* f);
void iw3_av_frame_set_gen(iw3_av_frame* f, int32_t gen);
bool iw3_av_frame_is_eof(const iw3_av_frame* f);
void iw3_av_frame_set_eof(iw3_av_frame* f, bool eof);
double iw3_av_audio_frame_duration(const iw3_av_frame* f);
size_t iw3_av_frame_queued_bytes(const iw3_av_frame* f);
const iw3_image* iw3_av_frame_surface(const iw3_av_frame* f);
dd_image_view iw3_av_frame_image_view(const iw3_av_frame* f);
iw3_av_video_picture iw3_av_frame_picture(const iw3_av_frame* f);
void iw3_av_frame_request_cpu_frames(const iw3_av_frame* f);

/* ---- Platform hardware decode hooks (platform_win_av.c / platform_linux_app.c) ------------------------------ */

bool iw3_av_platform_hw_decode_supported(struct AVBufferRef* device, enum AVCodecID codec, int32_t bit_depth,
                                         int32_t width, int32_t height);
bool iw3_av_platform_hw_device_usable(struct AVBufferRef* device);
struct AVBufferRef* iw3_av_platform_create_hw_device(int32_t device_type);
void iw3_av_platform_decode_lock(const struct AVHWFramesContext* frames, iw3_av_video_picture* picture);

typedef struct iw3_av_hw_decode_target
{
	int32_t device_type;
	enum AVPixelFormat pix_fmt;
} iw3_av_hw_decode_target;

static inline bool iw3_av_hw_decode_target_is_available(iw3_av_hw_decode_target t)
{
	return t.device_type != 0 && t.pix_fmt != AV_PIX_FMT_NONE;
}

iw3_av_hw_decode_target iw3_av_platform_hw_decode_target(void);

/* ---- Frame selection helpers --------------------------------------------------------------------------------- */

typedef struct iw3_av_nearest_frame_choice
{
	bool found;
	bool reached;
	double best_time;
	double best_dist;
} iw3_av_nearest_frame_choice;

static inline iw3_av_nearest_frame_choice iw3_av_nearest_frame_choice_make(void)
{
	iw3_av_nearest_frame_choice c;
	c.found = false;
	c.reached = false;
	c.best_time = 0.0;
	c.best_dist = DBL_MAX;
	return c;
}

bool iw3_av_nearest_frame_choice_consider(iw3_av_nearest_frame_choice* self, double time, double wanted_time,
                                          double tolerance);

static inline bool iw3_should_drain_delayed_video_frames_at_eof(const iw3_av_nearest_frame_choice* choice)
{
	return !choice->reached;
}

bool iw3_should_use_kept_sequential_frame(double kept_time, double decoded_time, double target_time);

/* ---- Global initialisation and codec docs -------------------------------------------------------------------- */

void iw3_av_initialise(void);

typedef enum iw3_av_codec_media_type
{
	IW3_AV_CODEC_VIDEO = 0,
	IW3_AV_CODEC_AUDIO = 1,
	IW3_AV_CODEC_OTHER = 2
} iw3_av_codec_media_type;

typedef struct iw3_av_codec_doc
{
	dd_string name;
	dd_string long_name;
	iw3_av_codec_media_type media_type;
} iw3_av_codec_doc;

dd_status iw3_av_supported_codecs(iw3_array* out);
txt_date iw3_dv_extract_rec_datetime(dd_view_u8 frame);

/* ---- Colour & siting ----------------------------------------------------------------------------------------- */

typedef struct iw3_av_matrix
{
	int32_t code;
	bool assumed;
} iw3_av_matrix;

iw3_av_matrix iw3_av_video_matrix(int32_t matrix, int32_t primaries, int32_t transfer, ld_size size);
void iw3_av_frame_color_space(const struct AVFrame* frame, dd_yuv_matrix* out_matrix, bool* out_limited_range);
dd_chroma_siting iw3_av_chroma_siting(int32_t chroma_location);
void iw3_av_request_cpu_video_frames(int32_t surface_format);

/* ---- Read-ahead budgets & queues ----------------------------------------------------------------------------- */

enum
{
	IW3_AV_READ_AHEAD_MAX_FRAMES = 16,
	IW3_AV_READ_AHEAD_BYTES = 24 * 1024 * 1024,
	IW3_AV_READ_AHEAD_MIN_FRAMES = 3,
	IW3_AV_QUEUE_HARD_MAX_QUEUED = 256,
	IW3_AV_QUEUE_HARD_MAX_BYTES = 32 * 1024 * 1024
};

static inline size_t iw3_av_read_ahead_frames(size_t frame_bytes)
{
	if (frame_bytes == 0)
	{
		return IW3_AV_READ_AHEAD_MAX_FRAMES;
	}
	const size_t raw = (size_t)IW3_AV_READ_AHEAD_BYTES / frame_bytes;
	return iw3_min_size((size_t)IW3_AV_READ_AHEAD_MAX_FRAMES, iw3_max_size((size_t)IW3_AV_READ_AHEAD_MIN_FRAMES, raw));
}

typedef struct iw3_av_queue
{
	sys_mutex mutex;
	iw3_array items;
	size_t bytes;
	bool is_frame_queue;
} iw3_av_queue;

void iw3_av_packet_queue_init(iw3_av_queue* q);
void iw3_av_frame_queue_init(iw3_av_queue* q);
void iw3_av_queue_free(iw3_av_queue* q);
void iw3_av_queue_clear(iw3_av_queue* q);
dd_status iw3_av_queue_push_packet(iw3_av_queue* q, const iw3_av_packet* packet);
dd_status iw3_av_queue_push_frame(iw3_av_queue* q, const iw3_av_frame* frame);
double iw3_av_queue_front_time(iw3_av_queue* q);
bool iw3_av_queue_pop_packet(iw3_av_queue* q, const iw3_av_packet** out);
bool iw3_av_queue_pop_frame(iw3_av_queue* q, const iw3_av_frame** out);
bool iw3_av_queue_is_empty(iw3_av_queue* q);
bool iw3_av_queue_should_receive(iw3_av_queue* q);
bool iw3_av_queue_is_full(iw3_av_queue* q);

/* ---- Stream & media info ------------------------------------------------------------------------------------- */

typedef struct iw3_av_rational
{
	int32_t num;
	int32_t den;
} iw3_av_rational;

typedef struct iw3_video_info
{
	ld_size display_dimensions;
	ld_size render_dimensions;
	ld_size aspect_ratio;
	enum AVPixelFormat format;
	bool is_yuv;
} iw3_video_info;

typedef enum iw3_av_stream_type
{
	IW3_AV_STREAM_VIDEO = 0,
	IW3_AV_STREAM_AUDIO,
	IW3_AV_STREAM_DATA,
	IW3_AV_STREAM_SUBTITLE
} iw3_av_stream_type;

typedef enum iw3_av_scan
{
	IW3_AV_SCAN_UNKNOWN = 0,
	IW3_AV_SCAN_PROGRESSIVE,
	IW3_AV_SCAN_INTERLACED,
	IW3_AV_SCAN_TOP_FIELD_FIRST,
	IW3_AV_SCAN_BOTTOM_FIELD_FIRST
} iw3_av_scan;

typedef struct iw3_av_stream_info
{
	int32_t index;
	bool is_playing;
	iw3_av_stream_type type;
	dd_string title;
	dd_string codec;
	dd_string fourcc;
	dd_string language;
	dd_string pixel_format;
	dd_string profile;
	int32_t bit_depth;
	dd_string hdr_transfer;
	int32_t color_primaries;
	int32_t color_transfer;
	int32_t color_matrix;
	bool has_full_range;
	bool full_range;
	ld_size coded_size;
	iw3_av_scan scan;
	int32_t audio_sample_rate;
	int32_t audio_channels;
	iw3_audio_sample_t audio_sample_type;
	bool is_commentary;
	bool is_audio_description;
	bool is_forced;
	int32_t rotation;
	iw3_metadata_kv_list metadata;
} iw3_av_stream_info;

void iw3_av_stream_info_init(iw3_av_stream_info* s);
void iw3_av_stream_info_free(iw3_av_stream_info* s);
dd_status iw3_av_stream_info_copy(iw3_av_stream_info* dst, const iw3_av_stream_info* src);
dd_string iw3_av_colour_text(const iw3_av_stream_info* stream, dd_slice_u8 out);
dd_string iw3_av_scan_text(const iw3_av_stream_info* stream);

typedef enum iw3_metadata_standard
{
	IW3_METADATA_MEDIA = 0,
	IW3_METADATA_EXIF,
	IW3_METADATA_IPTC,
	IW3_METADATA_XMP,
	IW3_METADATA_RAW,
	IW3_METADATA_FFMPEG,
	IW3_METADATA_ICC,
	IW3_METADATA_STRUCTURE
} iw3_metadata_standard;

typedef struct iw3_metadata_block
{
	iw3_metadata_standard standard;
	iw3_metadata_kv_list values;
	uint64_t bytes;
	bool parsed;
	const iw3_bytes* raw;
} iw3_metadata_block;

void iw3_metadata_block_init(iw3_metadata_block* b, iw3_metadata_standard standard);
void iw3_metadata_block_free(iw3_metadata_block* b);
dd_status iw3_metadata_block_copy(iw3_metadata_block* dst, const iw3_metadata_block* src);

typedef struct iw3_av_media_info
{
	iw3_array streams;  /* iw3_av_stream_info */
	iw3_array metadata; /* iw3_metadata_block */
	const iw3_image* cover_art;
	dd_string pixel_format;
	dd_string video_codec;
	dd_string audio_codec;
	int32_t audio_sample_rate;
	int32_t audio_channels;
	int64_t bitrate;
	double start;
	double end;
	double video_frame_rate;
	ld_size display_dimensions;
	ld_size render_dimensions;
	dd_orientation display_orientation;
	iw3_audio_sample_t audio_sample_type;
	bool has_audio;
	bool has_video;
	bool has_multiple_audio_streams;
} iw3_av_media_info;

void iw3_av_media_info_init(iw3_av_media_info* info);
void iw3_av_media_info_free(iw3_av_media_info* info);
void iw3_av_media_info_set_tracker_metadata(iw3_av_media_info* info, dd_string title, dd_string artist,
                                            dd_string tracker, dd_string message, dd_string date, dd_string type);
iw3_audio_sample_t iw3_coded_sample_type(uint32_t bits_per_sample, bool float_samples);

/* ---- PTS correction ------------------------------------------------------------------------------------------ */

typedef struct iw3_av_pts_correction
{
	int64_t last_output;
	int64_t frame_interval;
} iw3_av_pts_correction;

void iw3_av_pts_correction_init(iw3_av_pts_correction* self);
void iw3_av_pts_correction_clear(iw3_av_pts_correction* self);
int64_t iw3_av_pts_correction_guess(iw3_av_pts_correction* self, int64_t best_effort, int64_t pts, int64_t dts,
                                    int64_t duration);

/* ---- Audio resampler & Video scaler (implemented in av_format_convert.c, WP3) -------------------------------- */

typedef struct iw3_audio_resampler iw3_audio_resampler;
typedef struct iw3_av_scaler iw3_av_scaler;

iw3_audio_resampler* iw3_audio_resampler_create(const iw3_audio_info* info);
void iw3_audio_resampler_destroy(iw3_audio_resampler* self);
void iw3_audio_resampler_flush(iw3_audio_resampler* self);
void iw3_audio_resampler_drain(iw3_audio_resampler* self, iw3_audio_buffer* audio_buffer, int32_t gen);
void iw3_audio_resampler_resample_frame(iw3_audio_resampler* self, const iw3_av_frame* frame,
                                        iw3_audio_buffer* audio_buffer);
void iw3_audio_resampler_resample(iw3_audio_resampler* self, const struct AVFrame* frame,
                                  iw3_audio_buffer* audio_buffer, double time, int32_t generation);
void iw3_audio_resampler_set_gain(iw3_audio_resampler* self, double gain);

iw3_av_scaler* iw3_av_scaler_create(void);
void iw3_av_scaler_destroy(iw3_av_scaler* self);
struct AVFrame* iw3_av_scaler_download(iw3_av_scaler* self, const struct AVFrame* frame);
bool iw3_av_scaler_scale_surface(iw3_av_scaler* self, const iw3_image* surface_in, iw3_image** surface_out,
                                 ld_size dimensions_out, bool high_quality);
bool iw3_av_scaler_convert_yuv_surface(iw3_av_scaler* self, const iw3_image* surface_in, const iw3_tone_map_lut* lut,
                                       dd_yuv_matrix matrix, dd_chroma_siting siting, iw3_image** surface_out);
bool iw3_av_scaler_scale_av_frame(iw3_av_scaler* self, const iw3_av_frame* frame, iw3_image** surface_out);
bool iw3_av_scaler_scale_frame(iw3_av_scaler* self, const struct AVFrame* frame, iw3_image** surface_out,
                               ld_size max_dim, double time, dd_orientation orientation, iw3_av_rational container_sar,
                               bool preserve_alpha, const struct AVFrame* previous, bool second_field);
iw3_image* iw3_av_scaler_presentable_surface(iw3_av_scaler* self, const struct AVFrame* frame, double time,
                                             dd_orientation orientation, dd_yuv_matrix* out_matrix,
                                             dd_chroma_siting* out_siting, const iw3_tone_map_lut** out_tone_map);
iw3_image* iw3_av_decode_still(dd_view_u8 data, ld_size max_dim, dd_string extension_hint,
                               struct iw3_load_diagnostic* diagnostic);

/* ---- Format decoder ------------------------------------------------------------------------------------------ */

typedef struct iw3_av_format_decoder iw3_av_format_decoder;

iw3_av_format_decoder* iw3_av_format_decoder_create(void);
void iw3_av_format_decoder_destroy(iw3_av_format_decoder* self);
void iw3_av_format_decoder_close(iw3_av_format_decoder* self);
bool iw3_av_format_decoder_open_path(iw3_av_format_decoder* self, dd_string path, iw3_media_intent intent);
bool iw3_av_format_decoder_open_reader(iw3_av_format_decoder* self, dd_file_reader reader,
                                       struct iw3_rendered_audio_stream* rendered_stream, dd_string path,
                                       iw3_media_intent intent);
void iw3_av_format_decoder_init_streams(iw3_av_format_decoder* self, int32_t video_track, int32_t audio_track,
                                        bool can_use_hw, bool video_only, bool can_use_threads);
iw3_audio_resampler* iw3_av_format_decoder_make_audio_resampler(const iw3_av_format_decoder* self);
dd_string iw3_av_format_decoder_path(const iw3_av_format_decoder* self);
const iw3_av_packet* iw3_av_format_decoder_read_packet(const iw3_av_format_decoder* self);
bool iw3_av_format_decoder_seek(const iw3_av_format_decoder* self, double wanted);
void iw3_av_format_decoder_extract_metadata(const iw3_av_format_decoder* self, struct iw3_file_scan_result* sr,
                                            bool with_tags);
int64_t iw3_av_format_decoder_bitrate(const iw3_av_format_decoder* self);
const iw3_image* iw3_av_format_decoder_cover_art(const iw3_av_format_decoder* self);
bool iw3_av_format_decoder_open_subtitle_stream(iw3_av_format_decoder* self, int32_t stream_index);
int32_t iw3_av_format_decoder_subtitle_stream_id(const iw3_av_format_decoder* self);
const iw3_subtitle_script* iw3_av_format_decoder_subtitle_script_info(const iw3_av_format_decoder* self);
void iw3_av_format_decoder_decode_subtitle(iw3_av_format_decoder* self, const iw3_av_packet* packet, int32_t gen,
                                           iw3_array* out_events);
void iw3_av_format_decoder_flush_subtitles(iw3_av_format_decoder* self);
bool iw3_av_format_decoder_has_audio(const iw3_av_format_decoder* self);
bool iw3_av_format_decoder_has_video(const iw3_av_format_decoder* self);
int32_t iw3_av_format_decoder_video_stream_id(const iw3_av_format_decoder* self);
int32_t iw3_av_format_decoder_audio_stream_id(const iw3_av_format_decoder* self);
iw3_video_info iw3_av_format_decoder_video_information(const iw3_av_format_decoder* self);
dd_orientation iw3_av_format_decoder_orientation(const iw3_av_format_decoder* self);
double iw3_av_format_decoder_video_frame_rate(const iw3_av_format_decoder* self);
double iw3_av_format_decoder_video_average_frame_rate(const iw3_av_format_decoder* self);
iw3_audio_info iw3_av_format_decoder_audio_info(const iw3_av_format_decoder* self);
bool iw3_av_format_decoder_extract_seek_frame(iw3_av_format_decoder* self, iw3_image** dest_surface, ld_size max_dim,
                                              double pos_numerator, double pos_denominator, const iw3_cancel* abandon,
                                              uint32_t abandon_gen);
bool iw3_av_format_decoder_extract_thumbnail(iw3_av_format_decoder* self, iw3_image** dest_surface, ld_size max_dim,
                                             double pos_numerator, double pos_denominator, bool exact_frame,
                                             double tolerance_fraction, const iw3_cancel* abandon,
                                             uint32_t abandon_gen);
bool iw3_av_format_decoder_extract_frame_at(iw3_av_format_decoder* self, iw3_image** dest_surface, ld_size max_dim,
                                            double wanted_time, double tolerance_seconds, const iw3_cancel* abandon,
                                            uint32_t abandon_gen);
void iw3_av_format_decoder_extract_audio_peaks(iw3_av_format_decoder* self, int32_t buckets, const iw3_cancel* abandon,
                                               uint32_t abandon_gen, iw3_array* out_peaks);
void iw3_av_format_decoder_extract_audio_pcm(iw3_av_format_decoder* self, int32_t sample_rate, double max_seconds,
                                             const iw3_cancel* abandon, uint32_t abandon_gen, iw3_array* out_pcm);
void iw3_av_format_decoder_extract_audio_pcm_range(iw3_av_format_decoder* self, int32_t sample_rate,
                                                   double start_seconds, double duration_seconds,
                                                   const iw3_cancel* abandon, uint32_t abandon_gen, iw3_array* out_pcm);
struct iw3_file_load_result iw3_av_format_decoder_render_frame(const iw3_av_format_decoder* self,
                                                               const iw3_av_frame* frame_in);
void iw3_av_format_decoder_info(const iw3_av_format_decoder* self, iw3_av_media_info* out);
double iw3_av_format_decoder_start_time(const iw3_av_format_decoder* self);
double iw3_av_format_decoder_end_time(const iw3_av_format_decoder* self);
double iw3_av_format_decoder_to_video_seconds(const iw3_av_format_decoder* self, int64_t vt);

/* ---- Subtitle files ------------------------------------------------------------------------------------------ */

typedef struct iw3_subtitle_file
{
	iw3_subtitle_script script;
	ld_size canvas;
	iw3_array events; /* iw3_subtitle_event */
} iw3_subtitle_file;

void iw3_subtitle_file_init(iw3_subtitle_file* sf);
void iw3_subtitle_file_free(iw3_subtitle_file* sf);
void iw3_decode_subtitle_file(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_subtitle_file* out);
dd_string iw3_subtitle_text_as_utf8(dd_string bytes, dd_arena* arena);

/* ---- ImageWalker 3.0 Media API (port of Media.h/.cpp, MediaDecode.h/.cpp, MediaSystem.h) -------------------- */

typedef enum iw3_media_stream_kind
{
	IW3_MEDIA_STREAM_VIDEO = 0,
	IW3_MEDIA_STREAM_AUDIO,
	IW3_MEDIA_STREAM_SUBTITLE
} iw3_media_stream_kind;

typedef struct iw3_media_stream_info
{
	iw3_media_stream_kind kind;
	int32_t index;
	dd_string name; /* interned */
	bool is_default;
	bool playable;
	dd_string language; /* interned */
	bool forced;
} iw3_media_stream_info;

typedef struct iw3_media_info
{
	int64_t duration;
	int32_t width;
	int32_t height;
	double frame_rate;
	dd_string codec; /* interned */
	char error[IW3_LINE_CAP];
	bool has_duration;
	bool has_video;
	bool has_audio;
	iw3_array streams; /* iw3_media_stream_info */
} iw3_media_info;

void iw3_media_info_init(iw3_media_info* info);
void iw3_media_info_free(iw3_media_info* info);
dd_status iw3_media_info_copy(iw3_media_info* dst, const iw3_media_info* src);

typedef enum iw3_media_repeat
{
	IW3_REPEAT_NONE = 0,
	IW3_REPEAT_ALL,
	IW3_REPEAT_ONE
} iw3_media_repeat;

typedef struct iw3_playback_options
{
	int32_t volume;
	bool muted;
	bool auto_play;
	bool auto_advance;
	bool resume;
	iw3_media_repeat repeat;
	char audio_output[128];
} iw3_playback_options;

static inline iw3_playback_options iw3_playback_options_default(void)
{
	iw3_playback_options o;
	memset(&o, 0, sizeof(o));
	o.volume = 100;
	o.resume = true;
	o.repeat = IW3_REPEAT_NONE;
	return o;
}

typedef enum iw3_media_advance_kind
{
	IW3_ADVANCE_NONE = 0,
	IW3_ADVANCE_STOP,
	IW3_ADVANCE_HOLD,
	IW3_ADVANCE_NEXT
} iw3_media_advance_kind;

typedef struct iw3_sequence_end
{
	bool slideshow;
	bool photo;
	bool playable;
	bool media_ended;
	bool photo_elapsed;
	bool can_next;
	bool has_next;
	bool next_is_current;
	bool has_wrapped;
	bool wrapped_is_current;
	iw3_media_repeat repeat;
	bool auto_advance;
} iw3_sequence_end;

static inline iw3_media_advance_kind iw3_media_advance(const iw3_sequence_end* end)
{
	if (end->slideshow && !end->photo && !end->playable)
	{
		return IW3_ADVANCE_STOP;
	}
	if (!(end->photo ? end->photo_elapsed : end->media_ended))
	{
		return IW3_ADVANCE_NONE;
	}
	if (!end->can_next)
	{
		return IW3_ADVANCE_STOP;
	}
	if (end->repeat == IW3_REPEAT_ONE)
	{
		return IW3_ADVANCE_HOLD;
	}
	if (!end->slideshow && !end->auto_advance)
	{
		return IW3_ADVANCE_STOP;
	}
	if (end->has_next)
	{
		return end->next_is_current ? IW3_ADVANCE_HOLD : IW3_ADVANCE_NEXT;
	}
	if (end->repeat == IW3_REPEAT_ALL && end->has_wrapped)
	{
		return end->wrapped_is_current ? IW3_ADVANCE_HOLD : IW3_ADVANCE_NEXT;
	}
	return IW3_ADVANCE_STOP;
}

bool iw3_media_is_media(iw3_item_kind kind);
dd_string iw3_media_duration_text(int64_t ticks, dd_slice_u8 out);
double iw3_media_frame_rate(uint32_t numerator, uint32_t denominator);
void iw3_media_probe(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_media_info* out);
iw3_image* iw3_media_poster(dd_string path, int32_t max_width, int32_t max_height, const iw3_cancel* cancel,
                            uint32_t gen);

typedef enum iw3_media_sample_format
{
	IW3_MEDIA_SAMPLE_FLOAT32 = 0,
	IW3_MEDIA_SAMPLE_INT16,
	IW3_MEDIA_SAMPLE_INT32
} iw3_media_sample_format;

typedef struct iw3_media_audio_format
{
	uint32_t sample_rate;
	uint32_t channels;
	uint64_t channel_mask;
	iw3_media_sample_format format;
} iw3_media_audio_format;

static inline uint32_t iw3_media_audio_format_frame_bytes(const iw3_media_audio_format* fmt)
{
	return fmt->channels * (fmt->format == IW3_MEDIA_SAMPLE_INT16 ? 2u : 4u);
}

typedef struct iw3_media_video_frame
{
	int64_t time;
	int64_t duration;
	const iw3_image* picture; /* retained */
	bool early;
} iw3_media_video_frame;

void iw3_media_video_frame_init(iw3_media_video_frame* frame);
void iw3_media_video_frame_free(iw3_media_video_frame* frame);

typedef struct iw3_media_audio_block
{
	int64_t time;
	iw3_array samples; /* uint8_t */
} iw3_media_audio_block;

void iw3_media_audio_block_init(iw3_media_audio_block* block);
void iw3_media_audio_block_free(iw3_media_audio_block* block);

typedef enum iw3_media_read_result
{
	IW3_MEDIA_READ_SAMPLE = 0,
	IW3_MEDIA_READ_END,
	IW3_MEDIA_READ_FAILED
} iw3_media_read_result;

/* VideoReader */
typedef struct iw3_media_video_reader iw3_media_video_reader;

typedef struct iw3_video_output
{
	bool gpu;    /* allow hardware decoding and tone mapping */
	bool planar; /* the consumer accepts NV12 and P010 as well as packed pictures */
} iw3_video_output;

iw3_media_video_reader* iw3_media_video_reader_create(void);
void iw3_media_video_reader_destroy(iw3_media_video_reader* self);
bool iw3_media_video_reader_open(iw3_media_video_reader* self, dd_string path, const iw3_cancel* cancel, uint32_t gen,
                                 int32_t stream, int32_t subtitle, iw3_video_output output);
const iw3_media_info* iw3_media_video_reader_info(const iw3_media_video_reader* self);
dd_string iw3_media_video_reader_error(const iw3_media_video_reader* self);
int32_t iw3_media_video_reader_stream_index(const iw3_media_video_reader* self);
int32_t iw3_media_video_reader_subtitle_index(const iw3_media_video_reader* self);
iw3_media_read_result iw3_media_video_reader_read(iw3_media_video_reader* self, iw3_media_video_frame* frame,
                                                  ld_size limit);
bool iw3_media_video_reader_seek(iw3_media_video_reader* self, int64_t time);
/* Frames due by deadline are late, and the reader thins them to catch up; with drop_decode, the decoder may also
   drop frames nothing references. INT64_MIN: no deadline, every frame is converted. */
void iw3_media_video_reader_set_deadline(iw3_media_video_reader* self, int64_t deadline, bool drop_decode);
void iw3_media_video_reader_take_subtitles(iw3_media_video_reader* self, iw3_array* out_events);
void iw3_media_video_reader_publish_rendered_subtitles(iw3_media_video_reader* self, iw3_subtitle_events* store);

/* AudioReader */
typedef struct iw3_media_audio_reader iw3_media_audio_reader;

iw3_media_audio_reader* iw3_media_audio_reader_create(void);
void iw3_media_audio_reader_destroy(iw3_media_audio_reader* self);
bool iw3_media_audio_reader_open(iw3_media_audio_reader* self, dd_string path, const iw3_cancel* cancel, uint32_t gen,
                                 int32_t stream);
const iw3_media_info* iw3_media_audio_reader_info(const iw3_media_audio_reader* self);
dd_string iw3_media_audio_reader_error(const iw3_media_audio_reader* self);
int32_t iw3_media_audio_reader_stream_index(const iw3_media_audio_reader* self);
bool iw3_media_audio_reader_decode_audio(iw3_media_audio_reader* self, const iw3_media_audio_format* format);
iw3_media_read_result iw3_media_audio_reader_read(iw3_media_audio_reader* self, iw3_media_audio_block* block);
bool iw3_media_audio_reader_seek(iw3_media_audio_reader* self, int64_t time);

/* SoftwareDecoder */
typedef struct iw3_media_software_decoder iw3_media_software_decoder;

iw3_media_software_decoder* iw3_media_software_decoder_create(void);
void iw3_media_software_decoder_destroy(iw3_media_software_decoder* self);
bool iw3_media_software_decoder_open(iw3_media_software_decoder* self, dd_string path, const iw3_cancel* cancel,
                                     uint32_t gen, bool video_only);
const iw3_media_info* iw3_media_software_decoder_info(const iw3_media_software_decoder* self);
bool iw3_media_software_decoder_has_video(const iw3_media_software_decoder* self);
bool iw3_media_software_decoder_has_audio(const iw3_media_software_decoder* self);
bool iw3_media_software_decoder_decode_audio(iw3_media_software_decoder* self, const iw3_media_audio_format* format);
iw3_media_read_result iw3_media_software_decoder_read_video(iw3_media_software_decoder* self,
                                                            iw3_media_video_frame* frame, ld_size limit);
iw3_media_read_result iw3_media_software_decoder_read_audio(iw3_media_software_decoder* self,
                                                            iw3_media_audio_block* block);
bool iw3_media_software_decoder_seek(iw3_media_software_decoder* self, int64_t time);
dd_string iw3_media_software_decoder_error(const iw3_media_software_decoder* self);

void iw3_media_probe_software(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_media_info* out);
const iw3_image* iw3_media_picture_at(iw3_media_video_reader* reader, int64_t time, ld_size limit,
                                      const iw3_cancel* cancel, uint32_t gen);
dd_string iw3_media_subtitle_text(dd_string codec, dd_view_u8 packet, dd_slice_u8 out);

/* System codec fallback (Media Foundation on Windows, no-op on Linux/macOS) */
typedef struct iw3_media_system_decoder iw3_media_system_decoder;

void iw3_media_system_probe(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_media_info* out);
iw3_image* iw3_media_system_poster(dd_string path, int32_t max_width, int32_t max_height, const iw3_cancel* cancel,
                                   uint32_t gen);
iw3_media_system_decoder* iw3_media_system_open(dd_string path, bool video);
void iw3_media_system_decoder_destroy(iw3_media_system_decoder* self);
dd_string iw3_media_system_decoder_error(const iw3_media_system_decoder* self);
bool iw3_media_system_decoder_has_video(const iw3_media_system_decoder* self);
bool iw3_media_system_decoder_has_audio(const iw3_media_system_decoder* self);
bool iw3_media_system_decoder_can_seek(const iw3_media_system_decoder* self);
bool iw3_media_system_decoder_duration(const iw3_media_system_decoder* self, int64_t* out_duration);
bool iw3_media_system_decoder_decode_audio(iw3_media_system_decoder* self, const iw3_media_audio_format* format);
iw3_media_read_result iw3_media_system_decoder_read_video(iw3_media_system_decoder* self, iw3_media_video_frame* frame);
iw3_media_read_result iw3_media_system_decoder_read_audio(iw3_media_system_decoder* self, iw3_media_audio_block* block);
bool iw3_media_system_decoder_seek(iw3_media_system_decoder* self, int64_t time);

/* Test seam for suppressing Media Foundation acquisition on the current thread. */
bool iw3_media_native_scoped_unavailable_begin(void);
void iw3_media_native_scoped_unavailable_end(bool previous);

/* Unified Decoder (bundled FFmpeg + system fallback) */
typedef struct iw3_media_decoder iw3_media_decoder;

iw3_media_decoder* iw3_media_decoder_create(void);
void iw3_media_decoder_destroy(iw3_media_decoder* self);
bool iw3_media_decoder_open(iw3_media_decoder* self, dd_string path, const iw3_cancel* cancel, uint32_t gen);
bool iw3_media_decoder_decode_audio(iw3_media_decoder* self, const iw3_media_audio_format* format);
dd_string iw3_media_decoder_error(const iw3_media_decoder* self);
bool iw3_media_decoder_has_video(const iw3_media_decoder* self);
bool iw3_media_decoder_has_audio(const iw3_media_decoder* self);
dd_string iw3_media_decoder_notice(const iw3_media_decoder* self);
bool iw3_media_decoder_can_seek(const iw3_media_decoder* self);
bool iw3_media_decoder_duration(const iw3_media_decoder* self, int64_t* out_duration);
iw3_media_read_result iw3_media_decoder_read_video(iw3_media_decoder* self, iw3_media_video_frame* frame);
iw3_media_read_result iw3_media_decoder_read_audio(iw3_media_decoder* self, iw3_media_audio_block* block);
bool iw3_media_decoder_seek(iw3_media_decoder* self, int64_t time);

#ifdef __cplusplus
}
#endif

#endif
