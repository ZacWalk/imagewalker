// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Subtitles. What a subtitle track holds - text with the subset of ASS styling a player draws, or
// pictures on the video's canvas - which track a video shows, from its own streams and the sidecars beside
// it, the events a playing session keeps, and text sidecar cue parsing (SubRip, WebVTT, SubStation, SAMI,
// MPL2, MicroDVD).

#ifndef IW3_AV_SUBTITLE_H
#define IW3_AV_SUBTITLE_H

#include "iw3_base.h"
#include "libdesktop/sys/sync.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* A style from an ASS script's [V4+ Styles], with the fields a player is asked to honour. Sizes and margins
   are in the script's own pixels; colours are 0xAABBGGRR with straight alpha. */
typedef struct iw3_subtitle_style
{
	dd_string name; /* interned */
	dd_string font; /* interned */
	double size;
	uint32_t primary;
	uint32_t outline_color;
	double outline;
	bool bold;
	bool italic;
	/* As a numeric keypad lays them out: 1 to 3 along the bottom, 4 to 6 the middle, 7 to 9 the top. */
	int32_t alignment;
	int32_t margin_l;
	int32_t margin_r;
	int32_t margin_v;
} iw3_subtitle_style;

iw3_subtitle_style iw3_subtitle_style_default(void);

/* An ASS script's header: the canvas its positions and sizes are in, and its styles. */
typedef struct iw3_subtitle_script
{
	int32_t play_res_x;
	int32_t play_res_y;
	iw3_array styles; /* iw3_subtitle_style */
} iw3_subtitle_script;

void iw3_subtitle_script_init(iw3_subtitle_script* script);
void iw3_subtitle_script_free(iw3_subtitle_script* script);
dd_status iw3_subtitle_script_copy(iw3_subtitle_script* dst, const iw3_subtitle_script* src);

/* The named style, or the first, or a default one: a dialogue line naming a missing style still shows. */
iw3_subtitle_style iw3_subtitle_script_style(const iw3_subtitle_script* script, dd_string name);

void iw3_parse_ass_header(dd_string header, iw3_subtitle_script* out);

/* The fields FFmpeg gives an ASS rectangle: "ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,Effect,Text". */
typedef struct iw3_ass_event_fields
{
	dd_string style;
	dd_string text;
	int32_t margin_l;
	int32_t margin_r;
	int32_t margin_v;
} iw3_ass_event_fields;

iw3_ass_event_fields iw3_split_ass_event(dd_string ass);

typedef struct iw3_subtitle_run
{
	dd_string text; /* interned */
	uint32_t color;
	bool bold;
	bool italic;
} iw3_subtitle_run;

/* One line of dialogue, as runs styled by the overrides it carries and the style it names: bold, italic,
   colour, alignment and position. Other overrides are dropped, and so is drawing-mode text. */
typedef struct iw3_subtitle_text
{
	iw3_array runs; /* iw3_subtitle_run */
	dd_string font; /* interned */
	double size;
	double outline;
	uint32_t outline_color;
	int32_t alignment;
	int32_t margin_l;
	int32_t margin_r;
	int32_t margin_v;
	bool has_position;
	iw3_pointd position; /* \pos(x,y), in the script's pixels */
} iw3_subtitle_text;

void iw3_subtitle_text_init(iw3_subtitle_text* text);
void iw3_subtitle_text_free(iw3_subtitle_text* text);
dd_status iw3_subtitle_text_copy(iw3_subtitle_text* dst, const iw3_subtitle_text* src);
dd_string iw3_subtitle_text_plain(const iw3_subtitle_text* text, dd_slice_u8 out);
void iw3_parse_ass_dialogue(dd_string text, const iw3_subtitle_style* style, iw3_subtitle_text* out);

/* A picture subtitle as decoded, kept as palette indices until it is near enough to be shown. */
typedef struct iw3_subtitle_image
{
	ld_rect rect;
	iw3_array indices; /* uint8_t */
	iw3_array palette; /* uint32_t, 0xAARRGGBB */
} iw3_subtitle_image;

void iw3_subtitle_image_init(iw3_subtitle_image* image);
void iw3_subtitle_image_free(iw3_subtitle_image* image);
dd_status iw3_subtitle_image_copy(iw3_subtitle_image* dst, const iw3_subtitle_image* src);

/* Converts image's palette-indexed pixels to a BGRA8 iw3_image (refs 1). Caller must release. */
iw3_image* iw3_subtitle_image_surface(const iw3_subtitle_image* image);

/* A rasterised subtitle, placed on the canvas: the video's pixels. */
typedef struct iw3_subtitle_bitmap
{
	const iw3_image* surface; /* retained */
	iw3_rectd bounds;
} iw3_subtitle_bitmap;

void iw3_subtitle_bitmap_free(iw3_subtitle_bitmap* bitmap);

/* One subtitle on the presentation timeline. */
typedef struct iw3_subtitle_event
{
	double start;
	double end;
	int32_t gen;
	uint64_t id;
	bool forced;
	ld_size canvas;
	bool has_text;
	iw3_subtitle_text text;
	iw3_array images;  /* iw3_subtitle_image */
	iw3_array bitmaps; /* iw3_subtitle_bitmap */
} iw3_subtitle_event;

void iw3_subtitle_event_init(iw3_subtitle_event* event);
void iw3_subtitle_event_free(iw3_subtitle_event* event);

/* Rasterises a text event into one bitmap per block, placed on a video of video pixels.
   out_bitmaps must be initialized with stride sizeof(iw3_subtitle_bitmap). */
void iw3_render_subtitle_text(const iw3_subtitle_text* text, const iw3_subtitle_script* script, ld_size video,
                              iw3_array* out_bitmaps);

/* Converts an image event's pictures from its own canvas to the video's pixels.
   images is an iw3_array of iw3_subtitle_image; out_bitmaps is an iw3_array of iw3_subtitle_bitmap. */
void iw3_render_subtitle_images(const iw3_array* images, ld_size canvas, ld_size video, iw3_array* out_bitmaps);

/* Where a block of width x height lands on the video for an alignment, margins and an optional position. */
iw3_rectd iw3_place_subtitle(ld_size video, ld_size script_canvas, iw3_sized block, int32_t alignment, int32_t margin_l,
                             int32_t margin_r, int32_t margin_v, bool has_position, iw3_pointd position);

/* One bitmap on show and where it lands in the view. */
typedef struct iw3_subtitle_placement
{
	const iw3_subtitle_bitmap* bitmap;
	ld_rect bounds;
} iw3_subtitle_placement;

/* Where the bitmaps on show land in the view. shown is an iw3_array of iw3_subtitle_event; out_placements is an
   iw3_array of iw3_subtitle_placement. */
void iw3_place_subtitles_on_picture(const iw3_array* shown, ld_size video, ld_rect picture, int32_t clear_above,
                                    double raise, int32_t gap, iw3_array* out_placements);

/* Every subtitle event a session holds. */
typedef struct iw3_subtitle_events
{
	sys_mutex mutex;
	iw3_array events; /* iw3_subtitle_event */
	iw3_subtitle_script script;
	ld_size video;
	uint64_t next_id;
} iw3_subtitle_events;

void iw3_subtitle_events_init(iw3_subtitle_events* se);
void iw3_subtitle_events_free(iw3_subtitle_events* se);
void iw3_subtitle_events_reset(iw3_subtitle_events* se, const iw3_subtitle_script* script, ld_size video);
void iw3_subtitle_events_add(iw3_subtitle_events* se, iw3_subtitle_event* e);
void iw3_subtitle_events_add_all(iw3_subtitle_events* se, iw3_array* events);
void iw3_subtitle_events_set_layout(iw3_subtitle_events* se, ld_size video);
ld_size iw3_subtitle_events_layout(iw3_subtitle_events* se);
void iw3_subtitle_events_drop_older_than(iw3_subtitle_events* se, int32_t gen);
void iw3_subtitle_events_end_open(iw3_subtitle_events* se, double t);
void iw3_subtitle_events_prepare(iw3_subtitle_events* se, double pos);
void iw3_subtitle_events_at(iw3_subtitle_events* se, double pos, int32_t gen, bool forced_only, iw3_array* out_shown);
uint64_t iw3_subtitle_events_shown_key(iw3_subtitle_events* se, double pos, int32_t gen, bool forced_only);
size_t iw3_subtitle_events_size(iw3_subtitle_events* se);

uint64_t iw3_subtitle_shown_key(const iw3_array* shown);
void iw3_end_replaced_pictures(iw3_array* events);

typedef enum iw3_subtitle_mode
{
	IW3_SUBTITLE_MODE_OFF = 0,
	IW3_SUBTITLE_MODE_ALWAYS = 1,
	IW3_SUBTITLE_MODE_FOREIGN = 2
} iw3_subtitle_mode;

typedef struct iw3_subtitle_choice
{
	int32_t stream;    /* -1: none */
	dd_string sidecar; /* interned */
} iw3_subtitle_choice;

static inline iw3_subtitle_choice iw3_subtitle_choice_none(void)
{
	iw3_subtitle_choice c;
	c.stream = -1;
	c.sidecar = iw3_string_empty();
	return c;
}

static inline bool iw3_subtitle_choice_is_none(const iw3_subtitle_choice* c)
{
	return c == NULL || (c->stream < 0 && c->sidecar.len == 0);
}

static inline bool iw3_subtitle_choice_equal(const iw3_subtitle_choice* a, const iw3_subtitle_choice* b)
{
	return a->stream == b->stream && dd_string_eq(a->sidecar, b->sidecar);
}

typedef struct iw3_subtitle_offer
{
	iw3_subtitle_choice choice;
	dd_string language; /* interned */
	dd_string title;    /* interned */
	bool forced;
} iw3_subtitle_offer;

typedef struct iw3_sidecar_subtitle_name
{
	dd_string language; /* view into sidecar_name */
	bool forced;
} iw3_sidecar_subtitle_name;

iw3_sidecar_subtitle_name iw3_read_sidecar_subtitle_name(dd_string sidecar_name, dd_string video_name);
bool iw3_same_language(dd_string a, dd_string b);
bool iw3_is_language_word(dd_string word);

/* Whether an extension, with or without its dot, is a subtitle file's: srt, vtt, ass, ssa, smi, sub, idx, sup, mpl2. */
bool iw3_is_subtitle_extension(dd_string extension);

typedef struct iw3_styled_text_spec
{
	const iw3_subtitle_run* runs;
	size_t run_count;
	dd_string font_family;
	float font_px;
	float outline_px;
	uint32_t outline_color;
	int32_t alignment;
	int32_t wrap_width;
} iw3_styled_text_spec;

iw3_image* iw3_render_styled_text(const iw3_styled_text_spec* spec);

/* A language's English name, from its code or name: the text itself if unknown, empty for none or "und". */
dd_string iw3_language_name(dd_string language, dd_slice_u8 out);

/* How a menu names a subtitle file: its language, whether it is forced, and the file's name. */
dd_string iw3_subtitle_file_name(const iw3_subtitle_offer* file, dd_slice_u8 out);

/* offers is an iw3_array of iw3_subtitle_offer. */
iw3_subtitle_choice iw3_choose_subtitles(const iw3_array* offers, iw3_subtitle_mode mode, dd_string preferred_language,
                                         dd_string audio_language);

typedef struct iw3_subtitle_request
{
	bool has_chosen;
	iw3_subtitle_choice chosen;
	iw3_array sidecars; /* iw3_subtitle_offer */
	iw3_subtitle_mode mode;
	dd_string language; /* interned */
} iw3_subtitle_request;

typedef struct iw3_subtitle_state
{
	iw3_array offers; /* iw3_subtitle_offer */
	iw3_subtitle_choice choice;
} iw3_subtitle_state;

/* Appends offers from the first 128 sidecar names, separated by whitespace, commas or semicolons. */
void iw3_sidecar_subtitle_offers(dd_string video_path, dd_string sidecars, iw3_array* out_offers);

/* Pairs text subtitle files among names with video_path, sorted by natural compare. out_offers is an iw3_array of
   iw3_subtitle_offer. */
void iw3_subtitle_files(dd_string video_path, dd_view_string names, iw3_array* out_offers);

/* Enumerates video_path's folder and calls iw3_subtitle_files. */
void iw3_subtitle_files_in_folder(dd_string video_path, const iw3_cancel* cancel, uint32_t gen, iw3_array* out_offers);

/* ---- Plain text cue parsing (port of Subtitles.h/.cpp for ImageWalker's text subtitle sidecars) ------------- */

/* A subtitle's text and when it shows, in 100-nanosecond ticks on the media's timeline. */
typedef struct iw3_media_subtitle_event
{
	int64_t start;
	int64_t end;
	dd_string text; /* interned */
} iw3_media_subtitle_event;

/* Parses bytes (UTF-8, UTF-16 BOM, or Windows-1252) in the format named by extension (srt, vtt, ass, ssa, smi, mpl2,
   sub) into out_events (iw3_array of iw3_media_subtitle_event), sorted by start time. */
void iw3_parse_subtitles(dd_view_u8 bytes, dd_string extension, double frame_rate, iw3_array* out_events);

/* Reads path and parses its text subtitle cues into out_events (iw3_array of iw3_media_subtitle_event). */
void iw3_read_subtitle_file(dd_string path, double frame_rate, const iw3_cancel* cancel, uint32_t gen,
                            iw3_array* out_events);

#ifdef __cplusplus
}
#endif

#endif
